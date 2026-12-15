#include "telemetry.h"
#include "summary.h"
#include "periodic.h"
#include "capture.h"
#include <cstdlib>
#include <iostream>

using namespace recap;
#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " << #x << '\n'; std::exit(1); } } while (false)
Amount C(int32_t n) { return {n, Evidence::Confirmed}; }
Resource R(int32_t before, int32_t after, int32_t lost, int32_t restored) {
	return {C(before), C(after), C(lost), C(restored)};
}
Event E(uint64_t seq, uint64_t ms, Kind kind, Resource life = {}, Resource mana = {}) {
	Event e; e.session = 7; e.sequence = seq; e.ms = ms; e.kind = kind;
	e.cause = Evidence::Confirmed; e.life = life; e.mana = mana; return e;
}
void WriterCases() {
	RateOwners owners{};
	RateSnapshot before;
	before.valid = true;
	before.unclassified = 17; // unrelated negative stat on the base list
	before.frame = 50;
	auto after = before;
	after.count = 1;
	after.lists[0] = {1, 2, 1, 7, 50, 80, 240};
	Field<Unit> a{{1, 7, 5}, Evidence::Confirmed}, b{{1, 8, 5}, Evidence::Confirmed};
	after.poisonOverflow = true;
	BindRate(owners, before, after, 2, a);
	CHECK(!owners[0].source.Confirmed());
	after.poisonOverflow = false;
	after.burnOverflow = true;
	BindRate(owners, before, after, 2, a);
	CHECK(owners[0].source.Confirmed() && owners[0].source.value.id == 7);
	BindRate(owners, after, after, 2, b);
	CHECK(!owners[0].source.Confirmed());
	before = after;
	before.frame = ++after.frame;
	after.lists[0].start++;
	after.lists[0].amount = 920;
	BindRate(owners, before, after, 2, b);
	CHECK(owners[0].source.Confirmed() && owners[0].source.value.id == 8);
	after.frame++;
	BindRate(owners, after, after, 2, a);
	CHECK(owners[0].source.value.id == 8); // unchanged older list
	before = after;
	after.frame++;
	BindRate(owners, before, after, 2, a);
	CHECK(owners[0].source.Confirmed() && owners[0].source.value.id == 8);
	BindRate(owners, before, {}, 115, a);
	CHECK(owners[0].source.Confirmed());
	BindRate(owners, before, {}, 2, a);
	CHECK(!owners[0].source.Confirmed());
	after.lists[0].start = after.frame;
	BindRate(owners, before, after, 2, b, 920, true);
	CHECK(!owners[0].source.Confirmed() && owners[0].binding == Binding::Nested);
}
void BurstCases() {
	static Feed<2048> feed;
	static Rolling<4096> ring;
	ring.Reset(7, 0);
	Event e;
	for (uint64_t i = 1; i <= 16384; ++i) {
		CHECK(feed.Push(E(i, i, Kind::Damage, R(20000-int(i), 19999-int(i), 1, 0), R(0, 0, 0, 0))));
		if (!(i % 1024)) while (feed.Pop(e)) CHECK(ring.Push(e));
	}
	CHECK(ring.Push(E(16385, 16385, Kind::Death, R(3615, 3615, 0, 0), R(0, 0, 0, 0))));
	const auto report = ring.Freeze(4095);
	CHECK(report->Complete() && report->life.lost == 4095 && report->timeline.front().sequence == 12290);
	CHECK(ring.Freeze(4096)->windowTruncated);
	for (uint64_t i = 1; i < 2048; ++i) CHECK(feed.Push(E(i, i, Kind::Sample)));
	CHECK(!feed.Push(E(2048, 2048, Kind::Damage)));
	ring.Reset(7, 0);
	while (feed.Pop(e)) CHECK(ring.Push(e));
	CHECK(feed.Push(E(2049, 2049, Kind::Death)) && feed.Pop(e) && ring.Push(e));
	CHECK(ring.Freeze()->sequenceGap);
}
void RateCases() {
	auto e = E(3, 200, Kind::Regen, {C(2000), C(1040), {}, {}});
	e.maxLife = C(5000);
	Tick t;
	t.frame = 4111;
	t.gain = 128;
	t.rate = -960;
	t.count = 3;
	t.losses[0] = {2, 840, {{1, 7, 5}, Evidence::Confirmed}, 4110, 4360};
	t.losses[1] = {62, 62, t.losses[0].source};
	t.losses[2] = {62, 186, {{1, 6, 5}, Evidence::Confirmed}};
	CHECK(MeasureTick(e, t) && GrossKnown(e.life));
	Report r;
	r.timeline = {e};
	auto s = Summarize(r);
	CHECK(s.actualLifeLost.total == 1088 && s.impact.total == 1088 && !s.hits);
	CHECK(s.impact.types[4].total == 840 && s.impact.types[Bleeding].total == 248);
	CHECK(s.sources.size() == 2 && s.sources.at(Key(t.losses[0].source)).life.total == 902);
	CHECK(e.life.restored.value == 128 && e.life.lost.value == 1088);
	e.life.after = C(256);
	CHECK(!MeasureTick(e, t));
	e.life.before = C(300);
	CHECK(!MeasureTick(e, t)); // clipped mixed rates have no allocation
	CHECK(e.tick.clipped && !e.tick.measured);
	Event floor = E(5, 300, Kind::Regen, {C(739), C(256), {}, {}});
	floor.maxLife = C(5000);
	Tick mixed;
	mixed.gain = 128; mixed.rate = -1350; mixed.count = 4;
	mixed.losses[0] = {2, 920};
	for (size_t i = 1; i <= 3; ++i) mixed.losses[i] = {62, 186};
	CHECK(!MeasureTick(floor, mixed) && floor.tick.clipped && !GrossKnown(floor.life));
	Report clipped;
	clipped.timeline.push_back(floor);
	CHECK(Summarize(clipped).regenDecrease == 483 && !Summarize(clipped).actualLifeLost.known);
	mixed.losses[3] = {0, 186, {}, 0, 0, Binding::Untracked};
	floor.life = {C(3350), C(2000), {}, {}};
	CHECK(MeasureTick(floor, mixed));
	clipped.timeline[0] = floor;
	const auto split = Summarize(clipped);
	CHECK(split.actualLifeLost.total == 1478 && split.impact.types[Bleeding].total == 372);
	CHECK(split.impact.missingTypes == 186 && split.impact.types[4].total == 920);
	t.count = 1; t.gain = 0; t.rate = -840;
	CHECK(MeasureTick(e, t) && e.life.lost.value == 44);
	t.losses[0].state = 115;
	t.gain = 840; t.rate = 0;
	e.life.after = e.life.before;
	CHECK(MeasureTick(e, t) && e.life.lost.value == 840 && e.life.restored.value == 840);
	t.losses[0].raw = 839;
	CHECK(!MeasureTick(e, t));
}
void ImpactCases() {
	Event e = E(1, 0, Kind::Damage, R(21578, 0, 21578, 0));
	e.debitWitness = e.firstHitLoss = true;
	e.attacker = {{1, 2, 3}, Evidence::Confirmed};
	e.damage.post = C(30718);
	e.damage.postByElement.fill(C(0));
	e.damage.postByElement[0] = C(16794);
	e.damage.postByElement[3] = C(13924);
	Report r;
	r.timeline = {e};
	auto s = Summarize(r);
	CHECK(s.actualLifeLost.total == 21578 && s.hits == 1);
	CHECK(s.impact.total == 30718 && s.impact.excess == 9140 && !s.impact.flush);
	CHECK(s.impact.types[0].total == 16794 && s.impact.types[3].total == 13924);
	CHECK(s.sources.at(Key(e.attacker)).impact.excess == 9140);
	CHECK(!s.postByElement[0].known && !s.impact.missingLife);
	e.life = R(30718, 0, 30718, 0);
	r.timeline = {e};
	s = Summarize(r);
	CHECK(!s.impact.excess && s.impact.total == s.actualLifeLost.total);
	e.life = R(30719, 0, 30719, 0);
	r.timeline = {e};
	s = Summarize(r);
	CHECK(!s.impact.excess && s.impact.flush == 1 && s.impact.total + 1 == s.actualLifeLost.total);
	e.damage.postByElement[3] = C(13923);
	r.timeline = {e};
	s = Summarize(r);
	CHECK(s.impact.total == 30718 && s.impact.missingTypes == 30718 && !s.impact.types[3].known);
	CHECK(s.impact.flush == 1);
	e.life = R(21578, 0, 21578, 0);
	r.timeline = {e};
	s = Summarize(r);
	CHECK(s.impact.excess == 9140 && s.impact.missingTypes == 30718 && !s.impact.types[0].known);
}
void CommitCases() {
	Event e = E(1, 50, Kind::Damage, R(1000, 600, 400, 0), R(80, 80, 0, 0));
	e.debitWitness = e.firstHitLoss = true;
	e.attacker = {{1, 2, 3}, Evidence::Confirmed};
	e.damage.post = C(400);
	e.damage.postByElement.fill(C(0));
	e.damage.postByElement[0] = C(300);
	e.damage.postByElement[3] = C(100);
	e.damage.absorbOffer = C(19);
	auto hit = Applied(e);
	CHECK(hit.elements[0].value == 300 && hit.elements[3].value == 100 && !hit.untyped);
	auto calculation = e;
	calculation.kind = Kind::Effects;
	calculation.damage.postByElement[0] = C(8000);
	auto mana = E(3, 50, Kind::Damage, R(600, 600, 0, 0), R(80, 30, 50, 0));
	Report r;
	r.timeline = {calculation, e, mana, calculation};
	const auto s = Summarize(r);
	CHECK(s.hits == 1 && s.separateEffects == 2 && s.actualLifeLost.total == 400 && s.actualManaLost.total == 50);
	CHECK(s.postByElement[0].total == 300 && !s.postByElement[0].unknown && s.postByElement[3].total == 100);
	CHECK(s.sources.at(Key(e.attacker)).elements[0].total == 300 && s.untyped == 0);
	r.timeline = {calculation}; // no debit, e.g. block or full absorb
	CHECK(!Summarize(r).hits && !Summarize(r).actualLifeLost.known && Summarize(r).sources.empty());
	e.life = R(200, 0, 200, 0);
	CHECK(Applied(e).untyped == 200 && !Applied(e).elements[0].Confirmed());
	e.damage.postByElement[0] = C(400); e.damage.postByElement[3] = C(0);
	CHECK(Applied(e).elements[0].value == 200 && !Applied(e).untyped);
	e.life = R(420, 0, 420, 0);
	CHECK(Applied(e).elements[0].value == 400 && Applied(e).untyped == 20);
	e.damage.postByElement[0] = C(390);
	CHECK(Applied(e).untyped == 420);
	e.damage.postByElement[4] = C(10);
	CHECK(Applied(e).elements[4].value == 10 && Applied(e).untyped == 20);
	e.damage.postByElement[2] = {};
	CHECK(Applied(e).untyped == 420);
	e.debitWitness = false;
	e.attacker = {};
	r.timeline = {e};
	CHECK(Summarize(r).untyped == 420 && Summarize(r).noAttacker == 420);
	r.replicated = true;
	CHECK(!Summarize(r).actualLifeLost.known && !Summarize(r).hits);
	Accounting life;
	Account(life, R(800, 900, 0, 100), Kind::Healing);
	Account(life, {C(900), C(830), {}, {}}, Kind::Regen);
	Account(life, R(900, 500, 400, 0), Kind::Damage);
	CHECK(life.Reconciled() && life.netIncreases == 70 && life.netDecreases == 70 && life.unresolvedNet == 0);
	CHECK(life.lost == 400 && life.restored == 100 && life.unresolvedTransitions == 2);
}
int main() {
	WriterCases();
	BurstCases();
	RateCases();
	ImpactCases();
	CommitCases();
	Rolling<8> b;
	b.Reset(7, 0);
	CHECK(!b.Freeze());
	CHECK(b.Push(E(1, 1000, Kind::Damage, R(1000, 900, 100, 0), R(500, 350, 150, 0))));
	// Absorption can restore life while the same hit deducts it.
	CHECK(b.Push(E(2, 2000, Kind::Damage, R(900, 850, 100, 50), R(350, 350, 0, 0))));
	CHECK(b.Push(E(3, 3000, Kind::Potion, R(850, 950, 0, 100), R(350, 400, 0, 50))));
	CHECK(b.Push(E(4, 11000, Kind::Damage, R(950, 0, 950, 0), R(400, 400, 0, 0))));
	auto death = E(5, 11000, Kind::Death, {{}, C(0), {}, {}}, {{}, C(400), {}, {}});
	death.fatalSequence = {4, Evidence::Confirmed};
	CHECK(b.Push(death));
	CHECK(!b.Push(E(6, 11001, Kind::Death)));
	auto r = b.Freeze();
	CHECK(r && r->timeline.size() == 5 && r->Complete());
	CHECK(r->life.lost == 1150 && r->life.restored == 150 && r->mana.lost == 150 && r->mana.restored == 50);
	CHECK(b.Freeze(1000)->timeline.size() == 2);
	CHECK(b.Freeze(1000)->boundaryUnconfirmed);
	CHECK(KillingBlow(*r) && KillingBlow(*r)->sequence == 4);
	// A confirmed source groups measured loss; inferred source is unknown.
	r->timeline[0].origin = {{1, 17, 2}, Evidence::Confirmed};
	r->timeline[0].skill = {12, Evidence::Confirmed};
	r->timeline[0].damage.postByElement[0] = C(120);
	r->timeline[1].origin = {{1, 17, 2}, Evidence::Inferred};
	const auto summary = Summarize(*r);
	CHECK(summary.damageEvents == 3 && summary.actualLifeLost.total == 1150);
	CHECK(summary.lossByOrigin.at(std::nullopt).total == 1050);
	CHECK(summary.lossByOrigin.at(Key(r->timeline[0].origin)).total == 100);
	CHECK(summary.lossBySkill.at(12).total == 100);
	CHECK(summary.untyped == 1150 && !summary.postByElement[0].known && summary.postByElement[0].unknown == 3);
	CHECK(summary.overkill.known == 0 && summary.overkill.unknown == 3);
	b.Reset(7, 0);
	CHECK(b.Push(E(1, 100, Kind::Sample, {{}, C(1000), {}, {}})));
	CHECK(b.Push(E(2, 200, Kind::Damage, {C(900), C(700), {}, {}})));
	CHECK(!b.Push(E(2, 200, Kind::Damage)));
	auto uncertain = E(3, 300, Kind::Death); uncertain.cause = Evidence::Inferred;
	CHECK(!b.Push(uncertain));
	CHECK(b.Push(E(3, 300, Kind::Death)));
	r = b.Freeze();
	CHECK(r->life.Reconciled() && !r->life.Complete() && r->life.lost == 0 && r->life.unresolvedNet == -300);
	CHECK(r->rejected == 2 && !KillingBlow(*r) && r->deathResourcesUnconfirmed);
	CHECK(Summarize(*r).actualLifeLost.unknown == 1);
	b.Reset(7, 0);
	CHECK(b.Push(E(1, 0, Kind::Sample, {{}, C(1000), {}, {}}, {{}, C(500), {}, {}})));
	CHECK(b.Push(E(3, 1, Kind::Death, {{}, C(1000), {}, {}}, {{}, C(500), {}, {}})));
	CHECK(b.Freeze()->sequenceGap && !b.Freeze()->Complete());
	Rolling<2> tiny;
	tiny.Reset(7, 0);
	CHECK(tiny.Push(E(1, 1, Kind::Damage)));
	CHECK(tiny.Push(E(2, 2, Kind::Damage)));
	CHECK(tiny.Push(E(3, 3, Kind::Death)));
	CHECK(tiny.Freeze()->windowTruncated);
	tiny.Reset(7, 0);
	CHECK(tiny.Push(E(1, 1, Kind::Damage)));
	CHECK(tiny.Push(E(2, 20000, Kind::Damage)));
	CHECK(tiny.Push(E(3, 20001, Kind::Death)));
	CHECK(!tiny.Freeze()->windowTruncated);
	CHECK(!tiny.Freeze()->Complete());
	CHECK(r->timeline.size() == 3); // report owns its data independently
	std::cout << "telemetry tests passed\n";
}
