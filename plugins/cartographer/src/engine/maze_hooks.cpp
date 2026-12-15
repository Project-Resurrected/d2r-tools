#include "maze_hooks.h"

#include "core/part_signatures.h"
#include "arcane_void.h"
#include "automap_reset.h"
#include "core/text.h"
#include "log.h"
#include "hookguard.h"
#include "maze_tilesets.h"
#include "outdoor_hooks.h"
#include "steer.h"
#include "tomb_growers.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace carto {

namespace {

namespace cm = cartographer::maze;

// --- Engine facts. Offsets are into D2R's own structures (build 93847); each is recorded with its evidence in
// docs/reverse-engineering/cartographer.md (index): sections 1, 1a and 5. The functions are found by signature, never by address.
constexpr int LvlType = 0x00;         // int32: 1 maze, 2 preset, 3 outdoor
constexpr int LvlRoomCount = 0x08;    // int32
constexpr int LvlFirstRoom = 0x10;    // room*: the newest room (0x360ba0 adds at the head), next at RoomNext
constexpr int LvlMazeRow = 0x18;      // int32[7]*: the LvlMaze row {Level, Rooms[3], SizeX, SizeY, Merge}
constexpr int LvlOriginX = 0x24;      // int32 (never written here)
constexpr int LvlOriginY = 0x28;
constexpr int LvlSizeX = 0x2c;        // int32: the declared size, tiles
constexpr int LvlSizeY = 0x30;
constexpr int LvlNext = 0x1b8;        // level*: the next level in the game's list
constexpr int LvlDrlg = 0x1c8;        // drlg*: its level list head is at DrlgLevelList
constexpr int LvlTileType = 0x1e0;    // int32: the LevelType the maze case dispatches on (3 Cave, 4 Crypt)
constexpr int LvlSeed = 0x1e4;        // uint32
constexpr int LvlId = 0x1f8;          // int32
constexpr int DrlgLevelList = 0x868;
constexpr int ServerRoomDrlg = 0x18;  // a server room's DRLG room (UnitRoom's result; section 5, "Arrival room")
constexpr int RoomPiece = 0x40;       // piece*: {id +0, file +4, flags +0x10}
constexpr int RoomNext = 0x48;
constexpr int RoomFlags = 0x50;       // uint32; bits 16 and 17 (cm::kArrivalFlags) make the level-entry finder pick the room
constexpr int RoomX = 0x60, RoomY = 0x64, RoomW = 0x68, RoomH = 0x6c;
constexpr int PieceId = 0x00, PieceFile = 0x04, PieceFlags = 0x10;
constexpr uint32_t PieceFixed = 2;
constexpr int32_t MazeType = 1;
constexpr int MaxRooms = 4096;        // a sanity bound for the walks of the room list (the probe's and the event room's)
constexpr int MaxLevels = 400;        // the same for the level list

using WalkFn = void (*)(void* level) noexcept;
using SpecialFn = void (*)(void* level, int32_t* entry, uint32_t* rot) noexcept;
using RingFn = void (*)(void* level, int32_t n) noexcept;
using AddRoomFn = void* (*)(void* room, int32_t dir, int32_t merge) noexcept;
using LinkFn = uint64_t (*)(void* a, void* b, int32_t dir) noexcept;
using PickFn = uint64_t (*)(void* room, int32_t clearFixed) noexcept;

enum MazePartId { LevelBuild, MazeWalk, MazeEntranceExit, MazeRingGrower, MazeAddRoom, MazeLinkRooms, MazePiecePicker,
                  // Only checked, never called or hooked: the level-entry finder, its first-room-with-flags helper and the flag test. They gate
                  // MarkArrival alone; a missing one leaves the arrival to the game and does not turn the steering off.
                  ArrivalFinder, ArrivalRoomFinder, ArrivalFlagTest,
                  // Arcane Sanctuary's own room grower (RE note 37): hooked only when found; a missing one refuses Arcane maps and leaves the other maze tilesets on.
                  ArcaneGrower,
                  // Catacombs' room grower (RE note 46), called before the walk: skipped on a steered build, so the walk hook meets a level with its first room alone.
                  CatacombsGrower,
                  // Hooked only with WovenProbe on (issue #415): the room tile loader, to log which DT1 files a room loads. Never needed for steering.
                  RoomTileLoader, MazePartCount };
constexpr int MazeSteerParts = ArrivalFinder;  // the parts the steering needs

Part g_parts[MazePartCount] = {
	{"LevelBuild", sig::LevelBuild, 14, true, nullptr, {}, {}},
	{"MazeWalk", sig::MazeWalk, 18, true, nullptr, {}, {}},
	{"MazeEntranceExit", sig::MazeEntranceExit, 17, true, nullptr, {}, {}},
	{"MazeRingGrower", sig::MazeRingGrower, 14, true, nullptr, {}, {}},
	{"MazeAddRoom", sig::MazeAddRoom, 0, true, nullptr, {}, {}},
	{"MazeLinkRooms", sig::MazeLinkRooms, 0, true, nullptr, {}, {}},
	{"MazePiecePicker", sig::MazePiecePicker, 0, true, nullptr, {}, {}},
	{"ArrivalFinder", sig::ArrivalFinder, 0, false, nullptr, {}, {}},
	{"ArrivalRoomFinder", sig::ArrivalRoomFinder, 0, false, nullptr, {}, {}},
	{"ArrivalFlagTest", sig::ArrivalFlagTest, 0, false, nullptr, {}, {}},
	{"ArcaneGrower", sig::MazeArcaneGrower, 15, false, nullptr, {}, {}},
	{"CatacombsGrower", sig::MazeCatacombsGrower, 19, false, nullptr, {}, {}},
	{"RoomTileLoader", sig::RoomTileLoader, 15, false, nullptr, {}, {}},
};

LevelBuildFn g_levelOriginal = nullptr;
std::atomic<bool> g_levelBuildTried{false};  // InstallMazeHooks reached the level build hook (it may still have been refused)
WalkFn g_walkOriginal = nullptr;
WalkFn g_growerOriginal = nullptr;  // Arcane's grower 0x3e7a80, same shape as the walk: (level)
std::atomic<bool> g_growerHooked{false};
using CatacombsGrowerFn = void (*)(void* level, int32_t isLevel34) noexcept;
CatacombsGrowerFn g_catGrowerOriginal = nullptr;
std::atomic<bool> g_catGrowerHooked{false};
constexpr int kCatacombsLevelType = 10;
SpecialFn g_specialOriginal = nullptr;
RingFn g_ringOriginal = nullptr;

using RoomTilesFn = void (*)(uint8_t dataFlag, void* room) noexcept;
RoomTilesFn g_roomTilesOriginal = nullptr;
std::atomic<int> g_wovenBase{0};  // WovenProbe: the Def of the first Cave copy row, 0 off (set by SetMazeTables)

std::atomic<bool> g_live{false};
std::atomic<int> g_slotLevels[cm::MazeTilesetCount];  // the level id of each maze tileset's slot (the row order of cm::MazeTilesets), -1: none; set by SetMazeTables
std::atomic<int> g_dataFlag{-1};  // the data flag the level build was last called with in this game (-1: none yet); on a remote client every build is its own
std::atomic<bool> g_probe{false};
struct ClosedPiece {
	std::atomic<int> piece{-1};  // the closed piece the filler ring's rooms were given by the last steered walk, -1: none (cleared when a steered walk starts and on GameLeft)
};
ClosedPiece g_closedFillerPieces[cm::MazeTilesetCount];  // per maze slot level (the row order of cm::MazeTilesets)
cm::SlotBuildState g_slotStates[cm::MazeTilesetCount];  // a map's slot build is running or has run in this game (cleared on GameLeft), per maze slot level

// The map that was opened, and the plan for it. Guarded by g_lock.
struct Job {
	uint64_t id = 0;
	std::string name, tileset, shape, size;
	uint64_t seed = 0;
	cartographer::layout::ShapeTable shapes;
};
struct Prepared {
	std::shared_ptr<const Job> job;
	std::shared_ptr<const cm::MapPlan> plan;
	const int32_t* row = nullptr;  // the private LvlMaze row; never freed, because the level record keeps the pointer
};
std::mutex g_lock;
std::shared_ptr<const Job> g_jobs[cm::MazeTilesetCount];  // the map opened through each maze slot level (guarded by g_lock)
Prepared g_caches[cm::MazeTilesetCount];
uint64_t g_nextJobId = 1;
std::atomic<bool> g_arrivalLogged{false};
std::atomic<int> g_arrivalResult{0};  // MazeArrival: what the arrival probe found (AutoCheck reads it)
// What the slot level held when the hooks first saw it in this game, before any write: the declared size (the limit every
// plan uses) and the game's own LvlMaze row. Keyed by level id, cleared on GameLeft. Guarded by g_lock.
cm::DeclaredSizes g_declared;
std::map<int, const int32_t*> g_ownRows;
struct SlotOriginal {
	int sizeX = 0, sizeY = 0;
	const int32_t* row = nullptr;
};
struct Entrance {
	bool known = false;       // exactly one plan cell holds an entrance room
	int32_t x = 0, y = 0;     // that cell's top-left corner, tiles (the last one seen when not known)
	int32_t levelId = 0;
	int32_t minX = 0, minY = 0, unit = 0, unitY = 0;  // the rooms' box corner and the plan cell size, tiles (width, height): a room's cell = (pos - min) / unit
};
Entrance g_entrance;  // guarded by g_lock
MazeEventRect g_eventRooms[cm::MazeTilesetCount];  // per maze slot level, guarded by g_lock
MazeEventRect g_bossRooms[cm::MazeTilesetCount];   // per maze slot level, guarded by g_lock

// One build of the slot level, on the thread that runs it. The walk, special-room and ring hooks read it; they only act
// while it is set and the level is the one being built.
struct BuildCtx {
	void* level = nullptr;
	int slotIndex = -1;  // the maze slot index of level (SlotIndexOfId)
	SlotOriginal orig;
	Prepared prep;
	bool steer = false;
	bool fellBack = false;
	std::string why;
	cm::SpecialState special;
	std::vector<void*> rooms;
};
thread_local BuildCtx* t_ctx = nullptr;

template <typename Fn>
auto Call(MazePartId id) noexcept -> Fn {
	return reinterpret_cast<Fn>(const_cast<uint8_t*>(g_parts[id].address));
}

// --- Reading the game's memory (probes and sanity checks only) -----------------------------------------------------

auto Readable(const void* p, size_t n) noexcept -> bool {
	if (p == nullptr) {
		return false;
	}
	MEMORY_BASIC_INFORMATION mbi{};
	if (VirtualQuery(p, &mbi, sizeof(mbi)) == 0 || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
		return false;
	}
	const auto* end = static_cast<const uint8_t*>(mbi.BaseAddress) + mbi.RegionSize;
	return static_cast<const uint8_t*>(p) + n <= end;
}

template <typename T>
auto Read(const void* base, int offset) noexcept -> T {
	T value{};
	if (Readable(static_cast<const uint8_t*>(base) + offset, sizeof(T))) {
		std::memcpy(&value, static_cast<const uint8_t*>(base) + offset, sizeof(T));
	}
	return value;
}

template <typename T>
void Write(void* base, int offset, T value) noexcept {
	std::memcpy(static_cast<uint8_t*>(base) + offset, &value, sizeof(T));
}

// --- Probes (MazeProbe = 1 in cartographer.txt): what the game does, for the checks that need a game ------------------

void ProbeLevel(const void* level, const char* when) noexcept {
	if (!g_probe.load()) {
		return;
	}
	plog::Info("[maze probe] %s: level %d type %d levelType %d origin (%d,%d) size (%d,%d) rooms %d seed %08x lvlmaze row %p", when, Read<int32_t>(level, LvlId),
	           Read<int32_t>(level, LvlType), Read<int32_t>(level, LvlTileType), Read<int32_t>(level, LvlOriginX), Read<int32_t>(level, LvlOriginY),
	           Read<int32_t>(level, LvlSizeX), Read<int32_t>(level, LvlSizeY), Read<int32_t>(level, LvlRoomCount), Read<uint32_t>(level, LvlSeed),
	           Read<const void*>(level, LvlMazeRow));
}

// Every level in the game's list: id, origin and size (do the slot level's rect and the others overlap?).
void ProbeLevelList(const void* level) noexcept {
	if (!g_probe.load()) {
		return;
	}
	const void* drlg = Read<const void*>(level, LvlDrlg);
	if (drlg == nullptr) {
		plog::Info("[maze probe] level list: the level has no drlg pointer");
		return;
	}
	const void* node = Read<const void*>(drlg, DrlgLevelList);
	char line[800];
	size_t used = 0;
	int count = 0;
	line[0] = '\0';
	for (int i = 0; node != nullptr && i < MaxLevels && Readable(node, 0x200); ++i, node = Read<const void*>(node, LvlNext)) {
		char one[80];
		const int n = std::snprintf(one, sizeof(one), " %d:(%d,%d)+(%d,%d)", Read<int32_t>(node, LvlId), Read<int32_t>(node, LvlOriginX), Read<int32_t>(node, LvlOriginY),
		                            Read<int32_t>(node, LvlSizeX), Read<int32_t>(node, LvlSizeY));
		if (n > 0 && used + static_cast<size_t>(n) < sizeof(line) - 1) {
			std::memcpy(line + used, one, static_cast<size_t>(n) + 1);
			used += static_cast<size_t>(n);
		} else {
			plog::Info("[maze probe] levels (id:origin+size)%s", line);
			used = 0;
			line[0] = '\0';
			if (n > 0) {
				std::memcpy(line, one, static_cast<size_t>(n) + 1);
				used = static_cast<size_t>(n);
			}
		}
		++count;
	}
	if (used > 0) {
		plog::Info("[maze probe] levels (id:origin+size)%s", line);
	}
	plog::Info("[maze probe] level list: %d levels", count);
}

// The engine's rooms and the plan's cells as two character grids (one character per plan cell, each holding 3 x 3 engine rooms;
// '#' room, 'E' entrance), so the built shape can be compared with the planned one by eye, and the engine's room sizes (is a
// room the plan's room size?).
void ProbeShape(const void* level, const cm::Tileset& ts, const cm::Plan& plan, const char* when, int32_t minX, int32_t minY) noexcept {
	constexpr int GridMax = 40;
	const int unit = ts.roomTiles > 0 ? ts.roomTiles : 24;
	const int unitY = ts.roomTiles > 0 ? ts.roomH() : 24;
	char built[GridMax][GridMax + 1] = {};
	char planned[GridMax][GridMax + 1] = {};
	for (int y = 0; y < GridMax; ++y) {
		std::memset(built[y], '.', GridMax);
		std::memset(planned[y], '.', GridMax);
	}
	int sizes[4][3] = {};  // distinct (w, h) and how many rooms have it
	int distinct = 0, outside = 0, withPiece = 0, count = 0, fixedRooms = 0, sharedPieces = 0;
	// The pieces the rooms point at, to find rooms that share one: collected here, sorted and counted after the walk (a
	// thread_local buffer, not the hook's stack).
	thread_local static const void* pieces[MaxRooms];
	int pieceCount = 0;
	const void* room = Read<const void*>(level, LvlFirstRoom);
	for (; room != nullptr && count < MaxRooms && Readable(room, 0x98); room = Read<const void*>(room, RoomNext), ++count) {
		const int32_t w = Read<int32_t>(room, RoomW), h = Read<int32_t>(room, RoomH);
		int k = 0;
		while (k < distinct && !(sizes[k][0] == w && sizes[k][1] == h)) {
			++k;
		}
		if (k == distinct && distinct < 4) {
			sizes[distinct][0] = w;
			sizes[distinct][1] = h;
			++distinct;
		}
		if (k < distinct) {
			++sizes[k][2];
		}
		const int cx = (Read<int32_t>(room, RoomX) - minX) / unit, cy = (Read<int32_t>(room, RoomY) - minY) / unitY;
		const void* piece = Read<const void*>(room, RoomPiece);
		withPiece += piece != nullptr ? 1 : 0;
		if (piece != nullptr) {
			fixedRooms += (Read<uint32_t>(piece, PieceFlags) & PieceFixed) != 0 ? 1 : 0;
			pieces[pieceCount++] = piece;  // pieceCount <= count < MaxRooms
		}
		if (cx < 0 || cy < 0 || cx >= GridMax || cy >= GridMax) {
			++outside;
			continue;
		}
		built[cy][cx] = piece != nullptr && cm::isPrevPiece(ts, Read<int32_t>(piece, PieceId)) ? 'E' : (built[cy][cx] == 'E' ? 'E' : '#');
	}
	std::sort(pieces, pieces + pieceCount);
	const int seenCount = static_cast<int>(std::unique(pieces, pieces + pieceCount) - pieces);
	sharedPieces = pieceCount - seenCount;
	int pMinX = 1 << 30, pMinY = 1 << 30;
	for (const cm::Room& r : plan.rooms) {
		pMinX = std::min(pMinX, r.dx);
		pMinY = std::min(pMinY, r.dy);
	}
	for (size_t i = 0; i < plan.rooms.size(); ++i) {
		const int cx = plan.rooms[i].dx - pMinX, cy = plan.rooms[i].dy - pMinY;
		if (cx >= 0 && cy >= 0 && cx < GridMax && cy < GridMax) {
			planned[cy][cx] = static_cast<int>(i) == plan.entrance.room && plan.entrance.place ? 'E' : '#';
		}
	}
	char sz[160];
	size_t used = 0;
	sz[0] = '\0';
	for (int k = 0; k < distinct && used + 40 < sizeof(sz); ++k) {
		const int n = std::snprintf(sz + used, sizeof(sz) - used, " %dx%d:%d", sizes[k][0], sizes[k][1], sizes[k][2]);
		used += n > 0 ? static_cast<size_t>(n) : 0;
	}
	plog::Info("[maze probe] %s: room sizes (w x h : rooms)%s; rooms with a piece %d (distinct piece structs %d, rooms sharing one %d, Fixed flag set on %d), outside the grid %d; one character below = %d tiles", when, sz, withPiece, seenCount, sharedPieces, fixedRooms, outside, unit);  // one character is a cell wide; a cell is unitY tall
	for (int pass = 0; pass < 2; ++pass) {
		char (*grid)[GridMax + 1] = pass == 0 ? built : planned;
		int rows = 0, cols = 0;
		for (int y = 0; y < GridMax; ++y) {
			for (int x = 0; x < GridMax; ++x) {
				if (grid[y][x] != '.') {
					rows = std::max(rows, y + 1);
					cols = std::max(cols, x + 1);
				}
			}
		}
		plog::Info("[maze probe] %s: %s grid %d x %d", when, pass == 0 ? "built" : "planned", cols, rows);
		for (int y = 0; y < rows; ++y) {
			grid[y][cols] = '\0';
			plog::Info("[maze probe] %s: %s %s", when, pass == 0 ? "built  " : "planned", grid[y]);
		}
	}
}

// The rooms the walk made: how many, their bounding box, and the entrance room (a Prev piece).
void ProbeRooms(const void* level, const cm::Tileset& ts, const cm::Plan& plan, const char* when) noexcept {
	const void* room = Read<const void*>(level, LvlFirstRoom);
	int count = 0;
	int32_t minX = 0, minY = 0, maxX = 0, maxY = 0;
	for (; room != nullptr && count < MaxRooms && Readable(room, 0x98); room = Read<const void*>(room, RoomNext)) {
		const int32_t x = Read<int32_t>(room, RoomX), y = Read<int32_t>(room, RoomY), w = Read<int32_t>(room, RoomW), h = Read<int32_t>(room, RoomH);
		if (count == 0) {
			minX = x;
			minY = y;
			maxX = x + w;
			maxY = y + h;
		} else {
			minX = std::min(minX, x);
			minY = std::min(minY, y);
			maxX = std::max(maxX, x + w);
			maxY = std::max(maxY, y + h);
		}
		++count;
	}
	// The entrance is counted once per plan cell: a cell becomes 3 x 3 engine rooms and the Prev piece sits on each of them. The
	// cells are known only once the box is, so this is a second walk of the same list.
	const int unit = ts.roomTiles > 0 ? ts.roomTiles : 24;
	const int unitY = ts.roomTiles > 0 ? ts.roomH() : 24;
	constexpr int CellsKept = 8;
	int64_t cells[CellsKept] = {};
	int entranceRooms = 0, entranceCells = 0;
	int32_t entX = 0, entY = 0;
	room = Read<const void*>(level, LvlFirstRoom);
	for (int i = 0; i < count && room != nullptr && Readable(room, 0x98); ++i, room = Read<const void*>(room, RoomNext)) {
		const void* piece = Read<const void*>(room, RoomPiece);
		if (piece == nullptr || !cm::isPrevPiece(ts, Read<int32_t>(piece, PieceId))) {
			continue;
		}
		++entranceRooms;
		const int32_t cx = (Read<int32_t>(room, RoomX) - minX) / unit, cy = (Read<int32_t>(room, RoomY) - minY) / unitY;
		const int64_t key = (static_cast<int64_t>(cx) << 32) | static_cast<uint32_t>(cy);
		bool seen = false;
		for (int k = 0; k < std::min(entranceCells, CellsKept) && !seen; ++k) {
			seen = cells[k] == key;
		}
		if (!seen) {
			if (entranceCells < CellsKept) {
				cells[entranceCells] = key;
			}
			++entranceCells;  // past CellsKept it can only be "more than one", which is all the test needs
		}
		entX = minX + cx * unit;
		entY = minY + cy * unitY;
	}
	{
		std::lock_guard<std::mutex> lock(g_lock);
		g_entrance = {entranceCells == 1, entX, entY, Read<int32_t>(level, LvlId), minX, minY, unit, unitY};
	}
	if (!g_probe.load()) {
		return;
	}
	plog::Info("[maze probe] %s: %d rooms in the list (level count %d, plan %d), box (%d,%d)-(%d,%d) = %d x %d tiles, entrance: %d cell(s) (%d engine rooms with the Prev piece), cell at (%d,%d) size %d", when, count,
	           Read<int32_t>(level, LvlRoomCount), static_cast<int>(plan.rooms.size()), minX, minY, maxX, maxY, maxX - minX, maxY - minY, entranceCells, entranceRooms, entX, entY, unit);
	plog::Info("[maze probe] %s: level rect now origin (%d,%d) size (%d,%d); the plan asked for %d x %d", when, Read<int32_t>(level, LvlOriginX), Read<int32_t>(level, LvlOriginY),
	           Read<int32_t>(level, LvlSizeX), Read<int32_t>(level, LvlSizeY), plan.levelTilesX, plan.levelTilesY);
	ProbeShape(level, ts, plan, when, minX, minY);
}

// The arrival: the game's level-entry finder (0x3da650) takes the first room whose flags (+0x50) hold bit 16 or 17, and the
// maze pieces carry none, so the player lands wherever the finder's fallbacks put them (docs/reverse-engineering/cartographer.md
// section 5, "Arrival room: why the player arrives elsewhere"). Give the room in the middle of the planned entrance cell those
// bits and take them off every other room. Does nothing, and says why, when a guard part is missing or the rooms do not match the
// plan; the game then arrives as it always did.
// Not noexcept: it allocates, and a bad_alloc must reach the catch in LevelBuildHook instead of calling std::terminate.
void MarkArrival(const void* level, const cm::Plan& plan, int unit, int unitY) {
	static const char* const names[] = {"ArrivalFinder", "ArrivalRoomFinder", "ArrivalFlagTest"};
	for (int i = ArrivalFinder; i <= ArrivalFlagTest; ++i) {
		if (!g_parts[i].status.on) {
			plog::Warn("maze arrival: left to the game, because the part %s was not found", names[i - ArrivalFinder]);
			return;
		}
	}
	std::vector<void*> rooms;
	std::vector<cm::RoomRect> rects;
	for (void* room = Read<void*>(level, LvlFirstRoom); room != nullptr && rooms.size() < static_cast<size_t>(MaxRooms) && Readable(room, 0x98);
	     room = Read<void*>(room, RoomNext)) {
		rooms.push_back(room);
		rects.push_back({Read<int32_t>(room, RoomX), Read<int32_t>(room, RoomY), Read<int32_t>(room, RoomW), Read<int32_t>(room, RoomH),
		                 Read<uint32_t>(room, RoomFlags)});
	}
	const cm::ArrivalMark mark = cm::planArrival(plan, unit, rects, unitY);
	if (!mark.mark) {
		plog::Warn("maze arrival: left to the game, because %s", mark.why.c_str());
		return;
	}
	const auto flagsOf = [&](int i) { return Read<uint32_t>(rooms[static_cast<size_t>(i)], RoomFlags); };
	Write<uint32_t>(rooms[static_cast<size_t>(mark.room)], RoomFlags, flagsOf(mark.room) | cm::kArrivalFlags);
	for (const int i : mark.clear) {
		Write<uint32_t>(rooms[static_cast<size_t>(i)], RoomFlags, flagsOf(i) & ~cm::kArrivalFlags);
	}
	{
		std::lock_guard<std::mutex> lock(g_lock);
		g_entrance = {true, mark.originX, mark.originY, Read<int32_t>(level, LvlId), mark.minX, mark.minY, unit, unitY};
	}
	plog::Debug("maze arrival: room %d of %d (at %d,%d) marked as the level entry, in plan cell (%d,%d); %d other room(s) lost the mark", mark.room, static_cast<int>(rooms.size()),
	           rects[static_cast<size_t>(mark.room)].x, rects[static_cast<size_t>(mark.room)].y, mark.cellX, mark.cellY, static_cast<int>(mark.clear.size()));
}

// The plan's event room and boss room: the rect of the built DRLG room in each plan cell, which the event spawn compares with the room the
// game populates. ctx.rooms[plan room] is the walk's record of that room, but once the build splits the cell that record is stale: it is
// the cell's top-left 8 x 8 room, or no room at all (freed memory, read as (1,0) 0 x 0; issue #184, static from the dump plus the
// hell-check-2 log, see docs/reverse-engineering/cartographer/09-map-events.md). So each room is matched by rect in the level's list against its plan cell, as
// the arrival is. A room that cannot be found is refused here with the reason: the event then falls back to the distance rule and
// the map Boss is left off.
void RecordEventRoom(const void* level, int slotIndex, const cm::Plan& plan, int unit, int unitY) {
	std::vector<cm::RoomRect> rects;
	for (const void* room = Read<const void*>(level, LvlFirstRoom); room != nullptr && rects.size() < static_cast<size_t>(MaxRooms) && Readable(room, 0x98);
	     room = Read<const void*>(room, RoomNext)) {
		rects.push_back({Read<int32_t>(room, RoomX), Read<int32_t>(room, RoomY), Read<int32_t>(room, RoomW), Read<int32_t>(room, RoomH), 0});
	}
	const auto find = [&](int planRoom, const char* what, const char* instead) {
		MazeEventRect out;
		if (planRoom < 0) {
			plog::Debug("eventprobe: the maze plan has no %s room", what);
			return out;
		}
		const cm::CellRoom c = cm::planCellRoom(plan, unit, planRoom, rects, unitY);
		if (c.room < 0) {
			plog::Warn("eventprobe: the maze plan's %s room (plan room %d) was not found: %s; %s", what, planRoom, c.why.c_str(), instead);
			return out;
		}
		const cm::RoomRect& r = rects[static_cast<size_t>(c.room)];
		out = {true, Read<int32_t>(level, LvlId), r.x, r.y, r.w, r.h};
		for (size_t k = 1; k < c.ranked.size(); ++k) {
			const cm::RoomRect& o = rects[static_cast<size_t>(c.ranked[k])];
			out.more.push_back({o.x, o.y, o.w, o.h});
		}
		plog::Debug("eventprobe: maze %s room (plan room %d, cell %d,%d) is the DRLG room at list index %d, level %d, rect (%d,%d) %d x %d", what, planRoom, c.cellX, c.cellY, c.room,
		           out.levelId, out.x, out.y, out.w, out.h);
		return out;
	};
	const MazeEventRect rect = find(plan.eventRoom, "event", "the event room is chosen by the distance rule instead");
	const MazeEventRect boss = find(plan.bossRoom, "boss", "the map Boss is left off");
	std::lock_guard<std::mutex> lock(g_lock);
	g_eventRooms[slotIndex] = rect;
	g_bossRooms[slotIndex] = boss;
}

// --- The plan --------------------------------------------------------------------------------------------------------

// The plan for the current map at the size this level declared when it was first seen in this game (`declX` x `declY`, from
// g_declared, never the level record's current size, which the hooks overwrite); cached per game, so the server's build and
// the client's build get the same plan. Empty, with a reason, when no map was opened.
auto Prepare(void* level, int slotIndex, int declX, int declY, std::string* why) -> std::optional<Prepared> {
	std::shared_ptr<const Job> job;
	{
		std::lock_guard<std::mutex> lock(g_lock);
		job = g_jobs[slotIndex];
	}
	if (job == nullptr) {
		*why = "no maze map was opened for this slot level in this game";
		return std::nullopt;
	}
	std::lock_guard<std::mutex> lock(g_lock);
	if (g_caches[slotIndex].job == job && g_caches[slotIndex].plan != nullptr) {
		const cm::Plan& cached = g_caches[slotIndex].plan->seedPlan.plan;
		if (g_caches[slotIndex].plan->steer && (cached.levelTilesX > declX || cached.levelTilesY > declY)) {
			*why = "the level declares " + std::to_string(declX) + " x " + std::to_string(declY) + " tiles, less than the plan's " + std::to_string(cached.levelTilesX) + " x " +
			       std::to_string(cached.levelTilesY);
			return std::nullopt;
		}
		return g_caches[slotIndex];
	}
	Prepared prep;
	prep.job = job;
	prep.plan = std::make_shared<const cm::MapPlan>(cm::planForMap(job->tileset, job->shapes, job->shape, job->size, job->seed, declX, declY));
	if (prep.plan->steer) {
		const auto row = cm::lvlMazeRow(Read<int32_t>(level, LvlId), prep.plan->seedPlan.plan);
		auto* copy = new int32_t[row.size()];  // deliberately never freed
		std::memcpy(copy, row.data(), sizeof(int32_t) * row.size());
		prep.row = copy;
	}
	g_caches[slotIndex] = prep;
	return prep;
}

// --- The hooks -------------------------------------------------------------------------------------------------------

// Puts back what the slot level declared and its own LvlMaze row, so the game's walk (and any later unsteered build) runs
// against the level it was written for, not the plan's tight box and room count.
void RestoreSlot(void* level, const SlotOriginal& orig) noexcept {
	if (level == nullptr || orig.sizeX < 1) {
		return;
	}
	Write<int32_t>(level, LvlSizeX, orig.sizeX);
	Write<int32_t>(level, LvlSizeY, orig.sizeY);
	Write<const int32_t*>(level, LvlMazeRow, orig.row);
}

void Fallback(BuildCtx& ctx, const std::string& why) noexcept {
	ctx.steer = false;
	ctx.fellBack = true;
	RestoreSlot(ctx.level, ctx.orig);
	try {
		if (ctx.why.empty()) {
			ctx.why = why;
		}
	} catch (...) {  // out of memory: the fall back still happens; only the reason is lost from the summary
	}
	plog::Warn("maze slot level %d: falling back to the game's own maze build: %s", ctx.level != nullptr ? Read<int32_t>(ctx.level, LvlId) : -1, why.c_str());
}

constexpr int kLavaLevelType = 28;  // lvltypes row of the Lava maze tileset

// Woven tilesets prototype P1 (issue #415, RE note 33 section 7), debug only (WovenProbe): in a Lava plan, every room that is a straight run (exits W and E, or N
// and S) takes the Cave copy of its piece instead (the copy rows are lvlprest rows the test mod adds: Cave's 15 rows with Dt1Mask 1 << 11, the Cave file appended to the
// Lava LevelType). The write is the filler ring's: the piece id after the picker has run. A copy id is base + mask - 1 (the Cave row for mask m is 52 + m).
void WovenGuestRooms(BuildCtx& ctx) {
	const int base = g_wovenBase.load();
	if (base <= 0 || ctx.prep.plan->tileset.levelType != kLavaLevelType) {
		return;
	}
	const cm::Plan& plan = ctx.prep.plan->seedPlan.plan;
	int made = 0;
	for (size_t i = 0; i < plan.rooms.size(); ++i) {
		const cm::Room& r = plan.rooms[i];
		if (r.mask != 3 && r.mask != 12) {
			continue;
		}
		uint8_t* piece = Read<uint8_t*>(ctx.rooms[i], RoomPiece);
		if (piece == nullptr || !Readable(piece + PieceId, 4)) {
			continue;
		}
		const int32_t was = Read<int32_t>(piece, PieceId);
		Write<int32_t>(piece, PieceId, base + r.mask - 1);
		++made;
		plog::Info("[woven] plan room %d (cell %d,%d, exit mask %d): piece %d -> Cave copy %d", static_cast<int>(i), r.dx, r.dy, static_cast<int>(r.mask), was, base + r.mask - 1);
	}
	plog::Info("[woven] %d of %d plan rooms took a Cave copy piece (WovenProbe %d)", made, static_cast<int>(plan.rooms.size()), base);
}

// Replaces the walk: the plan's rooms in creation order, then its loop links, then the piece of every room.
// False (with ctx.why set by the caller from `why`) when the engine refuses a step; the caller then lets the game's walk finish.
auto SteeredWalk(void* level, BuildCtx& ctx, std::string* why, bool ownGrower) -> bool {  // may throw (strings, vectors); WalkHook catches
	g_closedFillerPieces[ctx.slotIndex].piece.store(-1);  // a fallback to the game's walk, or a build with no ring, must not keep an earlier build's piece
	const cm::Plan& plan = ctx.prep.plan->seedPlan.plan;
	void* first = Read<void*>(level, LvlFirstRoom);
	if (first == nullptr || Read<int32_t>(level, LvlRoomCount) != 1 || Read<void*>(first, RoomNext) != nullptr) {
		*why = "the level already holds " + std::to_string(Read<int32_t>(level, LvlRoomCount)) + " rooms before the walk, not just the first";
		return false;
	}
	const size_t n = plan.rooms.size();
	ctx.rooms.assign(n, nullptr);
	ctx.rooms[0] = first;
	const auto add = Call<AddRoomFn>(MazeAddRoom);
	for (const cm::AddStep& step : plan.adds) {
		if (step.parent < 0 || step.room <= 0 || static_cast<size_t>(step.parent) >= n || static_cast<size_t>(step.room) >= n || ctx.rooms[static_cast<size_t>(step.parent)] == nullptr) {
			*why = "the plan names a room that does not exist";
			return false;
		}
		void* made = add(ctx.rooms[static_cast<size_t>(step.parent)], step.dir, 0);
		if (made == nullptr) {
			*why = "the game refused room " + std::to_string(step.room) + " of " + std::to_string(n) + " (it does not fit the level as declared)";
			return false;
		}
		ctx.rooms[static_cast<size_t>(step.room)] = made;
	}
	const auto link = Call<LinkFn>(MazeLinkRooms);
	for (const cm::LinkStep& step : plan.links) {
		if (step.a < 0 || step.b < 0 || static_cast<size_t>(step.a) >= n || static_cast<size_t>(step.b) >= n || ctx.rooms[static_cast<size_t>(step.a)] == nullptr ||
		    ctx.rooms[static_cast<size_t>(step.b)] == nullptr) {
			*why = "the plan links a room that does not exist";
			return false;
		}
		(void)link(ctx.rooms[static_cast<size_t>(step.a)], ctx.rooms[static_cast<size_t>(step.b)], step.dir);
	}
	const auto pick = Call<PickFn>(MazePiecePicker);
	for (size_t i = 0; i < n; ++i) {
		(void)pick(ctx.rooms[i], 1);
	}
	// Arcane's grower gives each room of its spiral a DS1 file variant, (index / 15 + rot) & 3 (not to a one-exit piece: see arcaneFileVariant), after the spiral (0x3e7edb..), with rot the start
	// rotation it draws from the level seed (the same draw, so the seed moves on as in the game's build). The steered build writes the same
	// variants: plan room k is the game's room k-1 (its array does not hold the first room), and the first room is left as the picker made it.
	if (ownGrower && Readable(static_cast<uint8_t*>(level) + LvlSeed, 8)) {
		uint32_t lo = Read<uint32_t>(level, LvlSeed), hi = Read<uint32_t>(level, LvlSeed + 4);
		const uint32_t rot = cm::arcaneDrawRotation(&lo, &hi);
		Write<uint32_t>(level, LvlSeed, lo);
		Write<uint32_t>(level, LvlSeed + 4, hi);
		int perVariant[4] = {0, 0, 0, 0}, left = 0;
		for (size_t i = 1; i < n; ++i) {
			uint8_t* piece = Read<uint8_t*>(ctx.rooms[i], RoomPiece);
			if (piece != nullptr && Readable(piece + PieceFile, 4) && Readable(piece + PieceId, 4)) {
				const int32_t variant = cm::arcaneFileVariant(static_cast<int>(i - 1), rot, Read<int32_t>(piece, PieceId) - ctx.prep.plan->tileset.pieceBase);
				if (variant >= 0) {
					Write<int32_t>(piece, PieceFile, variant);
					++perVariant[variant & 3];
				} else {
					++left;
				}
			}
		}
		plog::Info("maze Arcane file variants: start rotation %u; rooms per variant 0/1/2/3 = %d/%d/%d/%d, %d one-exit rooms left to the engine", rot, perVariant[0], perVariant[1], perVariant[2], perVariant[3], left);
	}
	// The filler ring (Lava): cells around the layout so no void shows past its edges. Made after the plan rooms have their pieces, so
	// a plan room's piece never counts the link to the filler beside it. The picker gives a filler 836 + the mask of its link to its parent (a
	// walkable dead end), so the piece id is set back to the tileset's closed piece (pieceBase, no exits) after the pick. A refused filler is
	// only a gap in the ring (it also makes the built box differ from the plan's, so arrival, event and boss fall back): logged, the build goes on.
	if (!plan.fills.empty()) {
		std::vector<void*> all(ctx.rooms);
		int refused = 0, closed = 0;
		const int32_t closedPiece = ctx.prep.plan->tileset.pieceBase;
		for (const cm::AddStep& step : plan.fills) {
			void* parent = step.parent >= 0 && static_cast<size_t>(step.parent) < all.size() ? all[static_cast<size_t>(step.parent)] : nullptr;
			void* made = parent != nullptr ? add(parent, step.dir, 0) : nullptr;
			if (made == nullptr) {
				++refused;
			} else {
				(void)pick(made, 1);
				uint8_t* piece = Read<uint8_t*>(made, RoomPiece);
				if (piece != nullptr && Readable(piece + PieceId, 4)) {
					Write<int32_t>(piece, PieceId, closedPiece);
					++closed;
				}
			}
			all.push_back(made);  // a null keeps the indices; its children are refused too
		}
		const int made = static_cast<int>(plan.fills.size()) - refused;
		g_closedFillerPieces[ctx.slotIndex].piece.store(closed > 0 ? static_cast<int>(closedPiece) : -1);
		if (refused != 0) {
			plog::Warn("maze filler ring: only %d of %d rooms made, %d set to the closed piece %d; the built box no longer matches the plan, so the arrival, event and boss rooms are left to the game", made, static_cast<int>(plan.fills.size()), closed, static_cast<int>(closedPiece));
		} else {
			plog::Info("maze filler ring: %d of %d rooms made, %d set to the closed piece %d", made, static_cast<int>(plan.fills.size()), closed, static_cast<int>(closedPiece));
		}
	}
	WovenGuestRooms(ctx);
	for (size_t i = 0; i < n; ++i) {
		if (!cm::fixAfterWalk(plan, static_cast<int>(i))) {
			continue;
		}
		uint8_t* piece = Read<uint8_t*>(ctx.rooms[i], RoomPiece);
		if (piece != nullptr && Readable(piece + PieceFlags, 4)) {
			Write<uint32_t>(piece, PieceFlags, Read<uint32_t>(piece, PieceFlags) | PieceFixed);
		}
	}
	return true;
}

// The steered walk in place of a build step that has the walk's shape (level): the game's walk 0x3e96d0, or Arcane's own grower 0x3e7a80. `original` is that
// step's own function, run when the build is not steered or the engine refused a step.
// noResume: the game's step cannot continue from a partial build (Arcane's spiral, the ring grower): it runs only when no plan room was made.
template <class Original>
void SteeredStep(void* level, Original original, bool ownGrower, bool noResume) noexcept {
	BuildCtx* ctx = t_ctx;
	if (ctx == nullptr || !ctx->steer || ctx->fellBack || ctx->level != level) {
		original();
		return;
	}
	std::string why;
	bool done = false;
	try {
		done = SteeredWalk(level, *ctx, &why, ownGrower);
	} catch (...) {
		try {
			why = "an exception while building the rooms";
		} catch (...) {  // out of memory: Fallback logs an empty reason
		}
	}
	if (!done) {
		Fallback(*ctx, why);
		size_t made = 0;
		for (size_t i = 1; i < ctx->rooms.size(); ++i) {
			made += ctx->rooms[i] != nullptr ? 1 : 0;
		}
		if (cm::mayRunOriginalStep(noResume, made)) {
			original();  // the game grows the rest of the maze from the rooms that exist
			return;
		}
		// Arcane's spiral would pass a refused (null) room on as the next parent and crash: keep the rooms made, with their pieces, and stop.
		plog::Warn("maze: the steered build stopped after %d plan rooms and the game's grower is not run (it cannot continue from a partial build); the map is incomplete", static_cast<int>(made));
		const auto pick = Call<PickFn>(MazePiecePicker);
		for (void* room : ctx->rooms) {
			if (room != nullptr) {
				(void)pick(room, 1);
			}
		}
	}
}

void WalkHook(void* level) noexcept {
	if (g_walkOriginal != nullptr) {  // else unreachable unless the loader gave no way back; there is nothing to call
		SteeredStep(level, [level] { g_walkOriginal(level); }, false, false);
	}
}

void ArcaneGrowerHook(void* level) noexcept {
	if (g_growerOriginal != nullptr) {
		SteeredStep(level, [level] { g_growerOriginal(level); }, true, true);
	}
}

// Catacombs' case calls its grower (0x3e8610) and then the walk. The grower puts rooms beside the first, which the steered walk refuses (it needs the first room alone), and it writes the first room's piece as a Prev (Up stairs) piece 288..290 (RE note 46): every slot-level build skips it, so the walk grows from the lone first room as for Cave. Vanilla levels 34..36 have no build context and run it.
void CatacombsGrowerHook(void* level, int32_t isLevel34) noexcept {
	if (g_catGrowerOriginal == nullptr) {
		return;
	}
	BuildCtx* ctx = t_ctx;
	if (ctx != nullptr && ctx->level == level) {
		return;
	}
	g_catGrowerOriginal(level, isLevel34);
}

// True when the tileset's steered build needs a room-grower hook that is not in (Arcane's own grower, the Catacombs grower, the two Tombs growers).
auto GrowerHookMissing(const cm::MazeTileset& row) -> bool {
	return (row.ownGrower && !g_growerHooked.load()) || (row.levelType == kCatacombsLevelType && !g_catGrowerHooked.load()) ||
	       (row.tombGrowers && !TombGrowersHooked());
}

void SpecialHook(void* level, int32_t* entry, uint32_t* rot) noexcept {
	if (g_specialOriginal == nullptr) {
		return;
	}
	BuildCtx* ctx = t_ctx;
	if (ctx == nullptr || ctx->level != level) {
		g_specialOriginal(level, entry, rot);
		return;
	}
	if (!ctx->steer || ctx->fellBack) {
		// A map's only way in and out is its portal: the game's own Prev/Next/Down calls place nothing here either (#460).
		if (rot != nullptr) {
			*rot = cm::rotationAfter(*rot <= 3 ? *rot : 0);
		}
		return;
	}
	const cm::Plan& plan = ctx->prep.plan->seedPlan.plan;
	const uint32_t before = rot != nullptr ? *rot : 0xffffffffu;
	// The four entries of the group around the call: the call passes group[rot] and rot. Only a readable table is used.
	cm::Group group{};
	const cm::Group* groupPtr = nullptr;
	const uint8_t* base = nullptr;
	if (rot != nullptr && before <= 3 && entry != nullptr) {
		base = reinterpret_cast<const uint8_t*>(entry) - static_cast<size_t>(before) * sizeof(cm::TableEntry);
		if (Readable(base, sizeof(group))) {
			std::memcpy(&group, base, sizeof(group));
			groupPtr = &group;
		}
	}
	cm::SpecialAnswer answer;
	try {
		answer = cm::answerSpecial(ctx->prep.plan->tileset, plan, ctx->special, groupPtr, before);
	} catch (...) {  // out of memory while writing the fault text: stop steering, the game's walk finishes
		ctx->steer = false;
		ctx->fellBack = true;
		RestoreSlot(level, ctx->orig);
		if (rot != nullptr) {
			*rot = cm::rotationAfter(before <= 3 ? before : 0);  // suppressed, like every other call of a fallen-back build
		}
		return;
	}
	switch (answer.kind) {
	case cm::SpecialAnswer::Kind::Original:
		g_specialOriginal(level, entry, rot);
		break;
	case cm::SpecialAnswer::Kind::Redirect:
		*rot = static_cast<uint32_t>(answer.index);  // the game's own epilogue then stores index + 1 mod 4
		g_specialOriginal(level, reinterpret_cast<int32_t*>(const_cast<uint8_t*>(base) + static_cast<size_t>(answer.index) * sizeof(cm::TableEntry)), rot);
		*rot = cm::rotationAfter(static_cast<uint32_t>(answer.index));
		break;
	case cm::SpecialAnswer::Kind::Suppress:
		if (rot != nullptr) {
			*rot = cm::rotationAfter(before <= 3 ? before : 0);  // what the game's epilogue would store: stays in 0..3
		}
		break;
	}
	if (g_probe.load()) {
		char index[16] = "";
		if (answer.kind == cm::SpecialAnswer::Kind::Redirect) {
			std::snprintf(index, sizeof(index), "%d", answer.index);
		}
		const char* what = answer.kind == cm::SpecialAnswer::Kind::Original ? "passed" : answer.kind == cm::SpecialAnswer::Kind::Redirect ? "redirected" : "suppressed";
		plog::Info("[maze probe] special-room call %s: entry {%d,%d,%d,%d} rot %u -> %u%s%s", what, entry != nullptr ? entry[0] : -1, entry != nullptr ? entry[1] : -1,
		           entry != nullptr ? entry[2] : -1, entry != nullptr ? entry[3] : -1, before, rot != nullptr ? *rot : 0xffffffffu,
		           answer.kind == cm::SpecialAnswer::Kind::Redirect ? ", plan entry index " : "", index);
	}
}

void RingHook(void* level, int32_t n) noexcept {
	if (g_ringOriginal == nullptr) {
		return;
	}
	BuildCtx* ctx = t_ctx;
	if (ctx != nullptr && ctx->steer && !ctx->fellBack && ctx->level == level && ctx->prep.plan->seedPlan.plan.ring.graphInRing) {
		// No walk follows this tileset's ring grower (Harem, Palace Cellar): the plan's rooms are built here, in its place.
		SteeredStep(level, [level, n] { g_ringOriginal(level, n); }, false, true);
		return;
	}
	if (ctx != nullptr && ctx->steer && !ctx->fellBack && ctx->level == level && ctx->prep.plan->seedPlan.plan.ring.noOp) {
		if (g_probe.load()) {
			plog::Info("[maze probe] ring grower skipped (n %d)", n);
		}
		return;
	}
	g_ringOriginal(level, n);
}

// WovenProbe: after the game's room tile loader (RE note 33 section 2) has run, log the room's piece id, its DT1 mask and which of the 32 slots of its tile list (room +0xb0) hold data (the slots are tile data, not file names: how they map to the DT1 files is not decoded). One line per distinct (piece, mask, list); counts at the end of the game. Reads only.
std::mutex g_tileLock;
std::map<std::string, int> g_tileLists;

void RoomTileLoaderHook(uint8_t dataFlag, void* room) noexcept {
	if (g_roomTilesOriginal == nullptr) {
		return;
	}
	g_roomTilesOriginal(dataFlag, room);
	try {
		const void* level = Read<const void*>(room, 0x90);
		if (level == nullptr || !IsMazeSlotLevel(Read<int32_t>(level, LvlId))) {
			return;
		}
		const void* piece = Read<const void*>(room, RoomPiece);
		std::string list = "slots";
		for (int i = 0; i < 32; ++i) {
			// Each non-null entry is the tile data of one DT1 file (the first game run showed it is not a file name); how a slot maps to a DT1 file is not decoded.
			if (Read<const void*>(room, 0xb0 + i * 8) != nullptr) {
				list += " " + std::to_string(i);
			}
		}
		char head[160];
		std::snprintf(head, sizeof(head), "piece %d, mask 0x%x: ", piece != nullptr ? Read<int32_t>(piece, PieceId) : -1, Read<uint32_t>(room, 0x80));
		const std::string key = head + list;
		std::lock_guard<std::mutex> lock(g_tileLock);
		if (++g_tileLists[key] == 1) {
			plog::Info("[woven] room tile list: %s (first room at %d,%d %d x %d)", key.c_str(), Read<int32_t>(room, RoomX), Read<int32_t>(room, RoomY), Read<int32_t>(room, RoomW), Read<int32_t>(room, RoomH));
		}
	} catch (...) {
	}
}

// The row of cm::MazeTilesets whose slot level `level` is, or -1.
auto SlotIndexOfId(int id) noexcept -> int {
	for (size_t i = 0; i < cm::MazeTilesetCount; ++i) {
		const int slot = g_slotLevels[i].load();
		if (slot > 0 && slot == id) {
			return static_cast<int>(i);
		}
	}
	return -1;
}

auto SlotIndexOf(const void* level) noexcept -> int {
	if (level == nullptr || !Readable(level, 0x200)) {
		return -1;
	}
	return SlotIndexOfId(Read<int32_t>(level, LvlId));
}

auto LevelBuildHook(uint8_t dataFlag, void* level) noexcept -> uint64_t {
	if (g_levelOriginal == nullptr) {
		return 0;  // the loader gave no way back (logged at install): every level build is skipped until a restart
	}
	g_dataFlag = dataFlag;  // read by the map sync's client apply (MazeLevelDataFlag); the game's behaviour is unchanged
	{
		// The outdoor build shares this hook (the level build is hooked once): it builds the Outdoor slot level, if it is on, and no other level.
		uint64_t outdoorResult = 0;
		if (OutdoorLevelBuild(dataFlag, level, g_levelOriginal, &outdoorResult)) {
			return outdoorResult;
		}
	}
	const int slotIndex = g_live.load() ? SlotIndexOf(level) : -1;
	if (slotIndex < 0) {
		return g_levelOriginal(dataFlag, level);  // every other level runs the game's own build, untouched
	}
	BuildCtx ctx;
	ctx.level = level;
	ctx.slotIndex = slotIndex;
	const int id = Read<int32_t>(level, LvlId);
	if (Read<int32_t>(level, LvlType) != MazeType) {
		// Not a maze level (levels.txt DrlgType must be 1): nothing of ours is recorded or written to it.
		plog::Warn("maze slot level %d: not a maze level (levels.txt DrlgType must be 1); building the game's own level", id);
		return g_levelOriginal(dataFlag, level);
	}
	ProbeLevel(level, "before the slot build");
	ProbeLevelList(level);
	bool hadJob = false;
	try {
		{
			// The first time this level is seen in the game, nothing of ours has touched it: record what it declares.
			std::lock_guard<std::mutex> lock(g_lock);
			hadJob = g_jobs[slotIndex] != nullptr;
			// Marked as running in the same hold that reads the job, so a remote apply (MazeRemoteMapOpened) sees this build or this build sees its job.
			g_slotStates[slotIndex].begin();
			const cm::DeclaredSizes::Size size = g_declared.record(id, Read<int32_t>(level, LvlSizeX), Read<int32_t>(level, LvlSizeY));
			ctx.orig.sizeX = size.x;
			ctx.orig.sizeY = size.y;
			ctx.orig.row = g_ownRows.emplace(id, Read<const int32_t*>(level, LvlMazeRow)).first->second;
		}
		std::string why;
		if (const std::optional<Prepared> prep = Prepare(level, slotIndex, ctx.orig.sizeX, ctx.orig.sizeY, &why)) {
			ctx.prep = *prep;
			if (!prep->plan->steer) {
				why = prep->plan->reason;
			} else if (Read<int32_t>(level, LvlTileType) != prep->plan->tileset.levelType) {
				why = std::string("the ") + cm::MazeTilesets[slotIndex].slot + " slot level's LevelType is " + std::to_string(Read<int32_t>(level, LvlTileType)) + " but a " + prep->plan->tileset.name + " map needs " +
				      std::to_string(prep->plan->tileset.levelType) + " (levels.txt LevelType)";
			} else if (GrowerHookMissing(cm::MazeTilesets[slotIndex])) {
				why = std::string("the ") + prep->plan->tileset.name + " room grower was not found or not hooked (see 'cartographer check')";
			} else {
				ctx.steer = true;
			}
		}
		if (!ctx.steer) {
			// A cancelled or replaced job, or an earlier build, may have left the plan's size and private row on the level.
			RestoreSlot(level, ctx.orig);
			plog::Warn("maze slot level %d: building the game's own maze: %s", id, why.c_str());
		} else {
			const cm::Plan& plan = ctx.prep.plan->seedPlan.plan;
			// The size goes in before the original runs (the first room is centred in it and the span checks read it), and
			// never the origin: a world lookup can reach this level from elsewhere (docs/reverse-engineering/cartographer/05-maze-slot.md Q2).
			Write<int32_t>(level, LvlSizeX, plan.levelTilesX);
			Write<int32_t>(level, LvlSizeY, plan.levelTilesY);
			Write<const int32_t*>(level, LvlMazeRow, ctx.prep.row);
			AutomapResetArm(ctx.prep.plan->hash ^ (ctx.prep.job->seed * 0x9E3779B97F4A7C15ull), id);  // a new map starts with an empty automap: skip the read of an earlier map's revealed cells in this layer
			plog::Debug("maze slot level %d: steering '%s' (%s %s %s, seed %llu): %d rooms, level %d x %d tiles, plan %016llx, %d refits", id, ctx.prep.job->name.c_str(),
			           ctx.prep.plan->tileset.name.c_str(), ctx.prep.job->shape.c_str(), ctx.prep.job->size.c_str(), static_cast<unsigned long long>(ctx.prep.job->seed),
			           static_cast<int>(plan.rooms.size()), plan.levelTilesX, plan.levelTilesY, static_cast<unsigned long long>(ctx.prep.plan->hash), ctx.prep.plan->seedPlan.refits);
		}
	} catch (...) {
		ctx.steer = false;
		RestoreSlot(level, ctx.orig);  // a no-op until the declared size was recorded
		plog::Error("maze slot level %d: an exception while preparing the plan; building the game's own maze", id);
	}
	BuildCtx* previous = t_ctx;
	t_ctx = &ctx;  // also unsteered: the special-room hook still suppresses the game's stairs there
	const uint64_t result = g_levelOriginal(dataFlag, level);
	g_slotStates[slotIndex].end(hadJob);
	t_ctx = previous;
	if (ctx.steer) {
		try {
			const cm::Plan& plan = ctx.prep.plan->seedPlan.plan;
			const std::string problem = ctx.fellBack ? ctx.why : cm::specialProblem(plan, ctx.special);
			if (!problem.empty()) {
				plog::Warn("maze slot level %d: %s%s", id, ctx.fellBack ? "the steered build stopped and the game finished it (or, for Arcane, left it partial): " : "the entrance was not placed as planned: ", problem.c_str());
			} else {
				plog::Debug("maze slot level %d: built as planned (%d rooms, entrance %s)", id, static_cast<int>(plan.rooms.size()), plan.entrance.place ? "placed" : "an ordinary room");
			}
			ProbeRooms(level, ctx.prep.plan->tileset, plan, "after the slot build");
			const cm::Tileset &ts = ctx.prep.plan->tileset;
			const int unit = ts.roomTiles > 0 ? ts.roomTiles : 24;
			const int unitY = ts.roomTiles > 0 ? ts.roomH() : 24;
			if (!ctx.fellBack && problem.empty()) {
				MarkArrival(level, plan, unit, unitY);
			} else {
				plog::Warn("maze arrival: left to the game, because the build is not the plan");
			}
			RecordEventRoom(level, slotIndex, plan, unit, unitY);
		} catch (...) {
		}
	}
	return result;
}

}  // namespace

