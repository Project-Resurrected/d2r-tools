#include "portal.h"


#include "map_sync.h"
#include "maze_hooks.h"
#include "outdoor_hooks.h"
#include "scan.h"

#include "cartographer_open_extra_v1.h"
#include "core/consume_patch.h"
#include "core/part_signatures.h"
#include "core/request.h"
#include "core/sig.h"
#include "core/text.h"
#include "openextra/openextra.h"
#include "engine/stat_apply.h"
#include "engine/item_stats.h"
#include "engine/event_apply.h"
#include "engine/game_memory.h"
#include "engine/map_names.h"
#include "engine/map_lighting.h"
#include "engine/map_panel.h"
#include "engine/level_row.h"
#include "engine/arena_service.h"
#include "engine/auto_check.h"
#include "engine/automap_reset.h"
#include "log.h"
#include "hookguard.h"
#include "steer.h"

#include <D2RLPlugin/mutations.h>
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <map>
#include <mutex>

namespace carto {

namespace {

// --- Engine facts. Offsets are into D2R's own structures (build 93847); each one is recorded with its evidence in
// docs/reverse-engineering/cartographer.md (the index). The functions are found by signature, never by address.
constexpr int GameDifficultyOffset = 0x104;  // uint8: 0 Normal, 1 Nightmare, 2 Hell
constexpr int GameDataFlagOffset = 0x106;    // uint8: the first argument of the item record lookup
constexpr int GameCountersOffset = 0x1aac8;  // per-game counters (key -> int)
constexpr int RecordCodeOffset = 0x80;       // uint32: the item code, four letters
constexpr int RecordSpellOffset = 0x94;      // int32: misc.txt pSpell
constexpr int32_t MapSpell = 16;             // free in vanilla D2R
constexpr int RecordSpellIconOffset = 0x144; // int8: misc.txt spellicon; the client starts its item cursor for 0 to 9 (docs/reverse-engineering/cartographer/27-item-cursor-in-game.md)
constexpr int32_t RecordScanCap = 16384;     // upper bound for the item record walk
constexpr uint32_t OpenKey = 0x4d415053;     // 'MAPS': the game counter that allows one opening per game
constexpr uint32_t ExtraKey = 0x4d415058;    // 'MAPX': maps opened by cartographer.open-extra.v1 (the plugin bumps it; the engine never checks it)
// The CreatePortal and SetPortalDest calls inside OpenRedPortal, with the entry bytes Part 0 recorded (docs/reverse-engineering/cartographer/38-open-extra-portal.md).
constexpr uint32_t CreatePortalCallOffset = 0xf8;
constexpr uint32_t SetPortalDestCallOffset = 0x12a;
constexpr uint8_t CreatePortalEntry[] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x68, 0x20, 0x56, 0x57, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x50};
constexpr uint8_t SetPortalDestEntry[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x0F, 0xB6, 0xFA, 0x48, 0x8B, 0xD9};
constexpr int32_t StatLevel = 12;
constexpr int32_t HarrogathId = 109;
constexpr int32_t CantDoThat = 0x15;
constexpr int UnitTypeOffset = 0x00;        // int32: 0 for a player
constexpr int UnitIdOffset = 0x08;          // uint32: the unit id (quick-npc.md section 6)
constexpr uint32_t NoPlayer = 0xffffffffu;  // no local player known
constexpr uint64_t RequestLifeMs = 10000;   // a console request not served within this long is dropped

struct Game;
struct Unit;

using CheckFn = uint64_t (*)(Game*, Unit*, Unit*, Unit*) noexcept;
using UseFn = void (*)(Game*, Unit*, Unit*, Unit*) noexcept;
using ItemRecordFn = const uint8_t* (*)(uint32_t dataFlag, int32_t row) noexcept;
using UnitRoomFn = void* (*)(Unit*) noexcept;
using RoomLevelFn = int32_t (*)(void* room) noexcept;
using ClientMessageFn = void (*)(Unit* player, int32_t message, Unit* from) noexcept;
using OpenRedPortalFn = int32_t (*)(Game*, Unit* player, uint32_t key, int32_t level, int32_t max) noexcept;
using GameCounterFn = int32_t* (*)(uint8_t* counters, uint32_t* key) noexcept;
using UnitStatFn = int32_t (*)(Unit*, int32_t stat, int32_t index) noexcept;
using UnitCoordsFn = void (*)(Unit*, int32_t* xy) noexcept;
using FindFreeSpotFn = void (*)(Game*, void* room, int32_t* xy, uint32_t, uint32_t, void** found, uint64_t, int32_t) noexcept;
using PlayerTickFn = uint64_t (*)(Game*, Unit*) noexcept;
using CreatePortalFn = int32_t (*)(Game*, Unit* player, void* room, int32_t x, int32_t y, int32_t level, Unit** object, int32_t objectId, int32_t, int32_t) noexcept;
using SetPortalDestFn = void (*)(Unit* object, int32_t levelByte) noexcept;

enum PartId { ItemSpellCheck, ItemSpellUse, ItemRecord, UnitRoom, RoomLevelId, ClientMessage, OpenRedPortal, GameCounter, UnitStat, UnitCoords, FindFreeSpot, PlayerTick, PartCount };

Part g_parts[PartCount] = {
	{"ItemSpellCheck", sig::ItemSpellCheck, 15, true, nullptr, {}, {}},
	{"ItemSpellUse", sig::ItemSpellUse, 14, true, nullptr, {}, {}},
	{"ItemRecord", sig::ItemRecord, 0, true, nullptr, {}, {}},
	{"UnitRoom", sig::UnitRoom, 0, true, nullptr, {}, {}},
	{"RoomLevelId", sig::RoomLevelId, 0, true, nullptr, {}, {}},
	{"ClientMessage", sig::ClientMessage, 0, true, nullptr, {}, {}},
	{"OpenRedPortal", sig::OpenRedPortal, 0, true, nullptr, {}, {}},
	{"GameCounter", sig::GameCounter, 0, true, nullptr, {}, {}},
	{"UnitStat", sig::UnitStat, 0, true, nullptr, {}, {}},
	{"UnitCoords", sig::UnitCoords, 0, false, nullptr, {}, {}},
	{"FindFreeSpot", sig::FindFreeSpot, 0, false, nullptr, {}, {}},
	// Not needed by the map item: only the console command waits on it. Build 93847: the player mana step
	// (game, player), run once per frame for every live player (docs/reverse-engineering/cartographer/03-phase1-parts.md).
	{"PlayerTick", sig::PlayerTick, 14, false, nullptr, {}, {}},
};

std::mutex g_lock;
std::shared_ptr<const Tables> g_tables;
std::atomic<uint32_t> g_iconsCleared{0};  // bit per data bank whose map rows have spellicon -1 this process (never restored)
const MapDef* g_pending = nullptr;  // chosen at the check, used at the use; kept alive by g_pendingTables
std::shared_ptr<const Tables> g_pendingTables;
enum class Verdict { None, Map, Plain };  // what the check decided for g_pendingItem: opens a map, or goes to the game
Verdict g_verdict = Verdict::None;
const void* g_pendingGame = nullptr;    // the game, player and item the check decided for: the use must be the same
const void* g_pendingPlayer = nullptr;
const void* g_pendingItem = nullptr;
std::atomic<bool> g_live{false};
const D2RL::PluginContext* g_context = nullptr;
std::vector<SignatureOverride> g_overrides;  // kept for RescanPortal
bool g_hooksIn = false;                      // both item hooks were installed at load; they pass through until g_live
std::atomic<bool> g_keepOnFail{false};       // the UseConsume patch is in: a map use that opened nothing keeps its item (#592)
// The item-use handler's removal test right after its ItemSpellUse call (consume_patch.h); patched, never hooked.
Part g_useConsume = {"UseConsume", UseConsumeSignature, 0, false, nullptr, {}, {}};
CheckFn g_checkOriginal = nullptr;
UseFn g_useOriginal = nullptr;
PlayerTickFn g_tickOriginal = nullptr;
OpenRequest g_request;                     // the console's request; guarded by g_lock
std::atomic<bool> g_whereRequested{false};  // `cartographer where`: the next tick of the local player logs its position
std::atomic<bool> g_extraRequested{false};  // `cartographer open-extra`: the next tick of the local player opens a second map beside it
const uint8_t* g_createPortal = nullptr;    // OpenRedPortal's CreatePortal call (derived, ResolveExtraCalls); null when not found
const uint8_t* g_setPortalDest = nullptr;   // OpenRedPortal's SetPortalDest call (derived, ResolveExtraCalls)
// Guarded by g_lock: the slot levels with a map open in this game (level -> its monster level), and each source level's extra destination.
std::map<int, int> g_openedLevels;
std::map<int, int> g_extraFrom;
std::atomic<bool> g_requested{false};      // g_request has something to serve: the per-frame hook reads only this
std::atomic<bool> g_consoleLive{false};    // the tick hook and the game events are in
std::atomic<uint32_t> g_localPlayer{NoPlayer};  // unit id of the local player (LocalPlayerReady), else NoPlayer
std::atomic<bool> g_tickSeen{false};            // the tick hook has run in this game: this process has a server
bool g_installed = false;                       // InstallPortal ran to the end
std::atomic<bool> g_firstLogged{false};         // the first player the tick saw this game has been logged

// Forgets the check-to-use state. g_lock must be held.
void ClearPending() noexcept {
	g_pending = nullptr;
	g_pendingTables.reset();
	g_verdict = Verdict::None;
	g_pendingGame = g_pendingPlayer = g_pendingItem = nullptr;
}

auto NowMs() noexcept -> uint64_t {
	return GetTickCount64();
}

template <typename Fn>
auto Call(PartId id) noexcept -> Fn {
	return reinterpret_cast<Fn>(const_cast<uint8_t*>(g_parts[id].address));
}

// --- The game's own helpers ----------------------------------------------------------------------------------------

auto CodeOf(Game* game, Unit* item, const uint8_t** record) noexcept -> std::string {
	const int32_t row = At<int32_t>(item, UnitClassOffset);
	*record = Call<ItemRecordFn>(ItemRecord)(At<uint8_t>(game, GameDataFlagOffset), row);
	if (*record == nullptr) {
		return {};
	}
	char code[5] = {};
	std::memcpy(code, *record + RecordCodeOffset, 4);
	return Trim(code);
}

auto PlayerLevelId(Unit* player) noexcept -> int32_t {
	void* room = Call<UnitRoomFn>(UnitRoom)(player);
	return room != nullptr ? Call<RoomLevelFn>(RoomLevelId)(room) : -1;
}

auto Counter(Game* game, uint32_t key) noexcept -> int32_t {
	const int32_t* counter = Call<GameCounterFn>(GameCounter)(reinterpret_cast<uint8_t*>(game) + GameCountersOffset, &key);
	return counter != nullptr ? *counter : 0;
}

auto Openings(Game* game) noexcept -> int32_t {
	return Counter(game, OpenKey);
}

// Every map open in this game: the item and console opens ('MAPS') and the extra opens ('MAPX'). Numbers each map's opening.
auto AllOpenings(Game* game) noexcept -> int32_t {
	return Counter(game, OpenKey) + Counter(game, ExtraKey);
}

// True when [p, p + size) lies inside one of the executable sections (`ranges`, from CodeRanges). Checked before any byte of a
// derived target is read, so a body that moved on another build cannot make the load read unmapped memory.
auto InCode(const uint8_t* p, size_t size, const CodeRange* ranges, int count) noexcept -> bool {
	const uintptr_t start = reinterpret_cast<uintptr_t>(p);
	for (int i = 0; i < count; ++i) {
		const uintptr_t base = reinterpret_cast<uintptr_t>(ranges[i].start);
		if (start >= base && start + size <= base + ranges[i].size) {
			return true;
		}
	}
	return false;
}

// The target of the call at `fn + offset` (an E8 rel32), or null unless the call and its target lie in the executable sections and
// the target starts with the `entry` bytes. A derived address: found from OpenRedPortal's own code, never a fixed RVA (owner rule: signatures only).
auto CallTarget(const uint8_t* fn, uint32_t offset, const uint8_t* entry, size_t size, const CodeRange* ranges, int count) noexcept -> const uint8_t* {
	if (fn == nullptr || !InCode(fn + offset, 5, ranges, count)) {
		return nullptr;
	}
	if (fn[offset] != 0xE8) {
		return nullptr;
	}
	int32_t rel = 0;
	std::memcpy(&rel, fn + offset + 1, sizeof(rel));
	const uint8_t* target = fn + offset + 5 + rel;
	if (!InCode(target, size, ranges, count)) {
		return nullptr;
	}
	return std::memcmp(target, entry, size) == 0 ? target : nullptr;
}

// Sets g_createPortal and g_setPortalDest from OpenRedPortal's code. Called at install and at RescanPortal; logs each result.
void ResolveExtraCalls(const CodeRange* ranges, int count) noexcept {
	const uint8_t* open = g_parts[OpenRedPortal].address;
	g_createPortal = CallTarget(open, CreatePortalCallOffset, CreatePortalEntry, sizeof(CreatePortalEntry), ranges, count);
	g_setPortalDest = CallTarget(open, SetPortalDestCallOffset, SetPortalDestEntry, sizeof(SetPortalDestEntry), ranges, count);
	plog::Info("part CreatePortal (derived from OpenRedPortal): %s", g_createPortal != nullptr ? "found" : "off: the call does not match its recorded bytes");
	plog::Info("part SetPortalDest (derived from OpenRedPortal): %s", g_setPortalDest != nullptr ? "found" : "off: the call does not match its recorded bytes");
}

// OpenRedPortal's own spot search, so a refusal does not use the map up. Without the two helpers, assume a spot.
auto SpotFree(Game* game, Unit* player) noexcept -> bool {
	if (g_parts[UnitCoords].address == nullptr || g_parts[FindFreeSpot].address == nullptr) {
		return true;
	}
	void* room = Call<UnitRoomFn>(UnitRoom)(player);
	if (room == nullptr) {
		return false;
	}
	int32_t xy[2] = {};
	Call<UnitCoordsFn>(UnitCoords)(player, xy);
	void* found = nullptr;
	Call<FindFreeSpotFn>(FindFreeSpot)(game, room, xy, 3, 0x400, &found, 5, 100);
	return found != nullptr;
}

// The red portal to `level`, placed beside `nearUnit` (any unit: its room and position are read). What OpenRedPortal does after its
// town and counter checks, without them: OpenRedPortal only opens in town. Counts the open in ExtraKey, so AllOpenings numbers it. Game thread only.
auto OpenPortalBeside(Game* game, Unit* player, Unit* nearUnit, int level) noexcept -> int32_t {
	if (g_createPortal == nullptr || g_setPortalDest == nullptr || g_parts[UnitCoords].address == nullptr || g_parts[FindFreeSpot].address == nullptr ||
	    level < 1 || level > 255) {
		return 0;
	}
	void* room = Call<UnitRoomFn>(UnitRoom)(nearUnit);
	if (room == nullptr) {
		return 0;
	}
	int32_t xy[2] = {};
	Call<UnitCoordsFn>(UnitCoords)(nearUnit, xy);
	void* found = nullptr;
	Call<FindFreeSpotFn>(FindFreeSpot)(game, room, xy, 3, 0x400, &found, 5, 100);
	if (found == nullptr) {
		return 0;
	}
	Unit* object = nullptr;
	if (reinterpret_cast<CreatePortalFn>(const_cast<uint8_t*>(g_createPortal))(game, player, found, xy[0], xy[1], level, &object, 0x3c, 0, 1) == 0 || object == nullptr) {
		return 0;
	}
	reinterpret_cast<SetPortalDestFn>(const_cast<uint8_t*>(g_setPortalDest))(object, level & 0xff);
	uint32_t key = ExtraKey;
	++*Call<GameCounterFn>(GameCounter)(reinterpret_cast<uint8_t*>(game) + GameCountersOffset, &key);
	return 1;
}

// What the gates look at, read from the game for this player. Game thread only.
auto GateStateOf(Game* game, Unit* player) noexcept -> GateState {
	GateState state;
	state.difficulty = At<uint8_t>(game, GameDifficultyOffset);
	state.charLevel = Call<UnitStatFn>(UnitStat)(player, StatLevel, 0);
	state.areaId = PlayerLevelId(player);
	state.townId = HarrogathId;
	state.openings = Openings(game);
	state.spotFree = SpotFree(game, player);
	return state;
}

void Tell(const std::string& text) noexcept {
	plog::Debug("%s", text.c_str());
	if (g_context != nullptr) {
		g_context->WriteConsoleMessage(text.c_str());
	}
}

// The map is open: reads its properties off the item and starts applying them (stat_apply.cpp). Never lets a failure reach the game.
void StartMapStats(const MapDef& map, const std::shared_ptr<const Tables>& tables, Game* game,
                   const std::vector<cartographer::statplan::ItemStat>& itemStats = {}, int densityBonus = 0, bool unidentified = false) noexcept {
	try {
		StatApplyMapOpened(map, tables, static_cast<uint32_t>(AllOpenings(game)), itemStats, densityBonus, unidentified);
		if (tables != nullptr) {
			MapLightingMapOpened(map, SlotLevel(tables->slots, MapSlotName(map)));
		}
	} catch (...) {
		plog::Error("drawing the map's stats failed; '%s' opens without them", map.name.c_str());
	}
}

// The map is open: decides its event and arms the entry message (event_apply.cpp). Never lets a failure reach the game.
void StartMapEvents(const MapDef& map, const std::shared_ptr<const Tables>& tables, Game* game, Unit* player, int level, bool maze) noexcept {
	try {
		EventsMapOpened(map, tables, At<uint32_t>(player, UnitIdOffset), static_cast<uint32_t>(AllOpenings(game)), level, maze, player);
	} catch (...) {
		plog::Error("deciding the map's event failed; '%s' opens without one", map.name.c_str());
	}
}

// The map is open: tells the clients that have said hello which map it is (map_sync.cpp). Never lets a failure reach the game.
void NoteMapOpenedForClients(const MapDef& map, const Tables& tables, Game* game, int level, bool maze) noexcept {
	try {
		const bool outdoor = MapIsOutdoor(map);
		MapSyncMapOpened(map, tables, level, AllOpenings(game), maze, maze ? MazeOpenSeed(level) : outdoor ? OutdoorOpenSeed(level) : 0, outdoor);
	} catch (...) {
		plog::Error("telling the clients about '%s' failed", map.name.c_str());
	}
}

// A Cave or Crypt map opens through the Maze slot and is built by the maze steering hooks.
auto IsMazeMap(const MapDef& map) noexcept -> bool {
	return MapIsMaze(map);
}

// A Jungle map opens through the Outdoor slot and is built by the outdoor build hook.
auto IsOutdoorMap(const MapDef& map) noexcept -> bool {
	return MapIsOutdoor(map);
}

auto SlotNameFor(const MapDef& map) noexcept -> const char* {
	return MapSlotName(map);
}

// What stops an outdoor map from opening, or empty: a part or hook is missing, the Outdoor slot row is
// refused (a vanilla level, not Act 5) or has another LevelType or DrlgType than the tileset needs.
auto OutdoorProblem(const MapDef& map, const Tables& tables) -> std::string {
	if (!OutdoorBuildLive()) {
		return "Cartographer: the outdoor build is not running, so " + map.tileset + " maps cannot be built. Run 'cartographer check' and see the plugin log.";
	}
	for (const Slot& slot : tables.slots) {
		if (EqualsNoCase(slot.name, MapSlotName(map))) {
			if (const std::string refusal = OutdoorSlotRefusal(slot); !refusal.empty()) {
				return "Cartographer: " + refusal + ", so " + map.tileset + " maps cannot be built. Run tools\\install.ps1 and restart the game.";
			}
		}
	}
	const std::string problem = OutdoorSlotProblem(map, tables.slots);
	return problem.empty() ? problem : "Cartographer: " + problem;
}

// What stops a map from opening before the gates, or empty. `level` is the map's slot level (-1: not installed).
auto SlotProblem(const MapDef& map, const Tables& tables, int level) -> std::string {
	if (level <= 0) {
		return std::string("Cartographer: the ") + SlotNameFor(map) + " slot is not installed or was refused. Run tools\\install.ps1, see cartographer-report.txt, then restart the game.";
	}
	if (IsOutdoorMap(map)) {
		if (const std::string problem = OutdoorProblem(map, tables); !problem.empty()) {
			return problem;
		}
		if (OutdoorSlotBuilt(level)) {
			return "Cartographer: an outdoor level was already built (or is being built) in this game, so " + map.name + " cannot be opened now. Leave the game and start a new one.";
		}
		return {};
	}
	if (IsMazeMap(map) && !MazeSteeringLive()) {
		return "Cartographer: the maze steering is off, so " + map.tileset + " maps cannot be built. Run 'cartographer check' and see the plugin log.";
	}
	if (IsMazeMap(map)) {
		if (const std::string problem = MazeTilesetProblem(map, tables); !problem.empty()) {
			return problem;
		}
		if (MazeSlotBuilt(level)) {
			return std::string("Cartographer: a maze level was already built (or is being built) in this game, so " + map.name + " cannot be opened now. Leave the game and start a new one.");
		}
		return {};
	}
	return {};
}

// Opens `map` through its slot. A maze map hands its plan to the maze hooks first; if the game then opens no portal, the plan is dropped.
// `refusal` is set, with the portal not opened, when an outdoor map's plan cannot be made.
// `nearUnit` (optional, the extra open): the portal is placed beside that unit by OpenPortalBeside, not by OpenRedPortal (town only, counted in 'MAPS').
auto OpenMapPortal(Game* game, Unit* player, const MapDef& map, const Tables& tables, int level, std::string* refusal, bool* shapedOut = nullptr,
                   Unit* nearUnit = nullptr) noexcept -> int32_t {
	const bool maze = IsMazeMap(map);
	const bool outdoor = IsOutdoorMap(map);
	if (maze) {
		MazeMapOpened(map, tables, NowMs() ^ static_cast<uint64_t>(reinterpret_cast<uintptr_t>(game)));
	}
	if (outdoor) {
		OutdoorMapOpened(map, tables, NowMs() ^ static_cast<uint64_t>(reinterpret_cast<uintptr_t>(game)));
		// The plan is made now (and cached for the build), so a map that cannot be planned is refused before a portal exists.
		*refusal = OutdoorPlanProblem(level);
		if (!refusal->empty()) {
			OutdoorMapCancelled(level);
			return 0;
		}
	}
	// The map's own name goes into the slot row before the portal exists, so no reader sees the old text first.
	const bool named = MapNamesBeforeOpen(map, tables, level, At<uint8_t>(game, GameDataFlagOffset));
	// The map's monster columns go into the same row and the level's region record, for the same reason. The slot level is looked up
	// again from the slots table, so the writer checks it against the level it was given.
	const bool shaped = LevelRowBeforeOpen(map, level, SlotLevel(tables.slots, SlotNameFor(map)), game, At<uint8_t>(game, GameDataFlagOffset));
	const uint32_t key = nearUnit != nullptr ? ExtraKey : OpenKey;
	const int32_t before = Counter(game, key);
	const int32_t native = nearUnit != nullptr ? OpenPortalBeside(game, player, nearUnit, level) : Call<OpenRedPortalFn>(OpenRedPortal)(game, player, OpenKey, level, 1);
	const int32_t after = Counter(game, key);
	const int32_t opened = PortalOpened(native, before, after) ? 1 : 0;
	// One line per open, after the native call: "opened" only once a portal exists (#589).
	const uint64_t seed = maze ? MazeOpenSeed(level) : outdoor ? OutdoorOpenSeed(level) : 0;
	if (opened != 0) {
		plog::Info("map '%s' (%s, %s, %s) opened: portal to level %d, seed %llu, counter %d -> %d", map.name.c_str(), map.tileset.c_str(), map.shape.c_str(), map.size.c_str(), level,
		           static_cast<unsigned long long>(seed), before, after);
	} else {
		plog::Warn("map '%s' (%s, %s, %s) not opened: the game made no portal to level %d (native result %d, counter %d -> %d, seed %llu); nothing is counted as open and the plan is dropped",
		           map.name.c_str(), map.tileset.c_str(), map.shape.c_str(), map.size.c_str(), level, native, before, after, static_cast<unsigned long long>(seed));
	}
	if (shapedOut != nullptr) {
		*shapedOut = shaped && opened != 0;
	}
	if (named && opened == 0) {
		MapNamesOpenFailed(level);
	}
	if (opened == 0) {  // also when nothing was written (the unique pace is armed even then)
		LevelRowOpenFailed(level);
	}
	if (maze && opened == 0) {
		MazeMapCancelled(level);
	}
	if (outdoor && opened == 0) {
		OutdoorMapCancelled(level);
	}
	return opened;
}

// The client starts the identify-style item cursor on a right-click for any item whose misc.txt spellicon is 0 to 9 (note 27).
// A map row cloned from isc keeps 0, so a second map used while one is open shows the cursor. Setting spellicon to -1 is the
// verified fix (the owner confirmed it from misc.txt); this does the same in memory for rows a modder has not fixed. The item
// record lookup takes a data flag that picks one of up to four record tables (the game's own flag, game+0x106), so the walk
// covers the table the running game uses. Only rows whose item code a Maps table row names are touched: any other pSpell 16 row
// is not ours and keeps the game's check. The write is process-wide and is never restored. Static analysis only: not run in game.
void ClearMapItemCursor(Game* game) noexcept {
	if (game == nullptr || !g_parts[ItemRecord].status.on || g_parts[ItemRecord].address == nullptr) {
		return;
	}
	const uint8_t flag = At<uint8_t>(game, GameDataFlagOffset);
	if (flag >= 4) {
		return;  // the lookup asserts on a flag of 4 or more
	}
	const uint32_t bit = 1u << flag;
	if ((g_iconsCleared.load(std::memory_order_relaxed) & bit) != 0) {
		return;
	}
	std::shared_ptr<const Tables> tables;
	{
		std::lock_guard<std::mutex> lock(g_lock);
		tables = g_tables;
	}
	if (tables == nullptr) {
		return;
	}
	int changed = 0;
	int failed = 0;
	int32_t rows = 0;
	for (; rows < RecordScanCap; ++rows) {
		const uint8_t* record = Call<ItemRecordFn>(ItemRecord)(flag, rows);
		if (record == nullptr) {
			break;
		}
		if (At<int32_t>(record, RecordSpellOffset) != MapSpell || At<uint8_t>(record, RecordSpellIconOffset) >= 10) {
			continue;
		}
		char code[5] = {};
		std::memcpy(code, record + RecordCodeOffset, 4);
		if (FindMapByItem(tables->maps, Trim(code)) == nullptr) {
			continue;
		}
		const uint8_t minusOne = 0xff;
		if (WriteGame(const_cast<uint8_t*>(record) + RecordSpellIconOffset, &minusOne, 1)) {
			++changed;
		} else {
			++failed;
		}
	}
	if (rows > 0) {
		g_iconsCleared.fetch_or(bit);
		plog::Info("map items: spellicon set to -1 on %d map item row(s) of %d in data bank %u (%d write(s) failed)", changed, rows, static_cast<unsigned>(flag), failed);
	}
}

// --- The hooks ---------------------------------------------------------------------------------------------------------

auto OffPartsList() -> std::string {
	std::string out;
	for (const Part& part : g_parts) {
		if (part.required && !part.status.on) {
			out += (out.empty() ? "" : ", ") + std::string(part.name);
		}
	}
	return out.empty() ? "none" : out;
}


std::atomic<bool> g_noMapLogged{false};  // a map-spell item matched no map: logged once per process
std::atomic<bool> g_offUseLogged{false};  // a map use fell through to the game while the portal was off: logged once per process

// Logs once when a map item is used while the portal is off (the game then runs its plain use, a Town Portal).
void LogOffMapUse(Game* game, Unit* item) noexcept {
	if (g_offUseLogged.load(std::memory_order_relaxed) || game == nullptr || item == nullptr) {
		return;
	}
	// Read the address once: 'cartographer check' re-resolves the parts on the console thread.
	const uint8_t* recordAddress = g_parts[ItemRecord].address;
	if (recordAddress == nullptr) {
		return;
	}
	const int32_t row = At<int32_t>(item, UnitClassOffset);
	const uint8_t* record = reinterpret_cast<ItemRecordFn>(const_cast<uint8_t*>(recordAddress))(At<uint8_t>(game, GameDataFlagOffset), row);
	if (record != nullptr && At<int32_t>(record, RecordSpellOffset) == MapSpell && !g_offUseLogged.exchange(true)) {
		plog::Warn("a map item was used while the portal is off, so the game ran its plain use; parts still off: %s", OffPartsList().c_str());
	}
}

auto SpellCheckHook(Game* game, Unit* player, Unit* item, Unit* target) noexcept -> uint64_t {
	if (!g_live.load()) {
		return g_checkOriginal != nullptr ? g_checkOriginal(game, player, item, target) : 0;  // the portal is off: the game's own check
	}
	const uint8_t* record = nullptr;
	const std::string code = game != nullptr && player != nullptr && item != nullptr ? CodeOf(game, item, &record) : std::string();
	if (record == nullptr || At<int32_t>(record, RecordSpellOffset) != MapSpell) {
		return g_checkOriginal(game, player, item, target);
	}
	std::shared_ptr<const Tables> tables;
	{
		std::lock_guard<std::mutex> lock(g_lock);
		tables = g_tables;
	}
	{
		// Any earlier verdict is stale from here on: only a check that decides below sets it again.
		std::lock_guard<std::mutex> lock(g_lock);
		ClearPending();
	}
	const MapDef* map = tables != nullptr ? FindMapByItem(tables->maps, code) : nullptr;
	const int level = tables != nullptr && map != nullptr ? SlotLevel(tables->slots, SlotNameFor(*map)) : -1;
	const auto refuse = [&](const std::string& text) -> uint64_t {
		Tell(text);
		Call<ClientMessageFn>(ClientMessage)(player, CantDoThat, player);
		return 0;
	};
	if (map == nullptr && tables != nullptr) {
		if (const SkippedMap* skipped = FindSkippedByItem(tables->skippedMaps, code)) {
			plog::Warn("%s", SkippedMapLog(*skipped).c_str());
			return refuse(SkippedMapText(*skipped));  // refused, so the item is not used up
		}
	}
	if (map == nullptr) {
		if (!g_noMapLogged.exchange(true)) {
			// A map-spell item is a map item by construction: no row for its code is a table or setup problem. Log only.
			plog::Warn("an item with the map spell (code '%s') matches no map, so the game ran its plain use; tables loaded: %s, maps in them: %d", code.c_str(),
			           tables != nullptr ? "yes" : "no", tables != nullptr ? static_cast<int>(tables->maps.size()) : 0);
		}
		{
			// Recorded, so the use goes to the game as well even if a map for this code is added in between.
			std::lock_guard<std::mutex> lock(g_lock);
			g_verdict = Verdict::Plain;
			g_pendingGame = game;
			g_pendingPlayer = player;
			g_pendingItem = item;
		}
		return g_checkOriginal(game, player, item, target);  // no map names this item: it is not a map item, so the game's own check
	}
	if (const std::string problem = SlotProblem(*map, *tables, level); !problem.empty()) {
		return refuse(problem);
	}
	const GateState state = GateStateOf(game, player);
	const Gate gate = CheckGates(*map, state);
	if (gate != Gate::Open) {
		return refuse(RefusalText(gate, *map, state));
	}
	{
		std::lock_guard<std::mutex> lock(g_lock);
		g_pendingTables = tables;
		g_pending = map;
		g_verdict = Verdict::Map;
		g_pendingGame = game;
		g_pendingPlayer = player;
		g_pendingItem = item;
	}
	return 1;
}

// Returns the byte the patched handler reads (consume_patch.h): UseConsumeRemove lets the game remove the item as before, UseConsumeKeep leaves it
// (a map item that opened nothing). Without the patch the game ignores it and always removes the item.
auto SpellUseHook(Game* game, Unit* player, Unit* item, Unit* target) noexcept -> uint64_t {
	if (!g_live.load()) {
		LogOffMapUse(game, item);
		if (g_useOriginal != nullptr) {
			g_useOriginal(game, player, item, target);  // the portal is off: the game's own use
		}
		return UseConsumeRemove;
	}
	const uint8_t* record = nullptr;
	const std::string code = game != nullptr && player != nullptr && item != nullptr ? CodeOf(game, item, &record) : std::string();
	if (record == nullptr || At<int32_t>(record, RecordSpellOffset) != MapSpell) {
		g_useOriginal(game, player, item, target);
		return UseConsumeRemove;
	}
	std::shared_ptr<const Tables> tables;
	const MapDef* map = nullptr;
	bool mapItem = false;
	{
		std::lock_guard<std::mutex> lock(g_lock);
		tables = g_pendingTables;
		Verdict verdict = Verdict::None;
		if (g_pendingGame == game && g_pendingPlayer == player && g_pendingItem == item) {
			verdict = g_verdict;
			map = g_pending;
		}
		// The check's verdict decides, both ways, so a reload between check and use cannot turn a map item into a plain
		// one or a plain one into a map item. With no verdict for this use, the tables as they are now decide.
		mapItem = verdict == Verdict::Map     ? map != nullptr
		          : verdict == Verdict::Plain ? false
		                                      : g_tables != nullptr && FindMapByItem(g_tables->maps, code) != nullptr;
		ClearPending();
	}
	if (!mapItem) {
		g_useOriginal(game, player, item, target);  // no map names this item: it is not a map item, so the game's own use
		return UseConsumeRemove;
	}
	if (map == nullptr || tables == nullptr) {
		return UseConsumeKeep;  // the check refused (or did not run, or ran for another game, player or item): nothing opens, so the map stays
	}
	const int level = SlotLevel(tables->slots, SlotNameFor(*map));
	if (const std::string problem = SlotProblem(*map, *tables, level); !problem.empty()) {
		Tell(problem);  // the check passed, so a slot or the steering went away in between
		return UseConsumeKeep;
	}
	plog::Debug("opening '%s' (%s) through level %d", map->name.c_str(), map->tileset.c_str(), level);
	// The item's own stats, read now, before the game uses the item up: the map level and the map's properties (its rare or unique modifiers).
	std::vector<cartographer::statplan::ItemStat> itemStats;
	try {
		std::string note;
		itemStats = ReadMapItemStats(item, &note);
		if (!note.empty()) {
			plog::Warn("item stats: %s", note.c_str());
		}
	} catch (...) {
		plog::Error("reading the map item's stats failed; '%s' opens at its maps.txt Level", map->name.c_str());
		itemStats.clear();
	}
	// The map's level is the item's map-level stat, else the maps.txt Level. Everything the open writes or draws uses this copy.
	MapDef opening = *map;
	const cartographer::statplan::MapLevelPick pick = cartographer::statplan::mapLevelFromItem(itemStats, tables->statIds, map->level);
	opening.level = pick.level;
	const cartographer::statplan::MapRouting areas = cartographer::statplan::itemStatsToProperties(cartographer::statplan::withoutMapLevel(itemStats, tables->statIds), tables->statIds, tables->routes).routing;
	// The AreaLevel area param adds to the map's area level (the level row's monster level, which the game's 0x508f80 reads), cut to 1..255.
	const int levelBonus = areas.area("AreaLevel");
	if (levelBonus != 0) {
		opening.level = cartographer::statplan::levelWithBonus(pick.level, levelBonus);
		plog::Debug("map area level: %d from the item %+d from its affixes = %d", pick.level, levelBonus, opening.level);
	}
	const int uniquesBonus = areas.area("Uniques");
	if (uniquesBonus != 0) {
		opening.uniques = cartographer::statplan::densityWithBonus(map->uniques, uniquesBonus);
		plog::Debug("map uniques: %d%% from maps.txt %+d%% from the item's affixes = %d%%", map->uniques, uniquesBonus, opening.uniques);
	}
	if (!pick.note.empty()) {
		plog::Warn("map level: %s", pick.note.c_str());
	}
	plog::Debug("map level %d (%s)", pick.level, pick.fromItem ? "from the item's stat" : "the maps.txt Level; the item has no usable map-level stat");
	itemStats = cartographer::statplan::withoutMapLevel(itemStats, tables->statIds);
	// pd2-resurrected#1596: an unidentified map gives the Item Quantity bonus and shows only a few of its properties.
	const bool unidentified = !ItemIdentified(item);
	if (unidentified) {
		itemStats = cartographer::statplan::withUnidentifiedBonus(itemStats, tables->statIds);
	}
	// Bonus Density: the sum over the item's affixes (the Density area param of the stat routes) is added to the map's Density (uncapped).
	cartographer::statplan::MapRouting routing = areas;
	StatApplyTestRouting(&routing);
	const int densityBonus = routing.area("Density");
	opening.extraGroups = StatApplyExtraGroups(routing);  // extra_groups (issue #540): written into the region record by the level row hook
	if (densityBonus != 0) {
		opening.density = cartographer::statplan::densityWithBonus(map->density, densityBonus);
		plog::Debug("map density: %d%% from maps.txt %+d%% from the item's affixes = %d%%", map->density, densityBonus, opening.density);
	}
	std::string refusal;
	const int32_t opened = OpenMapPortal(game, player, opening, *tables, level, &refusal);
	if (!refusal.empty()) {
		Tell(refusal);
		return UseConsumeKeep;
	}
	Tell(opened != 0 ? "Cartographer: " + map->name + " is open."
	                 : "Cartographer: the game would not open a portal for " + map->name + (g_keepOnFail.load() ? "; the map was kept." : "."));
	if (opened != 0) {
		{
			std::lock_guard<std::mutex> lock(g_lock);
			g_openedLevels[level] = opening.level;  // cartographer.open-extra.v1 reads the monster level of the source from here
		}
		StartMapStats(opening, tables, game, itemStats, densityBonus, unidentified);
		StartMapEvents(opening, tables, game, player, level, IsMazeMap(*map));
		NoteMapOpenedForClients(*map, *tables, game, level, IsMazeMap(*map));
	}
	return opened != 0 ? UseConsumeRemove : UseConsumeKeep;
}

// The one open path for the console and AutoCheck: the map's row, its slot level, the same gates, then OpenMapPortal and what an opened map starts.
// `via` is only for the log line. `mapOut` (optional) gets a copy of the map's row once it is open.
auto OpenNamedMap(Game* game, Unit* player, const std::shared_ptr<const Tables>& tables, const std::string& name, const char* via, MapDef* mapOut) -> CheckOpen {
	CheckOpen out;
	if (!g_live.load()) {
		out.why = "the portal is off (not every part it needs was found)";
		return out;
	}
	const MapDef* map = tables != nullptr ? FindMap(tables->maps, name) : nullptr;
	if (map == nullptr) {
		out.noMap = true;
		out.why = "there is no map called '" + name + "'";
		return out;
	}
	const int level = SlotLevel(tables->slots, SlotNameFor(*map));
	out.level = level;
	if (const std::string problem = SlotProblem(*map, *tables, level); !problem.empty()) {
		out.refused = true;
		out.why = problem;
		return out;
	}
	const GateState state = GateStateOf(game, player);
	const Gate gate = CheckGates(*map, state);
	if (gate != Gate::Open) {
		out.refused = true;
		out.why = RefusalText(gate, *map, state);
		return out;
	}
	plog::Debug("opening '%s' (%s) through level %d %s", map->name.c_str(), map->tileset.c_str(), level, via);
	std::string refusal;
	MapDef opening = *map;
	{
		cartographer::statplan::MapRouting testRouting;  // CARTOGRAPHER_TEST_ROUTING only: this path has no item
		StatApplyTestRouting(&testRouting);
		opening.extraGroups = StatApplyExtraGroups(testRouting);
	}
	out.opened = OpenMapPortal(game, player, opening, *tables, level, &refusal, &out.shaped) != 0;
	if (!out.opened && !refusal.empty()) {
		out.refused = true;
		out.why = refusal;
		return out;
	}
	if (!out.opened) {
		out.why = "the game would not open a portal for " + map->name;
		return out;
	}
	{
		std::lock_guard<std::mutex> lock(g_lock);
		g_openedLevels[level] = map->level;
	}
	StartMapStats(*map, tables, game);
	StartMapEvents(*map, tables, game, player, level, IsMazeMap(*map));
	NoteMapOpenedForClients(*map, *tables, game, level, IsMazeMap(*map));
	if (mapOut != nullptr) {
		*mapOut = *map;
	}
	return out;
}

// --- The console path ------------------------------------------------------------------------------------------------
// 'cartographer open <Name>' runs on the UI thread and has no game or player. It posts a request; the player tick
// (game thread, once per frame per player, with the game and the player) serves it for the local player, through the
// same gates as the item. No game or player pointer is kept between frames.

void ServeRequest(Game* game, Unit* unit) noexcept {
	if (At<int32_t>(unit, UnitTypeOffset) != 0) {
		return;
	}
	const uint32_t local = g_localPlayer.load();
	const uint32_t unitId = At<uint32_t>(unit, UnitIdOffset);
	std::shared_ptr<const Tables> tables;
	OpenRequest::Taken taken;
	bool stale = false;
	{
		std::lock_guard<std::mutex> lock(g_lock);
		tables = g_tables;
		if (unitId == local) {
			taken = g_request.Take(NowMs(), RequestLifeMs);
			g_requested = false;
		} else if (g_request.Stale(NowMs(), RequestLifeMs)) {
			g_request.Clear();
			g_requested = false;
			stale = true;
		}
	}
	if (stale) {
		plog::Warn("open request dropped: no player with unit id %u was seen (this tick: %u)", local, unitId);
		Tell("Cartographer: could not find your character in the game. Try again, and see the plugin log.");
		return;
	}
	if (taken.state == OpenRequest::State::None) {
		return;
	}
	if (taken.state == OpenRequest::State::Expired) {
		Tell("Cartographer: the request waited too long. Run the command again.");
		return;
	}
	const CheckOpen opened = OpenNamedMap(game, unit, tables, taken.map, "from the console", nullptr);
	if (opened.noMap) {
		Tell("Cartographer: there is no map called '" + taken.map + "'. Run 'cartographer check'.");
	} else if (!opened.opened && opened.refused) {
		Tell(opened.why);
	} else {
		Tell(opened.opened ? "Cartographer: " + taken.map + " is open." : "Cartographer: the game would not open a portal for " + taken.map + ".");
	}
}

}  // namespace

