// bind-and-summon: the engine side. Evidence for every signature: docs/reverse-engineering/bind-and-summon.md.
//
// Keep: a hook before D2Game's pet table free (PlayerPets.cpp); the first call as a player leaves a game, while the
// pets still exist, writes each living summon (monster, summoning skill, level) to a file per character:
// <name>.pets next to <name>.d2s in the save folder, else <config folder>\bind-and-summon\<name>.pets (see PetPath),
// written to a temporary file, then moved over the old one.
// Bring back: a hook after the save loader's bound demon record, which runs when that character enters a game (and,
// as a fallback, one after the pet warp of an act change), reads and deletes that file and summons each pet again with
// its own skill (see bas::RestoreFor). All hooks run on the game server thread.
//
// No threads of our own and nothing left running at unload, so the original plugin's close-time crash (0xC0000409)
// should not apply to this rewrite.
#include "persist.h"

#include "bas_logic.h"
#include "log.h"

#define NOMINMAX
#include <windows.h>
// shlobj.h needs windows.h first
#include <D2RLPlugin/threads.h>

#include <knownfolders.h>
#include <shlobj.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>

namespace {

// --- Engine: found by signature (values in comments are build 93847's) ----------------------------------------------

struct Site {
	const char* name;
	const char* pattern;
	const uint8_t* at = nullptr;  // the match
};

// Pet table free 0x4feec0 (game, player), matched 14 bytes in. Hooked: PUSH RBP/RSI/R14/R15, SUB RSP,0x38, two MOVs.
Site g_petFree {"pet table free", "4C 8B FA 48 8B CA E8 ?? ?? ?? ?? 4C 8B F0 48 85 C0 75 13"};
constexpr uint8_t PetFreeEntry[] = {0x40, 0x55, 0x56, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x38, 0x48, 0x8B, 0xE9, 0x4C, 0x8B, 0xFA};
// Pet warp 0x500a40 (game, player, x, y), matched 14 bytes in. Hooked: two MOVs to the shadow space, five PUSHes.
Site g_warpPets {"pet warp", "41 55 41 56 48 8D AC 24 50 FE FF FF 48 81 EC B0 02 00 00"};
constexpr uint8_t WarpPetsEntry[] = {0x48, 0x89, 0x74, 0x24, 0x20, 0x48, 0x89, 0x54, 0x24, 0x10, 0x55, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56};
constexpr size_t EntrySkip = 14;

// Save loader's bound demon record 0x531510 (game, player, &cursor, end, size), matched at its entry; called once per
// character entering a game, after the Iron Golem record. Hooked: three PUSHes, LEA RBP, SUB RSP.
Site g_demonLoad {"save demon record",
                  "40 55 41 54 41 55 48 8D 6C 24 C1 48 81 EC F0 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45 0F 80 B9 06 01 00 00 01 4D 8B E8"};
constexpr uint8_t DemonLoadEntry[] = {0x40, 0x55, 0x41, 0x54, 0x41, 0x55, 0x48, 0x8D, 0x6C, 0x24, 0xC1, 0x48, 0x81, 0xEC, 0xF0, 0x00, 0x00, 0x00};
// FindUnit 0x48fe80 (game, type, id), matched 15 bytes in
Site g_findUnit {"find unit", "41 8B D8 8B F2 48 8B F9 48 85 C9 75 13 88 4C 24 38 48 8D 4C 24 38 E8 ?? ?? ?? ?? 84 C0 74 01 CC 83 FE 05"};
// SkillLevel 0x33d1e0 (unit, skill, 1, 0), matched 14 bytes in
Site g_skillLevel {"skill level", "88 4C 24 30 48 8D 4C 24 30 E8 ?? ?? ?? ?? 84 C0 74 01 CC 33 C0 48 83 C4 20 5F"};
// Raise Skeleton's do function 0x55e440 (srvdo 31) from its 21st byte: its calls give the target check, the skill
// record, the summon class and the pet type count.
Site g_skelHead {"raise skeleton head",
	"55 41 54 41 55 41 56 41 57 48 8D 6C 24 C9 48 81 EC B0 00 00 00 41 8B D9 45 8B E0 4C 8B FA 4C 8B F1 E8 ?? ?? ?? ?? "
	"48 8B F0 48 85 C0 74 71 33 D2 48 8B C8 E8 ?? ?? ?? ?? 85 C0 74 63 44 8B CB 45 8B C4 49 8B D7 49 8B CE E8 ?? ?? ?? ?? "
	"41 0F B6 8E 06 01 00 00 41 8B D4 E8 ?? ?? ?? ?? 4C 8B E8 48 85 C0 74 3A 33 FF 48 8D 45 E3 48 89 7C 24 30 44 8B CB "
	"48 89 7C 24 28 45 8B C4 33 D2 48 89 44 24 20 49 8B CF E8 ?? ?? ?? ?? 89 45 DF 85 C0 79 31 48 8D 4D C7 E8 ?? ?? ?? ?? "
	"84 C0 74 01 CC 33 C0 4C 8D 9C 24 B0 00 00 00 49 8B 5B 30 49 8B 73 38 49 8B 7B 40 49 8B E3 41 5F 41 5E 41 5D 41 5C "
	"5D C3 41 0F BE 9D 12 01 00 00 89 5D E7 85 DB 78 CE 41 0F B6 8E 06 01 00 00 E8 ?? ?? ?? ?? 3B D8 7D BD"};
constexpr size_t SkelHeadAt = 0x14;  // the match is this far into the function
// ... and its tail: the summon and everything done to the new pet
Site g_skelTail {"raise skeleton tail",
	"45 8B 85 14 01 00 00 89 7C 24 20 E8 ?? ?? ?? ?? 48 8D 55 EF 89 45 17 49 8B CE E8 ?? ?? ?? ?? 48 8B D8 48 85 C0 0F 84 "
	"?? ?? ?? ?? 45 33 C9 89 7C 24 20 4C 8B C0 49 8B D7 49 8B CE E8 ?? ?? ?? ?? 44 8B 4D D7 4C 8B C3 49 8B D7 89 7C 24 28 "
	"49 8B CE 44 89 64 24 20 E8 ?? ?? ?? ?? 49 8B CF E8 ?? ?? ?? ?? 89 74 24 30 45 8B CC 89 44 24 28 4C 8B C3 49 8B D7 89 "
	"7C 24 20 49 8B CE E8 ?? ?? ?? ?? 48 8B D3 49 8B CF E8 ?? ?? ?? ?? 49 8B CF E8 ?? ?? ?? ?? 44 8B C8 45 33 C0 48 8B D3 "
	"49 8B CE E8 ?? ?? ?? ??"};
// ... and the corpse's removal (RemoveUnit 0x48faa0)
Site g_skelRemove {"raise skeleton remove", "8B C7 8B D3 48 8B C8 E8 ?? ?? ?? ?? 48 8B D6 49 8B CE E8 ?? ?? ?? ??"};
// The summon 0x4350e0 at its room lookup: the unit's room, the room at x/y, SpawnMonster and the unit flag setter
Site g_summonRoom {"summon spawn",
	"E8 ?? ?? ?? ?? 44 8B C3 41 8B D6 48 8B C8 E8 ?? ?? ?? ?? 4C 8B F8 48 85 C0 0F 84 ?? ?? ?? ?? 0F BF 57 10 41 BD 42 00 "
	"00 00 8B 4F 18 44 8B CB 66 44 89 6C 24 38 45 8B C6 C7 44 24 30 FF FF FF FF 89 4C 24 28 48 8B CD 89 54 24 20 48 8B D0 "
	"E8 ?? ?? ?? ?? 48 8B F0 48 85 C0 75 43 F6 07 04 0F 85 ?? ?? ?? ?? 0F BF 4F 10 44 8B CB 8B 47 18 45 8B C6 66 44 89 6C "
	"24 38 49 8B D7 C7 44 24 30 04 00 00 00 89 44 24 28 89 4C 24 20 48 8B CD E8 ?? ?? ?? ?? 48 8B F0 48 85 C0 0F 84 ?? ?? "
	"?? ?? 8B 07 41 BF 01 00 00 00 A8 08 75 12 45 8B C7 BA 00 00 00 80 48 8B CE E8 ?? ?? ?? ?? 8B 07"};
// Bind Demon's do function 0x520cf0 (srvdo 158) after its roll: what it does to the monster, the bind 0x51ef90, after
Site g_bind {"bind demon",
	"48 8B CF E8 ?? ?? ?? ?? 48 8B 8E D0 01 00 00 48 8B D7 E8 ?? ?? ?? ?? 4C 8B C5 48 8B D7 48 8B CE E8 ?? ?? ?? ?? 48 8B "
	"97 C0 00 00 00 48 8B CE E8 ?? ?? ?? ?? 33 D2 48 8B CF E8 ?? ?? ?? ?? 48 8B CF E8 ?? ?? ?? ?? 48 8B CD E8 ?? ?? ?? ?? "
	"C6 44 24 30 01 45 8B CF 89 44 24 28 4C 8B C7 48 8B D5 44 89 64 24 20 48 8B CE E8 ?? ?? ?? ?? 84 C0 74 26 BA 01 00 00 "
	"00 48 8B CF E8 ?? ?? ?? ?? BA 08 00 00 00 48 8B CF 44 8D 42 F9 E8 ?? ?? ?? ?? 48 8B CF E8 ?? ?? ?? ??"};
// The skill start and do tables (srvstfunc, srvdofunc), from the LEA in their dispatchers
Site g_startTable {"skill start table", "66 83 F9 5A 77 62 48 8B C1 48 8D 0D ?? ?? ?? ?? 48 83 3C C1 00 48 8D 3C C1 74 4D 48 8B CD"};
Site g_doTable {"skill do table", "49 63 C0 4C 8B F1 48 8D 0D ?? ?? ?? ?? 48 89 7C 24 38 48 83 3C C1 00"};
// The summon 0x4350e0 (game, &params), from Raise Skeleton's tail. Hooked while a pet is brought back: MOV, MOV, 5 PUSHes.
constexpr uint8_t SummonEntry[] = {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x6C, 0x24, 0x20, 0x56, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57};

// Unit, player data and skill record fields
constexpr int MonsterLook = 0x08;
constexpr int UnitId = 0x08;
constexpr int UnitPath = 0x38, PathX = 0x02, PathY = 0x06;   // a player's dynamic path: uint16 x, y
constexpr int PathTargetX = 0x10, PathTargetY = 0x12;           // its target point (0x341cc0, 0x341cd0)
constexpr int UnitType = 0x00, UnitClass = 0x04, UnitData = 0x10, UnitSkills = 0x100, UnitMonsterGroup = 0xc0;
constexpr int PlayerName = 0x00, PlayerPets = 0x98;         // player data: char[0x40] name, pet table
constexpr int SkillsFirst = 0x00, SkillNext = 0x08, SkillRecord = 0x00;  // skill list, skill node, node -> record
constexpr int RecId = 0x00, RecClass = 0x2c, RecStart = 0x4c, RecDo = 0x4e, RecSummon = 0x110, RecPetType = 0x112,
              RecPetMax = 0x114;
constexpr int GameDataFlag = 0x106, GameMonsterRegions = 0x1d0;
constexpr int TablesPetTypes = 0x12d8, TablesPetTypeCount = 0x12e0, PetTypeSize = 200, PetTypeFlags = 4;
constexpr uint8_t PetTypeWarp = 1;                           // pettype.txt warp: the pet follows its owner
constexpr int PetEntrySize = 0x20, NodeFlags = 0x00, NodeId = 0x04, NodeNext = 0x18;
constexpr uint32_t UnitPlayer = 0, UnitMonster = 1;
constexpr int DoRaiseSkeleton = 31, StartRaiseSkeleton = 15, DoTableSize = 256;
constexpr int RaiseSkeleton = 70, RaiseSkeletalMage = 80;
constexpr int ModeNeutral = 1;

struct SummonParams {
	uint32_t flags;  // 1: at x/y; 0: at the owner's target unit, else the owner's target point
	uint32_t pad;
	void* owner;
	int16_t monster;
	int16_t zero12;
	int32_t zero14;
	int32_t mode;
	int32_t x, y;
	int32_t petType, petMax;
	int32_t zero2c;
};
static_assert(sizeof(SummonParams) == 0x30);

using PetFreeFn = void (*)(void* game, void* player) noexcept;
using WarpPetsFn = void (*)(void* game, void* player, int32_t x, int32_t y) noexcept;
using DemonLoadFn = int32_t (*)(void* game, void* player, void* cursor, uint64_t end, uint64_t size) noexcept;
using SkillFn = int64_t (*)(void* game, void* unit, int32_t skill, int32_t level) noexcept;  // srvst / srvdo
using FindUnitFn = void* (*)(void* game, uint32_t type, uint32_t id) noexcept;
using SkillLevelFn = int32_t (*)(void* unit, void* skill, int32_t bonus, int32_t zero) noexcept;
using SkillRecordFn = uint8_t* (*)(uint32_t dataFlag, int32_t skill) noexcept;
using SummonClassFn = int32_t (*)(void* owner, int32_t zero, int32_t skill, int32_t level, int32_t* mode, void*, void*) noexcept;
using DataTablesFn = uint8_t* (*)(uint32_t dataFlag) noexcept;
using EvalCalcFn = int32_t (*)(uint32_t dataFlag, void* unit, int32_t calc, int32_t skill, int32_t level) noexcept;
using SummonFn = void* (*)(void* game, SummonParams* params) noexcept;
using PetLevelFn = void (*)(void* game, void* owner, void* pet, int32_t zero, int32_t level) noexcept;
using SkelBonusFn = void (*)(void* game, void* owner, void* pet, int32_t corpseValue, int32_t skill, int32_t level) noexcept;
using OwnerValueFn = int32_t (*)(void* unit) noexcept;
using SkillToPetFn = void (*)(void* game, void* owner, void* pet, int32_t skill, int32_t level, int32_t ownerValue, int32_t zero) noexcept;
using SkelExtraFn = void (*)(void* owner, void* pet) noexcept;
using PetAiFn = void (*)(void* game, void* pet, int32_t zero, int32_t ownerValue) noexcept;
using RemoveUnitFn = void (*)(void* game, void* unit) noexcept;
using UnitRoomFn = void* (*)(void* unit) noexcept;
using FindRoomFn = void* (*)(void* room, int32_t x, int32_t y) noexcept;
using SpawnFn = void* (*)(void* game, void* room, int32_t x, int32_t y, int32_t monster, int32_t mode, int32_t search, int16_t flags) noexcept;
using SetFlagFn = void (*)(void* unit, uint32_t flag, int32_t on) noexcept;
using UnitFn = void (*)(void* unit) noexcept;
using UnitIntFn = void (*)(void* unit, int32_t value) noexcept;
using UnitIntIntFn = void (*)(void* unit, int32_t a, int32_t b) noexcept;
using PtrUnitFn = void (*)(void* a, void* unit) noexcept;
using GameUnitPlayerFn = void (*)(void* game, void* unit, void* player) noexcept;
using BindFn = bool (*)(void* game, void* player, void* monster, int32_t skill, int32_t level, int32_t ownerValue, uint8_t fresh) noexcept;

struct Engine {
	FindUnitFn findUnit;
	SkillLevelFn skillLevel;
	SkillRecordFn skillRecord;
	SummonClassFn summonClass;
	DataTablesFn dataTables;
	EvalCalcFn evalCalc;
	SummonFn summon;
	PetLevelFn petLevel;
	SkelBonusFn skelBonus;
	OwnerValueFn ownerValue;   // the owner's value SkillToPet takes (unit +0x12c)
	SkillToPetFn skillToPet;
	SkelExtraFn skelExtra;
	OwnerValueFn ownerAiValue;  // the owner's value the pet AI takes (unit +0x130)
	PetAiFn petAi;
	RemoveUnitFn removeUnit;
	UnitRoomFn unitRoom;
	FindRoomFn findRoom;
	SpawnFn spawn;
	SetFlagFn setFlag;
	UnitFn bindPrep0;            // what Bind Demon does to its target before the bind
	PtrUnitFn bindPrep1;         // (game's monster regions, monster)
	GameUnitPlayerFn bindPrep2;  // (game, monster, player)
	PtrUnitFn bindPrep3;         // (game, monster's group)
	UnitIntFn bindPrep4;         // (monster, 0)
	UnitFn bindPrep5;
	BindFn bind;
	UnitIntFn bindPost0;         // (monster, 1)
	UnitIntIntFn bindPost1;      // (monster, 8, 1)
	UnitFn bindPost2;
};
Engine g_engine {};

PetFreeFn g_petFreeOriginal = nullptr;
WarpPetsFn g_warpPetsOriginal = nullptr;
DemonLoadFn g_demonLoadOriginal = nullptr;
SummonFn g_summonOriginal = nullptr;
const uint8_t* g_doTableAt = nullptr;  // srvdofunc table: read at each bring back, so another plugin's function counts
SkillFn g_start15 = nullptr;  // the start and do slots' functions before ours
SkillFn g_do31 = nullptr;

const D2RL::PluginContext* g_context = nullptr;
bas::Settings g_settings;
std::atomic<bool> g_persistOn{false}, g_corpseFreeOn{false};
// The parts: a missing signature turns off only the part that needs it
bool g_skeletonsOn = false, g_ownDoOn = false, g_demonsOn = false;
std::atomic<int> g_layout{0};  // skill record layout: 0 not checked, 1 as expected, -1 not (persistence stays off)

// --- The kept pets: one file per character -------------------------------------------------------------------------

using bas::MaxPets;
using bas::SavedPet;

wchar_t g_petDir[MAX_PATH] = L"";  // <config folder>\bind-and-summon\ ; empty: keeping is off
SRWLOCK g_lock = SRWLOCK_INIT;     // g_last
std::atomic<uint32_t> g_kept{0}, g_restored{0}, g_demonsRestored{0}, g_failed{0}, g_corpseFree{0}, g_faults{0}, g_fileErrors{0};
char g_last[200] = "none";  // the last keep or bring back, for the status command

void SetLast(const char* text) noexcept {
	AcquireSRWLockExclusive(&g_lock);
	std::snprintf(g_last, sizeof(g_last), "%s", text);
	ReleaseSRWLockExclusive(&g_lock);
	plog::Info("%s", text);
}

void FileError(const char* what, const char* name) noexcept {
	if (plog::Sample(g_fileErrors)) {
		plog::Warn("%s for %s failed (error %lu, %u so far)", what, name, GetLastError(), g_fileErrors.load());
	}
}

wchar_t g_saveDir[MAX_PATH] = L"";  // the mod's save folder: Saved Games\Diablo II Resurrected[\mods\<savepath>]

auto ReadSmall(const wchar_t* path, char* out, size_t size) noexcept -> bool {
	HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) {
		return false;
	}
	DWORD read = 0;
	const bool ok = ReadFile(file, out, static_cast<DWORD>(size - 1), &read, nullptr) != FALSE;
	CloseHandle(file);
	out[ok ? read : 0] = '\0';
	return ok;
}

