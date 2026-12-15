// left-click-auras: the engine side. Evidence for every signature and offset: docs/reverse-engineering/left-click-auras.md.
//
// Server: D2R starts an aura only for the right skill (skill select 0x438a70 -> aura start 0x43b680, which arms unit
// event 8 with key -1; the event 8 handler 0x437460 performs the right skill each period). This plugin gives the left
// skill a timer of its own: unit event 8 with key LeftKey, armed from the skill select and handled by a wrapper put in
// event 8's slot of the unit event tables (the handler's own entry stays free for other plugins).
// Client: with an aura on the left skill, a left click on a monster walks to it instead of doing nothing.
#include "auras.h"

#include "log.h"

#include <D2RLPlugin/core_exports.h>
#include <D2RLPlugin/mutations.h>
#include <D2RLPlugin/reimplementation_exports.h>

#include <windows.h>
#include <intrin.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

// --- Engine layout (build 95032 values in comments; all from the signed sites below) --------------------------------

constexpr int32_t LeftKey = -2;               // event 8 key of the left aura's timer; vanilla uses -1 (right) and skill ids
constexpr int32_t AuraEvent = 8;              // unit event 8: aura timer
constexpr uint32_t CastFlag = 0x20000000;     // unit flag vanilla sets around a timer's cast
constexpr size_t UnitType = 0x00;             // u32, 0 = player
constexpr size_t UnitGame = 0xd8;             // the server game (0x48ff00 reads it)
constexpr size_t UnitSkills = 0x100;          // skill list: +0x08 left skill, +0x10 right skill (0x33ec70, 0x33db60)
constexpr size_t SkillsLeft = 0x08, SkillsRight = 0x10;
constexpr size_t SkillRecord = 0x00;          // a skill entry starts with its skills.txt record
constexpr size_t RecAuraState = 0xa0;         // i16 aurastate
constexpr size_t RecPerDelay = 0x180;         // perdelay calc
constexpr size_t GameDataFlag = 0x106, GameFrame = 0x170;

using GetSkillIdFn = int32_t (*)(void* skill, const char* file, int32_t line) noexcept;
using SkillLevelFn = int32_t (*)(void* unit, void* skill, int32_t withBonus, int32_t a4) noexcept;  // vanilla passes a4 = 0
using RecordFn = uint8_t* (*)(uint32_t dataFlag, int32_t skill) noexcept;
using IsDeadFn = int32_t (*)(void* unit) noexcept;
using GetCastIdFn = uint32_t (*)(void* unit) noexcept;
using SetUnitFlagFn = void (*)(void* unit, uint32_t flag, int32_t on) noexcept;
using DispatchFn = int64_t (*)(void* game, void* unit, int32_t skill, int32_t level, int32_t a5, int32_t a6, int32_t a7) noexcept;
using StateCountFn = int32_t (*)(uint32_t dataFlag) noexcept;
using StateOffFn = void (*)(void* unit, int32_t state, int32_t on) noexcept;
using StateListFn = void* (*)(void* unit, int32_t state) noexcept;
using DetachListFn = void (*)(void* unit, void* list) noexcept;
using FreeListFn = void (*)(uint32_t dataFlag, void* list) noexcept;
using RemoveEventFn = void (*)(void* game, void* unit, int32_t type, int32_t key) noexcept;
using AddEventFn = void (*)(void* game, void* unit, int32_t type, int32_t frame, int32_t key, int32_t a6, int32_t a7) noexcept;
using PerDelayFn = int32_t (*)(uint32_t dataFlag, void* unit, int32_t calc, int32_t skill, int32_t level) noexcept;
using EventFn = void (*)(void* game, void* unit, int32_t key, int32_t a4, int32_t a5) noexcept;
using SelectFn = void (*)(void* unit, int32_t isLeft, int32_t skill, int32_t owner) noexcept;
using UsableFn = int32_t (*)(void* unit, void* skill) noexcept;

struct Engine {
	GetSkillIdFn skillId;
	SkillLevelFn skillLevel;
	RecordFn record;
	IsDeadFn isDead;
	GetCastIdFn getCastId;
	D2RL::Reimplementations::SetUnitCastIdFn setCastId;
	D2RL::Reimplementations::GenerateUnitCastIdFn newCastId;
	SetUnitFlagFn setFlag;
	DispatchFn dispatch;
	StateCountFn stateCount;
	StateOffFn stateOff;
	StateListFn stateList;
	DetachListFn detachList;
	FreeListFn freeList;
	RemoveEventFn removeEvent;
	AddEventFn addEvent;
	PerDelayFn perDelay;
	const uint8_t* auraMask;  // byte the tick tests record +0x24 with
};

// --- Signatures (build 95032 RVAs; masked: rel32 and RIP displacements) ----------------------------------------------

struct Site {
	const char* name;
	const char* pattern;
	const uint8_t* at;
};