auto MazeBuildSkipsTombGrower(void* level) -> bool {
	const BuildCtx* ctx = t_ctx;
	return ctx != nullptr && ctx->level == level;
}

auto MazeLevelBuildHookTried() -> bool {
	return g_levelBuildTried.load();
}

auto MazeSteeringLive() -> bool {
	return g_live.load();
}

auto MazePartStatuses() -> std::vector<PartStatus> {
	std::vector<PartStatus> out;
	for (const Part& part : g_parts) {
		out.push_back(part.status);
	}
	for (PartStatus& status : TombGrowerStatuses()) {
		out.push_back(std::move(status));
	}
	out.push_back(ArcaneVoidTilePartStatus());
	AutomapResetPartStatuses(out);
	return out;
}

auto IsMazeSlotLevel(int level) -> bool {
	return level > 0 && SlotIndexOfId(level) >= 0;
}

auto IsArcaneSlotLevel(int level) -> bool {
	const int slot = level > 0 ? SlotIndexOfId(level) : -1;
	return slot >= 0 && cm::MazeTilesets[slot].levelType == 19;
}

void SetMazeTables(const std::shared_ptr<const Tables>& tables) {
	for (size_t i = 0; i < cm::MazeTilesetCount; ++i) {
		g_slotLevels[i] = tables != nullptr ? SlotLevel(tables->slots, cm::MazeTilesets[i].slot) : -1;
	}
	g_wovenBase = tables != nullptr ? tables->settings.wovenProbe : 0;
	g_probe = tables != nullptr && (tables->settings.mazeProbe != 0 || tables->settings.autoCheck != 0);  // AutoCheck reads the arrival probe
}

