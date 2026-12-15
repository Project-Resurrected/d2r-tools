#include "view.h"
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
	CHECK(rows.size() == 4 && rows[0].element == 2 && rows[0].fraction > .63 && rows[0].fraction < .65);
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
	CHECK(ranked[0]->elements[2].total == 400 && !ranked[0]->elements[1].known);
	CHECK(ranked[1]->elements[1].total == 120 && ranked[2]->life.total == 50 && !ranked[2]->debit.known);
	CHECK(!KillingBlow(mixed) && summary.actualLifeLost.total == 350);
	Defense d;
	d.stats[0] = {39, 0, Confirm(-10)};
	d.statCount = 1;
	CHECK(view::RawResistance(d, 39) == "-10%" && view::RawResistance(d, 43) == "--");
	d.stats[0].amount.evidence = Evidence::Inferred;
	CHECK(view::RawResistance(d, 39) == "--");
	CHECK(view::RingAt(1410, 270) == 0 && view::RingAt(1490, 350) == 24 && view::RingAt(1410, 350) == -1);
	CHECK(view::Sector(ranked, 350, 0) == 0 && view::Sector(ranked, 350, 65) == 1 && view::Sector(ranked, 350, 95) == 2);
	CHECK(view::Sector(ranked, 0, 1) == -1 && view::Sector(ranked, 350, -1) == -1);
	CHECK(view::TypeAt(610, 241) == 0 && view::TypeAt(1200, 818) == 5 && view::TypeAt(1240, 300) == -1);
	CHECK(view::Elements(ranked[0]->elements).front().element == 2 && view::Elements(ranked[2]->elements).empty());
	CHECK(!view::SummaryVisible(false, 0) && !view::SummaryVisible(false, 11));
	CHECK(view::SummaryVisible(false, 5) && !view::SummaryVisible(true, 4));
	CHECK(view::SummaryVisible(false, 1) && !view::SummaryVisible(true, 1));
	hit.kind = Kind::Effects;
	hit.damage.postByElement[3] = Confirm(500);
	mixed.timeline.push_back(hit);
	const auto withEffects = Summarize(mixed);
	CHECK(withEffects.separateEffects == 1 && withEffects.damageEvents == summary.damageEvents);
	CHECK(withEffects.postByElement[3].total == 500 && withEffects.actualLifeLost.total == 350);
	CHECK(withEffects.post.total == summary.post.total && !KillingBlow(mixed));
	Summary s;
	s.postByElement[0] = {100, 1, 0};
	s.postByElement[2] = {300, 1, 1};
	s.postByElement[4] = {0, 1, 0};
	auto sorted = view::Elements(s.postByElement);
	CHECK(sorted.size() == 2 && sorted[0].element == 2 && sorted[0].partial && sorted[0].fraction == .75);
	CHECK(view::Number(1842 * 256) == "1,842");
	CHECK(view::Number(0) == "0");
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