// Event 8 handler 0x437460 from +0x16 (past its prologue, which another plugin may hook) to its key -1 path's end
Site g_tick {"aura tick", "48 89 4C 24 40 45 8B F9 48 89 54 24 48 41 8B E8 48 8B FA 48 8B F1 41 83 F8 FF 0F 85 ?? ?? ?? ?? 48 8B CA E8 ?? ?? ?? ?? 48 8B D8 48 85 C0 0F 84 ?? ?? ?? ?? 41 B8 1B 0E 00 00 48 8D 15 ?? ?? ?? ?? 48 8B C8 E8 ?? ?? ?? ?? 45 33 C9 48 8B D3 48 8B CF 8B E8 45 8D 41 01 E8 ?? ?? ?? ?? 0F B6 8E 06 01 00 00 8B D5 44 8B E0 E8 ?? ?? ?? ?? 48 8B D8 48 85 C0 0F 84 ?? ?? ?? ?? 0F B6 48 24 84 0D ?? ?? ?? ?? 0F 84 ?? ?? ?? ?? 48 8B CF E8 ?? ?? ?? ?? 85 C0 0F 85 ?? ?? ?? ?? 41 8D 47 01 A9 FE FF FF FF 75 1A 48 8D 8C 24 90 00 00 00 C6 84 24 90 00 00 00 00 E8 ?? ?? ?? ?? 84 C0 74 01 CC 48 8B CF E8 ?? ?? ?? ?? 41 8B D7 48 8B CF 8B D8 E8 ?? ?? ?? ?? BA 00 00 00 20 41 B8 01 00 00 00 48 8B CF E8 ?? ?? ?? ?? 45 33 F6 45 8B CC 44 89 74 24 30 44 8B C5 44 89 74 24 28 48 8B D7 48 8B CE C7 44 24 20 01 00 00 00 E8 ?? ?? ?? ?? 45 33 C0 BA 00 00 00 20 48 8B CF E8 ?? ?? ?? ?? C7 44 24 28 01 00 00 00 E9 ?? ?? ?? ?? 0F B6 43 29 84 05 ?? ?? ?? ?? 74 5F 66 83 BB A0 00 00 00 00 7C 55 0F B6 8E 06 01 00 00 0F BF AB A0 00 00 00 E8 ?? ?? ?? ?? 3B E8 7D 3E 45 33 C0 8B D5 48 8B CF E8 ?? ?? ?? ?? 0F BF 93 A0 00 00 00 48 8B CF E8 ?? ?? ?? ?? 48 8B D8 48 85 C0 74 1A 48 8B D0 48 8B CF E8 ?? ?? ?? ?? 0F B6 8E 06 01 00 00 48 8B D3 E8 ?? ?? ?? ?? 41 B9 FF FF FF FF 41 B8 08 00 00 00 48 8B D7 48 8B CE E8 ?? ?? ?? ??", nullptr};
constexpr size_t TickSkip = 0x16;
// 0x43b2b0's reschedule from +0x4e: the perdelay calc and AddUnitEvent
Site g_rearm {"aura reschedule", "44 8B 80 80 01 00 00 45 8B CF 41 0F B6 8E 06 01 00 00 49 8B D4 48 89 6C 24 60 48 89 74 24 68 48 89 7C 24 70 44 89 6C 24 20 E8 ?? ?? ?? ?? 41 8B AE 70 01 00 00 BF 05 00 00 00 3B C7 BE FF FF FF FF 41 B8 08 00 00 00 49 8B D4 0F 4F F8 49 8B CE FF CD 03 EF 83 BC 24 88 00 00 00 00 41 0F 44 F7 44 8B CE E8 ?? ?? ?? ?? 44 8B 94 24 80 00 00 00 33 C9 39 8C 24 88 00 00 00 8B C5 99 41 B8 08 00 00 00 41 0F 44 CA 45 0F 44 D5 F7 FF 89 4C 24 30 49 8B CE 2B EA 44 89 54 24 28 49 8B D4 89 74 24 20 44 8D 4D 01 E8 ?? ?? ?? ??", nullptr};
// Server skill select 0x438a70, from its entry; +0xa..+0xe is wild because better-auras hooks its body there
Site g_select {"skill select", "41 83 F8 05 0F 84 ?? ?? ?? ?? ?? ?? ?? ?? ?? 55 41 56 41 57 48 83 EC 40 48 89 5C 24 60 45 8B F0 44 8B FA 48 8B E9", nullptr};
// The client's world click 0x102490 at +0x273: the call at +0x50 asks whether the clicked skill is usable (0x33f770)
Site g_click {"world click", "E8 ?? ?? ?? ?? 41 B8 2E 0A 00 00 48 8D 15 ?? ?? ?? ?? 49 8B CF 8B E8 E8 ?? ?? ?? ?? 83 7C 24 68 00 8B F0 75 20 8B C5 83 E8 02 74 0A 83 E8 02 74 05 83 F8 01 75 0F F6 C3 02 74 0A 41 83 FC 01 0F 85 ?? ?? ?? ?? 4C 8B 64 24 70 49 8B 16 49 8B CC E8 ?? ?? ?? ?? 85 C0", nullptr};
// Client 0x14a930 "is this skill bound to a controller button on this side": the controller's skill confirmation asks
// it for side 0 (right) only, and sets the skill back to Attack when the answer is no
Site g_bound {"controller binding", "48 83 EC 28 41 8B C0 44 0F B6 CA 41 83 F8 FF 74 1D 41 B8 FF FF FF FF 8B D0 41 0F B6 C9 E8 ?? ?? ?? ?? 83 F8 FF 74 07 B0 01 48 83 C4 28 C3 32 C0 48 83 C4 28 C3", nullptr};
// The stock XP widget gets the current local client unit (0x14cc8c0, calls at +0x1b and +0x22).
Site g_client {"local client lookup", "40 53 48 83 EC 50 80 B9 68 01 00 00 00 48 8B D9 0F 85 ?? ?? ?? ?? 48 89 7C 24 70 E8 ?? ?? ?? ?? 8B C8 E8 ?? ?? ?? ?? 48 8B F8 48 85 C0 0F 84 ?? ?? ?? ?? 48 89 6C 24 60", nullptr};
// GetUnitSkill(0x33dd40): locate an owned skill by its record ID, optionally including charged skills.
Site g_clientSkill {"client skill lookup", "48 89 5C 24 08 57 48 83 EC 20 41 0F B6 D8 8B FA E8 ?? ?? ?? ?? 48 85 C0 75 24 48 8D 4C 24 48 88 44 24 48 E8 ?? ?? ?? ?? 84 C0 74 01 CC 45 33 C0 41 8B C0 48 8B 5C 24 30 48 83 C4 20 5F C3 48 8B 00 45 33 C0 EB 3F 48 8B 08 0F BF 11 3B D7 75 31 84 DB 75 06 83 78 54 00 75 27 4D 85 C0 75 05 4C 8B C0 EB 1D 83 78 4C FF 75 05 4C 8B C0 EB 12 41 83 78 4C FF 74 0B 41 8B 48 40 39 48 40 4C 0F 4F C0 48 8B 40 08 48 85 C0 75 BC 48 8B 5C 24 30 49 8B C0 48 83 C4 20 5F C3", nullptr};
constexpr const char* LocalSlotBytes = "8B 05 ?? ?? ?? ?? C3";
constexpr const char* ClientUnitBytes = "48 89 5C 24 08 57 48 83 EC 20 83 F9 08 0F 83 ?? ?? ?? ?? 8B D9";
constexpr const char* UsableBytes = "48 85 C9 74 09 48 85 D2 74 04 8B 42 10 C3";