namespace {

// Makes `map` the map the next slot build uses. `seedSalt` is mixed with the job id into the layout seed; when `fixedSeed` is non-zero it is
// the seed as it is (a client takes the host's). With `requireNoBuild` the job is installed only if no slot build has started, tested under the
// same lock hold as the install; returns whether it was installed.
auto SetJob(const MapDef& map, const Tables& tables, uint64_t seedSalt, uint64_t fixedSeed, bool requireNoBuild) -> bool {
	const size_t slot = cm::mazeTilesetIndex(map.tileset);
	if (slot >= cm::MazeTilesetCount) {
		return false;  // not a maze tileset: it has no maze slot level
	}
	auto job = std::make_shared<Job>();
	job->name = map.name;
	job->tileset = map.tileset;
	job->shape = map.shape;
	job->size = map.size;
	job->shapes = tables.shapes;
	std::lock_guard<std::mutex> lock(g_lock);
	if (requireNoBuild && g_slotStates[slot].ranAny()) {
		return false;
	}
	job->id = g_nextJobId++;
	job->seed = fixedSeed != 0 ? fixedSeed : cm::mixSeed(seedSalt, job->id);
	g_jobs[slot] = job;
	g_caches[slot] = {};
	g_entrance = {};
	g_eventRooms[slot] = {};
	g_bossRooms[slot] = {};
	g_arrivalLogged = false;
	g_arrivalResult = 0;
	plog::Info("maze map '%s' (%s, %s, %s) planned with %sseed %llu", map.name.c_str(), map.tileset.c_str(), map.shape.c_str(), map.size.c_str(), fixedSeed != 0 ? "the host's " : "",
	           static_cast<unsigned long long>(job->seed));
	return true;
}

}  // namespace

