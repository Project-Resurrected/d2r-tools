#undef NDEBUG  // asserts are the test, also in Release
#include "bas_logic.h"

#include <cassert>
#include <cstdio>
#include <cstring>

int main() {
	using namespace bas;

	const Settings defaults = ParseSettings(nullptr);
	assert(defaults.bindDemonMultiple && defaults.bindDemonAllClasses && defaults.corpseFreeSkeletons);
	for (bool on : defaults.classSummons) {
		assert(on);
	}
	// The original plugin's file: its keys and comments
	const Settings s = ParseSettings(
		"# Bind And Summon\r\n[bindandsummon]\r\nbind-demon-multiple = false\nbind-demon-all-classes=false\n"
		"necromancer-summon-persistence = true\namazon-summon-persistence = false\nnonclass-summon-persistence = 0\n"
		"corpse-free-skeleton-summon = maybe\n# druid-summon-persistence = false\n");
	assert(!s.bindDemonMultiple && !s.bindDemonAllClasses && s.corpseFreeSkeletons);  // a bad value keeps the default
	assert(KeepsSummon(s, 2) && !KeepsSummon(s, 0) && KeepsSummon(s, 5));         // a comment changes nothing
	assert(!KeepsSummon(s, -1) && !KeepsSummon(s, 8) && !KeepsSummon(s, 42));       // blank charclass
	assert(KeepsDemon(s, Warlock) && !KeepsDemon(s, 2) && KeepsDemon(defaults, 2));

	// D2R brought one Vampire (612) back itself: it cancels one saved Vampire
	const int32_t saved[] = {612, 700, 612};
	const int32_t present[] = {612};
	size_t out[64];
	size_t n = DemonsToSpawn(defaults, saved, 3, present, 1, out);
	assert(n == 2 && out[0] == 1 && out[1] == 2);
	n = DemonsToSpawn(defaults, saved, 3, nullptr, 0, out);
	assert(n == 3);
	n = DemonsToSpawn(s, saved, 3, present, 1, out);  // not multiple: one is already there
	assert(n == 0);
	n = DemonsToSpawn(s, saved, 3, nullptr, 0, out);
	assert(n == 1 && out[0] == 0);

	// The pets file: a round trip; a bad magic, a cut file or a huge count is refused
	const SavedPet pets[2] = {{363, 70, 20, 0, {2, 1, 1, 2, 2, 0, 0, 0, 0, 0, 0, 2, 2}}, {612, 158, 18, 1, {}}};
	uint8_t file[MaxFileSize];
	SavedPet back[MaxPets];
	const size_t size = EncodePets(pets, 2, file);
	assert(size == FileHeader + 64 && DecodePets(file, size, back) == 2 && std::memcmp(back, pets, sizeof(pets)) == 0);
	assert(DecodePets(file, size - 1, back) == -1 && DecodePets(file, 3, back) == -1);
	assert(EncodePets(pets, 0, file) == FileHeader && DecodePets(file, FileHeader, back) == 0);
	file[0] = 'X';
	assert(DecodePets(file, FileHeader, back) == -1);
	const uint8_t huge[] = {'B', 'A', 'S', '1', 0xFF, 0xFF, 0xFF, 0x7F};
	assert(DecodePets(huge, sizeof(huge), back) == -1);
	assert(SafeName("Synpoo") && SafeName("a-b_c") && !SafeName("x") && !SafeName("..\\evil") && !SafeName("a/b") &&
	       !SafeName("a.b") && !SafeName("a b") && !SafeName("\xC3\xB6"));
	// Bjorn and Zoe with accents, Cyrillic and Korean; D2R allows 15 characters of up to 4 bytes
	assert(SafeName("Bj\xC3\xB6rn") && SafeName("Zo\xC3\xAB") && SafeName("\xD0\x92\xD0\xB0\xD0\xBD\xD1\x8F") &&
	       SafeName("\xED\x95\x9C\xEA\xB8\x80"));
	char longest[62] {};
	std::memset(longest, 'a', 60);
	assert(SafeName(longest));
	longest[60] = 'a';
	assert(!SafeName(longest));
	assert(!SafeName("Bj\xC3") && !SafeName("Bj\xB6rn") && !SafeName("a\xC0\xAF") && !SafeName("a\xED\xA0\x80"));  // broken UTF-8
	assert(RestoreFor(31) == Restore::Skeleton && RestoreFor(56) == Restore::OwnDo && RestoreFor(119) == Restore::OwnDo &&
	       RestoreFor(158) == Restore::Demon && RestoreFor(57) == Restore::None && RestoreFor(58) == Restore::None);
	char savepath[32];
	assert(ModinfoSavePath("{\"name\": \"PD2\", \"savepath\" : \"PD2R\\\\Bank/\"}", savepath, sizeof(savepath)) &&
	       std::strcmp(savepath, "PD2R\\Bank/") == 0);
	assert(ModinfoSavePath("{\"name\": \"x\"}", savepath, sizeof(savepath)) && savepath[0] == '\0');
	assert(!ModinfoSavePath("{\"savepath\": \"a-folder-name-longer-than-thirty-two-chars\"}", savepath, sizeof(savepath)) && savepath[0] == '\0');

	Pattern p {};
	assert(ParsePattern("48 8B ?? 05", &p) && p.size == 4 && p.wild[2] && p.bytes[3] == 0x05);
	assert(!ParsePattern("?? 8B", &p) && !ParsePattern("4", &p) && !ParsePattern("", &p) && !ParsePattern("4G", &p));
	const uint8_t code[] = {0x90, 0x48, 0x8B, 0x01, 0x05, 0x48, 0x8B, 0x02, 0x06, 0xE8, 0x10, 0x00, 0x00, 0x00};
	size_t first = 0;
	assert(ParsePattern("48 8B ?? 05", &p) && FindPattern(code, sizeof(code), p, &first) == 1 && first == 1);
	assert(ParsePattern("48 8B", &p) && FindPattern(code, sizeof(code), p, &first) == 2 && first == 1);
	// In more than 4096 bytes a sample picks the byte to search for: the only match, in the last place it fits, past a near one.
	static uint8_t big[10000];
	big[5] = big[9996] = 0x48;
	big[6] = big[9997] = 0x8B;
	big[9999] = 0x05;
	assert(ParsePattern("48 8B ?? 05", &p) && FindPattern(big, sizeof(big), p, &first) == 1 && first == 9996);
	assert(CallTarget(code + 9) == code + 9 + 5 + 0x10 && CallTarget(code) == nullptr && CallTarget(nullptr) == nullptr);

	std::puts("bas_logic_test: all passed");
	return 0;
}