// --- State --------------------------------------------------------------------------------------------------------

const D2RL::PluginContext* g_context = nullptr;
lca::Settings g_settings;
Engine g_engine {};
bool g_leftOn = false, g_moveOn = false, g_padOn = false;
EventFn g_tickOriginal = nullptr;
SelectFn g_selectOriginal = nullptr;
UsableFn g_usableOriginal = nullptr;
using BoundFn = uint8_t (*)(void* bindings, uint8_t side, int32_t skill) noexcept;
BoundFn g_boundOriginal = nullptr;
using LocalSlotFn = uint32_t (*)() noexcept;
using ClientUnitFn = void* (*)(uint32_t slot) noexcept;
using ClientSkillFn = void* (*)(void* unit, int32_t skill, uint8_t includeCharges) noexcept;
LocalSlotFn g_localSlot = nullptr;
ClientUnitFn g_clientUnit = nullptr;
ClientSkillFn g_clientSkillForId = nullptr;
const uint8_t* g_clickReturn = nullptr;
const char* g_selectWhere = "entry";
bool g_unsafe = false;                     // a failed change stayed in, or a live hook has no call-through
std::atomic<uint32_t> g_starts {0}, g_ticks {0}, g_casts {0}, g_stops {0}, g_walks {0}, g_pads {0}, g_faults {0};
char g_report[400] = "not installed";

template <typename T>
auto At(const void* base, size_t offset) noexcept -> T {
	T value {};
	std::memcpy(&value, static_cast<const uint8_t*>(base) + offset, sizeof(T));
	return value;
}

auto Fault(const char* where) noexcept -> void {
	static std::atomic<uint32_t> s_logged {0};
	++g_faults;
	if (plog::Sample(s_logged)) {
		plog::Error("fault in %s (%u so far); that call was skipped", where, g_faults.load());
	}
}

// --- Server: the left aura ------------------------------------------------------------------------------------------

auto IsAura(const uint8_t* rec) noexcept -> bool {
	return rec != nullptr && (rec[lca::RecFlags] & *g_engine.auraMask) != 0;
}

auto SkillEntry(void* unit, size_t which) noexcept -> void* {
	void* skills = At<void*>(unit, UnitSkills);
	return skills != nullptr ? At<void*>(skills, which) : nullptr;
}

auto SkillId(void* skill) noexcept -> int32_t {
	return skill != nullptr ? g_engine.skillId(skill, "left-click-auras", 0) : 0;
}

auto AuraState(uint32_t dataFlag, const uint8_t* rec) noexcept -> int32_t {
	if (rec == nullptr) {
		return -1;
	}
	const int32_t state = At<int16_t>(rec, RecAuraState);
	return state >= 0 && state < g_engine.stateCount(dataFlag) ? state : -1;
}

// As vanilla takes a stopped aura off: the state, then its stat list
void RemoveAuraState(uint32_t dataFlag, void* unit, int32_t state) noexcept {
	if (state < 0) {
		return;
	}
	g_engine.stateOff(unit, state, 0);
	if (void* list = g_engine.stateList(unit, state)) {
		g_engine.detachList(unit, list);
		g_engine.freeList(dataFlag, list);
	}
}

void Arm(void* game, void* unit, int32_t frame, int32_t castId, int32_t ran) noexcept {
	g_engine.removeEvent(game, unit, AuraEvent, LeftKey);
	g_engine.addEvent(game, unit, AuraEvent, frame, LeftKey, castId, ran);
}

auto GuardedDispatch(void* game, void* unit, int32_t skill, int32_t level) noexcept -> bool {
	__try {
		g_engine.dispatch(game, unit, skill, level, 1, 0, 0);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Fault("left aura cast");
		return false;
	}
}