void MazeMapOpened(const MapDef& map, const Tables& tables, uint64_t seedSalt) {
	SetJob(map, tables, seedSalt, 0, false);
}

auto MazeRemoteMapOpened(const MapDef& map, const Tables& tables, uint64_t hostSeed) -> bool {
	if (hostSeed == 0 || !g_live.load()) {
		return false;  // no plan to take, or steering off
	}
	return SetJob(map, tables, 0, hostSeed, true);  // false when the slot level exists already: it is not rebuilt
}

auto MazeSlotRanAny(int level) -> bool {
	const int slot = SlotIndexOfId(level);
	return slot >= 0 && g_slotStates[slot].ranAny();
}

auto MazeLevelDataFlag() -> int {
	return g_dataFlag.load();
}

auto MazeOpenSeed(int level) -> uint64_t {
	const int slot = SlotIndexOfId(level);
	std::lock_guard<std::mutex> lock(g_lock);
	return slot >= 0 && g_jobs[slot] != nullptr ? g_jobs[slot]->seed : 0;
}

void MazeMapCancelled(int level) {
	const int slot = SlotIndexOfId(level);
	if (slot < 0) {
		return;
	}
	std::lock_guard<std::mutex> lock(g_lock);
	g_jobs[slot].reset();
	g_caches[slot] = {};
}