// AutoCheck: the console path's body for a named map, with the refusal text returned instead of told.
auto OpenMapForCheck(void* gamePtr, void* playerPtr, const std::string& name, MapDef* mapOut) -> CheckOpen {
	std::shared_ptr<const Tables> tables;
	{
		std::lock_guard<std::mutex> lock(g_lock);
		tables = g_tables;
	}
	return OpenNamedMap(static_cast<Game*>(gamePtr), static_cast<Unit*>(playerPtr), tables, name, "for AutoCheck", mapOut);
}

auto RoomLevelOf(void* room) noexcept -> int {
	if (room == nullptr || g_parts[RoomLevelId].address == nullptr) {
		return -1;
	}
	return Call<RoomLevelFn>(RoomLevelId)(room);
}

auto PlayerLevelOf(void* player) noexcept -> int {
	if (player == nullptr || g_parts[UnitRoom].address == nullptr || g_parts[RoomLevelId].address == nullptr) {
		return -1;
	}
	return PlayerLevelId(static_cast<Unit*>(player));
}

auto GameDifficultyOf(void* game) noexcept -> int {
	return game != nullptr ? At<uint8_t>(game, GameDifficultyOffset) : -1;
}

namespace {

// MazeProbe: once per game, where the local player stands when it is in the Maze slot level (compared with the entrance room).
void MazeArrivalCheck(Unit* unit) noexcept {
	const bool maze = MazeArrivalPending(), outdoor = OutdoorArrivalPending();
	if (!maze && !outdoor) {
		return;  // the common case: the probes are off, or the arrivals were logged
	}
	if (g_parts[UnitRoom].address == nullptr || g_parts[RoomLevelId].address == nullptr) {
		return;
	}
	void* room = Call<UnitRoomFn>(UnitRoom)(unit);
	if (room == nullptr) {
		return;
	}
	const int level = Call<RoomLevelFn>(RoomLevelId)(room);
	if (maze && IsMazeSlotLevel(level)) {
		MazeProbeArrival(room, level);
	}
	if (outdoor && level == OutdoorSlotLevelId() && level > 0) {
		OutdoorProbeArrival(room, level);
	}
}

// `cartographer where`, on the game thread: the local player's subtile position, level id and, in the outdoor slot level, the box tile and plan cell. Console and log only.
void ServeWhere(Unit* unit) noexcept {
	if (!g_whereRequested.exchange(false)) {
		return;
	}
	const uint8_t* path = At<const uint8_t*>(unit, 0x38);  // the unit's path: a player has a dynamic path, subtile x, y are uint16 at +0x2 and +0x6 (better-auras UnitXY; +0x10/+0x14 is the static path of objects)
	if (path == nullptr) {
		Tell("Cartographer where: the player has no position yet.");
		return;
	}
	const int32_t x = At<uint16_t>(path, 0x2), y = At<uint16_t>(path, 0x6);
	const int level = PlayerLevelOf(unit);
	Tell("Cartographer where: level " + std::to_string(level) + ", subtile (" + std::to_string(x) + "," + std::to_string(y) + "), " + OutdoorWhereText(level, x, y));
}

// `cartographer open-extra`, on the game thread: opens a second map beside the local player from the level it stands in (the same open as the service).
void ServeOpenExtra(Game* game, Unit* unit) noexcept {
	if (!g_extraRequested.exchange(false)) {
		return;
	}
	OpenExtraResultV1 out{};
	out.structSize = sizeof(out);
	if (OpenExtraMap(game, unit, unit, PlayerLevelOf(unit), &out)) {
		Tell("Cartographer: open-extra: level " + std::to_string(out.level) + ", monster level " + std::to_string(out.monsterLevel) + ".");
	} else {
		Tell(std::string("Cartographer: open-extra refused: ") + out.why);
	}
}

auto PlayerTickHook(Game* game, Unit* unit) noexcept -> uint64_t {
	if (g_tickOriginal == nullptr) {
		// Reachable: the loader can patch the tick and still return no original (the install then logs an error and marks
		// the part off). The hook cannot be taken out and there is nothing to call, so the game's mana step is skipped for
		// every player until the game is restarted.
		return 0;
	}
	const uint64_t result = g_tickOriginal(game, unit);
	if (g_live.load(std::memory_order_relaxed)) {
		ClearMapItemCursor(game);
	}
	if (!g_tickSeen.load(std::memory_order_relaxed)) {
		g_tickSeen = true;
	}
	const uint32_t known = g_localPlayer.load();
	if (known != NoPlayer && !g_firstLogged.load(std::memory_order_relaxed) && unit != nullptr && At<int32_t>(unit, UnitTypeOffset) == 0) {
		g_firstLogged = true;  // once per game, and only once the player id is known: settles whether LocalPlayerReady.playerId is the unit id
		plog::Info("first player unit seen by the tick: id %u (LocalPlayerReady playerId %u)", At<uint32_t>(unit, UnitIdOffset), known);
	}
	if (known != NoPlayer && (MazeSteeringLive() || OutdoorBuildLive()) && unit != nullptr && At<int32_t>(unit, UnitTypeOffset) == 0 && At<uint32_t>(unit, UnitIdOffset) == known) {
		MazeArrivalCheck(unit);
	}
	if (g_requested.load(std::memory_order_relaxed) && g_live.load() && game != nullptr && unit != nullptr) {
		ServeRequest(game, unit);
	}
	StatApplyPlayerTick(game, unit);
	if (known != NoPlayer && unit != nullptr && At<int32_t>(unit, UnitTypeOffset) == 0 && At<uint32_t>(unit, UnitIdOffset) == known) {
		MapPanelPlayerTick(unit);
		MapLightingPlayerTick(PlayerLevelOf(unit));
		ServeWhere(unit);
		ServeOpenExtra(game, unit);
		AutomapResetPlayerTick(PlayerLevelOf(unit));
	}
	if (known != NoPlayer) {
		EventsPlayerTick(game, unit, known);
		AutoCheckTick(game, unit, known);
	}
	return result;
}

void (*g_firstGameStart)() noexcept = nullptr;
std::atomic<bool> g_firstGameStartDone{false};

void __cdecl OnGameplayEvent(const D2RL::PluginContext*, const D2RL::Lifecycle::GameplayEvent* event, void*) noexcept {
	if (!D2RL::Lifecycle::HasGameplayEventField(event, D2RL::Lifecycle::GameplayEventRequiredSize)) {
		return;
	}
	if (event->kind == D2RL::Lifecycle::GameplayEventKind::LocalPlayerReady) {
		plog::Info("local player ready (unit id %u)", event->playerId);
		g_localPlayer = event->playerId;
		if (g_firstGameStart != nullptr && !g_firstGameStartDone.exchange(true)) {
			g_firstGameStart();
		}
		g_tickSeen = false;  // an old server may tick once more after GameLeft: this game must show its own tick
		g_firstLogged = false;
		MapSyncGameEntered();
		AutoCheckGameEntered();
	} else if (event->kind == D2RL::Lifecycle::GameplayEventKind::LevelChanged) {
		// the player's level for the automap skip where there is no server tick (a TCP/IP client)
		AutomapResetPlayerTick(event->currentValue);
	} else if (event->kind == D2RL::Lifecycle::GameplayEventKind::GameLeft) {
		AutomapResetDisarm();
		StatApplyGameLeft();
		MapPanelGameLeft();
		MapLightingGameLeft();
		EventsGameLeft();
		MapNamesRestore();
		LevelRowRestore();
		MapSyncGameLeft();
		AutoCheckGameLeft();
		g_localPlayer = NoPlayer;
		g_whereRequested = false;
		g_extraRequested = false;
		g_tickSeen = false;
		g_firstLogged = false;
		std::lock_guard<std::mutex> lock(g_lock);
		g_request.Clear();
		g_requested = false;
		g_openedLevels.clear();
		g_extraFrom.clear();
		ClearPending();
	}
	if (event->kind == D2RL::Lifecycle::GameplayEventKind::GameLeft) {
		MazeGameLeft();
		OutdoorGameLeft();
	}
}

// Registers the game events and, when the tick part is on, hooks it. Best effort: failure leaves 'cartographer open'
// refusing (the map items still work). GameLeft is registered whether or not the tick part was found or hooked: the
// check-to-use reset on leaving a game depends on it.
void InstallConsolePath(const D2RL::PluginContext* context) noexcept {
	Part& part = g_parts[PlayerTick];
	const D2RL::LifecycleService* lifecycle = nullptr;
	if (context->QueryService(&lifecycle) != D2RL::ServiceQueryResult::Success || lifecycle == nullptr ||
	    !D2RL::HasLifecycleServiceField(lifecycle, D2RL::LifecycleServiceRequiredSize)) {
		plog::Warn("D2RLoader has no Lifecycle service of the expected version: the check-to-use state is not reset on leaving a game");
		if (part.address != nullptr) {
			part.status.on = false;
			part.status.detail = "off: D2RLoader has no Lifecycle service of the expected version";
		}
		return;
	}
	const auto listen = [&](D2RL::Lifecycle::GameplayEventKind kind, D2RL::Lifecycle::ListenerHandle* handle) {
		D2RL::Lifecycle::GameplayEventListener listener{};
		listener.structSize = D2RL::Lifecycle::GameplayEventListenerSize;
		listener.kind = kind;
		listener.callback = &OnGameplayEvent;
		*handle = D2RL::Lifecycle::InvalidHandle;
		return lifecycle->registerGameplayEventListener(context, &listener, handle) == D2RL::Lifecycle::Result::Success;
	};
	D2RL::Lifecycle::ListenerHandle leftHandle = D2RL::Lifecycle::InvalidHandle;
	if (!listen(D2RL::Lifecycle::GameplayEventKind::GameLeft, &leftHandle)) {
		plog::Warn("D2RLoader refused the GameLeft listener: the check-to-use state is not reset on leaving a game");
	}
	D2RL::Lifecycle::ListenerHandle levelHandle = D2RL::Lifecycle::InvalidHandle;
	if (!listen(D2RL::Lifecycle::GameplayEventKind::LevelChanged, &levelHandle)) {
		plog::Warn("D2RLoader refused the LevelChanged listener: the automap skip needs the server tick to know the player's level");
	}
	if (part.address == nullptr) {
		return;
	}
	D2RL::Lifecycle::ListenerHandle readyHandle = D2RL::Lifecycle::InvalidHandle;
	if (!listen(D2RL::Lifecycle::GameplayEventKind::LocalPlayerReady, &readyHandle)) {
		part.status.on = false;
		part.status.detail = "off: D2RLoader refused a gameplay event listener";
		return;
	}
	const uint64_t rva = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(part.address) - context->exeBase);
	const bool hooked = context->InstallInlineHook(rva, part.guard, part.hookSize, reinterpret_cast<void*>(&PlayerTickHook), reinterpret_cast<void**>(&g_tickOriginal));
	const bool ok = HookOutcome(part, hooked, g_tickOriginal != nullptr);
	g_consoleLive = ok;
	if (!ok) {
		if (lifecycle->unregisterGameplayEventListener != nullptr) {
			(void)lifecycle->unregisterGameplayEventListener(context, readyHandle);  // GameLeft stays
		}
	}
}