// One tick of the left aura's timer: a4 = its cast id, a5 = the aura it ran last tick (0: a fresh start)
void LeftTick(void* game, void* unit, int32_t castId, int32_t ran) noexcept {
	++g_ticks;
	const uint32_t dataFlag = At<uint8_t>(game, GameDataFlag);
	void* leftSkill = SkillEntry(unit, SkillsLeft);
	void* rightSkill = SkillEntry(unit, SkillsRight);
	const int32_t left = SkillId(leftSkill), right = SkillId(rightSkill);
	const uint8_t* leftRec = left > 0 ? g_engine.record(dataFlag, left) : nullptr;
	const uint8_t* rightRec = right > 0 ? g_engine.record(dataFlag, right) : nullptr;
	const uint8_t* ranRec = ran > 0 ? g_engine.record(dataFlag, ran) : nullptr;
	lca::TickInput in {};
	in.left = left;
	in.leftIsAura = IsAura(leftRec);
	in.dead = g_engine.isDead(unit) != 0;
	in.ran = ran;
	in.right = right;
	in.rightIsAura = IsAura(rightRec);
	in.ranState = AuraState(dataFlag, ranRec);
	in.leftState = AuraState(dataFlag, leftRec);
	in.rightState = in.rightIsAura ? AuraState(dataFlag, rightRec) : -1;
	in.singleEmanation = g_settings.singleEmanation;
	const lca::TickPlan plan = lca::PlanTick(in);
	if (plan.removeRanState) {
		++g_stops;
		RemoveAuraState(dataFlag, unit, in.ranState);
	}
	if (!plan.rearm) {
		g_engine.removeEvent(game, unit, AuraEvent, LeftKey);
		return;
	}
	// The level with every bonus, read again each tick as the right skill's timer does
	const int32_t level = g_engine.skillLevel(unit, leftSkill, 1, 0);
	if (plan.cast && level > 0) {
		++g_casts;
		const uint32_t oldCastId = g_engine.getCastId(unit);
		g_engine.setCastId(unit, static_cast<uint32_t>(castId));
		g_engine.setFlag(unit, CastFlag, 1);
		const bool cast = GuardedDispatch(game, unit, left, level);
		g_engine.setFlag(unit, CastFlag, 0);
		g_engine.setCastId(unit, oldCastId);
		if (!cast) {
			// The cast faulted: the unit's cast state is back, and this timer stops rather than fault every period
			g_engine.removeEvent(game, unit, AuraEvent, LeftKey);
			return;
		}
	}
	const int32_t delay = g_engine.perDelay(dataFlag, unit, At<int32_t>(leftRec, RecPerDelay), left, level > 0 ? level : 1);
	Arm(game, unit, lca::NextTickFrame(At<int32_t>(game, GameFrame), delay), castId, left);
}

// After vanilla set a skill: (re)start the left timer, or stop the left aura that was replaced
void AfterSelect(void* unit, int32_t isLeft, int32_t previousLeft) noexcept {
	void* game = At<void*>(unit, UnitGame);
	if (game == nullptr) {
		return;
	}
	const uint32_t dataFlag = At<uint8_t>(game, GameDataFlag);
	const int32_t left = SkillId(SkillEntry(unit, SkillsLeft));
	const uint8_t* leftRec = left > 0 ? g_engine.record(dataFlag, left) : nullptr;
	const bool leftIsAura = IsAura(leftRec);
	const int32_t next = At<int32_t>(game, GameFrame) + 1;
	if (isLeft == 0) {
		// The right aura changed; vanilla may have taken off a state the left aura shares: put it back next frame
		if (leftIsAura && g_engine.isDead(unit) == 0) {
			Arm(game, unit, next, static_cast<int32_t>(g_engine.newCastId(game)), left);
		}
		return;
	}
	const uint8_t* previousRec = previousLeft > 0 ? g_engine.record(dataFlag, previousLeft) : nullptr;
	if (previousLeft != left && IsAura(previousRec)) {
		// Stop the replaced aura now, as vanilla does for the right skill; the tick logic keeps a shared state.
		// Only an aura: a skill such as Frenzy also names an aurastate, but its state is not the left timer's.
		lca::TickInput in {};
		const int32_t right = SkillId(SkillEntry(unit, SkillsRight));
		const uint8_t* rightRec = right > 0 ? g_engine.record(dataFlag, right) : nullptr;
		in.left = left;
		in.leftIsAura = leftIsAura;
		in.ran = previousLeft;
		in.right = right;
		in.rightIsAura = IsAura(rightRec);
		in.ranState = AuraState(dataFlag, previousRec);
		in.leftState = AuraState(dataFlag, leftRec);
		in.rightState = in.rightIsAura ? AuraState(dataFlag, rightRec) : -1;
		if (lca::PlanTick(in).removeRanState) {
			++g_stops;
			RemoveAuraState(dataFlag, unit, in.ranState);
		}
	}
	g_engine.removeEvent(game, unit, AuraEvent, LeftKey);
	if (leftIsAura) {
		++g_starts;
		g_engine.addEvent(game, unit, AuraEvent, next, LeftKey, static_cast<int32_t>(g_engine.newCastId(game)), 0);
	}
}

auto GuardedTick(void* game, void* unit, int32_t castId, int32_t ran) noexcept -> void {
	__try {
		LeftTick(game, unit, castId, ran);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Fault("left aura tick");
	}
}