void MazeGameLeft() {
	g_dataFlag = -1;
	{
		std::lock_guard<std::mutex> tileLock(g_tileLock);
		for (const auto& entry : g_tileLists) {
			plog::Info("[woven] room tile list seen %d time(s): %s", entry.second, entry.first.c_str());
		}
		g_tileLists.clear();
	}
	std::lock_guard<std::mutex> lock(g_lock);
	for (size_t i = 0; i < cm::MazeTilesetCount; ++i) {
		g_closedFillerPieces[i].piece = -1;
		g_jobs[i].reset();
		g_caches[i] = {};
		g_slotStates[i].clear();
		g_eventRooms[i] = {};
		g_bossRooms[i] = {};
	}
	g_declared.clear();
	g_ownRows.clear();
	g_entrance = {};
	g_arrivalLogged = false;
	g_arrivalResult = 0;
}

auto MazeRoomPieceId(const void* drlgRoom) noexcept -> int {
	if (drlgRoom == nullptr || !Readable(drlgRoom, 0x48)) {
		return -1;
	}
	const void* piece = Read<const void*>(drlgRoom, RoomPiece);
	if (piece == nullptr || !Readable(piece, 4)) {
		return -1;
	}
	return Read<int32_t>(piece, PieceId);
}

auto MazeRoomIsFiller(const void* drlgRoom) noexcept -> bool {
	const int id = MazeRoomPieceId(drlgRoom);
	for (const ClosedPiece& closed : g_closedFillerPieces) {
		if (closed.piece.load() >= 0 && id == closed.piece.load()) {
			return true;
		}
	}
	return false;
}

