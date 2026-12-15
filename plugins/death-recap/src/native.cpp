// Contracts and ownership: docs/reverse-engineering/death-recap-static.md.
#include "native.h"
#include "periodic.h"
#include <type_traits>
#include "scan.h"
#include "signatures.h"
#include "log.h"
#include <D2RLPlugin/mutations.h>

namespace recap::native {
namespace {
const D2RL::PluginContext* context;
const D2RL::MutationService* mutations;
Feed<2048> feed;
std::atomic<uint64_t> identity {UINT32_MAX}, dropped {0};
std::atomic<DWORD> producer {0};
std::atomic<uint64_t> boundIdentity {UINT32_MAX};
std::atomic<bool> stopped {false};
uint32_t parts = 0;
bool unsafeInstall = false;
using StatFn = int32_t (*)(void*, int32_t, int32_t) noexcept;
using WriteFn = uint64_t (*)(void*, int32_t, int32_t, int32_t) noexcept;
using HitFn = uint64_t (*)(void*, void*, void*, int32_t, void*) noexcept;
using EffectsFn = uint64_t (*)(void*, void*, void*, void*) noexcept;
using HealFn = int32_t (*)(void*, int32_t) noexcept;
using ModeFn = uint64_t (*)(void*, void*, void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) noexcept;
using SlotFn = uint32_t (*)() noexcept;
using PlayerFn = void* (*)(uint32_t) noexcept;
StatFn stat;
D2RL::Reimplementations::GetLevelIdFromUnitFn levelFromUnit;
using HasStateFn = int32_t (*)(void*, int32_t) noexcept;
HasStateFn hasState, stateBit;
std::array<std::atomic<uint32_t>, 4> stateCounts {};
WriteFn lifeWrite, manaWrite, regenLifeWrite, regenManaWrite;
HitFn hitOriginal;
EffectsFn effectsOriginal;
HealFn healOriginal;
ModeFn modeOriginal;
SlotFn slot;
PlayerFn player;
uint64_t token = 0, sequence = 0, mutationsSeen = 0;
bool dead = false, deathPending = false;
Event pendingDeath;
DeathLatch latch;
struct Transaction { void* block = nullptr; void* victim = nullptr; Event metadata; bool counted = false; };
thread_local std::array<Transaction, 8> transactions;
thread_local unsigned depth = 0;

template<class T> T Read(const void* p, size_t offset) noexcept {
	T value; std::memcpy(&value, static_cast<const uint8_t*>(p) + offset, sizeof(value)); return value;
}
bool Local(void* u) noexcept {
	return u && !stopped.load(std::memory_order_relaxed) && boundIdentity.load(std::memory_order_acquire) == identity.load(std::memory_order_acquire) && GetCurrentThreadId() == producer.load(std::memory_order_acquire) &&
		Read<uint32_t>(u, 0) == 0 && Read<uint32_t>(u, 8) == static_cast<uint32_t>(identity.load(std::memory_order_acquire));
}
Endpoints Get(void* u) noexcept { return {stat(u, 6, 0), stat(u, 8, 0), stat(u, 7, 0), stat(u, 9, 0)}; }
void Emit(Event e) noexcept {
	if (dead && e.kind != Kind::Death) return;
	e.session = token; e.sequence = ++sequence; e.ms = GetTickCount64();
	if (!feed.Push(e)) {
		++dropped;
		if (e.kind == Kind::Death) { pendingDeath = e; deathPending = true; }
	}
}
void SourceContext(Event& event, void* game, void* attacker) noexcept {
	if (game) { const uint32_t bank = Read<uint8_t>(game, 0x106); if (bank >= 1 && bank <= 3) event.dataBank = {bank, Evidence::Confirmed}; }
	if (attacker) event.attacker = {{Read<uint32_t>(attacker, 0), Read<uint32_t>(attacker, 8), Read<uint32_t>(attacker, 4)}, Evidence::Confirmed};
}
// Combat callbacks in newer SDKs describe an offer before replacement.
// These narrow call sites observe the list both before and after the game
// decides. Read on the producer thread, never dereference a retained list.
using PoisonFn = uint64_t (*)(void*, void*, int, int, int, int, int) noexcept;
using BurnFn = uint64_t (*)(void*, void*, int, int) noexcept;
PoisonFn poison;
BurnFn burn;
StatFn regenRate;
struct RateContext {
	RateOwners applied{};
	std::array<Field<Unit>, 256> seen{};
	uint64_t applications = 0;
	size_t next = 0;
	Tick pending{};
	void* target = nullptr;
	uint32_t bank = 0;
};
thread_local RateContext rates;

RateSnapshot ReadRates(void* u) noexcept {
	RateSnapshot out;
	__try {
		auto* game = Read<void*>(u, 0xd8);
		auto* root = Read<void*>(u, 0x88);
		if (!game || !root || Read<int32_t>(root, 0x1c) >= 0) return {};
		out.frame = Read<uint32_t>(game, 0x170);
		out.bank = Read<uint8_t>(game, 0x106);
		if (out.bank < 1 || out.bank > 3) return {};
		for (const int chain : {0, 0x90, 0x98}) {
			auto* l = chain ? Read<void*>(root, chain) : root;
			unsigned guard = 0;
			for (; l; l = chain ? Read<void*>(l, 0x68) : nullptr) {
				if (++guard > 512) return {};
				const auto count = Read<uint64_t>(l, 0x38);
				const auto* values = Read<void*>(l, 0x30);
				if (count > 4096 || (count && !values)) return {};
				const uint32_t state = chain ? Read<uint32_t>(l, 0x20) : 0;
				int32_t rate = 0;
				uint32_t start = 0;
				for (size_t i = 0; i < count; ++i) {
					const auto offset = i * 16;
					const auto id = Read<int32_t>(values, offset + 4);
					if ((id != 74 && id != 84) || Read<int32_t>(values, offset)) continue;
					if (id == 74) rate = Read<int32_t>(values, offset + 8);
					else start = Read<uint32_t>(values, offset + 8);
				}
				if (rate >= 0) { out.gain += rate; continue; }
				if (rate == INT32_MIN) return {};
				if (out.count == out.lists.size() || (state != 2 && state != 62 && state != 115)) {
					out.poisonOverflow |= state == 2;
					out.burnOverflow |= state == 115;
					out.unclassified -= rate;
					continue;
				}
				const float expiry = Read<float>(l, 0x24);
				if (!(expiry >= 0 && expiry < 4294967296.)) return {};
				out.lists[out.count++] = {reinterpret_cast<uintptr_t>(l), state, Read<uint32_t>(l, 8),
				    Read<uint32_t>(l, 12), start, uint32_t(expiry), -rate};
			}
		}
		out.valid = out.gain <= INT32_MAX && out.unclassified <= INT32_MAX;
	} __except (EXCEPTION_EXECUTE_HANDLER) { return {}; }
	return out;
}
void Remember(const Field<Unit>& unit) noexcept {
	if (!unit.Confirmed()) return;
	for (auto& item : rates.seen)
		if (item.Confirmed() && item.value.type == unit.value.type && item.value.id == unit.value.id) {
			item = unit;
			return;
		}
	rates.seen[rates.next++ % rates.seen.size()] = unit;
}
template<class Fn, class... Args> uint64_t ApplyRate(uint32_t state, Fn original, void* source, void* u, int offered, Args... args) noexcept {
	RateSnapshot before;
	Event event;
	uint64_t stamp = 0;
	__try {
		if (Local(u) && !dead) {
			stamp = ++rates.applications;
			before = ReadRates(u);
			if (before.valid) SourceContext(event, nullptr, source);
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) { before.valid = false; }
	const auto result = original(source, u, offered, args...);
	if (stamp) BindRate(rates.applied, before, ReadRates(u), state, event.attacker, offered, stamp != rates.applications);
	return result;
}
uint64_t OnPoison(void* source, void* u, int rate, int duration, int a, int b, int c) noexcept {
	return ApplyRate(2, poison, source, u, rate, duration, a, b, c);
}
uint64_t OnBurn(void* source, void* u, int rate, int duration) noexcept {
	return ApplyRate(115, burn, source, u, rate, duration);
}
Tick Components(const RateSnapshot& active, int32_t rate) noexcept {
	Tick tick;
	if (!active.valid) return tick;
	tick.frame = active.frame;
	tick.rate = rate;
	tick.gain = int32_t(active.gain);
	for (size_t i = 0; i < active.count; ++i) {
		const auto& list = active.lists[i];
		auto& part = tick.losses[tick.count++];
		part = {list.state, list.amount, {}, list.start, list.expiry};
		if (list.state == 62) {
			part.binding = Binding::Wound;
			// Wound lists are keyed by attacker. Only recover class from a
			// confirmed observation of this instance in the current life.
			for (const auto& item : rates.seen)
				if (item.Confirmed() && item.value.type == list.type && item.value.id == list.id) part.source = item;
		} else {
			for (const auto& owner : rates.applied)
				if (owner.list == list) {
					part.source = owner.source;
					part.binding = owner.binding;
					part.offered = owner.offered;
				}
		}
	}
	if (active.unclassified)
		tick.losses[tick.count++] = {0, int32_t(active.unclassified), {}, 0, 0, Binding::Untracked};
	return tick;
}
int32_t ReadTickRate(void* u, int32_t id, int32_t layer) noexcept {
	const auto rate = regenRate(u, id, layer);
	__try {
		if (id != 74 || layer || !Local(u) || dead) return rate;
		const auto active = ReadRates(u);
		rates.pending = Components(active, rate);
		rates.target = active.valid && rate ? u : nullptr;
		rates.bank = active.bank;
		if (!rate && rates.pending.count) {
			// Exact cancellation skips the setter. Record only if the signed
			// contributions reconcile and the observed life is unchanged.
			const auto p = Get(u);
			Event e = Sample(p);
			e.kind = Kind::Regen;
			e.dataBank = {active.bank, Evidence::Confirmed};
			e.life = Transition(p.life, p.life, false);
			if (MeasureTick(e, rates.pending)) Emit(e);
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) { rates.target = nullptr; }
	return rate;
}
bool Begin(void* u) noexcept {
	const uint64_t now = boundIdentity.load(std::memory_order_acquire);
	if (now != identity.load(std::memory_order_acquire)) return false;
	if (now != token) { rates = {}; dropped = 0; token = now; sequence = mutationsSeen = 0; dead = deathPending = false; latch.Reset(); }
	if (!dead) Emit(Sample(Get(u)));
	return !dead;
}
Transaction* Current(void* u) noexcept {
	if (depth == 0 || depth > transactions.size()) return nullptr;
	auto& t = transactions[depth - 1];
	return t.victim == u ? &t : nullptr;
}
bool Before(void* u, Endpoints& out) noexcept {
	__try { if (!Local(u) || !Begin(u)) return false; out = Get(u); return true; }
	__except (EXCEPTION_EXECUTE_HANDLER) { stopped = true; return false; }
}
void After(void* u, Endpoints before, bool isolated, Kind kind, uint64_t nested, int32_t resource, Amount attempted = {}, const Event* commit = nullptr, void* block = nullptr) noexcept {
	__try {
		const auto after = Get(u);
		Event e;
		auto* transaction = Current(u);
		if (commit || transaction) {
			e = commit ? *commit : transaction->metadata;
			if (kind == Kind::Damage && resource == 6 && e.debitWitness) {
				e.damage.post = attempted;
				if (attempted.Confirmed() && attempted.value >= 0 && before.life >= 0)
					e.damage.overkill = Confirm(static_cast<int32_t>(std::max<int64_t>(0, int64_t(attempted.value) - before.life)));
			}
		}
		if (resource != 6 || kind != Kind::Damage) e.damage = {};
		e.kind = kind;
		if (kind == Kind::Damage) e.cause = Evidence::Confirmed;
		// Nested writes are already in the feed. Only retain a sample for the
		// enclosing writer; otherwise it would record those same losses twice.
		if (nested != mutationsSeen) { Emit(Sample(after)); return; }
		e.life = Transition(before.life, after.life, isolated && resource == 6);
		e.mana = Transition(before.mana, after.mana, isolated && resource == 8);
		e.maxLife = Confirm(after.maxLife); e.maxMana = Confirm(after.maxMana);
		if (kind == Kind::Regen && resource == 6 && rates.target == u) {
			rates.target = nullptr;
			auto* game = Read<void*>(u, 0xd8);
			if (game && rates.pending.frame == Read<uint32_t>(game, 0x170)) {
				e.dataBank = {rates.bank, Evidence::Confirmed};
				// Positive-only regeneration can be clipped by maximum HP.
				// Keep the actual gain, even if the potion list was removed.
				if (!rates.pending.count && rates.pending.rate > 0 &&
				    rates.pending.gain == rates.pending.rate && after.life >= before.life &&
				    after.life == std::min<int64_t>(int64_t(before.life) + rates.pending.rate, after.maxLife))
					e.life = Transition(before.life, after.life, true);
				else MeasureTick(e, rates.pending);
			}
		}
		if (resource != 6 && before.life == after.life) e.life = Transition(before.life, after.life, true);
		if (resource != 8 && before.mana == after.mana) e.mana = Transition(before.mana, after.mana, true);
		// The engine updates lastblockframe only when the block animation
		// is allowed. Keep evidence of a block, never infer a count from it.
		if (kind == Kind::Damage || (kind == Kind::Regen && resource == 8)) {
			const int frame = stat(u, 95, 0);
			if (frame > 0 && e.defense.statCount < e.defense.stats.size())
				e.defense.stats[e.defense.statCount++] = {95, 0, Confirm(frame)};
		}
		// One hit can perform multiple resource writes. Count only the first
		// measured life loss inside this exact victim's hit transaction.
		if (kind == Kind::Damage && e.life.lost.Confirmed() && e.life.lost.value > 0) {
			// HitEvents has exactly one direct life setter. Its mana write,
			// Effects calls and other resource transitions never count again.
			if (transaction && (!commit || transaction->block == block)) {
				e.firstHitLoss = !transaction->counted;
				transaction->counted = true;
			} else if (commit) {
				// Unwrapped caller (including a projectile): the guarded
				// call site itself is the unique direct write per invocation.
				e.firstHitLoss = true;
			}
		}
		++mutationsSeen; Emit(e);
		if (deathPending && !dead) { pendingDeath.life.after = Confirm(after.life); pendingDeath.mana.after = Confirm(after.mana); }
	} __except (EXCEPTION_EXECUTE_HANDLER) { stopped = true; }
}
template<WriteFn* Original, bool Isolated, int32_t Resource> uint64_t Write(void* u, int32_t id, int32_t value, int32_t layer) noexcept {
	Endpoints before;
	const bool observe = Before(u, before);
	const uint64_t nested = observe ? mutationsSeen : 0;
	const uint64_t result = (*Original)(u, id, value, layer);
	if (observe) After(u, before, Isolated, Isolated ? Kind::Damage : Kind::Regen, nested, Resource);
	return result;
}
int32_t HealHook(void* u, int32_t offered) noexcept {
	Endpoints before;
	const bool observe = Before(u, before);
	const auto nested = observe ? mutationsSeen : 0;
	const int32_t result = healOriginal(u, offered);
	if (observe) After(u, before, true, Kind::Healing, nested, 6);
	return result;
}
void Elements(Event& e, void* block, bool pre) noexcept {
	constexpr size_t offsets[] {0x18, 0x20, 0x2c, 0x34, 0, 0x30};
	auto& amounts = pre ? e.damage.preByElement : e.damage.postByElement;
	for (size_t i = 0; i < amounts.size(); ++i) if (offsets[i]) amounts[i] = Confirm(Read<int32_t>(block, offsets[i]));
}
// The SDK has no applied-damage event. Read this invocation's block at
// the existing setter call, after events and absorption, before mutation.
// Melee can calculate Effects earlier. Never associate by time or unit id.
extern "C" uint64_t RecapDebit(void*, int32_t, int32_t, int32_t) noexcept;
extern "C" uint64_t RecapLifeWrite(void* u, int32_t id, int32_t value, int32_t layer,
                                  void* game, void* attacker, void* block, int32_t attempted) noexcept {
	Endpoints before;
	if (id != 6 || layer != 0 || !Before(u, before)) return lifeWrite(u, id, value, layer);
	const auto nested = mutationsSeen;
	Event commit;
	__try {
		const int64_t remaining = int64_t(before.life) - attempted;
		if (block && attempted > 0 && value == (remaining < 256 ? 0 : remaining) && Read<int32_t>(block, 0x134) == attempted) {
			SourceContext(commit, game, attacker);
			Remember(commit.attacker);
			Elements(commit, block, false);
			// DamageEffects includes one +0x38 operand in its sum. Later
			// regeneration ticks are separate and are never derived from it.
			commit.damage.postByElement[size_t(Element::Poison)] = Confirm(Read<int32_t>(block, 0x38));
			commit.damage.absorbOffer = Confirm(Read<int32_t>(block, 0x130));
			commit.debitWitness = true;
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) { commit = {}; }
	const auto result = lifeWrite(u, id, value, layer);
	After(u, before, true, Kind::Damage, nested, 6, commit.debitWitness ? Confirm(attempted) : Amount{}, &commit, block);
	return result;
}
void Enter(void* game, void* attacker, void* victim, void* block) noexcept {
	__try {
		if (depth <= transactions.size()) {
			auto& t = transactions[depth - 1]; t = {}; t.block = block; t.victim = victim;
			SourceContext(t.metadata, game, attacker);
			if (Local(victim) && !dead) Remember(t.metadata.attacker);
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) { stopped = true; }
}
void PublishDeath() noexcept {
	if (GetCurrentThreadId() != producer.load(std::memory_order_acquire) || depth != 0 || !deathPending) return;
	if (!dead) {
		pendingDeath.session = token; pendingDeath.sequence = ++sequence; pendingDeath.ms = GetTickCount64(); dead = true;
	}
	if (feed.Push(pendingDeath)) deathPending = false;
}
uint64_t HitHook(void* game, void* attacker, void* victim, int32_t area, void* block) noexcept {
	// Context is bounded and thread-local, including non-local hits nested in a
	// local transaction. Overflow deliberately makes attribution unavailable.
	++depth; Enter(game, attacker, victim, block);
	const auto result = hitOriginal(game, attacker, victim, area, block);
	--depth; PublishDeath();
	return result;
}
uint64_t EffectsHook(void* game, void* attacker, void* victim, void* block) noexcept {
	Event stages;
	bool separate = false;
	__try {
		if (block && Local(victim)) {
			// Some companions own the entire hit or its caller. A calculation
			// is still observable, but cannot be joined to a later debit.
			separate = !(parts & 32) && !Current(victim) && Begin(victim);
			if (separate) SourceContext(stages, game, attacker);
			Elements(stages, block, true);
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) { stopped = true; }
	const auto result = effectsOriginal(game, attacker, victim, block);
	__try {
		if (auto* t = Current(victim); t && t->block == block) {
			Elements(stages, block, false);
			t->metadata.damage = stages.damage;
		} else if (separate && Local(victim) && !dead) {
			Elements(stages, block, false);
			Event e = Sample(Get(victim));
			e.kind = Kind::Effects;
			e.damage = stages.damage;
			e.attacker = stages.attacker;
			e.dataBank = stages.dataBank;
			Emit(e);
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) { stopped = true; }
	return result;
}
void Snapshot(void* game, void* u, Event& e) noexcept {
	const auto p = Get(u); e = Sample(p); e.kind = Kind::Death; e.cause = Evidence::Confirmed;
	const int level = stat(u, 12, 0);
	if (level > 0) e.characterLevel = {static_cast<uint32_t>(level), Evidence::Confirmed};
	if (levelFromUnit) {
		const int area = levelFromUnit(u);
		if (area > 0) e.areaId = {static_cast<uint32_t>(area), Evidence::Confirmed};
	}
	constexpr uint32_t ids[]{36, 37, 39, 40, 41, 42, 43, 44, 45, 34, 35, 142, 143, 144, 145, 148};
	for (uint32_t id : ids) e.defense.stats[e.defense.statCount++] = {id, 0, Confirm(stat(u, static_cast<int32_t>(id), 0))};
	if (game) {
		const uint32_t bank = Read<uint8_t>(game, 0x106);
		if (bank >= 1 && bank <= 3) {
			e.dataBank = {bank, Evidence::Confirmed};
			const auto count = stateCounts[bank].load();
			// Some hosts expose MonStats but no States row count. In that
			// case read only the shared, fixed states in the first four
			// bitmap words. Do not treat this subset as a complete dump.
			const auto active = hasState && count ? hasState : stateBit;
			if (active) {
				e.defense.stateEvidence = Evidence::Confirmed;
				const auto limit = count ? count : 116u;
				e.defense.statesTruncated = !count;
				for (uint32_t i = 0; i < limit; ++i) if (active(u, static_cast<int32_t>(i))) {
					if (e.defense.stateCount < e.defense.states.size()) e.defense.states[e.defense.stateCount++] = i;
					else e.defense.statesTruncated = true;
				}
			}
		}
	}
}
uint64_t ModeHook(void* game, void* u, void* skill, uint32_t mode, uint32_t type, uint32_t id, uint32_t a, uint32_t b) noexcept {
	Event death; uint32_t before = 0; bool observe = false;
	__try { if (mode == 0 && Local(u) && Begin(u)) { before = Read<uint32_t>(u, 0xc); Snapshot(game, u, death); observe = true; } }
	__except (EXCEPTION_EXECUTE_HANDLER) { stopped = true; }
	const auto result = modeOriginal(game, u, skill, mode, type, id, a, b);
	__try {
		if (observe && latch.ConfirmTransition(before, Read<uint32_t>(u, 0xc))) {
			const auto p = Get(u); death.life.after = Confirm(p.life); death.mana.after = Confirm(p.mana);
			pendingDeath = death; deathPending = true; PublishDeath();
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) { stopped = true; }
	return result;
}

bool Hook(const Signature& s, void* replacement, void** original) noexcept {
	const auto* address = Find(context->exeBase, s.bytes);
	if (!address) { plog::Warn("%s off: signature missing, ambiguous or owned", s.name); return false; }
	D2RL::Mutations::TransactionHandle tx = 0; D2RL::Mutations::OperationHandle op = 0;
	if (mutations->beginTransaction(context, &tx) != D2RL::Mutations::Result::Success) return false;
	D2RL::Mutations::InlineHookRequest request {};
	request.structSize = sizeof(request); request.rva = reinterpret_cast<uintptr_t>(address) - context->exeBase;
	request.expected = address; request.expectedSize = static_cast<uint32_t>(s.entrySize); request.target = replacement;
	D2RL::Mutations::CommitResult result {}; result.structSize = sizeof(result);
	const bool staged = mutations->stageInlineHook(context, tx, &request, &op) == D2RL::Mutations::Result::Success;
	bool ok = false;
	if (staged) {
		ok = mutations->commit(context, tx, &result) == D2RL::Mutations::Result::Success && result.result == D2RL::Mutations::Result::Success;
		if (!ok && !D2RL::Mutations::HasFlag(result.flags, D2RL::Mutations::CommitFlags::OriginalStateRestored)) unsafeInstall = true;
	}
	if (ok) {
		ok = mutations->getInlineHookOriginal(context, tx, op, original) == D2RL::Mutations::Result::Success && *original;
		if (!ok) unsafeInstall = true;  // reject plugin load so the SDK restores all committed mutations
	}
	else (void)mutations->cancelTransaction(context, tx);
	plog::Info("%s %s", s.name, ok ? "on" : "off: mutation refused"); return ok;
}
uint8_t* relays = nullptr;
const std::array<void*, 10> destinations{
	reinterpret_cast<void*>(Write<&lifeWrite, true, 6>), reinterpret_cast<void*>(Write<&manaWrite, true, 8>),
	reinterpret_cast<void*>(Write<&regenLifeWrite, false, 6>), reinterpret_cast<void*>(Write<&regenManaWrite, false, 8>),
	reinterpret_cast<void*>(ModeHook), reinterpret_cast<void*>(HitHook), reinterpret_cast<void*>(RecapDebit),
	reinterpret_cast<void*>(ReadTickRate), reinterpret_cast<void*>(OnPoison), reinterpret_cast<void*>(OnBurn)
};
// Prepare the entire page before publishing any call. No writable executable
// interval and no need to reopen a live relay to add another caller.
bool SealRelays(uint8_t* page) noexcept {
	for (size_t i = 0; i < destinations.size(); ++i) {
		auto* relay = page + i * 16;
		relay[0] = 0xff; relay[1] = 0x25;
		std::memset(relay + 2, 0, 4);
		std::memcpy(relay + 6, &destinations[i], sizeof(void*));
	}
	DWORD old = 0;
	return VirtualProtect(page, 4096, PAGE_EXECUTE_READ, &old) && FlushInstructionCache(GetCurrentProcess(), page, 4096);
}
template<class Fn> bool Call(const Signature& s, void* replacement, Fn& original, const uint8_t* expectedTarget) noexcept {
	const auto* start = Find(context->exeBase, s.bytes);
	const auto* call = start ? start + s.callOffset : nullptr;
	const auto* target = Target(call);
	if (!target || !Executable(context->exeBase, target) || target != expectedTarget || (std::is_same_v<Fn, WriteFn> && (target[0] != 0xff || target[1] != 0x25)) || !relays) {
		plog::Warn("%s off: %s", s.name, !start ? "missing or ambiguous caller" : target != expectedTarget ? "different call target" : "target or relay guard failed");
		return false;
	}
	const auto destination = std::find(destinations.begin(), destinations.end(), replacement);
	if (destination == destinations.end()) return false;
	const auto* relay = relays + (destination - destinations.begin()) * 16;
	const int64_t distance = reinterpret_cast<intptr_t>(relay) - reinterpret_cast<intptr_t>(call + 5);
	if (distance < INT32_MIN || distance > INT32_MAX) return false;
	uint8_t bytes[5] {0xe8}; const int32_t rel = static_cast<int32_t>(distance); std::memcpy(bytes + 1, &rel, 4);
	D2RL::Mutations::TransactionHandle tx = 0; D2RL::Mutations::OperationHandle op = 0;
	if (mutations->beginTransaction(context, &tx) != D2RL::Mutations::Result::Success) return false;
	D2RL::Mutations::BytePatchRequest request {};
	request.structSize = sizeof(request); request.rva = reinterpret_cast<uintptr_t>(call) - context->exeBase;
	request.expected = call; request.expectedSize = 5; request.bytes = bytes; request.size = 5;
	D2RL::Mutations::CommitResult result {}; result.structSize = sizeof(result);
	original = reinterpret_cast<Fn>(target);
	const bool staged = mutations->stageBytePatch(context, tx, &request, &op) == D2RL::Mutations::Result::Success;
	bool ok = false;
	if (staged) {
		ok = mutations->commit(context, tx, &result) == D2RL::Mutations::Result::Success && result.result == D2RL::Mutations::Result::Success;
		if (!ok && !D2RL::Mutations::HasFlag(result.flags, D2RL::Mutations::CommitFlags::OriginalStateRestored)) unsafeInstall = true;
	}
	if (!ok) (void)mutations->cancelTransaction(context, tx);
	plog::Info("%s %s", s.name, ok ? "on" : "off: ownership/expected bytes refused"); return ok;
}
}

// Verify the indirect destination but never modify a loader thunk or its slot.
const uint8_t* LoaderTarget(uintptr_t base, const Signature& sig, const char* name) noexcept {
	__try {
		const auto core = GetModuleHandleW(L"D2RCore.dll");
		const auto* start = Find(base, sig.bytes);
		const auto* thunk = start ? Target(start + sig.callOffset) : nullptr;
		if (!core || !thunk || !Executable(base, thunk) || thunk[0] != 0xff || thunk[1] != 0x25) return nullptr;
		const auto fn = GetProcAddress(core, name);
		return fn && Read<FARPROC>(thunk + 6 + Read<int32_t>(thunk, 2), 0) == fn ? thunk : nullptr;
	} __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
bool Install(const D2RL::PluginContext* ctx) noexcept {
	if (const auto core = GetModuleHandleW(L"D2RCore.dll"))
		levelFromUnit = reinterpret_cast<D2RL::Reimplementations::GetLevelIdFromUnitFn>(
			GetProcAddress(core, MAKEINTRESOURCEA(D2RL::Reimplementations::GetLevelIdFromUnitInfo.ordinal)));
	context = ctx;
	// Reuse proven client getters by signature; no fixed image-version gate.
	if (const auto* p = Find(ctx->exeBase, ClientSig)) {
		slot = reinterpret_cast<SlotFn>(Target(p + 0x1b)); player = reinterpret_cast<PlayerFn>(Target(p + 0x22));
		if (!Executable(ctx->exeBase, reinterpret_cast<const uint8_t*>(slot)) || !Executable(ctx->exeBase, reinterpret_cast<const uint8_t*>(player))) slot = nullptr;
	}
	stat = reinterpret_cast<StatFn>(Find(ctx->exeBase, GetterSig));
	hasState = reinterpret_cast<HasStateFn>(Find(ctx->exeBase, HasStateSig));
	stateBit = reinterpret_cast<HasStateFn>(Find(ctx->exeBase, StateBitSig));
	plog::Info("active state readers: checked %s, bitmap %s", hasState ? "on" : "off", stateBit ? "on" : "off");
	if (!stat || !Executable(ctx->exeBase, reinterpret_cast<const uint8_t*>(stat))) { plog::Warn("capture off: stat getter unavailable"); return true; }
	if (ctx->QueryService(&mutations) != D2RL::ServiceQueryResult::Success ||
		!D2RL::HasMutationServiceField(mutations, D2RL::MutationServiceRequiredSize)) { plog::Warn("capture off: mutation service unavailable"); return true; }
	// One page of call relays lives until process exit: SDK restores mutations
	// after Unload returns, so freeing executable relays inside Unload is unsafe.
	for (uintptr_t delta = 0x10000; delta < 0x70000000 && !relays; delta += 0x10000)
		relays = static_cast<uint8_t*>(VirtualAlloc(reinterpret_cast<void*>((ctx->exeBase + delta) & ~uintptr_t(0xffff)), 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
	if (relays && !SealRelays(relays)) {
		VirtualFree(relays, 0, MEM_RELEASE);
		relays = nullptr;
		plog::Warn("call observations off: relay protection failed");
	}
	const auto* setTarget = Find(ctx->exeBase, SetterSig);
	const auto* addTarget = Find(ctx->exeBase, AdderSig);
	if (Find(ctx->exeBase, DirectCommit.bytes)) {
		if (Call(DirectCommit, reinterpret_cast<void*>(RecapDebit), lifeWrite, setTarget)) parts |= 1 | 4096;
	} else if (Call(LifeDebit, reinterpret_cast<void*>(Write<&lifeWrite, true, 6>), lifeWrite, setTarget)) parts |= 1;
	if (Call(ManaDebit, reinterpret_cast<void*>(Write<&manaWrite, true, 8>), manaWrite, setTarget)) parts |= 2;
	if (Call(LifeRegen, reinterpret_cast<void*>(Write<&regenLifeWrite, false, 6>), regenLifeWrite, setTarget)) parts |= 4;
	if ((parts & 4) && stateBit && Call(TickRate, reinterpret_cast<void*>(ReadTickRate), regenRate, reinterpret_cast<const uint8_t*>(stat))) {
		parts |= 8192;
		if (const auto* target = LoaderTarget(ctx->exeBase, PoisonEntry, "ApplyPoison")) {
			for (const auto& site : {PoisonEntry, PoisonPart, PoisonRest})
				Call(site, reinterpret_cast<void*>(OnPoison), poison, target);
		} else plog::Warn("poison application source unavailable");
		if (const auto* target = LoaderTarget(ctx->exeBase, BurnEntry, "ApplyBurn"))
			Call(BurnEntry, reinterpret_cast<void*>(OnBurn), burn, target);
		else plog::Warn("burn application source unavailable");
	}
	if (Call(ManaRegen, reinterpret_cast<void*>(Write<&regenManaWrite, false, 8>), regenManaWrite, addTarget)) parts |= 8;
	if (Hook(Mode, reinterpret_cast<void*>(ModeHook), reinterpret_cast<void**>(&modeOriginal))) parts |= 16;
	else if (const auto* body = Find(ctx->exeBase, ModeBodySig)) {
		if (Call(FatalMode, reinterpret_cast<void*>(ModeHook), modeOriginal, body - Mode.entrySize)) parts |= 1024;
	}
	if (Hook(Hit, reinterpret_cast<void*>(HitHook), reinterpret_cast<void**>(&hitOriginal))) parts |= 32;
	else if (const auto* body = Find(ctx->exeBase, HitBodySig)) {
		// SDK has no incoming hit transaction service. Observe only these
		// guarded callers and call through the existing entry exactly once.
		const auto* entry = body - Hit.entrySize;
		if (Call(MeleeHit, reinterpret_cast<void*>(HitHook), hitOriginal, entry)) parts |= 256;
		if (Call(AreaHit, reinterpret_cast<void*>(HitHook), hitOriginal, entry)) parts |= 2048;
		if (Call(MissileHit, reinterpret_cast<void*>(HitHook), hitOriginal, entry)) parts |= 512;
	}
	if (Hook(Effects, reinterpret_cast<void*>(EffectsHook), reinterpret_cast<void**>(&effectsOriginal))) parts |= 64;
	if (Hook(Heal, reinterpret_cast<void*>(HealHook), reinterpret_cast<void**>(&healOriginal))) parts |= 128;
	return !unsafeInstall;
}
void Identity(uint64_t value) noexcept { identity.store(value, std::memory_order_release); }
void GameTick(const D2RL::PluginContext*, void*) noexcept {
	const uint64_t currentIdentity = identity.load(std::memory_order_acquire);
	if (currentIdentity != boundIdentity.load(std::memory_order_relaxed)) {
		producer.store(GetCurrentThreadId(), std::memory_order_relaxed);
		boundIdentity.store(currentIdentity, std::memory_order_release);
	}
	DWORD expected = 0; const DWORD current = GetCurrentThreadId();
	if (!producer.compare_exchange_strong(expected, current) && expected != current) { stopped = true; return; }
	PublishDeath();
}
bool Pop(Event& e) noexcept { return feed.Pop(e); }
bool ClientSample(Endpoints& p, uint32_t& mode) noexcept {
	__try {
		if (!slot || !player || !stat) return false;
		void* u = player(slot());
		if (!u || Read<uint32_t>(u, 0) != 0 || Read<uint32_t>(u, 8) != static_cast<uint32_t>(identity.load())) return false;
		p = Get(u); mode = Read<uint32_t>(u, 0xc); return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
uint64_t Dropped() noexcept { return dropped.load(); }
uint32_t Parts() noexcept { return parts; }
void Stop() noexcept { stopped = true; }
bool Faulted() noexcept { return stopped.load(); }
void StateCount(uint32_t bank, uint32_t count) noexcept { if (bank < stateCounts.size()) stateCounts[bank] = std::min(count, 1024U); }
}