auto RequiredPartsOn() noexcept -> bool {
	for (const Part& part : g_parts) {
		if (part.required && !part.status.on) {
			return false;
		}
	}
	return true;
}

}  // namespace

auto RequestWhere() -> bool {
	if (!g_consoleLive.load() || g_localPlayer.load() == NoPlayer || !g_tickSeen.load()) {
		return false;
	}
	g_whereRequested = true;
	return true;
}

auto RequestOpenExtra() -> bool {
	if (!g_consoleLive.load() || g_localPlayer.load() == NoPlayer || !g_tickSeen.load()) {
		return false;
	}
	g_extraRequested = true;
	return true;
}

// cartographer.open-extra.v1 (issue #485). The source level must hold a map opened in this game. The second map takes the source's
// monster level and a slot no other map in the game has, and leaves the first map's state alone (per-level state, Parts 1a and 1b).
auto OpenExtraMap(void* gamePtr, void* playerPtr, void* nearPtr, int32_t sourceLevel, OpenExtraResultV1* out) -> bool {
	if (out == nullptr) {
		return false;
	}
	out->level = -1;
	out->monsterLevel = 0;
	out->why[0] = '\0';
	const auto refuse = [&](const std::string& text) {
		std::snprintf(out->why, sizeof(out->why), "%s", text.c_str());
		plog::Warn("open-extra refused: %s", text.c_str());
		return false;
	};
	Game* game = static_cast<Game*>(gamePtr);
	Unit* player = static_cast<Unit*>(playerPtr);
	Unit* nearUnit = static_cast<Unit*>(nearPtr);
	std::shared_ptr<const Tables> tables;
	std::map<int, int> openedLevels;
	std::map<int, int> extraFrom;
	{
		std::lock_guard<std::mutex> lock(g_lock);
		tables = g_tables;
		openedLevels = g_openedLevels;
		extraFrom = g_extraFrom;
	}
	if (!g_live.load() || game == nullptr || player == nullptr || nearUnit == nullptr || tables == nullptr) {
		return refuse("the portal is off, or no game is running");
	}
	if (g_createPortal == nullptr || g_setPortalDest == nullptr) {
		return refuse("CreatePortal/SetPortalDest are off, see the log");
	}
	const auto source = openedLevels.find(sourceLevel);
	if (source == openedLevels.end()) {
		return refuse("no map was opened through level " + std::to_string(sourceLevel) + " in this game");
	}
	const int monsterLevel = source->second;
	if (const auto done = extraFrom.find(sourceLevel); done != extraFrom.end()) {
		// One destination per source: the same map again, opening nothing.
		const auto dest = openedLevels.find(done->second);
		out->level = done->second;
		out->monsterLevel = dest != openedLevels.end() ? dest->second : monsterLevel;
		return true;
	}
	if (PlayerLevelOf(nearUnit) != sourceLevel) {
		return refuse("the unit is not in level " + std::to_string(sourceLevel));
	}
	std::vector<cartographer::openextra::Candidate> candidates;
	std::vector<int> taken;
	for (const auto& entry : openedLevels) {
		taken.push_back(entry.first);
	}
	for (const MapDef& row : tables->maps) {
		cartographer::openextra::Candidate candidate;
		candidate.slotLevel = SlotLevel(tables->slots, SlotNameFor(row));
		candidate.minCharLevel = row.minCharLevel;
		candidate.usable = candidate.slotLevel > 0 && SlotProblem(row, *tables, candidate.slotLevel).empty();
		candidates.push_back(candidate);
		if (candidate.slotLevel > 0 && (MazeSlotBuilt(candidate.slotLevel) || OutdoorSlotBuilt(candidate.slotLevel))) {
			taken.push_back(candidate.slotLevel);
		}
	}
	const uint64_t seed = cartographer::statplan::mixSeed(GetTickCount64(), At<uint32_t>(player, UnitIdOffset), static_cast<uint32_t>(AllOpenings(game) + 1));
	const int index = cartographer::openextra::pickExtraMap(candidates, taken, sourceLevel, Call<UnitStatFn>(UnitStat)(player, StatLevel, 0), seed);
	if (index < 0) {
		return refuse("no eligible map is left: every other map slot is built or taken");
	}
	const MapDef& row = tables->maps[static_cast<size_t>(index)];
	const int destination = candidates[static_cast<size_t>(index)].slotLevel;
	MapDef opening = row;
	opening.level = monsterLevel;  // the source map's monster level, as the item's level stat gave it
	std::string refusal;
	const int32_t opened = OpenMapPortal(game, player, opening, *tables, destination, &refusal, nullptr, nearUnit);
	if (!refusal.empty()) {
		return refuse(refusal);
	}
	if (opened == 0) {
		return refuse("the game would not open a portal for " + row.name);
	}
	const bool maze = IsMazeMap(row);
	StartMapStats(opening, tables, game);
	StartMapEvents(opening, tables, game, player, destination, maze);
	NoteMapOpenedForClients(row, *tables, game, destination, maze);  // the table row, not the copy: map sync finds its index by the pointer
	{
		std::lock_guard<std::mutex> lock(g_lock);
		g_openedLevels[destination] = monsterLevel;
		g_extraFrom[sourceLevel] = destination;
	}
	out->level = destination;
	out->monsterLevel = monsterLevel;
	plog::Info("open-extra: '%s' (level %d, monster level %d) from level %d", row.name.c_str(), destination, monsterLevel, sourceLevel);
	return true;
}