auto LevelRoomRects(const void* level, std::vector<cartographer::eventplan::Rect>* out) noexcept -> bool {
	out->clear();
	if (level == nullptr) {
		return false;
	}
	const void* room = Read<const void*>(level, LvlFirstRoom);
	if (room == nullptr) {
		return false;
	}
	try {
		int count = 0;
		for (; room != nullptr; room = Read<const void*>(room, RoomNext), ++count) {
			if (count >= MaxRooms || !Readable(room, 0x98)) {
				out->clear();
				return false;
			}
			out->push_back({Read<int32_t>(room, RoomX), Read<int32_t>(room, RoomY), Read<int32_t>(room, RoomW), Read<int32_t>(room, RoomH)});
		}
	} catch (...) {
		out->clear();
		return false;
	}
	return !out->empty();
}

auto MazeEventRoom(int level) -> MazeEventRect {
	const int slot = SlotIndexOfId(level);
	std::lock_guard<std::mutex> lock(g_lock);
	return slot >= 0 ? g_eventRooms[slot] : MazeEventRect{};
}

auto MazeArrivalResult() -> int {
	return g_arrivalResult.load();
}

auto MazeBossRoom(int level) -> MazeEventRect {
	const int slot = SlotIndexOfId(level);
	std::lock_guard<std::mutex> lock(g_lock);
	return slot >= 0 ? g_bossRooms[slot] : MazeEventRect{};
}