// The save folder from the active mod's modinfo.json savepath, as multispec finds it
void FindSaveDir(const D2RL::PluginContext* context) noexcept {
	char savepath[MAX_PATH] = "";
	if (context->activeMod != nullptr && context->activeMod[0] != '\0' && context->modDirectory != nullptr) {
		wchar_t mod[128] = L"";
		MultiByteToWideChar(CP_UTF8, 0, context->activeMod, -1, mod, 128);
		wchar_t path[MAX_PATH];
		static char json[8192];
		if ((std::swprintf(path, MAX_PATH, L"%ls\\modinfo.json", context->modDirectory) > 0 && ReadSmall(path, json, sizeof(json))) ||
		    (std::swprintf(path, MAX_PATH, L"%ls\\%ls.mpq\\modinfo.json", context->modDirectory, mod) > 0 &&
		     ReadSmall(path, json, sizeof(json)))) {
			bas::ModinfoSavePath(json, savepath, sizeof(savepath));
		}
	}
	PWSTR saved = nullptr;
	if (FAILED(SHGetKnownFolderPath(FOLDERID_SavedGames, 0, nullptr, &saved)) || saved == nullptr) {
		return;
	}
	wchar_t sp[MAX_PATH] = L"";
	MultiByteToWideChar(CP_UTF8, 0, savepath, -1, sp, MAX_PATH);
	size_t n = std::wcslen(sp);
	while (n > 0 && (sp[n - 1] == L'/' || sp[n - 1] == L'\\')) {
		sp[--n] = L'\0';
	}
	for (wchar_t* c = sp; *c != L'\0'; ++c) {
		*c = *c == L'/' ? L'\\' : *c;
	}
	if (n > 0) {
		std::swprintf(g_saveDir, MAX_PATH, L"%ls\\Diablo II Resurrected\\mods\\%ls", saved, sp);
	} else {
		std::swprintf(g_saveDir, MAX_PATH, L"%ls\\Diablo II Resurrected", saved);
	}
	CoTaskMemFree(saved);
}

