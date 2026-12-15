#include "panel.h"
#include "scan.h"
#include "signatures.h"
#include "view.h"
#include "names.h"
#include "log.h"
#include <atomic>
#include <map>
#include <commctrl.h>

namespace recap::panel {
namespace {
const D2RL::PluginContext *context;
const D2RL::PanelService *panels;
const D2RL::WidgetService *widgets;
D2RL::Panels::RegistrationHandle handle = 0;
using FindPanelFn = void *(*)(const char *) noexcept;
using FindChildFn = void *(*)(void *, const char *) noexcept;
struct TextView {
	const char *text;
	uint64_t size;
};
using SetTextFn = void (*)(void *, const TextView *) noexcept;
FindPanelFn findPanel;
FindChildFn findChild;
SetTextFn setText;
using ScreenPosFn = void *(*)(void *, int32_t *) noexcept;
ScreenPosFn screenPos;
int32_t clipOffset = 0;
float uiScale = .5f;
view::Navigation nav;
std::array<size_t, 3> detailPages{1, 1, 1};
bool dirty = true, wasOpen = false, resetPage = false;
bool keyboardFocus = false;
uint64_t reportSession = 0, reportDeath = 0;
size_t reportCount = 0;
std::atomic<int> pending{0}, wheel{0};
std::atomic<bool> shown{false};
std::atomic<HWND> window{nullptr};
std::atomic<bool> removing{false};
HMODULE windowModule = nullptr;
UINT removeMessage = 0;
bool atDeath = false, summaryVisible = false, padConnected = false;
std::atomic<bool> toggleSummary{false};
std::atomic<uint64_t> buttonBounds{0};
std::atomic<int> hover{-1};
std::atomic<bool> closeSummary{false};
constexpr int SummaryTop = 1120;
int activeHover = -1, sourceCount = 0;
int selectedSource = -1;
constexpr UINT_PTR WheelSubclass = 1;
constexpr int W = 2520, H = 1940, Top = 350, Bottom = 1640;
struct Rect {
	int x, y, w, h;
};
constexpr Rect SummaryButton{784, 990, 122, 120};
struct Node {
	std::string name, type, fields, text, sentText;
	Rect initial{}, rect{}, sent{};
	bool content = false, visible = true, sentVisible = true;
	double scale = 1.;
};
std::vector<Node> nodes;
std::map<std::string, size_t> ids;
using Color = std::array<int, 3>;
constexpr Color Gold{202, 173, 118}, White{218, 215, 202}, Red{202, 55, 53}, Muted{160, 146, 117};
constexpr const char *ElementNames[]{"Physical", "Fire", "Lightning", "Cold", "Poison", "Magic"};
constexpr Color ElementColors[]{{163, 153, 139}, {193, 85, 16}, {45, 81, 217}, {68, 156, 195}, {76, 139, 25}, {170, 100, 190}};
std::string Rgb(Color c, double alpha = 1) {
	std::ostringstream o;
	o << '[' << c[0] / 255. << ',' << c[1] / 255. << ',' << c[2] / 255. << ',' << alpha << ']';
	return o.str();
}
void Add(std::string name, const char *type, Rect rect, std::string fields, bool content = true) {
	if (name.starts_with("Card")) rect.y += SummaryTop;
	ids[name] = nodes.size();
	nodes.push_back({std::move(name), type, std::move(fields), {}, {}, rect, rect, rect, content});
}
void Box(const std::string &name, Rect r, bool content = true, double alpha = .40) {
	Add(name, "NineTileImageWidget", r,
		"\"filename\":\"PANEL/TooltipBorder/TooltipBorder\",\"tileScale\":0.45,\"backgroundColor\":[0.025,0.022,0.019," + std::to_string(alpha) + "]", content);
}
void Rectangle(const std::string &name, Rect r, Color c, double alpha = 1, bool content = true) {
	Add(name, "RectangleWidget", r, "\"color\":" + Rgb(c, alpha), content);
}
void Label(const std::string &name, Rect r, int size, Color c = White, const char *align = "left", bool content = true) {
	std::ostringstream o;
	o << "\"text\":\"\",\"truncateWithEllipsis\":true,\"style\":{\"options\":{\"hideOverflow\":true,\"lineWrap\":false},\"pointSize\":" << size
	  << ",\"fontColor\":{\"r\":" << c[0] << ",\"g\":" << c[1] << ",\"b\":" << c[2]
	  << ",\"a\":255},\"dropShadow\":\"$DefaultDropShadow\",\"alignment\":{\"h\":\"" << align << "\",\"v\":\"center\"}}";
	Add(name, "TextBoxWidget", r, o.str(), content);
}
void Button(const std::string &name, Rect r, const char *action, bool content = true) {
	Add(name, "ButtonWidget", r, std::string("\"onClickMessage\":\"PanelManager:OpenPanel:death-recap/") + action + "\"", content);
}
Node &Get(const std::string &name) { return nodes[ids.at(name)]; }
void Text(const std::string &name, std::string value) { Get(name).text = std::move(value); }
void Move(const std::string &name, int y) { Get(name).rect.y = y; }
void Visible(const std::string &name, bool value) { Get(name).visible = value; }
void Art(std::string name, int x, int y, const std::string &path, double scale = 1.) {
	Add(std::move(name), "ImageWidget", {x, y, 0, 0}, "\"filename\":\"" + path + "\"", false);
	nodes.back().scale = scale;
}
void SummaryLayout() {
	Box("Badge", SummaryButton, false, .96);
	for (int i = 0; i < 3; ++i)
		Rectangle("BadgeBar" + std::to_string(i), {810 + 25 * i, 1040 - i * 13, 16, 36 + i * 13}, Gold, 1., false);
	Label("BadgeHint", {465, 908, 760, 68}, 36, White, "center", false);
	Art("Card", 507, 0, "PANEL/Loot_Filter/LootFilter_Modal_Profile", 1.21);
	Art("CardPlate", 960, 2, "PANEL/Quest_Log/QuestLogDialogueButton", 1.42);
	Art("CardSkull", 552, 3, "Frontend/HD/Frontend_CharSelectScrollSkull", .88);
	Label("CardTitle", {998, 11, 524, 78}, 43, Gold, "center", false);
	Add("CardClose", "ButtonWidget", {1890, 14, 83, 84}, R"("filename":"PANEL/closebtn_4x","hoveredFrame":3)", false);
	Label("CardTotal", {595, 107, 1330, 56}, 34, White, "center", false);
	for (const auto &[name, x, y] : {std::tuple{"Types", 581, 171}, {"Attackers", 1275, 171}, {"Effects", 1275, 487}}) {
		Art(std::string("CardHead") + name, x, y, "PANEL/Chronicle/Slot_List_Long", .615);
		Label(std::string("Card") + name, {x + 42, y, 600, 56}, 34, Gold, "left", false);
	}
	const char *icons[]{"physical", "fire", "ice", "lightning", "poison", "magic"};
	for (int i = 0; i < 6; ++i) {
		const int y = 237 + i * 97;
		const auto n = std::to_string(i);
		Art("CardRow" + n, 583, y, "Controller/Panel/CharacterSheet/V2/CharacterSheet_ResistanceInset", .91);
		Art("CardIcon" + n, 604, y + 15, std::string("Controller/HUD/EffectIcons/immune_") + icons[i]);
		Label("CardType" + n, {689, y + 6, 335, 51}, 33, White, "left", false);
		Label("CardValue" + n, {1065, y + 14, 153, 68}, 32, White, "center", false);
		Rectangle("CardTrack" + n, {688, y + 61, 330, 16}, {60, 54, 47}, 1, false);
		Rectangle("CardFill" + n, {688, y + 61, 330, 16}, ElementColors[view::DamageOrder[i]], 1, false);
	}
	Art("CardOuterRing", 1298, 238, "PANEL/Loot_Filter/Select_Slot_Circle", 3.34);
	for (int i = 0; i < view::RingSteps; ++i) {
		const auto angle = (i + .5) * view::Tau / view::RingSteps;
		for (int j = 0; j < 3; ++j) {
			const int radius = 62 + j * 14;
			const Rect r{view::RingX + int(radius * std::sin(angle)) - 8, view::RingY - int(radius * std::cos(angle)) - 8, 16, 16};
			const auto n = std::to_string(i) + "_" + std::to_string(j);
			Rectangle("CardArc" + n, r, {158, 146, 120}, 1., false);
			Rectangle("CardShade" + n, r, {82, 76, 67}, 1., false);
			Rectangle("CardLit" + n, r, {245, 202, 112}, 1., false);
		}
	}
	Art("CardInnerRing", 1357, 297, "PANEL/Loot_Filter/Select_Slot_Circle", 1.58);
	Label("CardCount", {1550, 266, 350, 60}, 33, Gold, "left", false);
	Label("CardNumber", {1550, 325, 350, 64}, 42, White, "left", false);
	Label("CardUnits", {1550, 391, 350, 52}, 28, White, "left", false);
	Art("CardStateBody", 1273, 546, "PANEL/Chronicle/Slot_List_XL", .57);
	for (int i = 0; i < 4; ++i)
		Label("CardState" + std::to_string(i), {1300, 546 + i * 40, 600, 40}, 28, White, "left", false);
	Label("CardHint", {1300, 709, 597, 41}, 28, Gold, "left", false);
	Box("CardTip", {1880, 218, 650, 510}, false, .98);
	for (int i = 0; i < 8; ++i)
		Label("CardTip" + std::to_string(i), {1910, 242 + i * 57, 590, 54}, 32, i == 0 ? Gold : White, "left", false);
}
std::string Layout() {
	Add("Catcher", "ClickCatcherWidget", {0, 0, W, H}, "\"visible\":true", false);
	for (int i = 0; i < 3; ++i)
		Add("Texture" + std::to_string(i), "ImageWidget",
			{0,
			 i == 0	  ? 0
			 : i == 1 ? 517
					  : 1023,
			 1245, 453},
			"\"filename\":\"PANEL/Modals/Modal_No_Title_BG\"", false);
	Add("ScaleMarker", "Widget", {W, 0, 0, 0}, "\"visible\":false", false);
	Box("TitlePlate", {800, -10, 920, 138}, false);
	Label("Title", {815, 5, 890, 100}, 64, Gold, "center", false);
	Label("Died", {170, 145, 2180, 110}, 82, Red, "center", false);
	Rectangle("HeaderRule", {500, 255, 1520, 2}, {100, 24, 21}, .65, false);
	Label("Context", {160, 266, 2200, 58}, 39, White, "center", false);
	Box("KillingFrame", {150, 0, 2220, 310});
	Label("KillingTitle", {220, 24, 1350, 55}, 39, Gold);
	for (int i = 0; i < 3; ++i) {
		const auto n = std::to_string(i);
		const int y = 86 + i * 65;
		Label("Source" + n, {220, y, 615, 55}, 37);
		Rectangle("SourceTrack" + n, {855, y + 18, 355, 22}, {44, 41, 36});
		Rectangle("SourceBar" + n, {855, y + 18, 355, 22}, {151, 45, 34});
		Label("Loss" + n, {1230, y, 300, 55}, 36, White, "right");
	}
	Label("ResistTitle", {1660, 24, 640, 55}, 37, Gold);
	Label("ResistA", {1660, 86, 640, 55}, 32);
	Label("ResistB", {1660, 151, 640, 55}, 32);
	Label("States", {1660, 216, 640, 55}, 32, Muted);
	Label("Attacker", {245, 90, 1320, 90}, 66, Gold);
	Label("Ability", {245, 200, 1300, 68}, 41);
	Rectangle("KillingDivider", {1600, 42, 2, 225}, Gold, .4);
	Label("FinalLabel", {1670, 55, 360, 62}, 32);
	Label("Final", {1980, 50, 300, 76}, 48, Red, "right");
	Label("FinalUnavailable", {1980, 50, 300, 76}, 30, Red, "right");
	Label("OverkillUnavailable", {1980, 175, 300, 76}, 30, White, "right");
	Rectangle("FinalRule", {1660, 150, 630, 2}, Muted, .28);
	Label("OverkillLabel", {1670, 179, 360, 62}, 32);
	Label("Overkill", {1980, 175, 300, 76}, 44, White, "right");
	Box("DamageFrame", {150, 360, 1110, 450});
	Box("LifeFrame", {1300, 360, 1070, 450});
	Label("DamageTitle", {188, 374, 1030, 62}, 43, Gold);
	Label("LifeTitle", {1350, 374, 970, 62}, 43, Gold);
	Rectangle("DamageRule", {195, 450, 1015, 2}, Muted, .25);
	for (size_t i = 0; i < 6; ++i) {
		const std::string n = std::to_string(i);
		const int y = 467 + int(i) * 44;
		Label("Element" + n, {220, y, 380, 44}, 34);
		Label("Damage" + n, {595, y, 170, 44}, 34, White, "right");
		Label("Percent" + n, {785, y, 130, 44}, 32, Gold, "right");
		Rectangle("Track" + n, {945, y + 14, 270, 23}, {44, 41, 36});
		for (size_t e = 0; e < 6; ++e)
			Rectangle("Bar" + n + "_" + std::to_string(e), {945, y + 14, 0, 23}, ElementColors[e]);
	}
	Label("DamageEmpty", {220, 480, 980, 100}, 36, Muted);
	Label("DamageNote", {210, 747, 1020, 47}, 28, Muted);
	constexpr int gx = 1490, gy = 472, gw = 840, gh = 280;
	for (int i = 0; i <= 4; ++i) {
		Rectangle("GridH" + std::to_string(i), {gx, gy + i * 70, gw, 4}, {104, 96, 80}, .28);
		Rectangle("GridV" + std::to_string(i), {gx + i * 210, gy, 4, gh}, {104, 96, 80}, .23);
		Label("Axis" + std::to_string(i), {1320, gy + i * 70 - 22, 145, 45}, 30, Gold, "right");
	}
	for (const char *prefix : {"Fill", "Curve", "Heal"})
		for (size_t i = 0; i < view::Graph::Columns; ++i) {
			const Color color = std::string_view(prefix) == "Fill"	  ? Color{125, 16, 16}
								: std::string_view(prefix) == "Curve" ? Color{204, 34, 29}
																	  : Color{77, 165, 30};
			Rectangle(std::string(prefix) + std::to_string(i), {gx + int(i) * 2, gy + gh, 4, 0}, color, std::string_view(prefix) == "Fill" ? .28 : 1.);
		}
	Rectangle("LastPoint", {1490, 749, 6, 6}, {220, 44, 37});
	Label("StartTime", {1490, 756, 310, 45}, 28, Muted);
	Label("EndTime", {2090, 756, 240, 45}, 28, Muted, "right");
	Label("GraphEmpty", {1510, 540, 800, 90}, 36, Muted, "center");
	for (int i = 0; i < 3; ++i) {
		const std::string n = std::to_string(i);
		const int y = 870 + i * 130;
		Box("Section" + n, {150, y, 2220, 110});
		Rectangle("Focus" + n, {168, y + 20, 3, 70}, Gold, .85);
		Label("SectionTitle" + n, {215, y + 15, 1940, 80}, 44, Gold);
		Label("Chevron" + n, {2220, y + 12, 90, 85}, 46, Gold, "center");
		Button("Toggle" + n, {155, y + 3, 2210, 104}, ("Toggle" + n).c_str());
		Box("Details" + n, {150, y + 112, 2220, 385});
		for (int row = 0; row < 7; ++row)
			Label("Detail" + n + "_" + std::to_string(row), {220, y + 130 + row * 48, 2060, 48}, 33);
	}
	// The stock modal button supplies native texture, hover and pressed states.
	for (const std::string action : {"Previous", "Next"})
		Add(action, "ButtonWidget", {action == "Previous" ? 340 : 1630, 1715, 550, 112},
			R"("filename":"PANEL/Modals/ModalButton","onClickMessage":"PanelManager:OpenPanel:death-recap/)" + action +
				R"(","hoveredFrame":3,"pressedFrame":1,"disabledFrame":2,"textString":")" + action + R"(","pointSize":43,"textColor":"$FontColorWhite")", false);
	Add("CloseButton", "ButtonWidget", {985, 1715, 550, 112},
		R"("filename":"PANEL/Modals/ModalButton","onClickMessage":"PanelManager:OpenPanel:death-recap/Close","hoveredFrame":3,"pressedFrame":1,"disabledFrame":2,"textString":"Close","pointSize":48,"textColor":"$FontColorWhite")",
		false);
	SummaryLayout();
	std::ostringstream o;
	o << R"({"type":"Panel","name":"death-recap/Recap","fields":{"rect":{"x":-1260,"y":-970,"width":2520,"height":1940},"anchor":{"x":0.5,"y":0.5},"priority":100},"children":[)";
	bool first = true;
	for (const auto &n : nodes) {
		if (!first) o << ',';
		first = false;
		const auto &r = n.initial;
		o << "{\"type\":\"" << n.type << "\",\"name\":\"" << n.name << "\",\"fields\":{\"rect\":{\"x\":" << r.x << ",\"y\":" << r.y + (n.content ? Top : 0)
		  << ",\"width\":" << r.w << ",\"height\":" << r.h << (n.name.starts_with("Texture") ? ",\"scale\":2.024096" : n.scale != 1. ? ",\"scale\":" + std::to_string(n.scale) : "") << "}," << n.fields << "}}";
	}
	o << "]}";
	return o.str();
}
const char *KindName(Kind k) {
	constexpr const char *names[]{"Damage", "Healing", "Potion", "Regeneration / net", "Resource cost", "State", "Sample", "Death", "Other", "Effects calculation"};
	return names[std::min<size_t>(size_t(k), 9)];
}
std::string Skill(const Event *e) {
	return e && e->skill.Confirmed() ? "Ability unavailable (#" + std::to_string(e->skill.value) + ")" : "Ability unavailable";
}
std::string MeasureText(const Measure &m) { return m.known ? view::Number(m.total) + (m.unknown ? " (partial)" : "") : "Unavailable"; }
std::string StatName(uint32_t id) {
	switch (id) {
	case 34:
		return "Flat physical damage reduction";
	case 35:
		return "Flat magic damage reduction";
	case 36:
		return "Physical damage reduction";
	case 37:
		return "Magic resistance";
	case 142:
		return "Fire absorption";
	case 143:
		return "Flat fire absorption";
	case 144:
		return "Lightning absorption";
	case 145:
		return "Flat lightning absorption";
	case 148:
		return "Cold absorption";
	case 39:
		return "Fire resistance";
	case 40:
		return "Maximum fire resistance";
	case 41:
		return "Lightning resistance";
	case 42:
		return "Maximum lightning resistance";
	case 43:
		return "Cold resistance";
	case 44:
		return "Maximum cold resistance";
	case 45:
		return "Poison resistance";
	default:
		return "Defense stat #" + std::to_string(id);
	}
}
void PresentSummary(const Report &r, const Summary &s, const std::vector<const Source *> &sources, uint64_t duration) {
	for (auto &node : nodes) {
		node.visible = node.name.starts_with("Badge") || (summaryVisible && node.name.starts_with("Card"));
	}
	Text("BadgeHint", padConnected ? (summaryVisible ? "LB  Hide Summary" : "RB  Show Summary")
								   : (summaryVisible ? "Hide Death Summary" : "Show Death Summary"));
	Visible("BadgeHint", padConnected || activeHover == 200);
	if (!summaryVisible) return;

	Text("CardTitle", "Death Summary");
	const bool incomplete = r.windowTruncated || r.sequenceGap || r.feedDropped;
	const auto span = r.timeline.empty() ? duration : std::min(duration, r.deathMs - r.timeline.front().ms);
	Text("CardTotal", "Life Lost  " + MeasureText(s.actualLifeLost) + "   |   " + view::Seconds(span) + "s" + (incomplete ? "   |   Partial window" : ""));
	Text("CardTypes", s.separateEffects ? "After Effects" : "Damage Taken");
	Text("CardAttackers", "Attackers");
	Text("CardEffects", "Active Effects");
	Text("CardCount", "Life Debits");
	uint64_t debits = 0;
	for (const auto &event : r.timeline)
		if (event.kind == Kind::Damage && GrossKnown(event.life) && event.life.lost.value > 0) ++debits;
	Text("CardNumber", debits ? std::to_string(debits) : "--");
	sourceCount = int(std::count_if(sources.begin(), sources.end(), [](auto source) { return source->life.total > 0; }));
	Text("CardUnits", padConnected ? "D-pad: sources" : std::to_string(sourceCount) + (sourceCount == 1 ? " source" : " sources"));
	const auto total = s.actualLifeLost.total;
	const int focus = activeHover >= 0 && activeHover < view::RingSteps ? view::Sector(sources, total, activeHover) : selectedSource;
	for (int i = 0; i < view::RingSteps; ++i) {
		const auto sector = view::Sector(sources, total, i);
		const bool gap = sector != view::Sector(sources, total, (i + 1) % view::RingSteps) && sector == view::Sector(sources, total, (i + view::RingSteps - 1) % view::RingSteps);
		for (int j = 0; j < 3; ++j) {
			const auto n = std::to_string(i) + "_" + std::to_string(j);
			const bool neutral = sector >= 0 && !gap && sector != focus;
			Visible("CardArc" + n, neutral && sector % 2 == 0);
			Visible("CardShade" + n, neutral && sector % 2 != 0);
			Visible("CardLit" + n, sector >= 0 && !gap && sector == focus);
		}
	}
	const Defense empty{};
	const auto &defense = r.timeline.empty() ? empty : r.timeline.back().defense;
	if (defense.stateEvidence == Evidence::Confirmed) {
		Text("CardState0", "State IDs" + std::string(defense.statesTruncated ? " (partial)" : ""));
		for (size_t i = 0; i < std::min<size_t>(defense.stateCount, defense.states.size()); ++i)
			Get("CardState" + std::to_string(1 + i / 6)).text += " " + std::to_string(defense.states[i]);
	} else {
		Text("CardState0", "States unavailable");
		if (defense.statCount) {
			Text("CardState1", "Raw resistances");
			Text("CardState2", "Fire " + view::RawResistance(defense, 39) + "    Cold " + view::RawResistance(defense, 43));
			Text("CardState3", "Ltng " + view::RawResistance(defense, 41) + "    Poison " + view::RawResistance(defense, 45));
		}
	}
	Text("CardHint", "* Partial   -- Unknown");
	int64_t components = 0;
	for (const auto &m : s.postByElement) components += m.total;
	for (int i = 0; i < 6; ++i) {
		const auto n = std::to_string(i);
		const auto type = view::DamageOrder[i];
		const auto &m = s.postByElement[type];
		const std::string value = !m.known || (!m.total && m.unknown) ? "--" : view::Number(m.total) + (m.unknown ? "*" : "");
		Text("CardType" + n, ElementNames[type]);
		Text("CardValue" + n, value);
		Get("CardFill" + n).rect.w = components ? int(330 * m.total / components) : 0;
	}
	std::vector<std::string> tip;
	if (focus >= 0 && focus < sourceCount) {
		const auto &source = *sources[size_t(focus)];
		const auto &event = r.timeline[source.first];
		tip.push_back(SourceName(r, event) + (event.attacker.Confirmed() ? " #" + std::to_string(event.attacker.value.id) : ""));
		tip.push_back("Life lost  " + MeasureText(source.life));
		for (const auto type : view::DamageOrder)
			if (source.elements[type].total > 0) tip.push_back(std::string(ElementNames[type]) + "  " + view::Number(source.elements[type].total) + (source.elements[type].unknown ? "*" : ""));
		if (tip.size() == 2) tip.push_back("Types unavailable");
	} else if (activeHover >= 100 && activeHover < 106) {
		const auto type = view::DamageOrder[activeHover - 100];
		auto stage = [](const Measure &m) {
			return m.known ? view::Number(m.total) + (m.unknown ? "*" : "") : "--";
		};
		tip = {std::string(ElementNames[type]) + " Damage", "Before effects  " + stage(s.preByElement[type]),
			   "After effects  " + stage(s.postByElement[type]), "Mitigation unavailable", "Over time unavailable"};
	}
	Visible("CardTip", !tip.empty());
	Get("CardTip").rect.h = 54 + 57 * int(tip.size());
	for (int i = 0; i < 8; ++i) {
		const auto name = "CardTip" + std::to_string(i);
		Visible(name, size_t(i) < tip.size());
		if (size_t(i) < tip.size()) Text(name, tip[i]);
	}
}
void Present(const Report *report, size_t page, bool preview) {
	for (auto &n : nodes) {
		n.rect = n.initial;
		n.visible = true;
		n.text.clear();
	}
	for (auto &n : nodes)
		if (n.name.starts_with("Card") || n.name.starts_with("Badge")) n.visible = false;
	Text("Title", "Death Recap");
	Text("Died", "You Have Died");
	Text("Context", preview ? "Synthetic preview - no character death" : "Character level and area unavailable");
	for (int i = 0; i < 3; ++i) {
		Visible("SourceTrack" + std::to_string(i), false);
		Visible("SourceBar" + std::to_string(i), false);
	}
	Text("KillingTitle", "Killing Blow");
	Text("FinalLabel", "Final Damage");
	Text("OverkillLabel", "Overkill");
	Text("Attacker", "Attribution unavailable");
	Text("Ability", "Ability unavailable");
	Text("Final", "");
	Text("Overkill", "");
	Text("FinalUnavailable", "Unavailable");
	Text("OverkillUnavailable", "Unavailable");
	Text("DamageEmpty", report ? "Element attribution unavailable" : "No recorded deaths");
	Text("DamageNote", "Measured post-mitigation; life loss unavailable");
	for (size_t i = 0; i < 6; ++i) {
		for (const char *prefix : {"Element", "Damage", "Percent", "Track"})
			Visible(std::string(prefix) + std::to_string(i), false);
		for (size_t e = 0; e < 6; ++e)
			Visible("Bar" + std::to_string(i) + "_" + std::to_string(e), false);
	}
	for (size_t i = 0; i < view::Graph::Columns; ++i) {
		for (const char *prefix : {"Fill", "Curve", "Heal"})
			Visible(std::string(prefix) + std::to_string(i), false);
	}
	Text("GraphEmpty", "Life telemetry unavailable");
	Visible("LastPoint", false);
	const uint64_t duration = report ? report->deathMs - report->windowStartMs : 10000;
	Text("DamageTitle", "Damage Taken (" + view::Seconds(duration) + "s)");
	Text("LifeTitle", "Life (Last " + view::Seconds(duration) + "s)");
	Text("StartTime", "-" + view::Seconds(duration) + "s");
	Text("EndTime", "0.0s");
	if (report) {
		const auto &r = *report;
		const auto s = Summarize(r);
		if (s.separateEffects) Text("DamageTitle", "After Effects (" + view::Seconds(duration) + "s)");
		if (preview && !r.areaName.empty()) Text("Context", "Synthetic preview | " + r.areaName);
		if (!preview && !r.timeline.empty()) {
			const auto &level = r.timeline.back().characterLevel;
			Text("Context", "Killed at " + (level.Confirmed() ? "Level " + std::to_string(level.value) : "level unavailable") + " in " +
								(r.areaName.empty() ? "area unavailable" : r.areaName));
		}
		const auto *fatal = KillingBlow(r);
		Text("Attacker", fatal && fatal->attacker.Confirmed() ? view::Shorten(SourceName(r, *fatal), 20) : "Attribution unavailable");
		Text("Ability", Skill(fatal));
		if (fatal) {
			if (fatal->damage.post.Confirmed()) {
				Text("Final", view::Value(fatal->damage.post));
				Visible("FinalUnavailable", false);
			}
			if (fatal->damage.overkill.Confirmed()) {
				Text("Overkill", view::Value(fatal->damage.overkill));
				Visible("OverkillUnavailable", false);
			}
		}
		const auto sources = view::RankedSources(s);
		if (!fatal || atDeath) {
			for (const char *name : {"Attacker", "Ability", "FinalLabel", "FinalUnavailable", "FinalRule", "OverkillLabel", "OverkillUnavailable"})
				Visible(name, false);
			Text("KillingTitle", "Life Lost by Source   |   Killing blow unknown");
			if (!s.actualLifeLost.total) Text("Source0", "No measured loss");
			for (size_t i = 0; i < std::min<size_t>(3, sources.size()); ++i) {
				const auto &source = *sources[i];
				if (!source.life.total) break;
				const auto n = std::to_string(i);
				const auto &event = r.timeline[source.first];
				Text("Source" + n, SourceName(r, event) + (event.attacker.Confirmed() ? " #" + std::to_string(event.attacker.value.id) : ""));
				Text("Loss" + n, view::Number(source.life.total) + (source.life.unknown ? "*" : ""));
				Visible("SourceTrack" + n, true);
				auto &bar = Get("SourceBar" + n);
				bar.visible = true;
				bar.rect.w = std::max(1, int(355. * source.life.total / s.actualLifeLost.total));
			}
			const Defense empty{};
			const auto &d = !r.timeline.empty() && r.timeline.back().kind == Kind::Death ? r.timeline.back().defense : empty;
			Text("ResistTitle", "Raw Resistances");
			Text("ResistA", "Fire " + view::RawResistance(d, 39) + "    Cold " + view::RawResistance(d, 43));
			Text("ResistB", "Ltng " + view::RawResistance(d, 41) + "    Poison " + view::RawResistance(d, 45));
			Text("States", d.stateEvidence == Evidence::Confirmed ? "Active states: " + std::to_string(d.stateCount) + (d.statesTruncated ? "+" : "")
															  : "States unavailable");
		}
		const auto rows = view::Elements(s.postByElement);
		if (rows.empty()) {
			Text("DamageEmpty", "Damage types unavailable");
			Text("Element0", "Direct debit");
			Text("Damage0", MeasureText(s.post));
			Text("Element1", "Life lost");
			Text("Damage1", MeasureText(s.actualLifeLost));
			for (int i = 0; i < 2; ++i) {
				const auto n = std::to_string(i);
				Visible("Element" + n, true);
				Visible("Damage" + n, true);
				Move("Element" + n, 570 + 70 * i);
				Move("Damage" + n, 570 + 70 * i);
				Get("Damage" + n).rect.w = 600;
			}
		}
		Visible("DamageEmpty", rows.empty());
		const int rowHeight = rows.size() > 4 ? 44 : 72;
		for (size_t i = 0; i < rows.size(); ++i) {
			const auto &row = rows[i];
			const std::string n = std::to_string(i);
			const int y = 467 + int(i) * rowHeight;
			for (const char *prefix : {"Element", "Damage", "Percent", "Track"}) {
				Visible(std::string(prefix) + n, true);
				Move(std::string(prefix) + n, y + (std::string(prefix) == "Track" ? 14 : 0));
			}
			Text("Element" + n, ElementNames[row.element]);
			Text("Damage" + n, view::Number(row.amount) + (row.partial ? "*" : ""));
			Text("Percent" + n, std::to_string(int(std::lround(row.fraction * 100))) + "%");
			auto &bar = Get("Bar" + n + "_" + std::to_string(row.element));
			bar.visible = true;
			bar.rect.y = y + 14;
			bar.rect.w = int(row.fraction * 270);
		}
		Text("DamageNote", rows.empty() ? "Measured subtotals only  |  * Partial source" : "Life lost: " + MeasureText(s.actualLifeLost) + "  |  * Partial data");
		if (atDeath) {
			PresentSummary(r, s, sources, duration);
			return;
		}
		const int pixelStep = std::max(1, int(std::ceil(840 * uiScale / view::Graph::Columns)));
		const size_t columns = std::clamp<size_t>(size_t(840 * uiScale / pixelStep), 1, view::Graph::Columns);
		const int stroke = std::max(1, int(std::ceil(pixelStep / uiScale)));
		const auto graph = view::Life(r, 280, columns);
		bool any = false;
		for (int i = 0; i <= 4; ++i)
			Text("Axis" + std::to_string(i), view::Number(graph.maximum * (4 - i) / 4));
		for (size_t i = 0; i < columns; ++i) {
			const auto &c = graph.columns[i];
			if (!c.known) continue;
			any = true;
			const std::string n = std::to_string(i);
			auto &fill = Get("Fill" + n);
			fill.visible = i == 0 || !graph.columns[i - 1].known || graph.columns[i - 1].life != c.life;
			size_t end = i + 1;
			if (fill.visible)
				while (end < columns && graph.columns[end].known && graph.columns[end].life == c.life)
					++end;
			fill.rect.x = 1490 + int(std::ceil(i * pixelStep / uiScale));
			fill.rect.w = int(std::ceil(end * pixelStep / uiScale)) - int(std::ceil(i * pixelStep / uiScale));
			fill.rect.y = 752 - c.life;
			fill.rect.h = c.life;
			auto &curve = Get("Curve" + n);
			const bool flat = c.low == c.high && !c.healing;
			curve.visible = !flat || i == 0 || !graph.columns[i - 1].known || graph.columns[i - 1].low != c.low || graph.columns[i - 1].high != c.high ||
							graph.columns[i - 1].healing;
			curve.rect.x = fill.rect.x;
			curve.rect.w = stroke;
			if (flat && curve.visible) {
				size_t endCurve = i + 1;
				while (endCurve < columns && graph.columns[endCurve].known && graph.columns[endCurve].low == c.low && graph.columns[endCurve].high == c.high &&
					   !graph.columns[endCurve].healing)
					++endCurve;
				curve.rect.w = int(std::ceil(endCurve * pixelStep / uiScale)) - int(std::ceil(i * pixelStep / uiScale));
			}
			curve.rect.y = 752 - c.high;
			curve.rect.h = std::max(stroke, c.high - c.low);
			auto &heal = Get("Heal" + n);
			heal.visible = c.healing;
			heal.rect.x = fill.rect.x;
			heal.rect.w = stroke;
			heal.rect.y = 752 - c.high;
			heal.rect.h = std::max(stroke, c.high - c.low);
		}
		Visible("GraphEmpty", !any);
		for (size_t i = columns; i > 0; --i)
			if (graph.columns[i - 1].known) {
				auto &point = Get("LastPoint");
				point.visible = true;
				point.rect.x = 1488 + int(std::ceil((i - 1) * pixelStep / uiScale));
				point.rect.y = 750 - graph.columns[i - 1].life;
				break;
			}
		std::array<std::vector<std::string>, 3> details;
		for (const auto &e : r.timeline) {
			if (e.kind == Kind::Sample) continue;
			std::string line = "-" + view::Seconds(r.deathMs - e.ms) + "s  " + KindName(e.kind);
			if (e.life.before.Confirmed() || e.life.after.Confirmed()) line += "  | Life " + view::Value(e.life.before) + " > " + view::Value(e.life.after);
			if (e.mana.before.Confirmed() || e.mana.after.Confirmed()) line += "  | Mana " + view::Value(e.mana.before) + " > " + view::Value(e.mana.after);
			if (e.kind == Kind::Damage || e.kind == Kind::Effects) line += "  | " + SourceName(r, e);
			details[0].push_back(std::move(line));
		}
		details[0].push_back(std::string(r.replicated ? "Replicated snapshots" : "Local capture") +
							 "; partial coverage. Missing events: " + std::to_string(r.feedDropped) + (r.sequenceGap ? "; sequence gap" : ""));
		details[0].push_back("Life restored: " + view::Number(r.life.restored) + "; mana lost: " + view::Number(r.mana.lost) +
							 "; unresolved life net: " + view::Number(r.life.unresolvedNet));
		const Defense *defense = nullptr;
		for (auto it = r.timeline.rbegin(); it != r.timeline.rend(); ++it)
			if (it->kind == Kind::Death) {
				defense = &it->defense;
				break;
			}
		if (defense) {
			for (size_t i = 0; i < std::min<size_t>(defense->statCount, defense->stats.size()); ++i) {
				const auto &stat = defense->stats[i];
				const bool percent = (stat.id >= 36 && stat.id <= 45) || stat.id == 142 || stat.id == 144 || stat.id == 148;
				details[1].push_back(StatName(stat.id) + (percent ? " (raw)" : "") + ": " +
									 (stat.amount.Confirmed() ? std::to_string(stat.amount.value) + (percent ? "%" : "") : "Unavailable"));
			}
			if (defense->stateEvidence == Evidence::Confirmed) {
				std::string states = "Active states";
				for (size_t i = 0; i < std::min<size_t>(defense->stateCount, defense->states.size()); ++i)
					states += " #" + std::to_string(defense->states[i]);
				details[1].push_back(states + (defense->statesTruncated ? " (truncated)" : ""));
			} else
				details[1].push_back("Curses, auras and active states: unavailable");
			if (defense->statsTruncated) details[1].push_back("Defense snapshot truncated");
		}
		details[1].push_back("Stat totals before difficulty penalties and caps; effective resistances unavailable.");
		details[1].push_back("Unlisted absorption, block and avoidance outcomes: unavailable");
		details[1].push_back("Partial evidence; no cause of death inferred from resistances alone.");
		for (const auto *source : sources) {
			const auto &event = r.timeline[source->first];
			std::string name = SourceName(r, event);
			if (event.attacker.Confirmed()) name += " #" + std::to_string(event.attacker.value.id);
			details[2].push_back(name + " | Life lost: " + MeasureText(source->life) + " | Direct debit: " + MeasureText(source->debit));
			for (size_t i = 0; i < source->elements.size(); ++i)
				if (source->elements[i].total > 0)
					details[2].push_back(std::string("  ") + ElementNames[i] + " after effects: " + MeasureText(source->elements[i]));
		}
		for (const auto &[skill, measure] : s.lossBySkill)
			details[2].push_back((skill ? "Ability #" + std::to_string(*skill) : "Ability unavailable") + " | actual life lost: " + MeasureText(measure));
		bool modifiers = false;
		for (const auto &e : r.timeline) {
			std::string line;
			for (const auto &m : e.modifiers)
				if (m.Confirmed()) {
					line += " #" + std::to_string(m.value);
					modifiers = true;
				}
			if (!line.empty()) details[2].push_back(SourceName(r, e) + " | modifier IDs:" + line);
			if (e.origin.Confirmed())
				details[2].push_back("Origin: type " + std::to_string(e.origin.value.type) + ", id " + std::to_string(e.origin.value.id) + ", class " +
									 std::to_string(e.origin.value.classId));
			if (e.missile.Confirmed())
				details[2].push_back("Missile: id " + std::to_string(e.missile.value.id) + ", class " + std::to_string(e.missile.value.classId));
		}
		if (!modifiers) details[2].push_back("Attacker modifiers: unavailable");
		details[2].push_back("Direct debit: " + MeasureText(s.post) + "; overkill: " + MeasureText(s.overkill));
		for (size_t section = 0; section < 3; ++section) {
			const auto lines = view::Wrap(details[section]);
			const size_t pages = std::max<size_t>(1, (lines.size() + 5) / 6);
			detailPages[section] = pages;
			const size_t first = std::min(page, pages - 1) * 6;
			for (size_t i = 0; i < 6; ++i)
				Text("Detail" + std::to_string(section) + "_" + std::to_string(i), first + i < lines.size() ? lines[first + i] : "");
			Text("Detail" + std::to_string(section) + "_6",
				 pages > 1 ? "Page " + std::to_string(std::min(page, pages - 1) + 1) + " / " + std::to_string(pages) + "  -  Page Up / Down or LB / RB" : "");
		}
	}
	const bool paging = report && nav.expanded[size_t(nav.focus)];
	Visible("Previous", paging && page > 0);
	Visible("Next", paging && page + 1 < Pages());
	const char *titles[]{"Combat Timeline", "Your Defenses at Death", "Attacker Details"};
	int y = 870;
	for (int i = 0; i < 3; ++i) {
		const std::string n = std::to_string(i);
		for (const char *prefix : {"Section", "Focus", "SectionTitle", "Chevron", "Toggle", "Details"})
			Get(std::string(prefix) + n).rect.y += y - (870 + i * 130);
		Text("SectionTitle" + n, titles[i]);
		if (i == 2 && report)
			if (const auto *fatal = KillingBlow(*report)) Text("SectionTitle" + n, "Attacker Details (" + SourceName(*report, *fatal) + ")");
		Text("Chevron" + n, nav.expanded[size_t(i)] ? "^" : "v");
		Visible("Focus" + n, nav.focus == i && (keyboardFocus || nav.expanded[size_t(i)]));
		Visible("Details" + n, nav.expanded[size_t(i)]);
		for (int j = 0; j < 7; ++j) {
			auto &line = Get("Detail" + n + "_" + std::to_string(j));
			line.rect.y += y - (870 + i * 130);
			line.visible = nav.expanded[size_t(i)];
		}
		y += 130 + (nav.expanded[size_t(i)] ? 400 : 0);
	}
}
// Check the complete last-written rect before touching an owned widget. A
// rebuilt panel starts from its declared rect; foreign layouts are left alone.
bool ApplyRaw(void *root, Node *n, Rect r, bool visible) noexcept {
	__try {
		void *child = findChild(root, n->name.c_str());
		if (!child) return false;
		if (n->type == "ImageWidget") {
			D2RL::Widgets::WidgetHandle panel = 0, image = 0;
			return widgets->findPanel(context, "death-recap/Recap", &panel) == D2RL::Widgets::Result::Success &&
				   widgets->findWidget(context, panel, n->name.c_str(), &image) == D2RL::Widgets::Result::Success &&
				   widgets->setWidgetVisible(context, image, visible) == D2RL::Widgets::Result::Success;
		}
		auto *rect = reinterpret_cast<Rect *>(static_cast<uint8_t *>(child) + 0x70);
		Rect initial = n->initial;
		if (n->content) initial.y += Top;
		if (std::memcmp(rect, &n->sent, sizeof(Rect)) != 0 && std::memcmp(rect, &initial, sizeof(Rect)) != 0) {
			static bool reported = false;
			if (!reported) plog::Warn("owned rect mismatch %s: %d,%d,%d,%d expected %d,%d,%d,%d", n->name.c_str(), rect->x, rect->y, rect->w, rect->h, initial.x, initial.y,
					   initial.w, initial.h);
			reported = true;
			return false;
		}
		*rect = r;
		n->sent = r;
		if (n->type == "RectangleWidget") {
			if (!visible) {
				rect->w = 0;
				rect->h = 0;
				n->sent = *rect;
			}
			return true;
		}
		D2RL::Widgets::WidgetHandle panel = 0, widget = 0;
		if (widgets->findPanel(context, "death-recap/Recap", &panel) != D2RL::Widgets::Result::Success ||
			widgets->findWidget(context, panel, n->name.c_str(), &widget) != D2RL::Widgets::Result::Success ||
			widgets->setWidgetVisible(context, widget, visible) != D2RL::Widgets::Result::Success)
			return false;
		if (n->type == "TextBoxWidget") {
			const TextView text{n->text.c_str(), n->text.size()};
			setText(child, &text);
		}
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}
bool ClipTextures(void *root) noexcept {
	__try {
		if (!screenPos || clipOffset != 0xac) return false;
		int32_t origin[2]{}, end[2]{};
		screenPos(root, origin);
		void *marker = findChild(root, "ScaleMarker");
		if (!marker) return false;
		screenPos(marker, end);
		static void *oldRoot = nullptr;
		if (oldRoot != root) {
			oldRoot = root;
			dirty = true;
		}
		static std::array<int32_t, 4> oldPosition{};
		const std::array<int32_t, 4> position{origin[0], origin[1], end[0], end[1]};
		if (position != oldPosition) {
			oldPosition = position;
			dirty = true;
		}
		const float scale = float(end[0] - origin[0]) / W;
		if (scale <= 0 || scale > 4) return false;
		uiScale = scale;
		if (atDeath) {
			constexpr auto button = SummaryButton;
			const auto x = origin[0] + int(button.x * scale), y = origin[1] + int(button.y * scale);
			buttonBounds = uint16_t(x) | (uint64_t(uint16_t(y)) << 16) | (uint64_t(button.w * scale) << 32) | (uint64_t(button.h * scale) << 48);
		}
		constexpr int tops[]{0, 700, 1240}, bottoms[]{700, 1240, H};
		for (int i = 0; i < 3; ++i) {
			char name[20];
			std::snprintf(name, sizeof(name), "Texture%d", i);
			void *image = findChild(root, name);
			if (!image) return false;
			auto *clip = reinterpret_cast<Rect *>(static_cast<uint8_t *>(image) + clipOffset);
			*clip = {origin[0], origin[1] + int(tops[i] * scale), int(W * scale), int((bottoms[i] - tops[i]) * scale)};
		}
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}
bool Apply() {
	void *root = findPanel("death-recap/Recap");
	if (!root) return false;
	if (!ClipTextures(root)) return false;
	for (auto &n : nodes) {
		auto r = n.rect;
		bool visible = n.visible;
		if (n.content && !atDeath) {
			if (n.initial.y < 350 && nav.scroll > 0) visible = false;
			if (n.initial.y >= 350 && n.initial.y < 810 && nav.scroll > 360) visible = false;
			r.y += Top - nav.scroll;
			// Keep text whole and reflow section borders around the visible body.
			if (n.type == "NineTileImageWidget") {
				const int bottom = std::min(Bottom, r.y + r.h);
				r.y = std::max(Top, r.y);
				r.h = std::max(0, bottom - r.y);
				visible = visible && r.h >= 24;
			} else if (r.y < Top || r.y + r.h > Bottom)
				visible = false;
		}
		if (!ApplyRaw(root, &n, r, visible)) {
			static bool logged = false;
			if (!logged) {
				plog::Warn("UI apply failed: %s", n.name.c_str());
				logged = true;
			}
			return false;
		}
	}
	return true;
}
LRESULT CALLBACK WheelProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
	if ((msg == removeMessage && removing.load()) || msg == WM_NCDESTROY) {
		const bool removed = RemoveWindowSubclass(hwnd, WheelProc, WheelSubclass) != FALSE;
		if (removed || msg == WM_NCDESTROY) window = nullptr;
		if (msg == removeMessage) return removed;
	}
	if (removing.load()) return DefSubclassProc(hwnd, msg, wp, lp);
	// The native death modal takes priority over panel click messages. Use
	// only the rendered button bounds, and leave the stock input untouched.
	if (msg == WM_LBUTTONUP || msg == WM_MOUSEMOVE) {
		const auto bounds = buttonBounds.load();
		const int x = short(LOWORD(lp)) - short(bounds), y = short(HIWORD(lp)) - short(bounds >> 16);
		const int width = uint16_t(bounds >> 32);
		if (msg == WM_LBUTTONUP && x >= 0 && y >= 0 && x < width && y < int(bounds >> 48)) toggleSummary = true;
		if (width) {
			const int px = SummaryButton.x + x * SummaryButton.w / width;
			const int py = SummaryButton.y + y * SummaryButton.w / width - SummaryTop;
			if (msg == WM_LBUTTONUP && px >= 1880 && px < 1975 && py >= 15 && py < 110) closeSummary = true;
			if (msg == WM_MOUSEMOVE) {
				const int row = view::TypeAt(px, py);
				const bool badge = x >= 0 && y >= 0 && x < width && y < int(bounds >> 48);
				hover = badge ? 200 : row >= 0 ? 100 + row : view::RingAt(px, py);
			}
		}
	}
	// The SDK flag applies even when only the badge is open. Leave Escape
	// to the stock Continue prompt and dismiss only the living player's panel.
	if (shown.load() && msg == WM_KEYDOWN && wp == VK_ESCAPE) {
		pending = 4;
		return 0;
	}
	if (shown.load() && msg == WM_MOUSEWHEEL) {
		wheel.fetch_add(-GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA);
		return 0;
	}
	return DefSubclassProc(hwnd, msg, wp, lp);
}
BOOL CALLBACK FindWindow(HWND hwnd, LPARAM result) {
	DWORD pid = 0;
	GetWindowThreadProcessId(hwnd, &pid);
	char name[32]{};
	if (pid == GetCurrentProcessId() && GetClassNameA(hwnd, name, sizeof(name)) && std::strcmp(name, "OsWindow") == 0) {
		*reinterpret_cast<HWND *>(result) = hwnd;
		return FALSE;
	}
	return TRUE;
}
void WatchWheel() {
	if (window.load() || removing.load()) return;
	HWND hwnd = nullptr;
	EnumWindows(FindWindow, reinterpret_cast<LPARAM>(&hwnd));
	if (!hwnd || GetWindowThreadProcessId(hwnd, nullptr) != GetCurrentThreadId()) return;
	removeMessage = RegisterWindowMessageW(L"D2RL.DeathRecap.RemoveSubclass");
	if (!removeMessage) return;
	// Hold the module while the OS can call the subclass, including when
	// another thread requests cleanup and the UI thread is unresponsive.
	if (!windowModule && !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
			reinterpret_cast<LPCWSTR>(&WheelProc), &windowModule)) return;
	if (SetWindowSubclass(hwnd, WheelProc, WheelSubclass, 0)) window = hwnd;
}
D2RL::SharedEvents::UiMessageAction Message(const D2RL::PluginContext *, const D2RL::SharedEvents::UiMessageEvent *e, void *) noexcept {
	if (!e || !e->target || !e->command || !e->text || std::strcmp(e->target, "PanelManager") || std::strcmp(e->command, "OpenPanel"))
		return D2RL::SharedEvents::UiMessageAction::Continue;
	constexpr const char *actions[]{"death-recap/Toggle0", "death-recap/Toggle1", "death-recap/Toggle2", "death-recap/Close", "death-recap/Previous", "death-recap/Next"};
	for (int i = 0; i < 6; ++i)
		if (!std::strcmp(e->text, actions[i])) {
			pending = i + 1;
			return D2RL::SharedEvents::UiMessageAction::Consume;
		}
	return D2RL::SharedEvents::UiMessageAction::Continue;
}
} // namespace
bool Install(const D2RL::PluginContext *ctx) noexcept {
	context = ctx;
	const D2RL::ResourceService *resources = nullptr;
	const D2RL::SharedEventService *events = nullptr;
	if (ctx->QueryService(&panels) != D2RL::ServiceQueryResult::Success || !D2RL::HasPanelServiceField(panels, D2RL::PanelServiceRequiredSize) ||
		ctx->QueryService(&widgets) != D2RL::ServiceQueryResult::Success || !D2RL::HasWidgetServiceField(widgets, D2RL::WidgetServiceRequiredSize) ||
		ctx->QueryService(&events) != D2RL::ServiceQueryResult::Success || !D2RL::HasSharedEventServiceField(events, D2RL::SharedEventServiceRequiredSize) ||
		ctx->QueryService(&resources) != D2RL::ServiceQueryResult::Success || !D2RL::HasResourceServiceField(resources, D2RL::ResourceServiceRequiredSize))
		return false;
	findPanel = reinterpret_cast<FindPanelFn>(native::Find(ctx->exeBase, native::FindPanelSig));
	findChild = reinterpret_cast<FindChildFn>(native::Find(ctx->exeBase, native::FindChildSig));
	const auto *text = native::Find(ctx->exeBase, native::SetTextSig);
	setText = text ? reinterpret_cast<SetTextFn>(const_cast<uint8_t *>(text - 16)) : nullptr;
	screenPos = reinterpret_cast<ScreenPosFn>(native::Find(ctx->exeBase, native::WidgetScreenPosSig));
	const auto *clip = native::Find(ctx->exeBase, native::ImageClipSig);
	if (clip) std::memcpy(&clipOffset, clip + 3, sizeof(clipOffset));
	if (!findPanel || !findChild || !setText || !screenPos || clipOffset != 0xac) {
		plog::Warn("recap UI off: native text/geometry/clip witness unavailable");
		return false;
	}
	try {
		const auto json = Layout();
		D2RL::Resources::ResourceRegistration resource{};
		resource.structSize = sizeof(resource);
		resource.path = "data/global/ui/layouts/death-recap/Recaphd.json";
		resource.bytes = json.data();
		resource.byteCount = json.size();
		D2RL::Resources::RegistrationHandle resourceHandle = 0;
		if (resources->registerResource(ctx, &resource, &resourceHandle) != D2RL::Resources::Result::Success) return false;
		D2RL::Panels::PanelRegistration registration{};
		registration.structSize = sizeof(registration);
		registration.localId = "Recap";
		registration.flags = D2RL::Panels::PanelFlags::None;
		if (panels->registerPanel(ctx, &registration, &handle) != D2RL::Panels::Result::Success) return false;
		D2RL::SharedEvents::UiMessageListener listener{};
		listener.structSize = sizeof(listener);
		listener.callback = Message;
		D2RL::SharedEvents::ListenerHandle listenerHandle = 0;
		if (events->registerUiMessageListener(ctx, &listener, &listenerHandle) != D2RL::SharedEvents::Result::Success) return false;
		// SDK v1 switcher routes require an inventory companion. This
		// independent death panel uses the same input path as its summary.
		return true;
	} catch (...) {
		return false;
	}
}
bool Open() noexcept {
	if (!handle) return false;
	D2RL::Panels::PanelInfo info{};
	info.structSize = sizeof(info);
	return panels->getPanelInfo(context, handle, &info) == D2RL::Panels::Result::Success && info.presentationState == D2RL::Panels::PresentationState::Open;
}
void PadConnected(bool connected) noexcept {
	if (padConnected != connected) {
		padConnected = connected;
		dirty = true;
	}
}
bool AtDeath() noexcept { return atDeath; }
void DeathPrompt(bool active) noexcept {
	atDeath = active;
	summaryVisible = false;
	buttonBounds = 0;
	toggleSummary = false;
	hover = activeHover = selectedSource = -1;
	closeSummary = false;
	if (active) Show();
}
void Show(bool toggle) noexcept {
	if (!handle) return;
	nav.Reset();
	keyboardFocus = false;
	dirty = true;
	if (toggle)
		(void)panels->togglePanel(context, handle);
	else
		(void)panels->openPanel(context, handle);
}
void Close() noexcept {
	shown = false;
	if (handle) (void)panels->closePanel(context, handle);
}
void Input(uint32_t command) noexcept {
	if (atDeath) {
		if (!Open() && (command == 1 || command == 5)) Show();
		if (summaryVisible && (command == 12 || command == 13)) {
			const int row = activeHover >= 100 && activeHover < 106 ? activeHover - 100 : -1;
			hover = activeHover = 100 + (row + (command == 12 ? 6 : 2)) % 7 - 1;
			if (activeHover == 99) hover = activeHover = -1;
			selectedSource = -1;
			dirty = true;
		}
		if (summaryVisible && (command == 2 || command == 3)) {
			hover = activeHover = -1;
			selectedSource = (selectedSource + (command == 2 ? sourceCount + 1 : 2)) % (sourceCount + 1) - 1;
			dirty = true;
		}
		if (command == 1 || command == 5 || command == 9 || command == 8 || command == 4) {
			summaryVisible = view::SummaryVisible(summaryVisible, command);
			selectedSource = -1;
			dirty = true;
		}
		return;
	}
	if (!Open()) return;
	if (command == 2) nav.focus = (nav.focus + 2) % 3;
	if (command == 3) nav.focus = (nav.focus + 1) % 3;
	if (command == 2 || command == 3) {
		keyboardFocus = true;
		resetPage = true;
		int y = 870 + nav.focus * 130;
		for (int i = 0; i < nav.focus; ++i)
			if (nav.expanded[size_t(i)]) y += 400;
		if (y < nav.scroll) nav.scroll = y;
		if (y + 110 > nav.scroll + 1290) nav.scroll = y + 110 - 1290;
		nav.Scroll(0);
	}
	if (command == 11) {
		nav.Toggle(nav.focus);
		resetPage = true;
	}
	if (command == 12) nav.Scroll(-144);
	if (command == 13) nav.Scroll(144);
	dirty = true;
}
size_t Pages() noexcept { return detailPages[size_t(nav.focus)]; }
void Stop() noexcept {
	shown = false;
	removing = true;
	buttonBounds = 0;
	const HWND hwnd = window.load();
	if (hwnd) {
		const auto owner = GetWindowThreadProcessId(hwnd, nullptr);
		if (owner == GetCurrentThreadId()) {
			if (RemoveWindowSubclass(hwnd, WheelProc, WheelSubclass)) window = nullptr;
		} else if (owner) {
			DWORD_PTR result = 0;
			SendMessageTimeoutW(hwnd, removeMessage, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 1000, &result);
		} else window = nullptr;
	}
	if (window.load()) {
		plog::Warn("window subclass removal unconfirmed; disabled, retaining module reference");
		return;
	}
	if (windowModule) {
		FreeLibrary(windowModule);
		windowModule = nullptr;
	}
}
void Update(const Reports &history, size_t selected, size_t &page, bool preview) noexcept {
	static size_t oldPage = 0;
	const bool open = Open();
	shown = open && !atDeath;
	if (!open) buttonBounds = 0;
	if (atDeath && toggleSummary.exchange(false)) Input(1);
	if (atDeath && closeSummary.exchange(false)) Input(8);
	if (atDeath && activeHover != hover.load()) {
		activeHover = hover.load();
		selectedSource = -1;
		dirty = true;
	}
	if (!open) {
		wasOpen = false;
		return;
	}
	if (!wasOpen) {
		nav.Reset();
		dirty = true;
		wasOpen = true;
	}
	WatchWheel();
	if (void *root = findPanel("death-recap/Recap")) (void)ClipTextures(root);
	if (reportCount != history.size()) {
		reportCount = history.size();
		dirty = true;
	}
	const auto *report = history.empty() ? nullptr : history[std::min(selected, history.size() - 1)].get();
	if (report && (reportSession != report->session || reportDeath != report->deathMs)) {
		nav.Reset();
		dirty = true;
		reportSession = report->session;
		reportDeath = report->deathMs;
	}
	const int command = pending.exchange(0), scroll = wheel.exchange(0);
	if (command == 4) {
		Close();
		return;
	}
	if (command == 5 && page) --page;
	if (command == 6 && page + 1 < Pages()) ++page;
	if (command >= 1 && command <= 3) {
		nav.Toggle(command - 1);
		resetPage = true;
		dirty = true;
	}
	if (scroll) {
		nav.Scroll(scroll * 144);
		dirty = true;
	}
	if (resetPage) {
		page = 0;
		resetPage = false;
	}
	if (oldPage != page) {
		dirty = true;
		oldPage = page;
	}
	if (!dirty) {
		if (void *root = findPanel("death-recap/Recap")) (void)ClipTextures(root);
		return;
	}
	try {
		Present(report, page, preview);
		if (Apply()) dirty = false;
	} catch (...) {
		plog::Warn("recap presentation failed; gameplay is unaffected");
	}
}
} // namespace recap::panel