auto MazeSlotBuilt(int level) -> bool {
	const int slot = SlotIndexOfId(level);
	return slot >= 0 && g_slotStates[slot].blocked();
}

// Any maze slot level is installed.
auto AnyMazeSlot() noexcept -> bool {
	for (const std::atomic<int>& slot : g_slotLevels) {
		if (slot.load(std::memory_order_relaxed) > 0) {
			return true;
		}
	}
	return false;
}

auto MazeArrivalPending() -> bool {
	return g_probe.load(std::memory_order_relaxed) && !g_arrivalLogged.load(std::memory_order_relaxed) && AnyMazeSlot();
}

auto MapIsMaze(const MapDef& map) -> bool {
	cm::Tileset ts;
	return cm::builtinTileset(map.tileset, ts);
}

auto MazeTilesetProblem(const MapDef& map, const Tables& tables) -> std::string {
	cm::Tileset ts;
	if (!cm::builtinTileset(map.tileset, ts)) {
		return {};
	}
	const cm::MazeTileset* row = cm::findMazeTileset(map.tileset);
	if (row != nullptr && g_live.load() && GrowerHookMissing(*row)) {
		return "Cartographer: the " + ts.name + " room grower was not found in this game build or its hook was refused, so " + ts.name + " map '" + map.name + "' is not opened (see 'cartographer check').";
	}
	for (const Slot& slot : tables.slots) {
		if (EqualsNoCase(slot.name, MapSlotName(map))) {
			return cm::slotTypeProblem(ts, slot.levelType, map.name);
		}
	}
	return {};  // no slot for the map's tileset: the "not installed" message says so
}