// The character's pets file: next to <name>.d2s in the save folder, so it is keyed by save folder and name; a
// character with no save there (a TCP/IP guest) uses <config folder>\bind-and-summon\<name>.pets. False for a name
// that is not a plain character name.
auto PetPath(const char* name, const wchar_t* suffix, wchar_t* out) noexcept -> bool {
	if (g_petDir[0] == L'\0' || !bas::SafeName(name)) {
		return false;
	}
	wchar_t wide[bas::NameBytes] {};
	if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, wide, static_cast<int>(bas::NameBytes)) == 0) {
		return false;
	}
	wchar_t d2s[MAX_PATH];
	if (g_saveDir[0] != L'\0' && std::swprintf(d2s, MAX_PATH, L"%ls\\%ls.d2s", g_saveDir, wide) > 0 &&
	    GetFileAttributesW(d2s) != INVALID_FILE_ATTRIBUTES) {
		return std::swprintf(out, MAX_PATH, L"%ls\\%ls%ls", g_saveDir, wide, suffix) > 0;
	}
	return std::swprintf(out, MAX_PATH, L"%ls%ls%ls", g_petDir, wide, suffix) > 0;
}

// Replaces the character's file (atomic: a temporary file moved over it). False when nothing was kept.
auto WritePets(const char* name, const SavedPet* pets, int n) noexcept -> bool {
	wchar_t path[MAX_PATH], temp[MAX_PATH];
	if (!PetPath(name, L".pets", path) || !PetPath(name, L".pets.tmp", temp)) {
		plog::Warn("no pets file for the name \"%s\"; the summons are not kept", name);
		return false;
	}
	uint8_t data[bas::MaxFileSize];
	const DWORD size = static_cast<DWORD>(bas::EncodePets(pets, n, data));
	HANDLE file = CreateFileW(temp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) {
		FileError("writing the pets file", name);
		return false;
	}
	DWORD written = 0;
	const bool ok = WriteFile(file, data, size, &written, nullptr) && written == size && FlushFileBuffers(file);
	CloseHandle(file);
	if (!ok || !MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
		FileError("writing the pets file", name);
		DeleteFileW(temp);
		return false;
	}
	return true;
}

