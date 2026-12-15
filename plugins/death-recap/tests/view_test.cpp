#include "ring.h"
#include "glyph.h"
#include "preview.h"
#include <cstdlib>
#include <iostream>
using namespace recap;
#define CHECK(x)                                                                                                                                               \
	do {                                                                                                                                                       \
		if (!(x)) {                                                                                                                                            \
			std::cerr << __LINE__ << ": " << #x << '\n';                                                                                                       \
			std::exit(1);                                                                                                                                      \
		}                                                                                                                                                      \
	} while (false)
int main() {
	for (const int scale : {1, 2}) {
		const auto strip = ring::Sprite(ring::Layer::Focus, scale);
		const int side = ring::Tile / scale;
		CHECK(strip[0] == 0x31617053 && strip[5] == view::RingSteps);
		CHECK(strip[2] == uint32_t(side * view::RingSteps) && strip[8] == 4 * (strip.size() - 10));
		for (int i = 0; i < view::RingSteps; ++i) {
			const auto axis = ring::Direction(i);
			CHECK(view::RingAt(view::RingX + axis.left + 40, view::RingY + axis.top + 40) == i);
			CHECK((strip[10 + side / 2 * strip[2] + i * side + side / 2] >> 24) == 255);
		}
		const auto bezel = ring::Sprite(ring::Layer::Bezel, scale);
		CHECK(std::any_of(bezel.begin() + 10, bezel.end(), [](uint32_t c) { return c >> 24 && (c >> 24) < 255; }));
	}
	for (int scale : {1, 2}) {
		for (const auto type : view::DamageOrder) {
			const auto art = glyph::Sprite(static_cast<Element>(type), scale);
			const auto side = uint32_t(glyph::Side / scale);
			CHECK(art[2] == side && art[3] == side && art.size() == 10 + side * side);
			CHECK(std::any_of(art.begin() + 10, art.end(), [](auto pixel) { return pixel >> 24 == 255; }));
			CHECK(std::any_of(art.begin() + 10, art.end(), [](auto pixel) { return pixel >> 24 && pixel >> 24 < 255; }));
			for (uint32_t i = 0; i < side; ++i) {
				CHECK(!(art[10 + i] >> 24) && !(art[art.size() - i - 1] >> 24));
				CHECK(!(art[10 + i * side] >> 24) && !(art[9 + (i + 1) * side] >> 24));
			}
		}
	}
	Report observed{};
	observed.windowStartMs = 100;
	observed.deathMs = 3200;
	Measure loss{};
	CHECK(view::DamageLine(observed, loss, view::Number(loss.total)) == "Damage unavailable");
	observed.timeline.emplace_back();
	observed.timeline.front().ms = 1200;
	loss.Add(Confirm(1150 * 256));
	CHECK(view::DamageLine(observed, loss, view::Number(loss.total)) == "Taken 1,150 damage in 2.0 seconds");
	observed.deathMs = 1200;
	CHECK(view::DamageLine(observed, loss, view::Number(loss.total)) == "Damage interval unavailable");
	observed.deathMs = 3200;
	observed.replicated = true;
	CHECK(view::DamageLine(observed, loss, view::Number(loss.total)) == "Damage unavailable");
	const auto preview = PreviewReport();
	const auto graph = view::Life(preview);
	CHECK(graph.maximum == 1000 * 256);
	CHECK(graph.columns.front().known && graph.columns.front().life == 280);
	CHECK(graph.columns.back().known && graph.columns.back().life == 0);
	const auto small = view::Life(preview, 280, 280);
	CHECK(small.columns[279].known && small.columns[279].life == 0 && !small.columns[280].known);
	CHECK(std::count_if(graph.columns.begin(), graph.columns.end(), [](auto c) { return c.healing; }) == 2);
	Report gap;
	gap.windowStartMs = 0;
	gap.deathMs = 1000;
	Event e = Sample({1000, 500, 1000, 500});
	e.sequence = 1;
	gap.timeline.push_back(e);
	e.ms = 1000;
	e.sequence = 2;
	e.life.after.value = 500;
	gap.timeline.push_back(e);
	auto broken = view::Life(gap);
	CHECK(!broken.columns[200].known);
	gap.timeline.back().ms = 400;
	gap.timeline.back().sequence = 3;
	CHECK(!view::Life(gap).columns[80].known);
	gap.timeline.back().sequence = 2;
	gap.timeline.back().life.after = {};
	CHECK(!view::Life(gap).columns[80].known);
	const auto rows = view::Elements(Summarize(preview).postByElement);
	CHECK(rows.empty()); // Preview calculations carry no commit witness.
	Report mixed;
	Event hit;
	hit.kind = Kind::Damage;
	hit.attacker = {{1, 10, 42}, Evidence::Confirmed};
	hit.life = Transition(300, 200, true);
	hit.damage.post = Confirm(120);
	hit.damage.postByElement[1] = Confirm(120);
	mixed.timeline.push_back(hit);
	hit.attacker.value.id = 11;
	hit.life = Transition(200, 0, true);
	hit.damage.post = Confirm(400);
	hit.damage.postByElement = {};
	hit.damage.postByElement[2] = Confirm(400);
	mixed.timeline.push_back(hit);
	hit.attacker.evidence = Evidence::Inferred;
	hit.life = Transition(350, 300, true);
	hit.damage = {};
	mixed.timeline.insert(mixed.timeline.begin(), hit);
	hit.attacker.evidence = Evidence::Confirmed;
	hit.life = {};
	mixed.timeline.push_back(hit);
	const auto summary = Summarize(mixed);
	const auto ranked = view::RankedSources(summary);
	CHECK(ranked.size() == 3 && ranked[0]->first == 2 && ranked[1]->first == 1 && ranked[2]->first == 0);
	CHECK(ranked[0]->life.total == 200 && ranked[0]->life.unknown == 1 && ranked[0]->debit.total == 400);
	CHECK(ranked[0]->untyped == 200 && !ranked[0]->elements[1].known);
	CHECK(ranked[1]->untyped == 100 && ranked[2]->life.total == 50 && !ranked[2]->debit.known);
	CHECK(!KillingBlow(mixed) && summary.actualLifeLost.total == 350);
	Defense d;
	d.stats[0] = {39, 0, Confirm(-10)};
	d.statCount = 1;
	CHECK(view::RawResistance(d, 39) == "-10%" && view::RawResistance(d, 43) == "--");
	d.stats[0].amount.evidence = Evidence::Inferred;
	CHECK(view::RawResistance(d, 39) == "--");
	CHECK(view::DamageAmount({}).empty() && view::DamageAmount({0, 1, 1}).empty());
	CHECK(view::DamageAmount({0, 1, 0}) == "0" && view::DamageAmount({512, 1, 1}) == "2");
	Report named;
	Event attacker;
	attacker.dataBank = {1, Evidence::Confirmed};
	attacker.attacker = {{1, 82, 12}, Evidence::Confirmed};
	CHECK(view::SourceName(named, attacker).empty());
	named.names.push_back({attacker.attacker.value, 1, "monstats:zombie1"});
	CHECK(view::SourceName(named, attacker).empty());
	named.names.front().text = "Zombie";
	CHECK(view::SourceName(named, attacker) == "Zombie");
	attacker.attacker.value.id++;
	CHECK(view::SourceName(named, attacker).empty());
	CHECK(!view::CompatibleBanner(""));
	CHECK(!view::CompatibleBanner("ActionBridge ContinueButton YouDiedModalMessage:Continue"));
	CHECK(view::CompatibleBanner("DeathRecapBridgeV1 ContinueButton YouDiedModalMessage:Continue"));
	Report hits;
	CHECK(view::Coverage(hits, {}).size() > 0);
	hits.life.first = hits.life.last = 256;
	CHECK(view::Coverage(hits, {}).empty());
	hits.life.Unresolved(512);
	Summary hidden;
	hidden.actualLifeLost.Add(Confirm(256));
	CHECK(view::Coverage(hits, hidden) == "Partial damage");
	CHECK(view::NetChange(hits) == "Net HP gain  2");
	CHECK(view::Observations(hits, hidden).front() == "Confirmed damage only");
	hits.life = {};
	hits.life.first = hits.life.last = 256;
	hidden.actualLifeLost.Add({});
	CHECK(view::Coverage(hits, hidden) == "Partial damage");
	hidden = {};
	hidden.noAttacker = 256;
	CHECK(view::Coverage(hits, hidden).empty());
	hidden.uncertainHits = true; hidden.hits = 1;
	CHECK(view::HitLabel(hits, hidden) == "Confirmed hits");
	hits.sequenceGap = true;
	CHECK(view::Coverage(hits, {}) == "Recording gap");
	hits.sequenceGap = false;
	Event debit;
	debit.kind = Kind::Damage;
	debit.life = Transition(768, 512, true);
	hits.timeline.push_back(debit);
	CHECK(view::HitsTaken(hits, Summarize(hits)).empty());
	hits.timeline[0].firstHitLoss = true;
	CHECK(view::HitsTaken(hits, Summarize(hits)) == "1");
	hits.timeline.push_back(debit);
	CHECK(view::HitsTaken(hits, Summarize(hits)) == "1");
	hits.replicated = true;
	CHECK(view::HitsTaken(hits, Summarize(hits)).empty());
	CHECK(view::RingAt(1412, 346) == 0 && view::RingAt(1512, 446) == 24 && view::RingAt(1412, 446) == -1);
	CHECK(view::Sector(ranked, 350, 0) == 0 && view::Sector(ranked, 350, 65) == 1 && view::Sector(ranked, 350, 95) == 2);
	CHECK(view::Sector(ranked, 0, 1) == -1 && view::Sector(ranked, 350, -1) == -1);
	CHECK(view::TypeAt(610, 324) == 0 && view::TypeAt(1200, 1026) == 5 && view::TypeAt(1240, 300) == -1);
	CHECK(view::Elements(ranked[0]->elements).empty() && view::Elements(ranked[2]->elements).empty());
	CHECK(!view::SummaryVisible(false, 0) && !view::SummaryVisible(false, 11));
	CHECK(view::SummaryVisible(false, 5) && !view::SummaryVisible(true, 4));
	CHECK(view::SummaryVisible(false, 1) && !view::SummaryVisible(true, 1));
	hit.kind = Kind::Effects;
	hit.damage.postByElement[3] = Confirm(500);
	mixed.timeline.push_back(hit);
	const auto withEffects = Summarize(mixed);
	CHECK(withEffects.separateEffects == 1 && withEffects.damageEvents == summary.damageEvents);
	CHECK(!withEffects.postByElement[3].known && withEffects.untyped == 350 && withEffects.actualLifeLost.total == 350);
	CHECK(withEffects.post.total == summary.post.total && !KillingBlow(mixed));
	Summary s;
	s.postByElement[0] = {100, 1, 0};
	s.postByElement[2] = {300, 1, 1};
	s.postByElement[4] = {0, 1, 0};
	auto sorted = view::Elements(s.postByElement);
	CHECK(sorted.size() == 2 && sorted[0].element == 2 && sorted[0].partial && sorted[0].fraction == .75);
	CHECK(view::Number(1842 * 256) == "1,842");
	CHECK(view::Number(0) == "0");
	CHECK(view::Seconds(9984) == "10.0" && view::Seconds(2969) == "3.0");
	Report status;
	Event final;
	final.kind = Kind::Death;
	final.cause = Evidence::Confirmed;
	final.defense.states = {2, 62, 100, 11, 11, 0};
	final.defense.stateCount = 6;
	status.timeline.push_back(final);
	CHECK(view::Debuffs(status).empty());
	status.timeline.back().defense.stateEvidence = Evidence::Confirmed;
	CHECK(view::Debuffs(status) == std::vector<std::string>({"Poisoned", "Open Wounds", "Chilled"}));
	status.replicated = true;
	CHECK(view::Debuffs(status).empty());
	Summary cap;
	cap.actualLifeLost = {294400, 1, 0};
	cap.impact.total = 314474;
	cap.impact.excess = 20074;
	cap.impact.types[0] = {265923, 1, 0};
	cap.impact.types[3] = {48551, 1, 0};
	const auto shown = view::Readout(cap.actualLifeLost, cap.impact);
	CHECK(shown.loss == "1,150" && shown.excess == "78");
	CHECK(shown.types[0] == "1,039" && shown.types[3] == "189");
	cap.impact.types[0].total = 314473;
	cap.impact.types[3].total = 1;
	CHECK(view::Readout(cap.actualLifeLost, cap.impact).types[3] == "<1");
	CHECK(view::Number(1) == "<1");
	Impact ties;
	ties.total = 768;
	ties.excess = 384;
	ties.types[0] = {768, 1, 0};
	const auto tied = view::Readout({384, 1, 0}, ties);
	CHECK(tied.types[0] == "3" && tied.loss == "2" && tied.excess == "1");
	Report ticks;
	Event tick;
	tick.kind = Kind::Regen;
	tick.life = Transition(688, 256, false);
	ticks.timeline.push_back(tick);
	ticks.life.netDecreases = 432;
	const auto periodic = Summarize(ticks);
	CHECK(periodic.regenDecrease == 432 && !periodic.hits && !periodic.impact.total);
	CHECK(view::Observations(ticks, periodic).at(0) == "Net regen loss: 2");
	CHECK(view::Number(128) == "<1" && view::Number(255) == "<1");
	for (int raw = 0; raw <= 2048; ++raw) CHECK(view::Number(raw).find('.') == std::string::npos);
	CHECK(view::Number(303540) == "1,186");
	CHECK(view::Number(9140) == "36");
	CHECK(view::Shorten("abc\xc3\xa9z", 4) == "abc...");
	const auto wrapped = view::Wrap({std::string(230, 'x')});
	CHECK(wrapped.size() == 4 && wrapped[0] + wrapped[1] + wrapped[2] + wrapped[3] == std::string(230, 'x'));
	view::Navigation nav;
	CHECK(nav.scroll == 0 && !nav.expanded[0] && !nav.expanded[1] && !nav.expanded[2]);
	nav.Toggle(0);
	CHECK(nav.expanded[0] && nav.scroll == 350);
	nav.Toggle(1);
	nav.Toggle(2);
	nav.Scroll(10000);
	CHECK(nav.scroll == nav.Height() - 1290);
	nav.Toggle(0);
	nav.Toggle(1);
	nav.Toggle(2);
	CHECK(nav.scroll == 0);
	nav.Reset();
	CHECK(nav.focus == 0 && nav.scroll == 0);
	std::cout << "presentation ordering, graph gaps, healing, formatting and expansion tests passed\n";
}