auto RequestOpen(const std::string& name, std::string* mapName) -> OpenStart {
	bool replaced = false;
	{
		std::lock_guard<std::mutex> lock(g_lock);
		const MapDef* map = g_tables != nullptr ? FindMap(g_tables->maps, name) : nullptr;
		if (map == nullptr) {
			return OpenStart::NoSuchMap;
		}
		if (!g_consoleLive.load() || !g_live.load()) {
			return OpenStart::Unavailable;
		}
		if (g_localPlayer.load() == NoPlayer) {
			return OpenStart::NotInGame;
		}
		if (!g_tickSeen.load()) {
			return OpenStart::NoServer;  // a remote client has no server: the tick would never run, and nothing would answer
		}
		if (g_request.Stale(NowMs(), RequestLifeMs)) {  // an old request the hook never reached
			plog::Warn("an earlier open request was never served and is dropped");
			g_request.Clear();
			replaced = true;
		}
		g_request.Post(map->name, NowMs());
		g_requested = true;
		if (mapName != nullptr) {
			*mapName = map->name;
		}
	}
	if (replaced) {
		Tell("Cartographer: your earlier open request was never served and was dropped.");
	}
	return OpenStart::Posted;
}

void SetFirstGameStartNotify(void (*notify)() noexcept) {
	g_firstGameStart = notify;
}

