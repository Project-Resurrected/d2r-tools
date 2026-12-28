// Pure logic of bind-and-summon: no Windows, no SDK, so tests/bas_logic_test.cpp runs it on any machine.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace bas {

// Skills.txt charclass as the engine stores it: 0 Amazon .. 7 Warlock; a blank charclass reads as 8.
constexpr int ClassCount = 8, NoClass = 8, Warlock = 7;

struct Settings {
	bool bindDemonMultiple = true;        // save and restore more than one bound demon
	bool bindDemonAllClasses = true;      // also for characters that are not Warlocks
	bool classSummons[ClassCount + 1] = {true, true, true, true, true, true, true, true, true};  // by skill charclass
	bool corpseFreeSkeletons = true;      // Raise Skeleton / Skeletal Mage without a corpse
};

// "true" / "false" (also 1 / 0); anything else keeps the default.
inline void ParseBool(const char* value, bool* out) noexcept {
	if (std::strncmp(value, "true", 4) == 0 || value[0] == '1') {
		*out = true;
	} else if (std::strncmp(value, "false", 5) == 0 || value[0] == '0') {
		*out = false;
	}
}

// The TOML subset the default file uses: `key = value` lines, comments, one section. The keys are the original Bind
// And Summon plugin's, so its settings file keeps working. Unknown keys and bad values keep the defaults.
inline auto ParseSettings(const char* toml) noexcept -> Settings {
	static constexpr const char* ClassKeys[ClassCount + 1] = {
		"amazon-summon-persistence",    "sorceress-summon-persistence", "necromancer-summon-persistence",
		"paladin-summon-persistence",   "barbarian-summon-persistence", "druid-summon-persistence",
		"assassin-summon-persistence",  "warlock-summon-persistence",   "nonclass-summon-persistence"};
	Settings s;
	if (toml == nullptr) {
		return s;
	}
	for (const char* line = toml; *line != '\0';) {
		const char* const end = line + std::strcspn(line, "\r\n");
		const char* p = line;
		while (p < end && (*p == ' ' || *p == '\t')) {
			++p;
		}
		const char* const key = p;
		while (p < end && *p != '=' && *p != ' ' && *p != '\t') {
			++p;
		}
		const size_t keySize = static_cast<size_t>(p - key);
		while (p < end && (*p == ' ' || *p == '\t')) {
			++p;
		}
		if (p < end && *p == '=' && keySize > 0 && *key != '#' && *key != '[') {
			++p;
			while (p < end && (*p == ' ' || *p == '\t')) {
				++p;
			}
			char value[16] {};
			const size_t n = static_cast<size_t>(end - p) < sizeof(value) - 1 ? static_cast<size_t>(end - p) : sizeof(value) - 1;
			std::memcpy(value, p, n);
			const auto is = [&](const char* name) { return keySize == std::strlen(name) && std::memcmp(key, name, keySize) == 0; };
			if (is("bind-demon-multiple")) ParseBool(value, &s.bindDemonMultiple);
			else if (is("bind-demon-all-classes")) ParseBool(value, &s.bindDemonAllClasses);
			else if (is("corpse-free-skeleton-summon")) ParseBool(value, &s.corpseFreeSkeletons);
			else {
				for (int c = 0; c <= ClassCount; ++c) {
					if (is(ClassKeys[c])) ParseBool(value, &s.classSummons[c]);
				}
			}
		}
		line = end;
		while (*line == '\r' || *line == '\n') {
			++line;
		}
	}
	return s;
}

// A summon is kept when its skill's charclass is switched on (a negative or unknown charclass is "blank").
inline auto KeepsSummon(const Settings& s, int skillClass) noexcept -> bool {
	return s.classSummons[skillClass >= 0 && skillClass < ClassCount ? skillClass : NoClass];
}

// A bound demon is kept for a Warlock, or for any class with bind-demon-all-classes.
inline auto KeepsDemon(const Settings& s, int playerClass) noexcept -> bool {
	return playerClass == Warlock || s.bindDemonAllClasses;
}

// The bound demons to spawn on a join: D2R itself saves and brings back one (the save's demon record), so each demon
// already there cancels one saved demon of the same monster. Without bind-demon-multiple the total stays at one.
// Writes the saved indexes to spawn into `out` and returns how many.
inline auto DemonsToSpawn(const Settings& s, const int32_t* saved, size_t savedCount, const int32_t* present,
                          size_t presentCount, size_t* out) noexcept -> size_t {
	bool used[64] {};
	for (size_t p = 0; p < presentCount; ++p) {
		for (size_t i = 0; i < savedCount && i < 64; ++i) {
			if (!used[i] && saved[i] == present[p]) {
				used[i] = true;
				break;
			}
		}
	}
	const size_t room = s.bindDemonMultiple ? 64 : (presentCount >= 1 ? 0 : 1);
	size_t n = 0;
	for (size_t i = 0; i < savedCount && i < 64 && n < room; ++i) {
		if (!used[i]) {
			out[n++] = i;
		}
	}
	return n;
}