auto GuardedAfterSelect(void* unit, int32_t isLeft, int32_t previousLeft) noexcept -> void {
	__try {
		AfterSelect(unit, isLeft, previousLeft);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Fault("skill select");
	}
}

auto GuardedLeftId(void* unit) noexcept -> int32_t {
	__try {
		return SkillId(SkillEntry(unit, SkillsLeft));
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Fault("left skill read");
		return 0;
	}
}

void TickHook(void* game, void* unit, int32_t key, int32_t a4, int32_t a5) noexcept {
	if (key == LeftKey && game != nullptr && unit != nullptr) {
		GuardedTick(game, unit, a4, a5);
		return;
	}
	g_tickOriginal(game, unit, key, a4, a5);
}

void SelectHook(void* unit, int32_t isLeft, int32_t skill, int32_t owner) noexcept {
	const bool player = unit != nullptr && At<uint32_t>(unit, UnitType) == 0;
	const int32_t previousLeft = player && isLeft != 0 ? GuardedLeftId(unit) : 0;
	g_selectOriginal(unit, isLeft, skill, owner);
	if (player) {
		GuardedAfterSelect(unit, isLeft, previousLeft);
	}
}

// --- Client: move-only clicks ---------------------------------------------------------------------------------------

auto LeftAuraClicked(void* unit, void* skill) noexcept -> bool {
	__try {
		return skill == SkillEntry(unit, SkillsLeft) && IsAura(At<const uint8_t*>(skill, SkillRecord));
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Fault("click check");
		return false;
	}
}

// "Is this skill usable?" as the world click asks it: no for a left aura, so the click walks like an unusable skill's
auto UsableHook(void* unit, void* skill) noexcept -> int32_t {
	const int32_t usable = g_usableOriginal(unit, skill);
	if (usable != 0 && _ReturnAddress() == g_clickReturn && unit != nullptr && skill != nullptr && LeftAuraClicked(unit, skill)) {
		++g_walks;
		return 0;
	}
	return usable;
}

auto ClientRecord(int32_t skill) noexcept -> const uint8_t* {
	void* player = g_clientUnit(g_localSlot());
	if (player == nullptr || At<uint32_t>(player, UnitType) != 0 || At<void*>(player, UnitSkills) == nullptr) {
		static std::atomic<uint32_t> s_missing {0};
		if (plog::Sample(s_missing)) {
			plog::Warn("controller aura check: no local client player with a skill list");
		}
		return nullptr;
	}
	// Resolve from the active client skill list every time, including before the confirmed skill is selected.
	void* entry = g_clientSkillForId(player, skill, 1);
	return entry != nullptr ? At<const uint8_t*>(entry, SkillRecord) : nullptr;
}

auto GuardedKeepControllerAura(void* bindings, uint8_t side, int32_t skill) noexcept -> bool {
	__try {
		return lca::KeepControllerAura(side, skill, *g_engine.auraMask,
		                              [=] { return g_boundOriginal(bindings, 1, skill) != 0; },
		                              [=] { return ClientRecord(skill); });
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Fault("controller aura check");
		return false;
	}
}

// An aura bound on the left side counts as bound when the right side is asked: the confirmation then keeps it, and
// the button's own side (left) selects it. Only side 0 and only auras are widened; other skills answer as before.
auto BoundHook(void* bindings, uint8_t side, int32_t skill) noexcept -> uint8_t {
	if (g_boundOriginal(bindings, side, skill) != 0) {
		return 1;
	}
	if (GuardedKeepControllerAura(bindings, side, skill)) {
		++g_pads;
		return 1;
	}
	return 0;
}

// --- Install --------------------------------------------------------------------------------------------------------

auto Sections(uintptr_t exeBase, const IMAGE_SECTION_HEADER** first) noexcept -> unsigned {
	const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(exeBase);
	const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exeBase + static_cast<uintptr_t>(dos->e_lfanew));
	*first = IMAGE_FIRST_SECTION(nt);
	return nt->FileHeader.NumberOfSections;
}

