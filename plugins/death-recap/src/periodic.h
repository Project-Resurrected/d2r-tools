#pragma once
#include "telemetry.h"
#include <limits>

namespace recap {
struct RateList {
	uintptr_t key = 0;
	uint32_t state = 0, type = 0, id = 0, start = 0, expiry = 0;
	int32_t amount = 0;
	bool operator==(const RateList&) const = default;
};
struct RateSnapshot {
	std::array<RateList, 8> lists{};
	size_t count = 0;
	uint32_t bank = 0, frame = 0;
	int64_t gain = 0, unclassified = 0;
	bool valid = false, poisonOverflow = false, burnOverflow = false;
};
struct RateOwner { RateList list; Field<Unit> source; Binding binding = Binding::Missing; int32_t offered = 0; };
using RateOwners = std::array<RateOwner, 8>;
inline void BindRate(RateOwners& applied, const RateSnapshot& before, const RateSnapshot& after,
                     uint32_t state, Field<Unit> source, int32_t offered = 0, bool nested = false) noexcept {
	// Keep other states keyed by exact list identity. Revalidate at the
	// next tick even when no after-snapshot was available.
	if (!after.valid) {
		for (auto& old : applied)
			if (old.list.state == state || nested) old = {};
		return;
	}
	RateOwners updated{};
	size_t changed = 0, at = 0;
	const bool reliable = before.valid && before.frame == after.frame && !nested &&
	                      (state == 2 ? !before.poisonOverflow && !after.poisonOverflow :
	                                    !before.burnOverflow && !after.burnOverflow);
	for (size_t i = 0; i < after.count; ++i) {
		const auto& list = after.lists[i];
		auto& item = updated[i];
		item.list = list;
		bool existed = false;
		if (before.valid)
			for (size_t j = 0; j < before.count; ++j) existed |= before.lists[j] == list;
		if (existed || list.state != state)
			for (const auto& old : applied) if (old.list == list) item = old;
		if (list.state != state) continue;
		if (!reliable) {
			if (!existed || list.start >= before.frame || nested)
				item = {list, {}, nested ? Binding::Nested : Binding::LostSnapshot, offered};
		} else if (!existed) {
			++changed;
			at = i;
		} else if (list.start == after.frame) {
			// Unchanged bytes cannot distinguish two writers in one frame.
			const auto prior = item.source;
			if (!source.Confirmed() || !prior.Confirmed() || source.value.type != prior.value.type ||
			    source.value.id != prior.value.id) item = {list, {}, Binding::SameFrame, offered};
		}
	}
	if (changed == 1 && after.lists[at].start == after.frame)
		updated[at] = {after.lists[at], source, Binding::Matched, offered};
	applied = updated;
}

// Rate and components were read before the engine capped life or removed
// a potion. Only a complete, reconciled calculation proves gross changes.
inline bool MeasureTick(Event& e, Tick tick) noexcept {
	if (e.kind != Kind::Regen || !e.life.before.Confirmed() || !e.life.after.Confirmed() ||
	    !e.maxLife.Confirmed() || e.maxLife.value < 256 || !tick.count ||
	    tick.count > tick.losses.size() || tick.gain < 0) return false;
	int64_t loss = 0;
	for (size_t i = 0; i < tick.count; ++i) {
		const auto& part = tick.losses[i];
		if ((part.state != 2 && part.state != 115 && part.state != 62 && part.binding != Binding::Untracked) || part.raw <= 0) return false;
		loss += part.raw;
	}
	if (loss > INT32_MAX || tick.gain - loss != tick.rate) return false;
	const int64_t due = int64_t(e.life.before.value) + tick.rate;
	if (e.life.after.value != std::clamp<int64_t>(due, 256, e.maxLife.value)) return false;
	// There is no ordering across signs or sources at the one-HP floor
	// or at maximum life. A sole damaging list has an exact capped loss.
	if (due < 256 || due > e.maxLife.value) {
		if (tick.count != 1 || tick.gain || e.life.before.value <= e.life.after.value) {
			tick.clipped = true;
			e.tick = tick; // export pre-clamp evidence only, never sum as applied
			return false;
		}
		loss = int64_t(e.life.before.value) - e.life.after.value;
		tick.losses[0].raw = int32_t(loss);
	}
	tick.measured = true;
	e.tick = tick;
	e.life.lost = {int32_t(loss), Evidence::Confirmed};
	e.life.restored = {tick.gain, Evidence::Confirmed};
	return true;
}
} // namespace recap