// --- Kept pets on disk: one file per character, "BAS1", count, then the pets -----------------------------------------

constexpr int MaxPets = 64;

struct SavedPet {
	int32_t monster;
	int32_t skill;
	int32_t level;
	int32_t demon;     // 1: a bound demon
	uint8_t look[16];  // the monster's components: a skeleton's gear, a Skeletal Mage's element
};
static_assert(sizeof(SavedPet) == 32);

constexpr uint8_t FileMagic[4] = {'B', 'A', 'S', '1'};
constexpr size_t FileHeader = 8;  // magic, uint32 count
constexpr size_t MaxFileSize = FileHeader + sizeof(SavedPet) * MaxPets;

// Writes `n` pets into `out` (MaxFileSize bytes) and returns the size.
inline auto EncodePets(const SavedPet* pets, int n, uint8_t* out) noexcept -> size_t {
	const uint32_t count = n < 0 ? 0 : (n > MaxPets ? MaxPets : static_cast<uint32_t>(n));
	std::memcpy(out, FileMagic, 4);
	std::memcpy(out + 4, &count, 4);
	if (count > 0) {
		std::memcpy(out + FileHeader, pets, sizeof(SavedPet) * count);
	}
	return FileHeader + sizeof(SavedPet) * count;
}

// The pets in a file, or -1 when it is not one of ours (wrong magic, size or count).
inline auto DecodePets(const uint8_t* data, size_t size, SavedPet* out) noexcept -> int {
	uint32_t count = 0;
	if (size < FileHeader || std::memcmp(data, FileMagic, 4) != 0) {
		return -1;
	}
	std::memcpy(&count, data + 4, 4);
	if (count > MaxPets || size != FileHeader + sizeof(SavedPet) * count) {
		return -1;
	}
	if (count > 0) {
		std::memcpy(out, data + FileHeader, sizeof(SavedPet) * count);
	}
	return static_cast<int>(count);
}

// A name in the player data (0x40 bytes there): D2R's own check (0x5ff7a0) refuses more than 60.
inline constexpr size_t NameBytes = 61;

// The bytes of the UTF-8 character at `s`, or 0 for a broken one.
inline auto Utf8Length(const char* s) noexcept -> size_t {
	const auto byte = [s](size_t i) noexcept { return static_cast<unsigned char>(s[i]); };
	const size_t n = byte(0) < 0x80 ? 1 : byte(0) >= 0xC2 && byte(0) < 0xE0 ? 2 : (byte(0) & 0xF0) == 0xE0 ? 3 : byte(0) >= 0xF0 && byte(0) < 0xF5 ? 4 : 0;
	for (size_t i = 1; i < n; ++i) {
		if ((byte(i) & 0xC0) != 0x80) {
			return 0;  // the end of the text too
		}
	}
	const bool overlong = (byte(0) == 0xE0 && byte(1) < 0xA0) || (byte(0) == 0xF0 && byte(1) < 0x90);
	const bool surrogate = byte(0) == 0xED && byte(1) >= 0xA0, past = byte(0) == 0xF4 && byte(1) >= 0x90;
	return overlong || surrogate || past ? 0 : n;
}

// True for a character name we may use as a file name: UTF-8 of 2 or more characters (D2R allows accents, Cyrillic,
// Korean and more), with nothing that Windows keeps out of file names.
inline auto SafeName(const char* name) noexcept -> bool {
	size_t bytes = 0, characters = 0;
	for (; name[bytes] != '\0'; ++characters) {
		const size_t n = Utf8Length(name + bytes);
		const auto c = static_cast<unsigned char>(name[bytes]);
		if (n == 0 || c <= ' ' || c == 0x7F || std::strchr("<>:\"/\\|?*.", name[bytes]) != nullptr) {
			return false;
		}
		bytes += n;
		if (bytes >= NameBytes) {
			return false;
		}
	}
	return characters >= 2;
}

// The "savepath" value of a modinfo.json text, unescaped ("" when absent; false when `out` is too small). A mod's
// saves are in Saved Games\Diablo II Resurrected\mods\<savepath>. The same reading as multispec's.
inline auto ModinfoSavePath(const char* json, char* out, size_t size) noexcept -> bool {
	if (out == nullptr || size == 0) {
		return false;
	}
	out[0] = '\0';
	const char* key = json != nullptr ? std::strstr(json, "\"savepath\"") : nullptr;
	if (key == nullptr) {
		return true;
	}
	const char* c = key + 10;
	while (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n') {
		++c;
	}
	if (*c++ != ':') {
		return true;
	}
	while (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n') {
		++c;
	}
	if (*c++ != '"') {
		return true;
	}
	size_t n = 0;
	for (; *c != '\0' && *c != '"'; ++c) {
		char ch = *c;
		if (ch == '\\' && c[1] != '\0') {
			ch = *++c;
		}
		if (n + 1 >= size) {
			out[0] = '\0';
			return false;
		}
		out[n++] = ch;
	}
	out[n] = '\0';
	return true;
}