// True when [p, p + size) lies inside one section of the game image (an executable one when `code`)
auto InImage(const void* p, size_t size, bool code) noexcept -> bool {
	const uintptr_t at = reinterpret_cast<uintptr_t>(p);
	const IMAGE_SECTION_HEADER* section = nullptr;
	const unsigned count = Sections(g_context->exeBase, &section);
	for (unsigned i = 0; i < count; ++i, ++section) {
		const uintptr_t start = g_context->exeBase + section->VirtualAddress;
		const uintptr_t end = start + section->Misc.VirtualSize;
		if ((!code || (section->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0) && at >= start && at < end && size <= end - at) {
			return true;
		}
	}
	return false;
}

auto MatchesCode(const uint8_t* at, const char* bytes) noexcept -> bool {
	lca::Pattern pattern;
	size_t first = 0;
	return at != nullptr && lca::ParsePattern(bytes, &pattern) && InImage(at, pattern.size, true) &&
	       lca::FindPattern(at, pattern.size, pattern, &first) == 1;
}

// A site found 0 or 2+ times stays null and is named in `missing`
void FindSite(uintptr_t exeBase, Site& site, char* missing, size_t size) noexcept {
	static lca::Pattern pattern;
	site.at = nullptr;
	int found = 0;
	const IMAGE_SECTION_HEADER* section = nullptr;
	const unsigned count = Sections(exeBase, &section);
	if (lca::ParsePattern(site.pattern, &pattern)) {
		for (unsigned i = 0; i < count; ++i, ++section) {
			if ((section->Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0 || section->Misc.VirtualSize == 0) {
				continue;
			}
			const auto* start = reinterpret_cast<const uint8_t*>(exeBase + section->VirtualAddress);
			size_t at = 0;
			const int n = lca::FindPattern(start, section->Misc.VirtualSize, pattern, &at);
			if (n > 0 && found == 0) {
				site.at = start + at;
			}
			found += n;
		}
	}
	if (found != 1) {
		site.at = nullptr;
		plog::Warn("signature for %s found %d times", site.name, found);
		const size_t used = std::strlen(missing);
		std::snprintf(missing + used, size - used, "%s%s", used > 0 ? ", " : "", site.name);
	}
}

template <typename Fn>
auto Call(const Site& site, size_t offset, Fn* out) noexcept -> bool {
	// The CALL displacements are wild in the signatures: a target outside the game's code is not the game's function
	const uint8_t* target = site.at != nullptr ? lca::CallTarget(site.at + offset) : nullptr;
	*out = target != nullptr && InImage(target, 1, true) ? reinterpret_cast<Fn>(const_cast<uint8_t*>(target)) : nullptr;
	return *out != nullptr;
}

// D2RCore's public cast id functions (reimplementation_exports.h ordinals 2004 / 2005)
auto ResolveCastId() noexcept -> bool {
	HMODULE core = GetModuleHandleA(D2RL::CoreExports::CoreDllName);
	if (core == nullptr) {
		return false;
	}
	g_engine.newCastId = reinterpret_cast<D2RL::Reimplementations::GenerateUnitCastIdFn>(
	    GetProcAddress(core, MAKEINTRESOURCEA(D2RL::Reimplementations::GenerateUnitCastIdInfo.ordinal)));
	g_engine.setCastId = reinterpret_cast<D2RL::Reimplementations::SetUnitCastIdFn>(
	    GetProcAddress(core, MAKEINTRESOURCEA(D2RL::Reimplementations::SetUnitCastIdInfo.ordinal)));
	return g_engine.newCastId != nullptr && g_engine.setCastId != nullptr;
}

// Offsets from the tick's entry (0x437460); every one is a CALL inside the signed range
auto ResolveServer() noexcept -> bool {
	if (g_tick.at == nullptr || g_rearm.at == nullptr || g_engine.auraMask == nullptr) {
		return false;
	}
	Engine& e = g_engine;
	const Site tick {"", "", g_tick.at - TickSkip};
	return Call(tick, 0x5a, &e.skillId) && Call(tick, 0x6e, &e.skillLevel) && Call(tick, 0x7f, &e.record) &&
	       Call(tick, 0xa3, &e.isDead) && Call(tick, 0xd8, &e.getCastId) && Call(tick, 0xf8, &e.setFlag) &&
	       Call(tick, 0x11e, &e.dispatch) && Call(tick, 0x164, &e.stateCount) && Call(tick, 0x175, &e.stateOff) &&
	       Call(tick, 0x184, &e.stateList) && Call(tick, 0x197, &e.detachList) && Call(tick, 0x1a6, &e.freeList) &&
	       Call(tick, 0x1bd, &e.removeEvent) && Call(g_rearm, 0x29, &e.perDelay) && Call(g_rearm, 0xa5, &e.addEvent) &&
	       ResolveCastId();
}

auto Mutations() noexcept -> const D2RL::MutationService* {
	const D2RL::MutationService* service = nullptr;
	return g_context->QueryService(&service) == D2RL::ServiceQueryResult::Success &&
	               D2RL::HasMutationServiceField(service, D2RL::MutationServiceRequiredSize)
	           ? service
	           : nullptr;
}

auto Rva(const void* at) noexcept -> uint64_t {
	return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(at) - g_context->exeBase);
}

// Commits `tx`; on failure cancels it (a second restore attempt after RollbackFailed, as the SDK asks) and says in
// `restored` whether nothing of it stayed active. Plugins load before any game exists, so no caller reaches a hook
// before its call-through pointer is stored right after this returns.
auto Commit(const D2RL::MutationService* m, D2RL::Mutations::TransactionHandle tx, const char* what, bool* restored) noexcept -> bool {
	D2RL::Mutations::CommitResult result {};
	result.structSize = D2RL::Mutations::CommitResultSize;
	const auto r = m->commit(g_context, tx, &result);
	*restored = true;
	if (r == D2RL::Mutations::Result::Success && result.result == D2RL::Mutations::Result::Success) {
		return true;
	}
	const bool cancelled = m->cancelTransaction(g_context, tx) == D2RL::Mutations::Result::Success;
	*restored = cancelled || (static_cast<uint32_t>(result.flags) & static_cast<uint32_t>(D2RL::Mutations::CommitFlags::OriginalStateRestored)) != 0;
	g_unsafe = g_unsafe || !*restored;
	plog::Warn("%s: commit refused (result %u, reason %u)%s", what, static_cast<unsigned>(result.result),
	           static_cast<unsigned>(result.failureReason), *restored ? "" : "; the loader could not restore every part");
	return false;
}

auto StageHook(const D2RL::MutationService* m, D2RL::Mutations::TransactionHandle tx, const uint8_t* at, size_t expectedSize, void* target,
               D2RL::Mutations::OperationHandle* op, const char* what) noexcept -> bool {
	D2RL::Mutations::InlineHookRequest request {};
	request.structSize = D2RL::Mutations::InlineHookRequestSize;
	request.rva = Rva(at);
	request.expected = at;  // the bytes the signature just matched
	request.expectedSize = static_cast<uint32_t>(expectedSize);
	request.target = target;
	const auto staged = m->stageInlineHook(g_context, tx, &request, op);
	if (staged != D2RL::Mutations::Result::Success) {
		plog::Warn("%s: hook at 0x%llx refused (result %u)", what, static_cast<unsigned long long>(request.rva), static_cast<unsigned>(staged));
		return false;
	}
	return true;
}

// The two event table slots (players, monsters) holding event 8's handler; each is followed by event 9's handler
auto FindTickSlots(const uint8_t* slots[2]) noexcept -> bool {
	const uintptr_t handler = reinterpret_cast<uintptr_t>(g_tick.at - TickSkip);
	int found = 0;
	const IMAGE_SECTION_HEADER* section = nullptr;
	const unsigned count = Sections(g_context->exeBase, &section);
	for (unsigned i = 0; i < count; ++i, ++section) {
		if ((section->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0 || (section->Characteristics & IMAGE_SCN_MEM_READ) == 0) {
			continue;
		}
		const auto* start = reinterpret_cast<const uint8_t*>(g_context->exeBase + section->VirtualAddress);
		for (size_t at = 0; at + 16 <= section->Misc.VirtualSize; at += 8) {
			if (At<uintptr_t>(start, at) == handler && InImage(reinterpret_cast<const void*>(At<uintptr_t>(start, at + 8)), 1, true)) {
				if (found < 2) {
					slots[found] = start + at;
				}
				++found;
			}
		}
	}
	// Fewer means another plugin owns a table's slot: the left timer would never reach this plugin there
	if (found != 2) {
		plog::Warn("aura tick: %d event table slots hold it (expected 2: players, monsters)", found);
		return false;
	}
	return true;
}

// One transaction: both tick slots and the skill select hook go in together, or nothing does
auto TryLeft(const D2RL::MutationService* m, const uint8_t* const slots[2], const uint8_t* select, size_t selectSize, const char* what,
             bool* restored) noexcept -> bool {
	*restored = true;
	D2RL::Mutations::TransactionHandle tx = D2RL::Mutations::InvalidTransactionHandle;
	if (m->beginTransaction(g_context, &tx) != D2RL::Mutations::Result::Success) {
		return false;
	}
	static const uintptr_t handler = reinterpret_cast<uintptr_t>(g_tick.at - TickSkip);
	static const uintptr_t hook = reinterpret_cast<uintptr_t>(&TickHook);
	for (int k = 0; k < 2; ++k) {
		D2RL::Mutations::BytePatchRequest request {};
		request.structSize = D2RL::Mutations::BytePatchRequestSize;
		request.rva = Rva(slots[k]);
		request.expected = &handler;
		request.expectedSize = sizeof(handler);
		request.bytes = &hook;
		request.size = sizeof(hook);
		D2RL::Mutations::OperationHandle op = D2RL::Mutations::InvalidOperationHandle;
		if (m->stageBytePatch(g_context, tx, &request, &op) != D2RL::Mutations::Result::Success) {
			plog::Warn("aura tick: slot at 0x%llx refused", static_cast<unsigned long long>(request.rva));
			m->cancelTransaction(g_context, tx);
			return false;
		}
	}
	D2RL::Mutations::OperationHandle op = D2RL::Mutations::InvalidOperationHandle;
	if (!StageHook(m, tx, select, selectSize, reinterpret_cast<void*>(&SelectHook), &op, what)) {
		m->cancelTransaction(g_context, tx);
		return false;
	}
	g_tickOriginal = reinterpret_cast<EventFn>(handler);
	void* original = nullptr;
	if (!Commit(m, tx, what, restored)) {
		return false;
	}
	// shortcut: a committed hook without its call-through cannot be undone before unload; the SDK promises it exists
	if (m->getInlineHookOriginal(g_context, tx, op, &original) != D2RL::Mutations::Result::Success || original == nullptr) {
		plog::Error("%s: committed, but the loader gave no call-through", what);
		g_unsafe = true;
		return false;
	}
	g_selectOriginal = reinterpret_cast<SelectFn>(original);
	return true;
}

auto InstallLeft(const D2RL::MutationService* m) noexcept -> bool {
	const uint8_t* slots[2] {};
	if (!ResolveServer() || g_select.at == nullptr || !FindTickSlots(slots)) {
		return false;
	}
	// Entry hook (CMP R8D,5 / JE rel32); a refused relocation falls back to the next instruction, which is where
	// skill 5 never arrives (vanilla returns at once for it)
	bool restored = true;
	if (TryLeft(m, slots, g_select.at, 10, "skill select", &restored)) {
		return true;
	}
	// Only when the first attempt left nothing behind, and only over the game's own bytes: another plugin's hook may sit there
	static constexpr uint8_t Body[] = {0x44, 0x89, 0x4C, 0x24, 0x20, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x40};
	if (!restored || std::memcmp(g_select.at + 10, Body, sizeof(Body)) != 0) {
		return false;
	}
	g_selectWhere = "body";
	return TryLeft(m, slots, g_select.at + 10, sizeof(Body), "skill select body", &restored);
}

// One inline hook in its own transaction; `original` gets the call-through
auto HookFunction(const D2RL::MutationService* m, const uint8_t* at, size_t expectedSize, void* target, void** original, const char* what) noexcept
    -> bool {
	D2RL::Mutations::TransactionHandle tx = D2RL::Mutations::InvalidTransactionHandle;
	if (m->beginTransaction(g_context, &tx) != D2RL::Mutations::Result::Success) {
		return false;
	}
	D2RL::Mutations::OperationHandle op = D2RL::Mutations::InvalidOperationHandle;
	if (!StageHook(m, tx, at, expectedSize, target, &op, what)) {
		m->cancelTransaction(g_context, tx);
		return false;
	}
	bool restored = true;
	void* call = nullptr;
	if (!Commit(m, tx, what, &restored)) {
		return false;
	}
	if (m->getInlineHookOriginal(g_context, tx, op, &call) != D2RL::Mutations::Result::Success || call == nullptr) {
		plog::Error("%s: committed, but the loader gave no call-through", what);
		g_unsafe = true;
		return false;
	}
	*original = call;
	return true;
}

auto InstallMoveOnly(const D2RL::MutationService* m) noexcept -> bool {
	if (g_click.at == nullptr || g_engine.auraMask == nullptr) {
		return false;
	}
	const uint8_t* usable = lca::CallTarget(g_click.at + 0x50);
	// The call must still reach the game's own function (another plugin may have redirected it)
	if (!MatchesCode(usable, UsableBytes)) {
		plog::Warn("move-only clicks: the world click's usable check is not the game's (another plugin changed it)");
		return false;
	}
	g_clickReturn = g_click.at + 0x55;
	return HookFunction(m, usable, 5, reinterpret_cast<void*>(&UsableHook), reinterpret_cast<void**>(&g_usableOriginal), "move-only clicks");
}

auto InstallController(const D2RL::MutationService* m) noexcept -> bool {
	if (g_bound.at == nullptr || g_client.at == nullptr || g_clientSkill.at == nullptr || g_engine.auraMask == nullptr) {
		return false;
	}
	const uint8_t* slot = lca::CallTarget(g_client.at + 0x1b);
	const uint8_t* unit = lca::CallTarget(g_client.at + 0x22);
	if (!MatchesCode(slot, LocalSlotBytes) || !MatchesCode(unit, ClientUnitBytes)) {
		plog::Warn("controller auras: local client lookup calls do not match the game");
		return false;
	}
	g_localSlot = reinterpret_cast<LocalSlotFn>(slot);
	g_clientUnit = reinterpret_cast<ClientUnitFn>(unit);
	g_clientSkillForId = reinterpret_cast<ClientSkillFn>(g_clientSkill.at);
	return HookFunction(m, g_bound.at, 15, reinterpret_cast<void*>(&BoundHook), reinterpret_cast<void**>(&g_boundOriginal), "controller auras");
}

}  // namespace

auto InstallAuras(const D2RL::PluginContext* context, const lca::Settings& settings, char* report, size_t reportSize) noexcept -> bool {
	g_context = context;
	g_settings = settings;
	char missing[200] = "";
	for (Site* site : {&g_tick, &g_rearm, &g_select, &g_click, &g_bound}) {
		FindSite(context->exeBase, *site, missing, sizeof(missing));
	}
	if (settings.leftSlotAuras && settings.controllerAuras) {
		for (Site* site : {&g_client, &g_clientSkill}) {
			FindSite(context->exeBase, *site, missing, sizeof(missing));
		}
	}
	// The aura mask is read from the tick site; move-only needs it too
	if (g_tick.at != nullptr) {
		int32_t disp = 0;
		std::memcpy(&disp, g_tick.at - TickSkip + 0x94 + 2, sizeof(disp));
		const uint8_t* mask = g_tick.at - TickSkip + 0x94 + 6 + disp;  // test byte ptr [rip+mask], cl
		g_engine.auraMask = InImage(mask, 1, false) ? mask : nullptr;
	}
	const D2RL::MutationService* m = Mutations();
	if (m == nullptr) {
		std::snprintf(report, reportSize, "off: no MutationService in this D2RLoader");
		std::snprintf(g_report, sizeof(g_report), "%s", report);
		return true;
	}
	g_leftOn = settings.leftSlotAuras && InstallLeft(m);
	g_moveOn = settings.moveOnlyClicks && InstallMoveOnly(m);
	// Keeping a left aura selected is only useful when its timer runs
	g_padOn = g_leftOn && settings.controllerAuras && InstallController(m);
	std::snprintf(report, reportSize, "left slot auras %s (select hook at %s), single emanation %s, move-only clicks %s, controller auras %s%s%s",
	              g_leftOn ? "on" : "off", g_selectWhere, g_leftOn && settings.singleEmanation ? "on" : "off",
	              g_moveOn ? "on" : "off", g_padOn ? "on" : "off", missing[0] != '\0' ? "; signatures not found: " : "", missing);
	std::snprintf(g_report, sizeof(g_report), "%s", report);
	return !g_unsafe;
}

void AurasStatus(char* out, size_t size) noexcept {
	std::snprintf(out, size, "%s | left aura starts %u, ticks %u, casts %u, stops %u; walk clicks %u; controller keeps %u; faults %u", g_report,
	              g_starts.load(), g_ticks.load(), g_casts.load(), g_stops.load(), g_walks.load(), g_pads.load(), g_faults.load());
}