// `room` is what UnitRoom returned: the player's server room. Its DRLG room (+0x18) carries the position and size the build
// wrote (the server room's own +0x60.. are not a tile rect). Every pointer goes through Read, so a wrong layout logs zeros.
void MazeProbeArrival(void* room, int32_t levelId) {
	if (!g_probe.load() || room == nullptr || !IsMazeSlotLevel(levelId) || g_arrivalLogged.exchange(true)) {
		return;
	}
	Entrance entrance;
	{
		std::lock_guard<std::mutex> lock(g_lock);
		entrance = g_entrance;
	}
	const void* drlg = Read<const void*>(room, ServerRoomDrlg);
	const int32_t x = Read<int32_t>(drlg, RoomX), y = Read<int32_t>(drlg, RoomY), w = Read<int32_t>(drlg, RoomW), h = Read<int32_t>(drlg, RoomH);
	if (drlg == nullptr || w <= 0 || h <= 0) {
		plog::Info("[maze probe] arrival: the player's server room %p has no readable DRLG room (%p)", room, drlg);
		return;
	}
	const bool haveCell = entrance.unit > 0 && entrance.levelId == levelId;
	// Integer division rounds toward zero, so a room left of or above the box would land in cell 0: say it is outside instead.
	const bool outsideBox = haveCell && (x < entrance.minX || y < entrance.minY);
	const bool inCell = haveCell && !outsideBox;
	const int32_t cellX = inCell ? entrance.minX + (x - entrance.minX) / entrance.unit * entrance.unit : 0;
	const int32_t cellY = inCell ? entrance.minY + (y - entrance.minY) / entrance.unitY * entrance.unitY : 0;
	char cell[64];
	if (outsideBox) {
		std::snprintf(cell, sizeof(cell), "outside the room box");
	} else {
		std::snprintf(cell, sizeof(cell), "(%d,%d)", cellX, cellY);
	}
	g_arrivalResult = entrance.known && inCell ? (cellX == entrance.x && cellY == entrance.y ? 1 : 2) : 3;
	plog::Info("[maze probe] arrival: the player is in DRLG room %p (server room %p) of level %d at (%d,%d) size %d x %d, in plan cell %s; the entrance cell is %s (%d,%d)%s", drlg,
	           room, levelId, x, y, w, h, cell, entrance.known ? "at" : "unknown, last seen at", entrance.x, entrance.y,
	           entrance.known && inCell ? (cellX == entrance.x && cellY == entrance.y ? ": ARRIVAL IS IN THE ENTRANCE CELL" : ": arrival is NOT in the entrance cell") : "");
}

void InstallMazeHooks(const D2RL::PluginContext* context, const std::vector<SignatureOverride>& overrides, const CodeRange* ranges, int count) {
	for (Part& part : g_parts) {
		ResolvePart(context, overrides, ranges, count, part);
	}
	bool allOn = true;
	for (int i = 0; i < MazeSteerParts; ++i) {
		allOn = allOn && g_parts[i].status.on;
	}
	if (!allOn) {
		// Nothing is hooked: one missing part turns only the maze steering off, and a half-installed set could not be taken out.
		for (Part& part : g_parts) {
			if (part.status.on) {
				part.status.on = false;
				part.status.detail = "off: not hooked, because another maze part was not found";
			}
		}
		plog::Warn("maze steering is off: not every maze part was found (see 'cartographer check'); Cave and Crypt maps are refused, the others still work");
		return;
	}
	const auto install = [&](MazePartId id, void* target, void** original) {
		Part& part = g_parts[id];
		if (id == LevelBuild) {
			g_levelBuildTried = true;
		}
		const uint64_t rva = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(part.address) - context->exeBase);
		const bool hooked = context->InstallInlineHook(rva, part.guard, part.hookSize, target, original);
		return HookOutcome(part, hooked, *original != nullptr);
	};
	// Inner hooks first; the level build, which switches the others on, last.
	bool ok = install(MazeRingGrower, reinterpret_cast<void*>(&RingHook), reinterpret_cast<void**>(&g_ringOriginal));
	ok = ok && install(MazeEntranceExit, reinterpret_cast<void*>(&SpecialHook), reinterpret_cast<void**>(&g_specialOriginal));
	ok = ok && install(MazeWalk, reinterpret_cast<void*>(&WalkHook), reinterpret_cast<void**>(&g_walkOriginal));
	if (ok && g_parts[ArcaneGrower].status.on) {
		// Optional: only Arcane maps need it. A refusal leaves the part off, and Arcane maps are refused (MazeTilesetProblem, LevelBuildHook).
		g_growerHooked = install(ArcaneGrower, reinterpret_cast<void*>(&ArcaneGrowerHook), reinterpret_cast<void**>(&g_growerOriginal));
	}
	if (ok && g_parts[CatacombsGrower].status.on) {
		g_catGrowerHooked = install(CatacombsGrower, reinterpret_cast<void*>(&CatacombsGrowerHook), reinterpret_cast<void**>(&g_catGrowerOriginal));
	}
	if (ok) {
		InstallTombGrowerHooks(context, overrides, ranges, count);  // optional, like Arcane's: a refusal refuses only Tombs maps (GrowerHookMissing)
		InstallArcaneVoidTile(context, overrides, ranges, count);  // optional: without it Arcane maps' void blocks missiles (issue #566)
	}
	ok = ok && install(LevelBuild, reinterpret_cast<void*>(&LevelBuildHook), reinterpret_cast<void**>(&g_levelOriginal));
	if (!ok) {
		plog::Warn("maze steering is off: a hook was refused (see 'cartographer check'); the hooks that went in pass straight through");
		return;
	}
	g_live = true;
	if (g_wovenBase.load() > 0) {
		// Debug only; a refusal leaves the steering and the guest write as they are (the tile list is just not logged).
		Part& part = g_parts[RoomTileLoader];
		if (part.status.on) {
			const uint64_t rva = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(part.address) - context->exeBase);
			const bool hooked = context->InstallInlineHook(rva, part.guard, part.hookSize, reinterpret_cast<void*>(&RoomTileLoaderHook), reinterpret_cast<void**>(&g_roomTilesOriginal));
			(void)HookOutcome(part, hooked, g_roomTilesOriginal != nullptr);
		}
	}
}

}  // namespace carto