// Reads and deletes the character's file: its pets, or 0 for none or a missing file. A file that cannot be read now stays for
// the next try, and one that is not ours or damaged is set aside as <name>.pets.bad: it may be all that is left of the pets.
auto TakePets(const char* name, SavedPet* out) noexcept -> int {
	wchar_t path[MAX_PATH];
	if (!PetPath(name, L".pets", path)) {
		return 0;
	}
	HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) {
		if (GetLastError() != ERROR_FILE_NOT_FOUND) {
			FileError("reading the pets file", name);
		}
		return 0;
	}
	uint8_t data[bas::MaxFileSize + 1];
	DWORD size = 0;
	const bool read = ReadFile(file, data, sizeof(data), &size, nullptr) != FALSE;
	if (!read) {
		FileError("reading the pets file", name);
	}
	CloseHandle(file);
	if (!read) {
		return 0;
	}
	const int n = bas::DecodePets(data, size, out);
	if (n < 0) {
		wchar_t bad[MAX_PATH];
		if (PetPath(name, L".pets.bad", bad) && MoveFileExW(path, bad, MOVEFILE_REPLACE_EXISTING)) {
			plog::Warn("pets file for %s is damaged; set aside as %s.pets.bad", name, name);
		} else {
			FileError("setting aside the damaged pets file", name);
		}
		return 0;
	}
	DeleteFileW(path);  // brought back once; the next leave writes it again
	return n;
}

auto At8(const void* p, int offset) noexcept -> uint8_t {
	return *(static_cast<const uint8_t*>(p) + offset);
}
template <typename T>
auto At(const void* p, int offset) noexcept -> T {
	T v;
	std::memcpy(&v, static_cast<const uint8_t*>(p) + offset, sizeof(T));
	return v;
}

auto PlayerData(void* player) noexcept -> uint8_t* {
	return player != nullptr && At<uint32_t>(player, UnitType) == UnitPlayer ? At<uint8_t*>(player, UnitData) : nullptr;
}

void CopyName(const uint8_t* data, char* out) noexcept {
	std::memcpy(out, data + PlayerName, bas::NameBytes);
	out[bas::NameBytes - 1] = '\0';
}

// The record layout is checked once, on Raise Skeleton (start 15, do 31, a skeleton pet type, charclass Necromancer).
auto LayoutOk(uint32_t dataFlag) noexcept -> bool {
	if (g_layout == 0) {
		const uint8_t* rec = g_engine.skillRecord(dataFlag, RaiseSkeleton);
		const bool ok = rec != nullptr && At<int16_t>(rec, RecId) == RaiseSkeleton && At<int16_t>(rec, RecStart) == StartRaiseSkeleton &&
		                At<int16_t>(rec, RecDo) == DoRaiseSkeleton && static_cast<int8_t>(At8(rec, RecPetType)) > 0 &&
		                static_cast<int8_t>(At8(rec, RecClass)) == 2;
		g_layout = ok ? 1 : -1;
		if (!ok) {
			plog::Warn("skill record layout not as expected (Raise Skeleton): keeping and bringing back summons is off");
		}
	}
	return g_layout == 1;
}

// The owner's skill that summons `monster` as `petType`; else the first of that pet type; null for neither.
auto OwnerSkill(void* owner, int petType, int32_t monster) noexcept -> void* {
	const uint8_t* list = At<uint8_t*>(owner, UnitSkills);
	void* any = nullptr;
	for (uint8_t* s = list != nullptr ? At<uint8_t*>(list, SkillsFirst) : nullptr; s != nullptr; s = At<uint8_t*>(s, SkillNext)) {
		const uint8_t* rec = At<uint8_t*>(s, SkillRecord);
		if (rec == nullptr || static_cast<int8_t>(At8(rec, RecPetType)) != petType) {
			continue;
		}
		if (At<int16_t>(rec, RecSummon) == monster) {
			return s;
		}
		if (any == nullptr) {
			any = s;
		}
	}
	return any;
}

auto OwnerSkillById(void* owner, int32_t skill) noexcept -> void* {
	const uint8_t* list = At<uint8_t*>(owner, UnitSkills);
	for (uint8_t* s = list != nullptr ? At<uint8_t*>(list, SkillsFirst) : nullptr; s != nullptr; s = At<uint8_t*>(s, SkillNext)) {
		const uint8_t* rec = At<uint8_t*>(s, SkillRecord);
		if (rec != nullptr && At<int16_t>(rec, RecId) == skill) {
			return s;
		}
	}
	return nullptr;
}

auto RestoreOn(bas::Restore how) noexcept -> bool {
	switch (how) {
	case bas::Restore::Skeleton: return g_skeletonsOn;
	case bas::Restore::OwnDo: return g_ownDoOn;
	case bas::Restore::Demon: return g_demonsOn;
	default: return false;
	}
}

// Every warp pet of `player` that a summon skill of theirs made, in pet type order, that this plugin can bring back.
auto Collect(void* game, void* player, SavedPet* out) noexcept -> int {
	uint8_t* data = PlayerData(player);
	const uint8_t* table = data != nullptr ? At<uint8_t*>(data, PlayerPets) : nullptr;
	const uint32_t dataFlag = At8(game, GameDataFlag);
	if (table == nullptr || !LayoutOk(dataFlag)) {
		return -1;
	}
	const uint8_t* tables = g_engine.dataTables(dataFlag);
	const int64_t typeCount = At<int64_t>(tables, TablesPetTypeCount);
	const uint8_t* types = At<uint8_t*>(tables, TablesPetTypes);
	const uint8_t* entries = At<uint8_t*>(table, 0);
	const int playerClass = At<int32_t>(player, UnitClass);
	int n = 0;
	for (int type = 1; type < typeCount && entries != nullptr; ++type) {
		if ((At8(types + static_cast<size_t>(type) * PetTypeSize, PetTypeFlags) & PetTypeWarp) == 0) {
			continue;
		}
		for (const uint8_t* node = At<uint8_t*>(entries + static_cast<size_t>(type) * PetEntrySize, 0); node != nullptr;
		     node = At<uint8_t*>(node, NodeNext)) {
			if ((At8(node, NodeFlags) & 1) != 0) {
				continue;
			}
			void* pet = g_engine.findUnit(game, UnitMonster, At<uint32_t>(node, NodeId));
			if (pet == nullptr || n == MaxPets) {
				continue;
			}
			const int32_t monster = At<int32_t>(pet, UnitClass);
			void* skill = OwnerSkill(player, type, monster);
			const uint8_t* rec = skill != nullptr ? At<uint8_t*>(skill, SkillRecord) : nullptr;
			if (rec == nullptr) {
				continue;  // not from a skill of theirs: the hireling, a pet from another source
			}
			const bas::Restore how = bas::RestoreFor(At<int16_t>(rec, RecDo));
			const bool demon = how == bas::Restore::Demon;
			if (!RestoreOn(how) ||
			    (demon ? !bas::KeepsDemon(g_settings, playerClass) : !bas::KeepsSummon(g_settings, static_cast<int8_t>(At8(rec, RecClass))))) {
				continue;  // a pet we could not bring back is left to D2R
			}
			out[n] = {monster, At<int16_t>(rec, RecId), g_engine.skillLevel(player, skill, 1, 0), demon ? 1 : 0, {}};
			if (const uint8_t* md = At<uint8_t*>(pet, UnitData); md != nullptr) {
				std::memcpy(out[n].look, md + MonsterLook, sizeof(out[n].look));
			}
			++n;
		}
	}
	return n;
}