void SetTables(std::shared_ptr<const Tables> tables) {
	SetMazeTables(tables);
	SetOutdoorTables(tables);
	AutoCheckSetTables(tables);
	MapNamesSetTables(tables);
	MapSyncSetTables(tables);
	ArenaServiceSetTables(tables);
	std::lock_guard<std::mutex> lock(g_lock);
	g_tables = std::move(tables);
}

auto MapLevelStatFor(const std::string& code, int* statId, int* level) -> bool {
	std::shared_ptr<const Tables> tables;
	{
		std::lock_guard<std::mutex> lock(g_lock);
		tables = g_tables;
	}
	if (tables == nullptr) {
		return false;
	}
	const MapDef* map = FindMapByItem(tables->maps, code);
	const int stat = tables->statIds.find(cartographer::statplan::kMapLevelStat);
	if (map == nullptr || stat < 0) {
		return false;
	}
	*statId = stat;
	*level = map->level;
	return true;
}

auto RescanPortal() -> bool {
	// The hooks are written at load only, never here. This looks again for the called parts (a part that was missing at
	// load, such as D2RLoader's UnitStat thunk, may be there now) and turns the portal on when every required part is.
	if (g_context == nullptr || g_live.load()) {
		return g_live.load();
	}
	if (!g_hooksIn) {
		plog::Warn("the item hooks were not installed at load: restart the game after fixing the parts that are off");
		return false;
	}
	CodeRange ranges[8];
	const int count = CodeRanges(g_context->exeBase, ranges, 8);
	for (Part& part : g_parts) {
		if (part.hookSize == 0) {  // the called parts only; a hooked part is settled at load
			ResolvePart(g_context, g_overrides, ranges, count, part);
		}
	}
	ResolveExtraCalls(ranges, count);
	g_live = RequiredPartsOn();
	for (const Part& part : g_parts) {
		plog::Info("part %s: %s", part.name, part.status.detail.c_str());
	}
	return g_live.load();
}

