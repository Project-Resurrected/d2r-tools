#include "panel.h"
#include "scan.h"
#include "signatures.h"
#include "ring.h"
#include "glyph.h"
#include "log.h"
#include <atomic>
#include <map>
#include <fstream>
#include <filesystem>
#include <commctrl.h>

namespace recap::panel {
namespace {
const D2RL::PluginContext *context;
const D2RL::PanelService *panels;
const D2RL::WidgetService *widgets;
struct Surface {
	const char *id;
	const char *name;
	const char *path;
	D2RL::Panels::RegistrationHandle handle = 0;
};
Surface death{"Summary", "death-recap/Summary", "data/global/ui/layouts/death-recap/Summaryhd.json"};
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
bool dirty = true;
std::atomic<bool> pressed{false};
bool activePress = false;
std::atomic<HWND> window{nullptr};
std::atomic<bool> removing{false};
HMODULE windowModule = nullptr;
UINT removeMessage = 0;
std::atomic<bool> atDeath{false};
bool summaryVisible = false, padConnected = false;
std::atomic<bool> toggleSummary{false};
std::atomic<uint64_t> buttonBounds{0};
std::atomic<int> hover{-1};
std::atomic<bool> closeSummary{false};
constexpr int SummaryTop = 448;
int activeHover = -1, sourceCount = 0;
int selectedSource = -1;
constexpr UINT_PTR RecapSubclass = 1;
constexpr int W = 2520;
struct Rect {
	int x, y, w, h;
};
// Lift only the crown to center the frame without moving the chart or actions.
constexpr int CrownY = -48;
constexpr int BandTop = CrownY + 156, ColumnsTop = 217;
constexpr Rect CloseButton{2014, CrownY + 36, 83, 84};
constexpr Rect SummaryButton{866, 1566, 98, 98};
struct Node {
	std::string name, type, fields, text;
	Rect initial{}, rect{}, sent{};
	bool visible = true;
	double scale = 1.;
};
std::vector<Node> nodes;
std::map<std::string, size_t> ids;
using Color = std::array<int, 3>;
constexpr Color Gold{202, 173, 118}, White{218, 215, 202};
constexpr const char *ElementNames[]{"Physical", "Fire", "Lightning", "Cold", "Poison", "Magic"};
constexpr Color ElementColors[]{{163, 153, 139}, {193, 85, 16}, {45, 81, 217}, {68, 156, 195}, {76, 139, 25}, {170, 100, 190}};
std::string Rgb(Color c, double alpha = 1) {
	std::ostringstream o;
	o << '[' << c[0] / 255. << ',' << c[1] / 255. << ',' << c[2] / 255. << ',' << alpha << ']';
	return o.str();
}
void Add(std::string name, const char *type, Rect rect, std::string fields) {
	if (name.starts_with("Card")) rect.y += SummaryTop;
	ids[name] = nodes.size();
	nodes.push_back({std::move(name), type, std::move(fields), {}, rect, rect, rect});
}
void Box(const std::string &name, Rect r, double alpha = .40) {
	Add(name, "NineTileImageWidget", r,
		"\"filename\":\"PANEL/TooltipBorder/TooltipBorder\",\"tileScale\":0.45,\"backgroundColor\":[0.025,0.022,0.019," + std::to_string(alpha) + "]");
}
void Rectangle(const std::string &name, Rect r, Color c, double alpha = 1) {
	Add(name, "RectangleWidget", r, "\"color\":" + Rgb(c, alpha));
}
void Label(const std::string &name, Rect r, int size, Color c = White, const char *align = "left") {
	std::ostringstream o;
	o << "\"text\":\"\",\"truncateWithEllipsis\":true,\"style\":{\"options\":{\"hideOverflow\":true,\"lineWrap\":false},\"pointSize\":" << size
	  << ",\"fontColor\":{\"r\":" << c[0] << ",\"g\":" << c[1] << ",\"b\":" << c[2]
	  << ",\"a\":255},\"dropShadow\":\"$DefaultDropShadow\",\"alignment\":{\"h\":\"" << align << "\",\"v\":\"center\"}}";
	Add(name, "TextBoxWidget", r, o.str());
}
Node &Get(const std::string &name) { return nodes[ids.at(name)]; }
void Text(const std::string &name, std::string value) { Get(name).text = std::move(value); }
void Visible(const std::string &name, bool value) { Get(name).visible = value; }
void Art(std::string name, int x, int y, const std::string &path, double scale = 1.) {
	Add(std::move(name), "ImageWidget", {x, y, 0, 0}, "\"filename\":\"" + path + "\"");
	nodes.back().scale = scale;
}
template<class Make>
bool RegisterArt(const D2RL::ResourceService *resources, const std::string& path, Make make) {
	for (int scale : {1, 2}) {
		const auto file = "data/hd/global/ui/" + path + (scale == 1 ? ".sprite" : ".lowend.sprite");
		const auto pixels = make(scale);
		D2RL::Resources::ResourceRegistration resource{};
		resource.structSize = sizeof(resource);
		resource.path = file.c_str();
		resource.bytes = pixels.data();
		resource.byteCount = pixels.size() * sizeof(uint32_t);
		D2RL::Resources::RegistrationHandle handle{};
		if (resources->registerResource(context, &resource, &handle) != D2RL::Resources::Result::Success) return false;
	}
	return true;
}
bool BuildRing(const D2RL::ResourceService *resources) {
	using ring::Layer;
	for (const auto &[layer, name] : {std::pair{Layer::Face, "face"}, {Layer::Shade, "shade"},
	                                 {Layer::Focus, "focus"}, {Layer::Divider, "divider"}, {Layer::Bezel, "bezel"}}) {
		const std::string path = std::string("d2rloader/death-recap/") + name;
		if (!RegisterArt(resources, path, [&](int scale) { return ring::Sprite(layer, scale); })) return false;
		const std::string id = std::string("CardRing") + name;
		if (layer == Layer::Face || layer == Layer::Bezel) {
			Art(id, view::RingX - ring::Diameter / 2, view::RingY - ring::Diameter / 2, path);
			continue;
		}
		for (int i = 0; i < view::RingSteps; ++i) {
			const auto axis = ring::Direction(i);
			const auto frame = std::to_string(i);
			Add(id + frame, "ImageWidget", {view::RingX + axis.left, view::RingY + axis.top, 0, 0},
			    R"("filename":")" + path + R"(","frame":)" + frame);
		}
	}
	return true;
}
bool BuildNodes(const D2RL::ResourceService *resources) {
	Add("ScaleMarker", "Widget", {W, 0, 0, 0}, "\"visible\":false");
	// Use the stock vendor button's stone and gilt states. Set a small
	// inset chart over its pictogram, leaving the bevel and corners intact.
	const auto [bx, by, bw, bh] = SummaryButton;
	for (int i = 0; i < 3; ++i) {
		Add("BadgeFrame" + std::to_string(i), "ImageWidget", {bx, by, 0, 0},
		    R"("filename":"PANEL/Vendors/Repair_Button","frame":)" + std::to_string(i));
		nodes.back().scale = .845;
	}
	Rectangle("BadgeInset", {bx + 15, by + 15, 69, 69}, {22, 20, 18});
	Rectangle("BadgeFloor", {bx + 23, by + 71, 52, 2}, {139, 112, 70});
	for (int i = 0; i < 3; ++i) {
		const int x = bx + 25 + i * 17, height = 18 + 13 * i, y = by + 67 - height;
		const auto n = std::to_string(i);
		Rectangle("BadgeShadow" + n, {x - 2, y - 2, 16, height + 4}, {8, 7, 6}, 1);
		Rectangle("BadgeBar" + n, {x, y, 12, height}, {169, 125, 65}, 1);
		Rectangle("BadgeLight" + n, {x, y, 9, height - 4}, {222, 183, 109}, 1);
		Rectangle("BadgeEdge" + n, {x, y, 12, 3}, {255, 233, 171}, 1);
	}
	// Keep prompts beside the filigree, clear of the native XP line and footer seam.
	Box("BadgeHintFrame", {-99, by + 18, 628, 62}, .98);
	Label("BadgeHint", {-97, by + 18, 624, 62}, 30, White, "center");

	Art("Card", 395, 92, "PANEL/Loot_Filter/LootFilter_Modal_Profile", 1.39);
	Art("CardCrown", 395, CrownY, "PANEL/Chronicle/Slot_List_Long", 1.626);
	Art("CardPlate", 804, CrownY, "PANEL/Quest_Log/QuestLogDialogueButton", 2.16);
	Box("CardCrownRail", {395, CrownY, 1730, 156}, .46);
	Art("CardTrimLeft", 400, CrownY + 4, "Frontend/HD/Frontend_CCBottomFiligreeL", .55);
	Art("CardTrimRight", 1889, CrownY + 4, "Frontend/HD/Frontend_CCBottomFiligreeR", .55);
	Art("CardSkull", 422, CrownY + 8, "Frontend/HD/Frontend_CharSelectScrollSkull", 1.18);
	Label("CardTitle", {874, CrownY + 12, 772, 128}, 54, Gold, "center");
	Add("CardClose", "ButtonWidget", CloseButton, R"("filename":"PANEL/closebtn_4x","hoveredFrame":3)");
	const Rect band{437, BandTop, 1646, ColumnsTop - BandTop};
	Rectangle("CardBand", band, {20, 15, 10}, .52);
	Label("CardTotal", {band.x, band.y + 3, band.w, band.h}, 38, White, "center");
	Label("CardScope", {band.x + 28, band.y + 3, 394, band.h}, 27, Gold);
	Label("CardNet", {band.x + band.w - 422, band.y + 3, 394, band.h}, 27, Gold, "right");
	Box("CardLeft", {437, ColumnsTop, 818, 837}, .32);
	Box("CardRight", {1265, ColumnsTop, 818, 837}, .32);
	// Keep the full sprite (including its end cap) inside the nine-tile rails.
	// Both columns share a 22-unit gutter and the same baseline.
	constexpr int left = 459, right = 1287, inner = 774;
	constexpr int headerY = ColumnsTop + 16;
	for (const auto &[name, x, y] : {std::tuple{"Types", left, headerY}, {"Attackers", right, headerY}, {"Effects", right, 597}}) {
		const auto id = std::string("CardHead") + name;
		Art(id, x, y, "PANEL/Chronicle/Slot_List_Long", inner / 1064.);
		Rectangle(id + "Tone", {x + 16, y + 3, inner - 20, 62}, {34, 22, 9}, .34);
		Label(std::string("Card") + name, {x + 29, y + 1, inner - 52, 68}, id == "CardHeadTypes" ? 35 : 38, Gold);
	}
	Label("CardSourceGap", {right + 310, headerY + 2, inner - 338, 68}, 26, White, "right");
	Label("CardBleed", {right + 335, 598, inner - 360, 68}, 28, White, "right");
	Label("CardBasis", {left + 377, headerY + 2, inner - 405, 68}, 26, White, "right");
	for (int i = 0; i < 6; ++i) {
		const int y = view::RowTop + i * view::RowHeight;
		const auto n = std::to_string(i);
		Art("CardRow" + n, left + 9, y, "PANEL/Chronicle/Slot_List_XL", 756. / 1157.);
		Rectangle("CardGlaze" + n, {left + 23, y + 3, 738, 111}, {25, 17, 8}, .48);
		Box("CardSocket" + n, {left + 28, y + 11, 94, 94}, .86);
		const auto path = "d2rloader/death-recap/relief" + n;
		const auto type = static_cast<Element>(view::DamageOrder[i]);
		if (!RegisterArt(resources, path, [type](int scale) { return glyph::Sprite(type, scale); })) return false;
		Art("CardIcon" + n, left + 39, y + 22, path);
		Label("CardType" + n, {590, y + 4, 621, 59}, 35);
		Rectangle("CardLip" + n, {587, y + 65, 624, 34}, {92, 80, 58});
		Rectangle("CardTrack" + n, {589, y + 67, 620, 30}, {10, 9, 8});
		Rectangle("CardFill" + n, {592, y + 70, 614, 24}, ElementColors[view::DamageOrder[i]]);
		Rectangle("CardShine" + n, {592, y + 70, 614, 5}, White, .26);
	}
	if (!BuildRing(resources)) return false;
	// One shared inset beside the ring. Keep the entire second line for
	// the grouped count and its optional coverage marker.
	constexpr int hitX = 1582, hitY = view::RingY - ring::Diameter / 2, hitWidth = 460;
	constexpr int inset = 30;
	Box("CardHitsFrame", {hitX, hitY, hitWidth, 150}, .72);
	Label("CardCount", {hitX + inset, hitY + 13, hitWidth - 2 * inset, 58}, 35, Gold);
	Label("CardHits", {hitX + inset, hitY + 69, hitWidth - 2 * inset, 67}, 46);
	Box("CardOverkillFrame", {hitX, hitY + 163, hitWidth, 91}, .60);
	Label("CardOverkill", {hitX + inset, hitY + 174, 224, 68}, 28, Gold);
	Label("CardExcess", {hitX + 235, hitY + 174, hitWidth - 235 - inset, 68}, 29, White, "right");
	Rectangle("CardStateBody", {right, 670, inner, 345}, {8, 7, 6}, .46);
	for (int i = 0; i < 12; ++i) {
		const int x = right + 30 + (i % 2) * 374, y = 679 + (i / 2) * 55;
		const auto n = std::to_string(i);
		Rectangle("CardMark" + n, {x, y + 14, 5, 26}, Gold, .84);
		Label("CardState" + n, {x + 17, y, 335, 54}, 29);
	}
	// Outside the side rail with a 27-unit gutter. Leave space for a
	// grouped multi-digit value alongside the longest damage label.
	Box("CardTip", {2152, 296, 784, 510}, .98);
	for (int i = 0; i < 14; ++i)
		Label("CardTip" + std::to_string(i), {2182, 320 + i * 55, 724, 52}, 30, i == 0 ? Gold : White, "left");
	return true;
}
std::string Layout(const Surface &surface) {
	std::ostringstream o;
	o << R"({"type":"Panel","name":")" << surface.name << R"(","fields":{"rect":{"x":-1260,"y":-970,"width":2520,"height":1940},"anchor":{"x":0.5,"y":0.5},"priority":)"
	  << view::DeathPriority << R"(},"children":[)";
	bool first = true;
	for (const auto &n : nodes) {
		if (!first) o << ',';
		first = false;
		const auto &r = n.initial;
		o << "{\"type\":\"" << n.type << "\",\"name\":\"" << n.name << "\",\"fields\":{\"rect\":{\"x\":" << r.x << ",\"y\":" << r.y
		  << ",\"width\":" << r.w << ",\"height\":" << r.h << (n.scale != 1. ? ",\"scale\":" + std::to_string(n.scale) : "") << "}," << n.fields << "}}";
	}
	o << "]}";
	return o.str();
}
void PresentSummary(const Report &r, const Summary &s, const std::vector<const Source *> &sources) {
	for (auto &node : nodes) {
		node.visible = node.name.starts_with("Badge") || (summaryVisible && node.name.starts_with("Card"));
	}
	const int state = activePress ? 2 : (padConnected || activeHover == 200) ? 1 : 0;
	for (int i = 0; i < 3; ++i) Visible("BadgeFrame" + std::to_string(i), i == state);
	Text("BadgeHint", padConnected ? (summaryVisible ? "LB  Hide Death Summary" : "RB  Show Death Summary")
								   : (summaryVisible ? "Hide Death Summary" : "Show Death Summary"));
	Visible("BadgeHintFrame", padConnected || activeHover == 200);
	Visible("BadgeHint", padConnected || activeHover == 200);
	if (!summaryVisible) return;

	Text("CardTitle", "Death Summary");
	const auto display = view::Readout(s.actualLifeLost, s.impact);
	Text("CardTotal", view::DamageLine(r, s.actualLifeLost, display.loss));
	Text("CardScope", view::Coverage(r, s));
	Text("CardNet", view::NetChange(r));
	Text("CardSourceGap", s.noAttacker ? view::Number(s.noAttacker) + " HP unassigned" : "");
	Text("CardTypes", "Damage Taken");
	Text("CardAttackers", "Attackers");
	Text("CardBasis", s.impact.missingTypes || s.impact.missingLife ? "Partial pre-cap" : "Before overkill");
	Text("CardEffects", "Debuffs");
	Visible("CardBleed", s.impact.types[Bleeding].total > 0);
	Text("CardBleed", "Bleeding  " + display.types[Bleeding]);
	const auto effects = view::Debuffs(r);
	for (int i = 0; i < 12; ++i) {
		const auto n = std::to_string(i);
		const bool present = size_t(i) < effects.size();
		Visible("CardMark" + n, present);
		Visible("CardState" + n, present);
		if (present) Text("CardState" + n, effects[i]);
	}
	sourceCount = int(std::count_if(sources.begin(), sources.end(), [](auto source) { return source->life.total > 0; }));
	Text("CardCount", view::HitLabel(r, s));
	const auto hits = view::HitsTaken(r, s);
	const bool unavailable = hits.empty() && (s.uncertainHits || view::PartialDamage(r, s));
	Text("CardHits", unavailable ? "Unavailable" : hits);
	Visible("CardHitsFrame", unavailable || !hits.empty());
	Visible("CardCount", unavailable || !hits.empty());
	const auto total = s.actualLifeLost.total;
	const int focus =
		activeHover >= 0 && activeHover < view::RingSteps ? view::Sector(sources, total, activeHover) : selectedSource;
	for (int i = 0; i < view::RingSteps; ++i) {
		const auto sector = view::Sector(sources, total, i);
		const auto n = std::to_string(i);
		const int previous = view::Sector(sources, total, (i + view::RingSteps - 1) % view::RingSteps);
		Visible("CardRingshade" + n, sector >= 0 && sector % 2 && sector != focus);
		Visible("CardRingfocus" + n, sector >= 0 && sector == focus);
		Visible("CardRingdivider" + n, sector >= 0 && sector != previous);
	}
	const auto& impact = s.impact;
	Visible("CardOverkillFrame", impact.excess > 0);
	Visible("CardOverkill", impact.excess > 0);
	Visible("CardExcess", impact.excess > 0);
	Text("CardOverkill", "Overkill");
	Text("CardExcess", display.excess);
	for (int i = 0; i < 6; ++i) {
		const auto n = std::to_string(i);
		const auto type = view::DamageOrder[i];
		const auto &m = impact.types[type];
		const auto& value = display.types[type];
		Text("CardType" + n, (value.empty() ? "" : value + " ") + ElementNames[type]);
		const int width = impact.total ? int(614 * m.total / impact.total) : 0;
		Get("CardFill" + n).rect.w = Get("CardShine" + n).rect.w = width;
	}
	std::vector<std::string> tip;
	if (focus >= 0 && focus < sourceCount) {
		const auto &source = *sources[size_t(focus)];
		auto event = r.timeline[source.first];
		event.attacker = source.actor;
		if (auto name = view::SourceName(r, event); !name.empty()) tip.push_back(name);
		tip.push_back("HP lost  " + view::DamageAmount(source.life));
		const auto& hit = source.impact;
		const auto detail = view::Readout(source.life, hit);
		if (hit.excess) tip.push_back("Overkill  " + detail.excess);
		if (hit.missingLife) tip.push_back("Impact missing for " + view::Number(hit.missingLife) + " HP");
		if (hit.missingTypes) tip.push_back("No split for " + view::Number(hit.missingTypes));
		if (hit.flush) tip.push_back("Final HP cleared  " + view::Number(hit.flush));
		if (hit.types[Bleeding].total) tip.push_back("Bleeding  " + detail.types[Bleeding]);
		if (hit.total > hit.missingTypes + hit.types[Bleeding].total) tip.push_back("Before overkill");
		for (const auto type : view::DamageOrder)
			if (hit.types[type].total > 0)
				tip.push_back(std::string(ElementNames[type]) + "  " + detail.types[type]);
	} else if (activeHover >= 100 && activeHover < 106) {
		const auto type = view::DamageOrder[activeHover - 100];
		const auto before = view::DamageAmount(s.preByElement[type]);
		const auto taken = display.types[type];
		if (!before.empty() || !taken.empty()) tip.push_back(std::string(ElementNames[type]) + " Damage");
		if (!before.empty()) tip.push_back("Before effects  " + before);
		if (!taken.empty()) tip.push_back("Before overkill  " + taken);
		if (!tip.empty())
			for (const auto& line : view::Observations(r, s)) tip.push_back(line);
	}
	Visible("CardTip", !tip.empty());
	Get("CardTip").rect.h = 54 + 55 * int(tip.size());
	for (int i = 0; i < 14; ++i) {
		const auto name = "CardTip" + std::to_string(i);
		Visible(name, size_t(i) < tip.size());
		if (size_t(i) < tip.size()) Text(name, tip[i]);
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
			return widgets->findPanel(context, death.name, &panel) == D2RL::Widgets::Result::Success &&
				   widgets->findWidget(context, panel, n->name.c_str(), &image) == D2RL::Widgets::Result::Success &&
				   widgets->setWidgetVisible(context, image, visible) == D2RL::Widgets::Result::Success;
		}
		auto *rect = reinterpret_cast<Rect *>(static_cast<uint8_t *>(child) + 0x70);
		Rect initial = n->initial;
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
		if (widgets->findPanel(context, death.name, &panel) != D2RL::Widgets::Result::Success ||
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
bool Position(void *root) noexcept {
	__try {
		if (!screenPos) return false;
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
		// Convert from the whole panel span. A rounded button width compounds
		// into a multi-pixel hit-test error on the far edge at fractional scale.
		buttonBounds = uint16_t(origin[0]) | (uint64_t(uint16_t(origin[1])) << 16) | (uint64_t(end[0] - origin[0]) << 32);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}
bool Apply(void *root) {
	for (auto &n : nodes) {
		if (!ApplyRaw(root, &n, n.rect, n.visible)) {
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
LRESULT CALLBACK RecapProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
	if ((msg == removeMessage && removing.load()) || msg == WM_NCDESTROY) {
		const bool removed = RemoveWindowSubclass(hwnd, RecapProc, RecapSubclass) != FALSE;
		if (removed || msg == WM_NCDESTROY) window = nullptr;
		if (msg == removeMessage) return removed;
	}
	if (removing.load()) return DefSubclassProc(hwnd, msg, wp, lp);
	// The native death modal still owns input. Hit-test only the rendered
	// recap controls and leave the stock Continue action untouched.
	if (msg == WM_LBUTTONUP || msg == WM_LBUTTONDOWN || msg == WM_MOUSEMOVE) {
		const auto bounds = buttonBounds.load();
		const int x = short(LOWORD(lp)) - short(bounds), y = short(HIWORD(lp)) - short(bounds >> 16);
		const int span = uint16_t(bounds >> 32);
		if (span) {
			const int px = x * W / span;
			const int localY = y * W / span;
			const int py = localY - SummaryTop;
			const bool badge = px >= SummaryButton.x && px < SummaryButton.x + SummaryButton.w &&
			                   localY >= SummaryButton.y && localY < SummaryButton.y + SummaryButton.h;
			if (msg == WM_LBUTTONDOWN) pressed = badge;
			if (msg == WM_LBUTTONUP && pressed.exchange(false) && badge) toggleSummary = true;
			if (msg == WM_LBUTTONUP && px >= CloseButton.x && px < CloseButton.x + CloseButton.w &&
			    py >= CloseButton.y && py < CloseButton.y + CloseButton.h) closeSummary = true;
			if (msg == WM_MOUSEMOVE) {
				const int row = view::TypeAt(px, py);
				hover = badge ? 200 : row >= 0 ? 100 + row : view::RingAt(px, py);
			}
		}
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
void WatchInput() {
	if (window.load() || removing.load()) return;
	HWND hwnd = nullptr;
	EnumWindows(FindWindow, reinterpret_cast<LPARAM>(&hwnd));
	if (!hwnd || GetWindowThreadProcessId(hwnd, nullptr) != GetCurrentThreadId()) return;
	removeMessage = RegisterWindowMessageW(L"D2RL.DeathRecap.RemoveSubclass");
	if (!removeMessage) return;
	// Hold the module while the OS can call the subclass, including when
	// another thread requests cleanup and the UI thread is unresponsive.
	if (!windowModule && !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
			reinterpret_cast<LPCWSTR>(&RecapProc), &windowModule)) return;
	if (SetWindowSubclass(hwnd, RecapProc, RecapSubclass, 0)) window = hwnd;
}
} // namespace
// No geometry or input assumptions about a stock or older death screen.
// The SDK does not expose the merged contents of packed UI archives.
bool CompatibleLayout(const D2RL::PluginContext* ctx) noexcept {
	try {
		if (!ctx->modDirectory || !ctx->activeMod || !*ctx->activeMod) return false;
		const auto data = std::filesystem::path(ctx->modDirectory) /
		                  (std::filesystem::u8path(ctx->activeMod).wstring() + L".mpq");
		if (std::filesystem::is_regular_file(data)) return false;
		std::ifstream file(data / L"data/global/ui/layouts/youdiedmodalhd.json", std::ios::binary | std::ios::ate);
		if (!file || file.tellg() <= 0 || file.tellg() > 128 * 1024) return false;
		std::string layout(size_t(file.tellg()), ' ');
		file.seekg(0);
		return file.read(layout.data(), std::streamsize(layout.size())) &&
		       view::CompatibleBanner(layout);
	} catch (...) { return false; }
}
bool Install(const D2RL::PluginContext *ctx) noexcept {
	if (!CompatibleLayout(ctx)) {
		plog::Warn("summary UI disabled: matching loose HD death layout required");
		return false;
	}
	context = ctx;
	const D2RL::ResourceService *resources = nullptr;
	if (ctx->QueryService(&panels) != D2RL::ServiceQueryResult::Success || !D2RL::HasPanelServiceField(panels, D2RL::PanelServiceRequiredSize) ||
		ctx->QueryService(&widgets) != D2RL::ServiceQueryResult::Success || !D2RL::HasWidgetServiceField(widgets, D2RL::WidgetServiceRequiredSize) ||
		ctx->QueryService(&resources) != D2RL::ServiceQueryResult::Success || !D2RL::HasResourceServiceField(resources, D2RL::ResourceServiceRequiredSize))
		return false;
	findPanel = reinterpret_cast<FindPanelFn>(native::Find(ctx->exeBase, native::FindPanelSig));
	findChild = reinterpret_cast<FindChildFn>(native::Find(ctx->exeBase, native::FindChildSig));
	const auto *text = native::Find(ctx->exeBase, native::SetTextSig);
	setText = text ? reinterpret_cast<SetTextFn>(const_cast<uint8_t *>(text - 16)) : nullptr;
	screenPos = reinterpret_cast<ScreenPosFn>(native::Find(ctx->exeBase, native::WidgetScreenPosSig));
	if (!findPanel || !findChild || !setText || !screenPos) {
		plog::Warn("recap UI off: native text/geometry witness unavailable");
		return false;
	}
	try {
		if (!BuildNodes(resources)) return false;
		const auto json = Layout(death);
		D2RL::Resources::ResourceRegistration resource{};
		resource.structSize = sizeof(resource);
		resource.path = death.path;
		resource.bytes = json.data();
		resource.byteCount = json.size();
		D2RL::Resources::RegistrationHandle resourceHandle = 0;
		if (resources->registerResource(ctx, &resource, &resourceHandle) != D2RL::Resources::Result::Success) return false;
		D2RL::Panels::PanelRegistration registration{};
		registration.structSize = sizeof(registration);
		registration.localId = death.id;
		registration.flags = D2RL::Panels::PanelFlags::None;
		if (panels->registerPanel(ctx, &registration, &death.handle) != D2RL::Panels::Result::Success) return false;
		return true;
	} catch (...) {
		return false;
	}
}
bool Open() noexcept {
	const auto handle = death.handle;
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
	toggleSummary = closeSummary = pressed = false;
	hover = activeHover = selectedSource = -1;
	sourceCount = 0;
	dirty = true;
	if (!death.handle) return;
	if (active) (void)panels->openPanel(context, death.handle);
	else (void)panels->closePanel(context, death.handle);
}
void Input(uint32_t command) noexcept {
	if (atDeath) {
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
		if (command == 1 || command == 5 || command == 8 || command == 4) {
			summaryVisible = view::SummaryVisible(summaryVisible, command);
			// Do not resurrect a tooltip from a previous controller selection
			// or a mouse move over the collapsed card's former location.
			if (command != 1 || activeHover != 200) hover = activeHover = -1;
			selectedSource = -1;
			dirty = true;
		}
	}
}
void Stop() noexcept {
	removing = true;
	buttonBounds = 0;
	const HWND hwnd = window.load();
	if (hwnd) {
		const auto owner = GetWindowThreadProcessId(hwnd, nullptr);
		if (owner == GetCurrentThreadId()) {
			if (RemoveWindowSubclass(hwnd, RecapProc, RecapSubclass)) window = nullptr;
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
void Update(const Report &report) noexcept {
	if (!atDeath || !Open()) {
		buttonBounds = 0;
		return;
	}
	if (toggleSummary.exchange(false)) Input(1);
	if (closeSummary.exchange(false)) Input(8);
	if (activeHover != hover.load() || activePress != pressed.load()) {
		activeHover = hover.load();
		activePress = pressed.load();
		selectedSource = -1;
		dirty = true;
	}
	WatchInput();
	void *root = findPanel(death.name);
	if (!root || !Position(root) || !dirty) return;
	try {
		const auto summary = Summarize(report);
		PresentSummary(report, summary, view::RankedSources(summary));
		if (Apply(root)) dirty = false;
	} catch (...) {
		plog::Warn("recap presentation failed; gameplay is unaffected");
	}
}
} // namespace recap::panel