void Keep(void* game, void* player) noexcept {
	SavedPet pets[MaxPets];
	const int n = Collect(game, player, pets);
	if (n <= 0) {
		// D2R frees the pet table more than once as a player leaves (once with the pets, then empty): only the call
		// that sees pets writes; the file is deleted when they come back.
		return;
	}
	char name[bas::NameBytes];
	CopyName(PlayerData(player), name);
	if (!WritePets(name, pets, n)) {
		return;
	}
	g_kept += static_cast<uint32_t>(n);
	char line[200];
	std::snprintf(line, sizeof(line), "kept %d for %s (first: monster %d, skill %d, level %d)", n, name, pets[0].monster,
	              pets[0].skill, pets[0].level);
	SetLast(line);
}

// Summons `monster` for `owner` as `skill` does: at x/y when `atXY`, else at the owner's target. As Raise Skeleton's do
// function 0x55e440 does after its corpse checks; the skeleton bonuses only for its own pets.
auto SummonPet(void* game, void* owner, int32_t skill, int32_t level, int32_t monster, bool atXY, int32_t x, int32_t y) noexcept -> void* {
	const uint32_t dataFlag = At8(game, GameDataFlag);
	const uint8_t* rec = g_engine.skillRecord(dataFlag, skill);
	if (rec == nullptr) {
		return nullptr;
	}
	const int petType = static_cast<int8_t>(At8(rec, RecPetType));
	if (petType < 0 || petType >= At<int64_t>(g_engine.dataTables(dataFlag), TablesPetTypeCount)) {
		return nullptr;
	}
	int32_t mode = 0;
	const int32_t skillMonster = g_engine.summonClass(owner, 0, skill, level, &mode, nullptr, nullptr);
	if (skillMonster < 0) {
		return nullptr;
	}
	SummonParams params {};
	params.flags = atXY ? 1 : 0;
	params.owner = owner;
	params.monster = static_cast<int16_t>(monster >= 0 ? monster : skillMonster);
	params.mode = mode;
	params.x = x;
	params.y = y;
	params.petType = petType;
	params.petMax = g_engine.evalCalc(dataFlag, owner, At<int32_t>(rec, RecPetMax), skill, level);
	void* pet = g_engine.summon(game, &params);
	if (pet == nullptr) {
		return nullptr;
	}
	const bool skeleton = At<int16_t>(rec, RecDo) == DoRaiseSkeleton;
	g_engine.petLevel(game, owner, pet, 0, level);
	if (skeleton) {
		g_engine.skelBonus(game, owner, pet, 0, skill, level);  // corpse value: 0 without a corpse
	}
	g_engine.skillToPet(game, owner, pet, skill, level, g_engine.ownerValue(owner), 0);
	if (skeleton) {
		g_engine.skelExtra(owner, pet);
	}
	g_engine.petAi(game, pet, 0, g_engine.ownerAiValue(owner));
	return pet;
}

// A bound demon, as Bind Demon's do function 0x520cf0 binds a monster once its roll succeeds
auto BindDemon(void* game, void* player, int32_t skill, int32_t level, int32_t monster, int32_t x, int32_t y) noexcept -> bool {
	void* room = g_engine.findRoom(g_engine.unitRoom(player), x, y);
	if (room == nullptr) {
		return false;
	}
	void* mon = g_engine.spawn(game, room, x, y, monster, ModeNeutral, -1, 0x42);
	if (mon == nullptr) {
		mon = g_engine.spawn(game, room, x, y, monster, ModeNeutral, 4, 0x42);
	}
	if (mon == nullptr) {
		return false;
	}
	g_engine.setFlag(mon, 0x80000000u, 1);
	g_engine.bindPrep0(mon);
	g_engine.bindPrep1(At<void*>(game, GameMonsterRegions), mon);
	g_engine.bindPrep2(game, mon, player);
	g_engine.bindPrep3(game, At<void*>(mon, UnitMonsterGroup));
	g_engine.bindPrep4(mon, 0);
	g_engine.bindPrep5(mon);
	if (!g_engine.bind(game, player, mon, skill, level, g_engine.ownerValue(player), 1)) {
		g_engine.removeUnit(game, mon);
		return false;
	}
	g_engine.bindPost0(mon, 1);
	g_engine.bindPost1(mon, 8, 1);
	g_engine.bindPost2(mon);
	return true;
}

// While a pet is brought back with its skill's own do function, the summon puts it at the warp point instead of the
// owner's target (set and read on the game server thread only).
struct Override {
	DWORD thread;
	void* owner;
	int32_t x, y;
};
Override g_override {};

auto SummonHook(void* game, SummonParams* params) noexcept -> void* {
	if (params != nullptr && g_override.owner != nullptr && params->owner == g_override.owner &&
	    g_override.thread == GetCurrentThreadId()) {
		params->flags |= 1;
		params->x = g_override.x;
		params->y = g_override.y;
	}
	return g_summonOriginal(game, params);
}

// A pet summoned as a cast of `skill` would: the skill's own do function, from the table as it is now
auto OwnDo(void* game, void* player, int32_t skill, int32_t level, int32_t x, int32_t y) noexcept -> bool {
	const uint8_t* rec = g_engine.skillRecord(At8(game, GameDataFlag), skill);
	const int16_t doFn = rec != nullptr ? At<int16_t>(rec, RecDo) : -1;
	if (doFn <= 0 || doFn >= DoTableSize) {
		return false;
	}
	const auto fn = reinterpret_cast<SkillFn>(At<uintptr_t>(g_doTableAt, doFn * 8));
	if (fn == nullptr) {
		return false;
	}
	// Wolves' and spirits' do functions (srvdo 119) give up while the owner has no target point (0x432b70), as on
	// entering a game: aim the owner at the warp point for the call
	uint8_t* path = At<uint8_t*>(player, UnitPath);
	const uint16_t aim[2] = {path != nullptr ? At<uint16_t>(path, PathTargetX) : uint16_t{}, path != nullptr ? At<uint16_t>(path, PathTargetY) : uint16_t{}};
	if (path != nullptr) {
		*reinterpret_cast<uint16_t*>(path + PathTargetX) = static_cast<uint16_t>(x);
		*reinterpret_cast<uint16_t*>(path + PathTargetY) = static_cast<uint16_t>(y);
	}
	g_override = {GetCurrentThreadId(), player, x, y};
	bool ok = false;
	__try {
		ok = fn(game, player, skill, level) != 0;
	} __finally {  // also on a fault, which GuardedBringBack catches
		g_override = {};
		if (path != nullptr) {
			*reinterpret_cast<uint16_t*>(path + PathTargetX) = aim[0];
			*reinterpret_cast<uint16_t*>(path + PathTargetY) = aim[1];
		}
	}
	return ok;
}

// The bound demons the player has now (D2R brings one back from the save on its own)
auto PresentDemons(void* game, void* player, int32_t bindSkill, int32_t* out) noexcept -> size_t {
	const uint8_t* table = At<uint8_t*>(PlayerData(player), PlayerPets);
	const uint8_t* entries = table != nullptr ? At<uint8_t*>(table, 0) : nullptr;
	const uint32_t dataFlag = At8(game, GameDataFlag);
	const uint8_t* rec = g_engine.skillRecord(dataFlag, bindSkill);
	if (entries == nullptr || rec == nullptr) {
		return 0;
	}
	const int petType = static_cast<int8_t>(At8(rec, RecPetType));
	size_t n = 0;
	for (const uint8_t* node = petType > 0 ? At<uint8_t*>(entries + static_cast<size_t>(petType) * PetEntrySize, 0) : nullptr;
	     node != nullptr && n < MaxPets; node = At<uint8_t*>(node, NodeNext)) {
		if (void* pet = g_engine.findUnit(game, UnitMonster, At<uint32_t>(node, NodeId)); pet != nullptr) {
			out[n++] = At<int32_t>(pet, UnitClass);
		}
	}
	return n;
}