auto PortalLive() -> bool {
	return g_live.load();
}

auto ServerTickSeen() -> bool {
	return g_tickSeen.load();
}

auto NeedsRestart() -> bool {
	return g_installed && !g_hooksIn;  // not when loading threw before the parts were looked at
}

auto PartStatuses() -> std::vector<PartStatus> {
	std::vector<PartStatus> out;
	for (const Part& part : g_parts) {
		out.push_back(part.status);
	}
	for (PartStatus& status : MazePartStatuses()) {
		out.push_back(std::move(status));
	}
	for (PartStatus& status : OutdoorPartStatuses()) {
		out.push_back(std::move(status));
	}
	return out;
}

// d2r-tools#592: the item-use handler removes the item after ItemSpellUse whatever the use did (it returns void), so a map whose
// open made no portal was used up. No SDK service covers the server's item use or removal (ItemInteractionService is the client's
// UI click), so the handler's own removal test is patched through MutationService to also read the use hook's al. Found by its
// byte signature, never an RVA; on no match, other bytes than recorded, or a refused commit, it logs and stays off (the item is
// then removed as before). The success path is the game's unchanged removal, run once.
void InstallUseConsume(const D2RL::PluginContext* context, const CodeRange* ranges, int count) noexcept {
	ResolvePart(context, g_overrides, ranges, count, g_useConsume);
	if (!g_useConsume.status.on || g_useConsume.address == nullptr) {
		plog::Info("part UseConsume: %s; a map that opens no portal is still used up", g_useConsume.status.detail.c_str());
		return;
	}
	uint8_t live[UseConsumePatchSize] = {};
	std::memcpy(live, g_useConsume.address, sizeof(live));
	uint8_t patch[UseConsumePatchSize] = {};
	if (!MakeUseConsumePatch(live, patch)) {
		plog::Warn("part UseConsume: found, but its bytes are not the recorded instructions; left off, a map that opens no portal is still used up");
		return;
	}
	const D2RL::MutationService* mutations = nullptr;
	if (context->QueryService(&mutations) != D2RL::ServiceQueryResult::Success || !D2RL::HasMutationServiceField(mutations, D2RL::MutationServiceRequiredSize)) {
		plog::Warn("part UseConsume: found, but the loader has no mutation service; left off, a map that opens no portal is still used up");
		return;
	}
	D2RL::Mutations::TransactionHandle transaction{};
	if (mutations->beginTransaction(context, &transaction) != D2RL::Mutations::Result::Success) {
		plog::Warn("part UseConsume: the mutation service refused a transaction; left off");
		return;
	}
	D2RL::Mutations::BytePatchRequest request{};
	request.structSize = sizeof(request);
	request.rva = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(g_useConsume.address) - context->exeBase);
	request.expected = live;
	request.expectedSize = UseConsumePatchSize;
	request.bytes = patch;
	request.size = UseConsumePatchSize;
	D2RL::Mutations::OperationHandle operation{};
	D2RL::Mutations::CommitResult result{};
	result.structSize = sizeof(result);
	if (mutations->stageBytePatch(context, transaction, &request, &operation) != D2RL::Mutations::Result::Success) {
		mutations->cancelTransaction(context, transaction);
		plog::Warn("part UseConsume: the mutation service refused the patch; left off");
		return;
	}
	if (mutations->commit(context, transaction, &result) != D2RL::Mutations::Result::Success || result.result != D2RL::Mutations::Result::Success) {
		plog::Warn("part UseConsume: the patch did not commit (reason %u); left off, a map that opens no portal is still used up", static_cast<unsigned>(result.failureReason));
		return;
	}
	g_keepOnFail = true;
	plog::Info("part UseConsume: found by signature, patched (a map that opens no portal keeps its item)");
}