// --- How a kept pet comes back, by its skill's srvdofunc ----------------------------------------------------------------

enum class Restore { None, Skeleton, OwnDo, Demon };

// 31 (Raise Skeleton, Skeletal Mage, Skeleton Archer) needs a corpse, so its summon is rebuilt from do 31's tail. The
// do functions below summon at the owner when there is no target and set the pet up themselves, so they are called as
// a cast calls them: 16 Valkyrie, 49 Shadow Warrior / Master, 56 Clay / Blood / Fire Golem and the Warlock's demons,
// 114 Raven, 115 Plague Poppy / Vines, 119 the druid spirits, wolves and bear. 158 is Bind Demon. Any other do
// function (Iron Golem 57 and Revive 58, which D2R handles, or a mod's own) is not brought back, so it is not kept.
inline auto RestoreFor(int doFn) noexcept -> Restore {
	switch (doFn) {
	case 31: return Restore::Skeleton;
	case 16: case 49: case 56: case 114: case 115: case 119: return Restore::OwnDo;
	case 158: return Restore::Demon;
	default: return Restore::None;
	}
}

// --- Byte signatures (the same scheme as dps-counter; plugins share no code) -----------------------------------------

constexpr size_t MaxPattern = 256;

inline auto HexDigit(char c) noexcept -> int {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

// "48 8B ?? 05": hex bytes and ?? wildcards separated by spaces.
struct Pattern {
	uint8_t bytes[MaxPattern];
	bool wild[MaxPattern];
	size_t size;
};

// False on a malformed signature, an empty one, one longer than MaxPattern or one starting with a wildcard.
inline auto ParsePattern(const char* text, Pattern* out) noexcept -> bool {
	out->size = 0;
	for (const char* p = text; *p != '\0';) {
		if (*p == ' ') {
			++p;
			continue;
		}
		if (out->size == MaxPattern || p[1] == '\0' || (p[2] != ' ' && p[2] != '\0')) {
			return false;
		}
		if (p[0] == '?' && p[1] == '?') {
			out->wild[out->size] = true;
			out->bytes[out->size] = 0;
		} else {
			const int hi = HexDigit(p[0]), lo = HexDigit(p[1]);
			if (hi < 0 || lo < 0) {
				return false;
			}
			out->wild[out->size] = false;
			out->bytes[out->size] = static_cast<uint8_t>(hi * 16 + lo);
		}
		++out->size;
		p += 2;
	}
	return out->size > 0 && !out->wild[0];
}

// Matches of `pat` in data[0, size): returns how many (counting stops at 2) and the first one's offset in *first.
inline auto FindPattern(const uint8_t* data, size_t size, const Pattern& pat, size_t* first) noexcept -> int {
	int count = 0;
	if (pat.size == 0 || size < pat.size) {
		return 0;
	}
	// Search for the pattern byte that is rarest in a sample of the data: the first one is often 48, which code is full of.
	uint32_t seen[256] {};
	for (size_t i = 0; i < size; i += size / 4096 + 1) {
		++seen[data[i]];
	}
	size_t key = 0;  // bytes[0] is never wild
	for (size_t i = 1; i < pat.size; ++i) {
		if (!pat.wild[i] && seen[pat.bytes[i]] < seen[pat.bytes[key]]) {
			key = i;
		}
	}
	const uint8_t* const end = data + size - pat.size + 1;
	for (const uint8_t* p = data; p < end;) {
		const void* const hit = std::memchr(p + key, pat.bytes[key], static_cast<size_t>(end - p));
		if (hit == nullptr) {
			break;
		}
		p = static_cast<const uint8_t*>(hit) - key;
		size_t i = 0;
		while (i < pat.size && (pat.wild[i] || p[i] == pat.bytes[i])) {
			++i;
		}
		if (i == pat.size) {
			if (count == 0) {
				*first = static_cast<size_t>(p - data);
			}
			if (++count == 2) {
				break;
			}
		}
		++p;
	}
	return count;
}

// Target of the CALL rel32 (E8) at `at`, or null when the byte there is not E8.
inline auto CallTarget(const uint8_t* at) noexcept -> const uint8_t* {
	if (at == nullptr || at[0] != 0xE8) {
		return nullptr;
	}
	int32_t rel = 0;
	std::memcpy(&rel, at + 1, sizeof(rel));
	return at + 5 + rel;
}

}  // namespace bas