// How many pets of `petType` the player has now
auto PetsOfType(void* player, uint32_t dataFlag, int petType) noexcept -> int {
	const uint8_t* table = At<uint8_t*>(PlayerData(player), PlayerPets);
	const uint8_t* entries = table != nullptr ? At<uint8_t*>(table, 0) : nullptr;
	const int64_t typeCount = At<int64_t>(g_engine.dataTables(dataFlag), TablesPetTypeCount);
	int n = 0;
	for (const uint8_t* node = entries != nullptr && petType > 0 && petType < typeCount ? At<uint8_t*>(entries + static_cast<size_t>(petType) * PetEntrySize, 0) : nullptr;
	     node != nullptr && n < 1000; node = At<uint8_t*>(node, NodeNext)) {
		n += (At8(node, NodeFlags) & 1) == 0 ? 1 : 0;  // as Collect: a flagged node is not a live pet
	}
	return n;
}

// Whether the player has as many pets of `rec`'s pet type as the file kept: by pet type, as skills that share one (Clay,
// Blood, Fire Golem) stack
auto AllBack(void* player, uint32_t dataFlag, const SavedPet* pets, int n, const uint8_t* rec) noexcept -> bool {
	const int petType = static_cast<int8_t>(At8(rec, RecPetType));
	int kept = 0;
	for (int k = 0; k < n; ++k) {
		const uint8_t* other = pets[k].demon ? nullptr : g_engine.skillRecord(dataFlag, pets[k].skill);
		kept += other != nullptr && static_cast<int8_t>(At8(other, RecPetType)) == petType ? 1 : 0;
	}
	return PetsOfType(player, dataFlag, petType) >= kept;
}

void BringBack(void* game, void* player, int32_t x, int32_t y) noexcept {
	if (PlayerData(player) == nullptr || !LayoutOk(At8(game, GameDataFlag))) {
		return;  // before the file is taken: it stays
	}
	char name[bas::NameBytes];
	CopyName(PlayerData(player), name);
	SavedPet pets[MaxPets];
	const int n = TakePets(name, pets);
	if (n == 0) {
		return;
	}
	int summons = 0, demons = 0, failed = 0, strangers = 0;
	int32_t saved[MaxPets], present[MaxPets];
	size_t savedIndex[MaxPets], savedCount = 0;
	for (int i = 0; i < n; ++i) {
		if (pets[i].demon) {
			savedIndex[savedCount] = static_cast<size_t>(i);
			saved[savedCount++] = pets[i].monster;
			continue;
		}
		void* skill = OwnerSkillById(player, pets[i].skill);
		const int32_t now = skill != nullptr ? g_engine.skillLevel(player, skill, 1, 0) : 0;
		if (now <= 0) {
			++strangers;  // a new character with an old one's name, or the skill is gone
			continue;
		}
		const uint8_t* rec = g_engine.skillRecord(At8(game, GameDataFlag), pets[i].skill);
		const bas::Restore how = rec != nullptr ? bas::RestoreFor(At<int16_t>(rec, RecDo)) : bas::Restore::None;
		// Only up to the number kept: one cast can summon several (Raven), and when the file is read late, on a pet warp, the
		// player may have summoned new ones already.
		bool ok = RestoreOn(how) && AllBack(player, At8(game, GameDataFlag), pets, n, rec);
		if (!ok && how == bas::Restore::Skeleton && g_skeletonsOn) {
			// The same monster with the same components: a skeleton keeps its gear, a Skeletal Mage its element
			void* pet = SummonPet(game, player, pets[i].skill, now, pets[i].monster, true, x, y);
			if (uint8_t* md = pet != nullptr ? At<uint8_t*>(pet, UnitData) : nullptr; md != nullptr) {
				std::memcpy(md + MonsterLook, pets[i].look, sizeof(pets[i].look));
			}
			ok = pet != nullptr;
		} else if (!ok && how == bas::Restore::OwnDo && g_ownDoOn) {
			ok = OwnDo(game, player, pets[i].skill, now, x, y);
		}
		++(ok ? summons : failed);
	}
	if (savedCount > 0 && g_demonsOn) {
		const size_t presentCount = PresentDemons(game, player, pets[savedIndex[0]].skill, present);
		size_t spawn[MaxPets];
		const size_t m = bas::DemonsToSpawn(g_settings, saved, savedCount, present, presentCount, spawn);
		for (size_t k = 0; k < m; ++k) {
			const SavedPet& p = pets[savedIndex[spawn[k]]];
			void* skill = OwnerSkillById(player, p.skill);
			const int32_t level = skill != nullptr ? g_engine.skillLevel(player, skill, 1, 0) : 0;
			if (level <= 0) {
				++strangers;
			} else if (BindDemon(game, player, p.skill, level, p.monster, x, y)) {
				++demons;
			} else {
				++failed;
			}
		}
	}
	g_restored += static_cast<uint32_t>(summons);
	g_demonsRestored += static_cast<uint32_t>(demons);
	g_failed += static_cast<uint32_t>(failed);
	char line[200];
	std::snprintf(line, sizeof(line), "brought back %d summons and %d bound demons for %s (%d failed, %d without their skill)", summons, demons,
	              name, failed, strangers);
	SetLast(line);
}

void Fault(const char* what) noexcept {
	if (plog::Sample(g_faults)) {
		plog::Warn("memory fault in %s (%u so far); this game's state may be inconsistent", what, g_faults.load());
	}
}

void GuardedKeep(void* game, void* player) noexcept {
	__try {
		Keep(game, player);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Fault("keep");
	}
}

void GuardedBringBack(void* game, void* player, int32_t x, int32_t y) noexcept {
	__try {
		BringBack(game, player, x, y);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Fault("bring back");
	}
}

void PetFree(void* game, void* player) noexcept {
	if (g_persistOn && game != nullptr) {
		GuardedKeep(game, player);
	}
	g_petFreeOriginal(game, player);
}

void WarpPets(void* game, void* player, int32_t x, int32_t y) noexcept {
	g_warpPetsOriginal(game, player, x, y);
	if (g_persistOn && game != nullptr) {
		GuardedBringBack(game, player, x, y);
	}
}

// A character entering a game is loaded before it is placed: its pets come back on a later game update, once it is
// in a room. Pending entries are touched on the game thread only; the SDK drops queued work when the game ends.
struct Pending {
	void* game;
	uint32_t player;  // unit id
	int tries;
};
constexpr int MaxPending = 16, MaxTries = 250;  // 250 game updates: 10 s
Pending g_pending[MaxPending] {};
const D2RL::ThreadService* g_gameThread = nullptr;

void BringBackLater(const D2RL::PluginContext* context, void* user) noexcept {
	Pending& p = g_pending[reinterpret_cast<uintptr_t>(user)];
	if (p.game == nullptr) {
		return;
	}
	void* player = g_persistOn ? g_engine.findUnit(p.game, UnitPlayer, p.player) : nullptr;
	const uint8_t* path = player != nullptr ? At<uint8_t*>(player, UnitPath) : nullptr;
	if (path != nullptr && g_engine.unitRoom(player) != nullptr) {
		GuardedBringBack(p.game, player, At<uint16_t>(path, PathX), At<uint16_t>(path, PathY));
		p = {};
	} else if (player == nullptr || ++p.tries >= MaxTries ||
	           g_gameThread->runOnGameThread(context, BringBackLater, user) != D2RL::Threads::Result::Success) {
		p = {};  // the file stays for the next pet warp
	}
}