auto InstallPortal(const D2RL::PluginContext* context, const std::vector<SignatureOverride>& overrides, std::vector<PartStatus>* parts) -> bool {
	g_context = context;
	g_overrides = overrides;
	CodeRange ranges[8];
	const int count = CodeRanges(context->exeBase, ranges, 8);
	for (Part& part : g_parts) {
		ResolvePart(context, overrides, ranges, count, part);
	}
	// Both item hooks go in now, once, whenever the two hooked parts were found: code is never written later. They pass
	// straight through to the game until g_live, which needs every required part. The use hook goes in first.
	const auto install = [&](PartId id, void* target, void** original) {
		Part& part = g_parts[id];
		if (!part.status.on) {
			return false;
		}
		const uint64_t rva = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(part.address) - context->exeBase);
		const bool hooked = context->InstallInlineHook(rva, part.guard, part.hookSize, target, original);
		return HookOutcome(part, hooked, *original != nullptr);
	};
	g_hooksIn = install(ItemSpellUse, reinterpret_cast<void*>(&SpellUseHook), reinterpret_cast<void**>(&g_useOriginal));
	if (g_hooksIn) {
		g_hooksIn = install(ItemSpellCheck, reinterpret_cast<void*>(&SpellCheckHook), reinterpret_cast<void**>(&g_checkOriginal));
	} else {
		Part& check = g_parts[ItemSpellCheck];
		if (check.status.on) {
			check.status.on = false;  // found, but never tried
			check.status.detail = "off: not hooked, because the ItemSpellUse hook did not go in";
		}
	}
	ResolveExtraCalls(ranges, count);  // after the parts: the calls are read from OpenRedPortal's code
	if (g_hooksIn) {
		InstallUseConsume(context, ranges, count);  // after the use hook: the patch reads the hook's return value
	}
	g_live = g_hooksIn && RequiredPartsOn();
	InstallConsolePath(context);
	InstallMazeHooks(context, overrides, ranges, count);  // after the portal's: a maze part that is missing turns off only Cave and Crypt
	InstallOutdoorHooks(context, overrides, ranges, count);  // after the maze hooks: the level build hook (0x3271c0) is shared
	InstallAutoCheck(context, overrides, ranges, count);
	InstallAutomapReset(context, overrides, ranges, count);
	if (!g_live) {
		plog::Warn("the portal is off: not every part it needs was found (see 'cartographer check')");
	}
	if (parts != nullptr) {
		*parts = PartStatuses();
	}
	for (const Part& part : g_parts) {
		plog::Info("part %s: %s", part.name, part.status.detail.c_str());
	}
	for (const PartStatus& status : MazePartStatuses()) {
		plog::Info("part %s: %s", status.name.c_str(), status.detail.c_str());
	}
	for (const PartStatus& status : OutdoorPartStatuses()) {
		plog::Info("part %s: %s", status.name.c_str(), status.detail.c_str());
	}
	g_installed = true;
	return g_live;
}

}  // namespace carto
