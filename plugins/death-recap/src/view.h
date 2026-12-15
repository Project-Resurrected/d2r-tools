#pragma once
#include "summary.h"
#include <cmath>
#include <sstream>
#include <iomanip>
#include <string_view>

namespace recap::view {
// TooltipsPanel (including the corpse name) is 2147483644. The
// reconnect and input candidate panels remain above us.
inline constexpr int DeathPriority = 2147483645;
inline constexpr int RowTop = 308, RowHeight = 120;
inline std::string Number(int64_t raw) {
	if (raw > 0 && raw < 256) return "<1";
	const auto whole = (raw + 128) / 256;
	std::string s = std::to_string(whole);
	for (int i = int(s.size()) - 3; i > (whole < 0 ? 1 : 0); i -= 3)
		s.insert(size_t(i), ",");
	return s;
}
inline std::string Value(const Amount &a) { return a.Confirmed() ? Number(a.value) : "Unavailable"; }
inline std::string Seconds(uint64_t ms) {
	std::ostringstream o;
	o << std::fixed << std::setprecision(1) << double(ms) / 1000.;
	return o.str();
}
inline std::string Shorten(const std::string &s, size_t limit) {
	if (s.size() <= limit) return s;
	size_t end = limit;
	while (end && (static_cast<unsigned char>(s[end]) & 0xc0) == 0x80)
		--end;
	return s.substr(0, end) + "...";
}
inline std::vector<std::string> Wrap(const std::vector<std::string> &lines) {
	std::vector<std::string> result;
	for (const auto &line : lines) {
		size_t start = 0;
		while (line.size() - start > 60) {
			size_t end = start + 60;
			while (end > start && (static_cast<unsigned char>(line[end]) & 0xc0) == 0x80)
				--end;
			const size_t space = line.rfind(' ', end);
			if (space > start && space != std::string::npos) end = space;
			result.push_back(line.substr(start, end - start));
			start = end;
			if (line[start] == ' ') ++start;
		}
		result.push_back(line.substr(start));
	}
	return result;
}
inline std::vector<const Source *> RankedSources(const Summary &s) {
	std::vector<const Source *> rows;
	for (const auto &[key, source] : s.sources)
		rows.push_back(&source);
	std::stable_sort(rows.begin(), rows.end(), [](const Source *a, const Source *b) {
		return a->life.total > b->life.total;
	});
	return rows;
}
inline std::string RawResistance(const Defense &d, uint32_t id) {
	for (size_t i = 0; i < std::min<size_t>(d.statCount, d.stats.size()); ++i)
		if (d.stats[i].id == id && d.stats[i].amount.Confirmed()) return std::to_string(d.stats[i].amount.value) + "%";
	return "--";
}
struct ElementRow {
	size_t element;
	int64_t amount;
	double fraction;
	bool partial;
};
inline std::string SourceName(const Report &r, const Event &e) {
	if (!e.attacker.Confirmed() || !e.dataBank.Confirmed()) return {};
	const auto &u = e.attacker.value;
	for (const auto &n : r.names) {
		if (n.bank == e.dataBank.value && n.unit.type == u.type && n.unit.id == u.id &&
		    n.unit.classId == u.classId && !n.text.starts_with("monstats:")) return n.text;
	}
	return {};
}
inline std::string DamageAmount(const Measure &m) {
	if (!m.known || (!m.total && m.unknown)) return {};
	return Number(m.total);
}
struct Display {
	std::string loss, excess;
	std::array<std::string, Bleeding + 1> types;
};
// Whole HP is a display convention only. Assign leftover units to the
// largest remainders so the type rows reconcile with HP loss plus overkill.
// A sub-one amount must stay "<1", even when it is closer to one than zero.
inline Display Readout(const Measure& loss, const Impact& impact) {
	Display result{Number(loss.total), Number(impact.excess), {}};
	for (size_t i = 0; i < impact.types.size(); ++i) result.types[i] = DamageAmount(impact.types[i]);
	const auto tiny = [](int64_t v) { return v > 0 && v < 256; };
	if (impact.missingLife || impact.missingTypes || impact.flush || tiny(loss.total) || tiny(impact.excess) ||
	    loss.total + impact.excess != impact.total) return result;
	auto left = (loss.total + 128) / 256 + (impact.excess + 128) / 256;
	std::array<int64_t, Bleeding + 1> values{}, remainder{};
	for (size_t i = 0; i < values.size(); ++i) {
		const auto raw = impact.types[i].total;
		if (tiny(raw)) return result;
		values[i] = raw / 256;
		remainder[i] = raw % 256;
		left -= values[i];
	}
	while (left-- > 0) {
		auto next = std::max_element(remainder.begin(), remainder.end());
		if (!*next) {
			// Two exact half-HP ties can both round up even when every
			// component is integral. Break just the excess tie downward.
			if (loss.total % 256 == 128 && impact.excess % 256 == 128 && left == 0) {
				result.excess = Number(impact.excess - 128);
				break;
			}
			return result;
		}
		++values[size_t(next - remainder.begin())];
		*next = 0;
	}
	for (size_t i = 0; i < values.size(); ++i)
		if (!result.types[i].empty()) result.types[i] = Number(values[i] * 256);
	return result;
}
inline std::string DamageLine(const Report &r, const Measure &loss, const std::string& amount) {
	if (r.replicated || !loss.known || r.timeline.empty()) return "Damage unavailable";
	const auto start = std::max(r.windowStartMs, r.timeline.front().ms);
	if (r.deathMs <= start) return "Damage interval unavailable";
	return "Taken " + amount + " damage in " + Seconds(r.deathMs - start) + " seconds";
}
inline bool CompatibleBanner(const std::string& layout) {
	return layout.find("DeathRecapBridgeV1") != std::string::npos &&
	       layout.find("ContinueButton") != std::string::npos &&
	       layout.find("YouDiedModalMessage:Continue") != std::string::npos;
}
inline bool SummaryVisible(bool visible, uint32_t command) {
	if (command == 1) return !visible;
	if (command == 5) return true;
	if (command == 4 || command == 8) return false;
	return visible;
}
// Death summary coordinates are relative to its top edge. The ring
// represents measured life lost, never an inferred hit count.
constexpr int RingX = 1412, RingY = 446, RingSteps = 96;
constexpr double Tau = 6.283185307179586;
constexpr size_t DamageOrder[]{0, 1, 3, 2, 4, 5};
inline int RingAt(int x, int y) {
	const double dx = x - RingX, dy = y - RingY;
	const auto radius = std::hypot(dx, dy);
	if (radius < 65 || radius > 124) return -1;
	const double angle = std::atan2(dx, -dy);
	return int((angle < 0 ? angle + Tau : angle) * RingSteps / Tau) % RingSteps;
}
inline int Sector(const std::vector<const Source *> &sources, int64_t total, int step) {
	if (step < 0 || step >= RingSteps || total <= 0) return -1;
	int64_t cumulative = 0;
	for (size_t i = 0; i < sources.size(); ++i) {
		cumulative += sources[i]->life.total;
		if (cumulative * (2 * RingSteps) > total * (2 * step + 1)) return int(i);
	}
	return -1;
}
// Keep amount, attribution and count distinct. A net gain can also
// contain an unresolved loss. No cursor or highlighted row is required.
inline bool PartialDamage(const Report& r, const Summary& s) {
	return PartialWindow(r) || !r.life.Complete() || s.actualLifeLost.unknown;
}
inline std::string Coverage(const Report& r, const Summary& s) {
	if (r.replicated) return "Network snapshots";
	if (s.actualLifeLost.unknown || r.life.unresolvedTransitions || r.life.missingEndpoints)
		return "Partial damage";
	if (r.sequenceGap || r.feedDropped || r.rejected) return "Recording gap";
	if (PartialDamage(r, s)) return "Partial window";
	return {};
}
inline std::string NetChange(const Report& r) {
	if (!r.life.unresolvedTransitions) return {};
	const auto n = r.life.unresolvedNet;
	if (!n) return "Net HP unchanged";
	return std::string(n < 0 ? "Net HP drop  " : "Net HP gain  ") + Number(n < 0 ? -n : n);
}
inline std::string HitLabel(const Report& r, const Summary& s) {
	if (r.replicated || !s.hits) return "Hits Taken";
	if (s.uncertainHits || PartialDamage(r, s)) return "Confirmed hits";
	return "Hits Taken";
}
inline std::string HitsTaken(const Report &r, const Summary &s) {
	if (r.replicated || !s.hits) return {};
	return std::to_string(s.hits);
}
// The original state ids below are shared by D2R and PD2R. The fatal
// transition provides a snapshot before death removes timed effects.
// Do not derive debuffs from an element, a past hit or a net life change.
inline std::vector<std::string> Debuffs(const Report& r) {
	std::vector<std::string> out;
	if (r.replicated || r.timeline.empty()) return out;
	const auto& death = r.timeline.back();
	const auto& d = death.defense;
	if (death.kind != Kind::Death || death.cause != Evidence::Confirmed || d.stateEvidence != Evidence::Confirmed)
		return out;
	constexpr std::pair<uint32_t, const char*> harmful[]{
		{2,"Poisoned"}, {62,"Open Wounds"}, {115,"Burning"}, {1,"Frozen"}, {11,"Chilled"}, {44,"Holy Freeze"},
		{21,"Stunned"}, {24,"Slowed"}, {9,"Amplify Damage"}, {19,"Weaken"}, {29,"Conviction"}, {55,"Iron Maiden"},
		{58,"Life Tap"}, {60,"Decrepify"}, {61,"Lower Resist"}, {87,"Slow Missiles"}, {112,"Rabies"}, {114,"Blood Mana"}
	};
	const auto end = d.states.begin() + std::min<size_t>(d.stateCount, d.states.size());
	for (const auto& [id, name] : harmful)
		if (std::find(d.states.begin(), end, id) != end) out.emplace_back(name);
	return out;
}
inline std::vector<std::string> Observations(const Report& r, const Summary& s) {
	std::vector<std::string> lines;
	if (r.replicated) return lines;
	if (s.noAttacker) lines.push_back("No source for " + Number(s.noAttacker) + " HP");
	if (r.sequenceGap || r.feedDropped || r.rejected || r.windowTruncated || s.uncertainHits)
		lines.push_back("Incomplete recording");
	if ((r.life.unresolvedTransitions || s.actualLifeLost.unknown || r.life.netDecreases) && s.actualLifeLost.known)
		lines.push_back("Confirmed damage only");
	if (r.life.netIncreases && r.life.unresolvedTransitions)
		lines.push_back("Net HP increases: " + Number(r.life.netIncreases));
	if (s.regenDecrease)
		lines.push_back("Net regen loss: " + Number(s.regenDecrease));
	if (r.life.netDecreases > s.regenDecrease)
		lines.push_back("HP drop between samples: " + Number(r.life.netDecreases - s.regenDecrease));
	if (s.impact.flush) lines.push_back("Final HP cleared: " + Number(s.impact.flush));
	if (s.impact.missingLife) lines.push_back("Impact missing for " + Number(s.impact.missingLife) + " HP");
	if (s.impact.missingTypes) lines.push_back("No split for " + Number(s.impact.missingTypes) + " damage");
	return lines;
}
inline int TypeAt(int x, int y) {
	return x >= 468 && x < 1224 && y >= RowTop && y < RowTop + 6 * RowHeight ? (y - RowTop) / RowHeight : -1;
}
inline std::vector<ElementRow> Elements(const std::array<Measure, static_cast<size_t>(Element::Count)> &amounts) {
	std::vector<ElementRow> rows;
	int64_t total = 0;
	for (size_t i = 0; i < amounts.size(); ++i) {
		const auto &m = amounts[i];
		if (m.known && m.total > 0) {
			rows.push_back({i, m.total, 0, m.unknown != 0});
			total += m.total;
		}
	}
	std::stable_sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.amount > b.amount; });
	for (auto &row : rows)
		row.fraction = double(row.amount) / double(total);
	return rows;
}
struct GraphColumn {
	bool known = false, healing = false;
	int low = 0, high = 0, life = 0;
};
struct Graph {
	static constexpr size_t Columns = 420;
	std::array<GraphColumn, Columns> columns{};
	int64_t maximum = 256;
};
// A step trace follows observed endpoints. Never interpolate across a sequence
// gap, an unknown endpoint or more than 500ms without an observation.
inline Graph Life(const Report &r, int height = 280, size_t columns = Graph::Columns) {
	columns = std::clamp<size_t>(columns, 1, Graph::Columns);
	Graph g;
	for (const auto &e : r.timeline) {
		for (const auto *a : {&e.maxLife, &e.life.before, &e.life.after})
			if (a->Confirmed()) g.maximum = std::max<int64_t>(g.maximum, a->value);
	}
	const uint64_t duration = std::max<uint64_t>(1, r.deathMs - r.windowStartMs);
	auto x = [&](uint64_t ms) { return size_t(std::min<uint64_t>(columns - 1, (ms - r.windowStartMs) * (columns - 1) / duration)); };
	auto y = [&](int32_t value) { return int(std::clamp<int64_t>(int64_t(value) * height / g.maximum, 0, height)); };
	const Event *previous = nullptr;
	for (const auto &e : r.timeline) {
		if (e.ms < r.windowStartMs || e.ms > r.deathMs) continue;
		if (!e.life.after.Confirmed()) {
			previous = nullptr;
			continue;
		}
		const size_t at = x(e.ms);
		if (previous && e.sequence == previous->sequence + 1 && e.ms - previous->ms <= 500 &&
			(!e.life.before.Confirmed() || e.life.before.value == previous->life.after.value)) {
			for (size_t i = x(previous->ms) + 1; i < at; ++i) {
				auto &c = g.columns[i];
				c.known = true;
				c.life = c.low = c.high = y(previous->life.after.value);
			}
		}
		auto &c = g.columns[at];
		const int after = y(e.life.after.value), before = e.life.before.Confirmed() ? y(e.life.before.value) : after;
		const int lo = std::min(before, after), hi = std::max(before, after);
		c.low = c.known ? std::min(c.low, lo) : lo;
		c.high = c.known ? std::max(c.high, hi) : hi;
		c.known = true;
		c.life = after;
		c.healing = c.healing || (GrossKnown(e.life) && e.life.restored.value > 0);
		previous = &e;
	}
	return g;
}
struct Navigation {
	std::array<bool, 3> expanded{};
	int focus = 0, scroll = 0;
	void Reset() noexcept {
		expanded = {};
		focus = scroll = 0;
	}
	int Height() const noexcept {
		int h = 1240;
		for (bool e : expanded)
			if (e) h += 400;
		return h;
	}
	void Scroll(int delta) noexcept { scroll = std::clamp(scroll + delta, 0, std::max(0, Height() - 1290)); }
	void Toggle(int section) noexcept {
		if (section < 0 || section > 2) return;
		expanded[size_t(section)] = !expanded[size_t(section)];
		focus = section;
		int top = 870 + section * 130;
		for (int i = 0; i < section; ++i)
			if (expanded[size_t(i)]) top += 400;
		if (expanded[size_t(section)] && top + 510 - scroll > 1290) scroll = std::max(350, top + 510 - 1290);
		Scroll(0);
	}
};
} // namespace recap::view