auto DemonLoad(void* game, void* player, void* cursor, uint64_t end, uint64_t size) noexcept -> int32_t {
	const int32_t result = g_demonLoadOriginal(game, player, cursor, end, size);
	if (g_persistOn && g_gameThread != nullptr && g_engine.unitRoom != nullptr && game != nullptr && player != nullptr && At<uint32_t>(player, UnitType) == UnitPlayer) {
		for (uintptr_t k = 0; k < MaxPending; ++k) {
			// a slot of another game is stale (its queued work was dropped when that game ended)
			if (g_pending[k].game != game || g_pending[k].player == At<uint32_t>(player, UnitId)) {
				g_pending[k] = {game, At<uint32_t>(player, UnitId), 0};
				if (g_gameThread->runOnGameThread(g_context, BringBackLater, reinterpret_cast<void*>(k)) != D2RL::Threads::Result::Success) {
					g_pending[k] = {};
				}
				break;
			}
		}
	}
	return result;
}

// --- Skeletons without a corpse ------------------------------------------------------------------------------------

auto CorpseFreeSkill(void* unit, int32_t skill) noexcept -> bool {
	return g_corpseFreeOn && (skill == RaiseSkeleton || skill == RaiseSkeletalMage) && unit != nullptr &&
	       At<uint32_t>(unit, UnitType) == UnitPlayer;
}

// Start 15 (Raise Skeleton, Raise Skeletal Mage) refuses the cast with no corpse under the cursor: allow it.
auto Start15(void* game, void* unit, int32_t skill, int32_t level) noexcept -> int64_t {
	const int64_t ok = g_start15(game, unit, skill, level);
	return ok == 0 && CorpseFreeSkill(unit, skill) ? 1 : ok;
}

auto GuardedCorpseFree(void* game, void* unit, int32_t skill, int32_t level) noexcept -> int64_t {
	__try {
		return SummonPet(game, unit, skill, level, -1, false, 0, 0) != nullptr ? 1 : 0;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Fault("corpse-free summon");
		return 0;
	}
}

// Do 31: with a corpse, D2R's function; without one, the same summon at the cast's target
auto Do31(void* game, void* unit, int32_t skill, int32_t level) noexcept -> int64_t {
	if (CorpseFreeSkill(unit, skill) && g_start15(game, unit, skill, level) == 0) {
		const int64_t ran = GuardedCorpseFree(game, unit, skill, level);
		g_corpseFree += ran != 0 ? 1 : 0;
		return ran;
	}
	return g_do31(game, unit, skill, level);
}

// --- Install --------------------------------------------------------------------------------------------------------

// Finds each site; a site found 0 or 2+ times stays null and is named in `missing`, so only the parts needing it go off
void FindSites(uintptr_t exeBase, Site* const* sites, size_t count, char* missing, size_t size) noexcept {
	const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(exeBase);
	const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exeBase + static_cast<uintptr_t>(dos->e_lfanew));
	for (size_t k = 0; k < count; ++k) {
		Site& site = *sites[k];
		static bas::Pattern pattern;
		site.at = nullptr;
		int found = 0;
		if (bas::ParsePattern(site.pattern, &pattern)) {
			const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
			for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
				if ((section->Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0 || section->Misc.VirtualSize == 0) {
					continue;
				}
				const auto* start = reinterpret_cast<const uint8_t*>(exeBase + section->VirtualAddress);
				size_t at = 0;
				const int n = bas::FindPattern(start, section->Misc.VirtualSize, pattern, &at);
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
}

auto LeaTarget(const uint8_t* lea) noexcept -> const uint8_t* {
	int32_t disp = 0;
	std::memcpy(&disp, lea + 3, sizeof(disp));
	return lea + 7 + disp;
}

template <typename Fn>
auto Call(const Site& site, size_t offset, Fn* out) noexcept -> bool {
	*out = site.at != nullptr ? reinterpret_cast<Fn>(const_cast<uint8_t*>(bas::CallTarget(site.at + offset))) : nullptr;
	return *out != nullptr;
}

// Raise Skeleton's head: the skill record, the summon class and the data tables
auto ResolveHead() noexcept -> bool {
	Engine& e = g_engine;
	using PetTypeCountFn = void (*)() noexcept;
	PetTypeCountFn petTypeCount = nullptr;
	return Call(g_skelHead, 0x58, &e.skillRecord) && Call(g_skelHead, 0x85, &e.summonClass) && Call(g_skelHead, 0xd9, &petTypeCount) &&
	       (e.dataTables = reinterpret_cast<DataTablesFn>(const_cast<uint8_t*>(
	            bas::CallTarget(reinterpret_cast<const uint8_t*>(petTypeCount) + 6)))) != nullptr;
}

// What keeping needs: the hooks' sites and reading the pet table and skills
auto ResolveBase() noexcept -> bool {
	Engine& e = g_engine;
	if (g_petFree.at == nullptr || g_warpPets.at == nullptr || g_findUnit.at == nullptr || g_skillLevel.at == nullptr) {
		return false;
	}
	e.findUnit = reinterpret_cast<FindUnitFn>(const_cast<uint8_t*>(g_findUnit.at - 15));
	e.skillLevel = reinterpret_cast<SkillLevelFn>(const_cast<uint8_t*>(g_skillLevel.at - 14));
	return ResolveHead();
}

// Raise Skeleton's summon and pet setup (kept and corpse-free skeletons; the summon the own-do override hooks)
auto ResolveSkeleton() noexcept -> bool {
	Engine& e = g_engine;
	return ResolveHead() && Call(g_skelTail, 0x0b, &e.evalCalc) && Call(g_skelTail, 0x1a, &e.summon) && Call(g_skelTail, 0x3b, &e.petLevel) &&
	       Call(g_skelTail, 0x56, &e.skelBonus) && Call(g_skelTail, 0x5e, &e.ownerValue) && Call(g_skelTail, 0x7b, &e.skillToPet) &&
	       Call(g_skelTail, 0x86, &e.skelExtra) && Call(g_skelTail, 0x8e, &e.ownerAiValue) && Call(g_skelTail, 0x9f, &e.petAi);
}

// Bind Demon's steps, the spawn and RemoveUnit
auto ResolveDemons() noexcept -> bool {
	Engine& e = g_engine;
	return Call(g_skelTail, 0x5e, &e.ownerValue) && Call(g_skelRemove, 0x12, &e.removeUnit) && Call(g_summonRoom, 0x00, &e.unitRoom) &&
	       Call(g_summonRoom, 0x0e, &e.findRoom) && Call(g_summonRoom, 0x4e, &e.spawn) && Call(g_summonRoom, 0xb5, &e.setFlag) &&
	       Call(g_bind, 0x03, &e.bindPrep0) && Call(g_bind, 0x12, &e.bindPrep1) && Call(g_bind, 0x20, &e.bindPrep2) &&
	       Call(g_bind, 0x2f, &e.bindPrep3) && Call(g_bind, 0x39, &e.bindPrep4) && Call(g_bind, 0x41, &e.bindPrep5) &&
	       Call(g_bind, 0x68, &e.bind) && Call(g_bind, 0x79, &e.bindPost0) && Call(g_bind, 0x8a, &e.bindPost1) &&
	       Call(g_bind, 0x92, &e.bindPost2);
}

// Puts `function` in a skill table slot, keeping the slot's current function in `own`
auto WrapSlot(const uint8_t* table, int slot, SkillFn* own, SkillFn function) noexcept -> bool {
	const uint64_t slotRva = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(table) - g_context->exeBase) + static_cast<uint64_t>(slot) * 8;
	uint64_t current = 0;
	std::memcpy(&current, table + static_cast<size_t>(slot) * 8, sizeof(current));
	*own = reinterpret_cast<SkillFn>(current);
	return current != 0 && g_context->PatchWriteU64(slotRva, &current, sizeof(current), reinterpret_cast<uint64_t>(function));
}

auto HookAt(const uint8_t* entry, const uint8_t* entryBytes, uint32_t entrySize, void* target, void** original) noexcept -> bool {
	return entry != nullptr && std::memcmp(entry, entryBytes, entrySize) == 0 &&
	       g_context->InstallInlineHook(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(entry) - g_context->exeBase), entryBytes,
	                                    entrySize, target, original);
}


