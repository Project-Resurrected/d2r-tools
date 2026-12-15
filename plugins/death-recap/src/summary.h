#pragma once
#include "telemetry.h"
#include <map>
#include <tuple>

namespace recap {

// Measured subtotal, not a complete total unless coverage says so.
struct Measure {
	int64_t total = 0;
	uint64_t known = 0, unknown = 0;
	void Add(const Amount& amount) noexcept {
		if (amount.Confirmed() && amount.value >= 0) {
			total += amount.value;
			++known;
		} else {
			++unknown;
		}
	}
};
using UnitKey = std::optional<std::tuple<uint32_t, uint32_t, uint32_t>>;
inline UnitKey Key(const Field<Unit>& field) noexcept {
	if (!field.Confirmed()) return std::nullopt;
	return std::tuple{field.value.type, field.value.id, field.value.classId};
}
// Attempted damage at the setter, separate from measured life loss.
// No distribution of a mixed hit's overkill across its component types.
constexpr size_t Bleeding = static_cast<size_t>(Element::Count);
struct Impact {
	std::array<Measure, Bleeding + 1> types {};
	int64_t total = 0, excess = 0, flush = 0, missingLife = 0, missingTypes = 0;
};
struct Source {
	Field<Unit> actor;
	Impact impact;
	size_t first = 0;
	Measure life, debit;
	int64_t untyped = 0;
	std::array<Measure, static_cast<size_t>(Element::Count)> elements {};
};
struct Summary {
	Impact impact;
	int64_t regenDecrease = 0;
	uint64_t damageEvents = 0, separateEffects = 0;
	Measure pre, post, actualLifeLost, actualManaLost, overkill;
	int64_t untyped = 0, noAttacker = 0;
	uint64_t hits = 0;
	bool uncertainHits = false;
	std::array<Measure, static_cast<size_t>(Element::Count)> preByElement {}, postByElement {};
	std::map<UnitKey, Source> sources;
	std::map<UnitKey, Measure> lossByOrigin;
	std::map<std::optional<uint32_t>, Measure> lossBySkill;
};

struct Allocation {
	std::array<Amount, static_cast<size_t>(Element::Count)> elements{};
	int32_t untyped = 0;
	bool verifiedDebit = false, verifiedImpact = false;
};
// All six operands must reconcile with the direct debit in raw units.
// Never multiply the poison operand by duration. A mixed lethal cap
// has no observed split. A sub-HP flush is a separate untyped remainder.
inline Allocation Applied(const Event& e) {
	Allocation a;
	if (e.kind != Kind::Damage || !GrossKnown(e.life) || !e.life.lost.value) return a;
	a.untyped = e.life.lost.value;
	const auto& d = e.damage;
	if (!e.debitWitness || !d.post.Confirmed() || d.post.value <= 0) return a;
	const auto due = int64_t(e.life.before.value) - d.post.value;
	if (e.life.after.value != (due < 256 ? 0 : due) || e.life.restored.value) return a;
	a.verifiedDebit = true;
	int64_t sum = 0;
	unsigned positive = 0;
	for (size_t i = 0; i < a.elements.size(); ++i) {
		const auto& channel = d.postByElement[i];
		if (!channel.Confirmed() || channel.value < 0) return a;
		sum += channel.value;
		positive += channel.value > 0;
	}
	if (sum != d.post.value) return a;
	a.verifiedImpact = true;
	if (sum > a.untyped && positive != 1) return a;
	for (size_t i = 0; i < a.elements.size(); ++i) {
		const auto value = std::min(d.postByElement[i].value, e.life.lost.value);
		a.elements[i] = {value, Evidence::Confirmed};
		a.untyped -= value;
	}
	return a;
}
inline void AddImpact(Impact& impact, const Event& e, const Allocation& applied) {
	if (!applied.verifiedImpact)
		for (auto& m : impact.types) ++m.unknown;
	if (!applied.verifiedDebit) {
		if (GrossKnown(e.life)) impact.missingLife += e.life.lost.value;
		return;
	}
	impact.total += e.damage.post.value;
	const int64_t difference = int64_t(e.damage.post.value) - e.life.lost.value;
	if (difference > 0) impact.excess += difference;
	else impact.flush -= difference;
	if (!applied.verifiedImpact) {
		impact.missingTypes += e.damage.post.value;
		return;
	}
	for (size_t i = 0; i < e.damage.postByElement.size(); ++i)
		impact.types[i].Add(e.damage.postByElement[i]);
}
inline bool PartialWindow(const Report& r) {
	return r.replicated || r.windowTruncated || r.sequenceGap || r.feedDropped || r.rejected ||
	       r.boundaryUnconfirmed || r.deathResourcesUnconfirmed;
}
inline Summary Summarize(const Report& report) {
	Summary s;
	for (size_t index = 0; index < report.timeline.size(); ++index) {
		const auto& e = report.timeline[index];
		// A calculation can be blocked, capped or superseded. It is not a debit.
		if (e.kind == Kind::Effects) { ++s.separateEffects; continue; }
		if (report.replicated) continue;
		if (e.kind == Kind::Regen && e.life.before.Confirmed() && e.life.after.Confirmed() &&
		    !GrossKnown(e.life) && e.life.before.value > e.life.after.value)
			s.regenDecrease += int64_t(e.life.before.value) - e.life.after.value;
		if (e.kind == Kind::Regen && e.tick.measured && GrossKnown(e.life)) {
			for (size_t j = 0; j < e.tick.count; ++j) {
				const auto& loss = e.tick.losses[j];
				if (!loss.state) {
					const Amount value{loss.raw, Evidence::Confirmed};
					s.actualLifeLost.Add(value);
					s.noAttacker += loss.raw;
					s.untyped += loss.raw;
					s.impact.total += loss.raw;
					s.impact.missingTypes += loss.raw;
					auto& missing = s.sources[std::nullopt];
					if (!missing.life.total) missing.first = index;
					missing.life.Add(value);
					missing.impact.total += loss.raw;
					missing.impact.missingTypes += loss.raw;
					continue;
				}
				const auto type = loss.state == 62 ? Bleeding : size_t(loss.state == 2 ? Element::Poison : Element::Fire);
				const Amount amount{loss.raw, Evidence::Confirmed};
				auto& source = s.sources[Key(loss.source)];
				if (!source.life.total) { source.first = index; source.actor = loss.source; }
				if (!loss.source.Confirmed()) s.noAttacker += loss.raw;
				source.life.Add(amount);
				s.actualLifeLost.Add(amount);
				for (auto* impact : {&s.impact, &source.impact}) {
					impact->total += loss.raw;
					impact->types[type].Add(amount);
				}
			}
			continue;
		}
		if (e.kind != Kind::Damage) continue;
		if (e.firstHitLoss && GrossKnown(e.life) && e.life.lost.value > 0) ++s.hits;
		else if (!GrossKnown(e.life) || (e.life.lost.value > 0 && !e.debitWitness)) s.uncertainHits = true;
		if (GrossKnown(e.life) && !e.life.lost.value && GrossKnown(e.mana) && !e.mana.lost.value) continue;
		const auto key = Key(e.attacker);
		auto [it, inserted] = s.sources.try_emplace(key);
		auto& source = it->second;
		if (inserted || (!source.life.total && GrossKnown(e.life) && e.life.lost.value > 0)) { source.first = index; source.actor = e.attacker; }
		if (!GrossKnown(e.life) || e.life.lost.value > 0) {
			const auto applied = Applied(e);
			AddImpact(s.impact, e, applied);
			AddImpact(source.impact, e, applied);
			s.untyped += applied.untyped;
			source.untyped += applied.untyped;
			if (!key && GrossKnown(e.life)) s.noAttacker += e.life.lost.value;
			for (size_t i = 0; i < applied.elements.size(); ++i) {
				s.preByElement[i].Add(e.damage.preByElement[i]);
				s.postByElement[i].Add(applied.elements[i]);
				source.elements[i].Add(applied.elements[i]);
			}
		}
		++s.damageEvents;
		const Amount life = GrossKnown(e.life) ? e.life.lost : Amount{};
		const Amount mana = GrossKnown(e.mana) ? e.mana.lost : Amount{};
		s.pre.Add(e.damage.pre);
		s.post.Add(e.damage.post);
		s.overkill.Add(e.damage.overkill);
		if (!life.Confirmed() || life.value > 0) s.actualLifeLost.Add(life);
		s.actualManaLost.Add(mana);
		source.life.Add(life);
		source.debit.Add(e.damage.post);
		s.lossByOrigin[Key(e.origin)].Add(life);
		const auto skill = e.skill.Confirmed() ? std::optional<uint32_t>(e.skill.value) : std::nullopt;
		s.lossBySkill[skill].Add(life);
	}
	return s;
}

}  // namespace recap
