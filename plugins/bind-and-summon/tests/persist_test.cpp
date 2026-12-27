// The kept pets on disk and their way back, with real files and a stand-in for the engine (#601).
#include "../src/persist.cpp"

#include <initializer_list>
#include <string>

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
	std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
	g_failures += ok ? 0 : 1;
}

// --- Files -----------------------------------------------------------------------------------------------------------

auto FilePath(const wchar_t* suffix) -> std::wstring { return std::wstring(g_petDir) + L"Hero" + suffix; }
auto Exists(const wchar_t* suffix) -> bool { return GetFileAttributesW(FilePath(suffix).c_str()) != INVALID_FILE_ATTRIBUTES; }

void Write(const wchar_t* suffix, const std::string& bytes) {
	HANDLE file = CreateFileW(FilePath(suffix).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
	DWORD n = 0;
	WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr);
	CloseHandle(file);
}
auto Read(const wchar_t* suffix) -> std::string {
	char bytes[4096];
	DWORD n = 0;
	HANDLE file = CreateFileW(FilePath(suffix).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
	ReadFile(file, bytes, sizeof(bytes), &n, nullptr);
	CloseHandle(file);
	return {bytes, n};
}
void Clean() {
	for (const wchar_t* suffix : {L".pets", L".pets.bad", L".pets.tmp"}) DeleteFileW(FilePath(suffix).c_str());
}

// --- Engine stand-in ---------------------------------------------------------------------------------------------------

constexpr int SkeletonType = 3;
alignas(8) uint8_t g_game[0x200], g_player[0x200], g_playerData[0x100], g_path[0x40], g_table[8], g_entries[8 * PetEntrySize],
    g_tables[0x1300], g_skeleton[0x200], g_valkyrie[0x200], g_pet[0x200], g_petData[0x40], g_nodes[16][0x20];
int g_petCount = 0, g_summoned = 0;

template <class T> void Put(uint8_t* base, int offset, T value) { std::memcpy(base + offset, &value, sizeof(value)); }

void AddSkeleton() {
	uint8_t* node = g_nodes[g_petCount];
	std::memset(node, 0, sizeof(g_nodes[0]));
	Put(node, NodeNext, At<uint8_t*>(g_entries + SkeletonType * PetEntrySize, 0));
	Put(g_entries + SkeletonType * PetEntrySize, 0, node);
	++g_petCount;
}

auto Faulting(void*, void*, int32_t, int32_t) noexcept -> int64_t { return *static_cast<volatile int*>(nullptr); }
uintptr_t g_doFunctions[DoTableSize] {};

void NewPlayer() {
	std::memset(g_entries, 0, sizeof(g_entries));
	g_petCount = g_summoned = 0;
	g_layout = 0;
	Put(g_player, UnitData, &g_playerData[0]);
	Put(g_player, UnitPath, &g_path[0]);
	std::memcpy(g_playerData + PlayerName, "Hero", 5);
	Put(g_playerData, PlayerPets, &g_table[0]);
	Put(g_table, 0, &g_entries[0]);
	Put(g_tables, TablesPetTypeCount, int64_t{8});
	Put(g_skeleton, RecId, int16_t{RaiseSkeleton});
	Put(g_skeleton, RecStart, int16_t{StartRaiseSkeleton});
	Put(g_skeleton, RecDo, int16_t{DoRaiseSkeleton});
	Put(g_skeleton, RecPetType, int8_t{SkeletonType});
	Put(g_skeleton, RecClass, int8_t{2});
	Put(g_valkyrie, RecDo, int16_t{16});
	Put(g_pet, UnitData, &g_petData[0]);
	g_doFunctions[16] = reinterpret_cast<uintptr_t>(&Faulting);
	g_doTableAt = reinterpret_cast<const uint8_t*>(g_doFunctions);
	g_skeletonsOn = g_ownDoOn = true;
	g_engine.skillRecord = [](uint32_t, int32_t skill) noexcept -> uint8_t* { return skill == RaiseSkeleton ? g_skeleton : g_valkyrie; };
	g_engine.dataTables = [](uint32_t) noexcept -> uint8_t* { return g_tables; };
	g_engine.summonClass = [](void*, int32_t, int32_t, int32_t, int32_t*, void*, void*) noexcept -> int32_t { return 363; };
	g_engine.evalCalc = [](uint32_t, void*, int32_t, int32_t, int32_t) noexcept -> int32_t { return 5; };
	g_engine.summon = [](void*, SummonParams*) noexcept -> void* { ++g_summoned; AddSkeleton(); return g_pet; };
	g_engine.petLevel = [](void*, void*, void*, int32_t, int32_t) noexcept {};
	g_engine.skelBonus = [](void*, void*, void*, int32_t, int32_t, int32_t) noexcept {};
	g_engine.ownerValue = g_engine.ownerAiValue = [](void*) noexcept -> int32_t { return 0; };
	g_engine.skillToPet = [](void*, void*, void*, int32_t, int32_t, int32_t, int32_t) noexcept {};
	g_engine.skelExtra = [](void*, void*) noexcept {};
	g_engine.petAi = [](void*, void*, int32_t, int32_t) noexcept {};
}

const SavedPet Skeletons[2] = {{363, RaiseSkeleton, 20, 0, {}}, {363, RaiseSkeleton, 20, 0, {}}};

void Files() {
	SavedPet back[MaxPets];
	Clean();
	WritePets("Hero", Skeletons, 2);
	Check(TakePets("Hero", back) == 2 && !Exists(L".pets") && !Exists(L".pets.bad"), "a good file is read once, then gone");

	const std::string damaged = "BAS1 not a pets file";
	Write(L".pets", damaged);
	Check(TakePets("Hero", back) == 0 && !Exists(L".pets"), "a damaged file brings nothing back");
	Check(Exists(L".pets.bad") && Read(L".pets.bad") == damaged, "and is set aside, not deleted");

	Clean();
	WritePets("Hero", Skeletons, 2);
	const std::string good = Read(L".pets");
	HANDLE other = CreateFileW(FilePath(L".pets").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
	                           OPEN_EXISTING, 0, nullptr);
	LockFile(other, 0, 0, 4096, 0);  // the file opens, but the read fails
	SavedPet none[MaxPets];
	HANDLE probe = CreateFileW(FilePath(L".pets").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
	char byte;
	DWORD n = 0;
	Check(probe != INVALID_HANDLE_VALUE && !ReadFile(probe, &byte, 1, &n, nullptr), "(the test's lock works)");
	CloseHandle(probe);
	const int taken = TakePets("Hero", none);
	UnlockFile(other, 0, 0, 4096, 0);
	CloseHandle(other);
	Check(taken == 0 && Exists(L".pets") && Read(L".pets") == good, "a file that cannot be read now stays for the next try");
}

void WayBack() {
	Clean();
	NewPlayer();
	WritePets("Hero", Skeletons, 2);
	BringBack(g_game, g_player, 10, 20);
	Check(g_summoned == 2 && !Exists(L".pets"), "two kept skeletons come back");

	NewPlayer();
	WritePets("Hero", Skeletons, 2);
	AddSkeleton();
	BringBack(g_game, g_player, 10, 20);
	Check(g_summoned == 1 && g_petCount == 2, "late, with one raised already: only one more, never past the number kept");

	NewPlayer();
	WritePets("Hero", Skeletons, 2);
	Put(g_skeleton, RecDo, int16_t{1});  // another skill table than expected
	BringBack(g_game, g_player, 10, 20);
	Check(g_summoned == 0 && Exists(L".pets"), "with an unknown skill table nothing comes back, and the file stays");
}

void FaultInSkill() {
	Clean();
	NewPlayer();
	Put(g_path, PathTargetX, uint16_t{111});
	Put(g_path, PathTargetY, uint16_t{222});
	const SavedPet valkyrie {357, 32, 20, 0, {}};
	WritePets("Hero", &valkyrie, 1);
	GuardedBringBack(g_game, g_player, 10, 20);
	Check(g_faults == 1 && g_override.owner == nullptr, "a fault in the skill's own function is caught");
	Check(At<uint16_t>(g_path, PathTargetX) == 111 && At<uint16_t>(g_path, PathTargetY) == 222, "and the player's target point is put back");
}

}  // namespace

int main() {
	wchar_t temp[MAX_PATH];
	GetTempPathW(MAX_PATH, temp);
	std::swprintf(g_petDir, MAX_PATH, L"%lsbas-persist-test-%lu\\", temp, GetCurrentProcessId());
	CreateDirectoryW(g_petDir, nullptr);
	Files();
	WayBack();
	FaultInSkill();
	Clean();
	RemoveDirectoryW(g_petDir);
	return g_failures == 0 ? 0 : 1;
}