// The original plugin's settings file, <config folder>\bindandsummon.toml, wins when it is there
auto ReadOldSettings(const wchar_t* dir, char* out, size_t size) noexcept -> bool {
	wchar_t path[MAX_PATH];
	if (std::swprintf(path, MAX_PATH, L"%lsbindandsummon.toml", dir) <= 0) {
		return false;
	}
	HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) {
		return false;
	}
	DWORD read = 0;
	const bool ok = ReadFile(file, out, static_cast<DWORD>(size - 1), &read, nullptr) != FALSE;
	CloseHandle(file);
	out[ok ? read : 0] = '\0';
	return ok;
}

}  // namespace

auto InstallPersist(const D2RL::PluginContext* context, char* report, size_t size) noexcept -> bool {
	g_context = context;
	// The config folder: the pets folder and the original's settings file live there
	wchar_t dir[MAX_PATH] = L"";
	if (context->pluginConfigPath != nullptr && std::wcslen(context->pluginConfigPath) < MAX_PATH) {
		wcscpy_s(dir, context->pluginConfigPath);
		if (wchar_t* slash = std::wcsrchr(dir, L'\\'); slash != nullptr) {
			slash[1] = L'\0';
		} else {
			dir[0] = L'\0';
		}
	}
	static char toml[4096];
	if (dir[0] != L'\0' && ReadOldSettings(dir, toml, sizeof(toml))) {
		g_settings = bas::ParseSettings(toml);
		plog::Info("settings from bindandsummon.toml (the original plugin's file; bind-and-summon.toml is not read)");
	} else if (context->ReadConfig(toml, sizeof(toml) - 1)) {
		g_settings = bas::ParseSettings(toml);
		plog::Info("settings from bind-and-summon.toml");
	} else {
		plog::Warn("config not readable; using defaults");
	}
	if (dir[0] != L'\0' && std::swprintf(g_petDir, MAX_PATH, L"%lsbind-and-summon\\", dir) > 0 &&
	    !CreateDirectoryW(g_petDir, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
		g_petDir[0] = L'\0';
	}
	FindSaveDir(context);
	char saves[MAX_PATH * 2] = "";
	WideCharToMultiByte(CP_UTF8, 0, g_saveDir, -1, saves, sizeof(saves), nullptr, nullptr);
	plog::Info("pets files: next to <character>.d2s in %s, else in the config folder", saves[0] != '\0' ? saves : "(no save folder)");

	Site* const sites[] = {&g_petFree, &g_warpPets, &g_demonLoad, &g_findUnit, &g_skillLevel, &g_skelHead, &g_skelTail,
	                       &g_skelRemove, &g_summonRoom, &g_bind, &g_startTable, &g_doTable};
	char missing[160] = "";
	FindSites(context->exeBase, sites, std::size(sites), missing, sizeof(missing));

	const bool base = g_petDir[0] != L'\0' && ResolveBase();
	const bool skeleton = ResolveSkeleton();
	g_skeletonsOn = base && skeleton;
	g_demonsOn = base && ResolveDemons();
	if (base && skeleton && g_doTable.at != nullptr) {
		g_doTableAt = LeaTarget(g_doTable.at + 6);
		g_ownDoOn = HookAt(reinterpret_cast<const uint8_t*>(g_engine.summon), SummonEntry, sizeof(SummonEntry),
		                   reinterpret_cast<void*>(&SummonHook), reinterpret_cast<void**>(&g_summonOriginal));
	}
	if (context->QueryService(&g_gameThread) != D2RL::ServiceQueryResult::Success ||
	    !D2RL::HasThreadServiceField(g_gameThread, D2RL::ThreadServiceRequiredSize)) {
		g_gameThread = nullptr;
		plog::Warn("no SDK thread service: pets come back at the next act change instead of on entering a game");
	}
	bool kept = false;
	if (g_skeletonsOn || g_ownDoOn || g_demonsOn) {
		kept = HookAt(g_petFree.at - EntrySkip, PetFreeEntry, sizeof(PetFreeEntry), reinterpret_cast<void*>(&PetFree),
		              reinterpret_cast<void**>(&g_petFreeOriginal)) &&
		       HookAt(g_warpPets.at - EntrySkip, WarpPetsEntry, sizeof(WarpPetsEntry), reinterpret_cast<void*>(&WarpPets),
		              reinterpret_cast<void**>(&g_warpPetsOriginal));
	}
	// Optional: without it pets still come back at the next act change
	if (kept && g_gameThread != nullptr &&
	    (g_demonLoad.at == nullptr || !HookAt(g_demonLoad.at, DemonLoadEntry, sizeof(DemonLoadEntry), reinterpret_cast<void*>(&DemonLoad),
	                                          reinterpret_cast<void**>(&g_demonLoadOriginal)))) {
		plog::Warn("save demon record not hooked: pets come back at the next act change instead of on entering a game");
	}
	g_persistOn = kept;

	bool corpseFree = false;
	if (g_settings.corpseFreeSkeletons && skeleton && g_startTable.at != nullptr && g_doTable.at != nullptr) {
		const uint8_t* startTable = LeaTarget(g_startTable.at + 9);
		const uint8_t* doTable = LeaTarget(g_doTable.at + 6);
		const uint8_t* skeletonDo = g_skelHead.at - SkelHeadAt;
		uint64_t do31 = 0;
		std::memcpy(&do31, doTable + static_cast<size_t>(DoRaiseSkeleton) * 8, sizeof(do31));
		// Only over D2R's own do 31: another plugin's function there may not be Raise Skeleton's.
		corpseFree = do31 == reinterpret_cast<uintptr_t>(skeletonDo) && WrapSlot(startTable, StartRaiseSkeleton, &g_start15, Start15) &&
		             WrapSlot(doTable, DoRaiseSkeleton, &g_do31, Do31);
	}
	g_corpseFreeOn = corpseFree;
	std::snprintf(report, size, "keep summons %s (skeletons %s, other summons %s, bound demons %s), corpse-free skeletons %s%s%s",
	              kept ? "on" : "off", g_persistOn && g_skeletonsOn ? "on" : "off", g_persistOn && g_ownDoOn ? "on" : "off",
	              g_persistOn && g_demonsOn ? "on" : "off",
	              corpseFree ? "on" : (g_settings.corpseFreeSkeletons ? "off" : "off in settings"),
	              missing[0] != '\0' ? "; signatures not found: " : "", missing);
	if (g_petDir[0] == L'\0') {
		plog::Warn("no pets folder next to the settings file: keeping summons is off");
	}
	return kept || corpseFree;
}

void UninstallPersist() noexcept {
	g_persistOn = false;
	g_corpseFreeOn = false;
}

void PersistStatus(char* out, size_t size) noexcept {
	char last[200];
	AcquireSRWLockShared(&g_lock);
	std::memcpy(last, g_last, sizeof(last));
	ReleaseSRWLockShared(&g_lock);
	std::snprintf(out, size,
	              "keep %s (skeletons %s, other summons %s, demons %s), corpse-free %s, layout %d | kept %u, brought back %u summons + "
	              "%u demons, failed %u, corpse-free casts %u, faults %u, file errors %u | last: %s",
	              g_persistOn ? "on" : "off", g_skeletonsOn ? "on" : "off", g_ownDoOn ? "on" : "off", g_demonsOn ? "on" : "off",
	              g_corpseFreeOn ? "on" : "off", g_layout.load(), g_kept.load(), g_restored.load(), g_demonsRestored.load(),
	              g_failed.load(), g_corpseFree.load(), g_faults.load(), g_fileErrors.load(), last);
}
