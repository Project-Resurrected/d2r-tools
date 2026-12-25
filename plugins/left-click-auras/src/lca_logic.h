// Pure logic of left-click-auras: no Windows, no SDK, so tests/lca_logic_test.cpp runs it on any machine.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace lca {

struct Settings {
	bool enabled = true;
	bool leftSlotAuras = true;     // an aura on the left skill runs, with its own timer
	bool singleEmanation = true;   // the same aura on both skills performs once
	bool moveOnlyClicks = true;    // a left click on a monster with a left aura walks to it
	bool controllerAuras = true;   // a controller button with a left aura starts it instead of resetting to Attack
};

// The TOML subset the default file uses: `key = true|false` lines and comments. Unknown keys and bad values keep the
// defaults.
inline auto ParseSettings(const char* toml) noexcept -> Settings {
	struct Key {
		const char* name;
		bool Settings::*field;
	};
	static constexpr Key Keys[] = {{"enabled", &Settings::enabled},
	                               {"left_slot_auras", &Settings::leftSlotAuras},
	                               {"single_emanation", &Settings::singleEmanation},
	                               {"move_only_clicks", &Settings::moveOnlyClicks},
	                               {"controller_auras", &Settings::controllerAuras}};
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
		if (p < end && *p == '=') {
			++p;
			while (p < end && (*p == ' ' || *p == '\t')) {
				++p;
			}
			const size_t rest = static_cast<size_t>(end - p);
			const bool on = rest >= 4 && std::strncmp(p, "true", 4) == 0;
			const bool off = rest >= 5 && std::strncmp(p, "false", 5) == 0;
			for (const Key& k : Keys) {
				if ((on || off) && std::strlen(k.name) == keySize && std::strncmp(k.name, key, keySize) == 0) {
					s.*k.field = on;
				}
			}
		}
		line = *end != '\0' ? end + 1 : end;
	}
	return s;
}

// --- The left aura's timer ------------------------------------------------------------------------------------------

// What one tick of the left aura's timer sees. Skill ids are 0 for none.
struct TickInput {
	int32_t left;        // the left skill now
	bool leftIsAura;     // its record has the aura bit
	bool dead;
	int32_t ran;         // the aura the timer ran last tick (0: a fresh start)
	int32_t right;       // the right skill now
	bool rightIsAura;
	int32_t ranState;    // aurastate of `ran` (-1 none)
	int32_t leftState;   // aurastate of `left` (-1 none)
	int32_t rightState;  // aurastate of `right` when it is an aura (-1 otherwise)
	bool singleEmanation;
};

struct TickPlan {
	bool removeRanState;  // take `ran`'s aurastate off the unit
	bool cast;            // perform `left` now
	bool rearm;           // keep the timer (false: it ends)
};

inline auto PlanTick(const TickInput& in) noexcept -> TickPlan {
	TickPlan plan {};
	// The timer keeps running while the unit is dead, so the aura comes back after a resurrection; it casts only alive.
	const bool runs = in.left > 0 && in.leftIsAura;
	// A state another running aura still uses is left alone: that aura's next tick keeps it.
	const bool shared = in.ranState >= 0 && ((in.rightIsAura && !in.dead && in.rightState == in.ranState) || (runs && in.leftState == in.ranState));
	plan.removeRanState = in.ran > 0 && in.ran != (runs ? in.left : 0) && in.ranState >= 0 && !shared;
	if (!runs) {
		return plan;
	}
	plan.rearm = true;
	// The right skill's own timer already performs this aura: emanate once.
	plan.cast = !in.dead && !(in.singleEmanation && in.rightIsAura && in.right == in.left);
	return plan;
}

// The frame of the next tick: vanilla's grid (0x43b2b0), a multiple of the delay plus one, the delay at least 5.
inline auto NextTickFrame(int32_t frame, int32_t perDelay) noexcept -> int32_t {
	const int32_t delay = perDelay > 5 ? perDelay : 5;
	const int32_t at = frame - 1 + delay;
	return at - at % delay + 1;
}

// The compiled Skills row uses a signed 16-bit ID at +0 and the aura flags at +0x24.
constexpr size_t RecFlags = 0x24;

template <typename BoundLeft, typename ClientRecord>
inline auto KeepControllerAura(uint8_t side, int32_t skill, uint8_t mask, BoundLeft boundLeft, ClientRecord clientRecord) noexcept -> bool {
	if (side != 0 || skill <= 0 || skill > INT16_MAX || mask == 0 || !boundLeft()) {
		return false;
	}
	const uint8_t* row = clientRecord();
	if (row == nullptr) {
		return false;
	}
	int16_t id = 0;
	std::memcpy(&id, row, sizeof(id));
	return id == skill && (row[RecFlags] & mask) != 0;
}

// --- Byte signatures (the same scheme as bind-and-summon; plugins share no code) ------------------------------------

constexpr size_t MaxPattern = 512;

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

}  // namespace lca
