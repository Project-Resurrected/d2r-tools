#undef NDEBUG  // asserts are the test, also in Release
#include "dps_logic.h"
#include "lan_meter.h"

#include <cassert>
#include <initializer_list>
#include <cmath>
#include <cstring>

int main() {
	using namespace dps;

	const Settings defaults = ParseSettings(nullptr);
	assert(defaults.enabled && defaults.windowSeconds == 5.0f && defaults.offsetY == 830.0f);
	assert(!ParseSettings("enabled = false\n").enabled);
	assert(ParseSettings("enabled = maybe\n").enabled);  // a bad value keeps the default
	const Settings s = ParseSettings("# c\r\n[dps-counter]\r\nwindow_seconds = 10\noffset_x=-40\noffset_y = nope\ntext_size = 500\n");
	assert(s.windowSeconds == 10.0f && s.offsetX == -40.0f);
	assert(s.offsetY == 830.0f && s.textSize == 22.0f);  // bad values keep the defaults

	Window w(5.0f);
	assert(w.PerSecond(0.0) == 0.0);
	w.Add(100.0, 1000);
	assert(w.PerSecond(100.05) == 1000.0);  // under a second of fight: divided by one second
	w.Add(101.0, 1000);
	w.Add(102.0, 1000);
	assert(std::fabs(w.PerSecond(102.0) - 3000.0 / 2.1) < 1.0);  // a fight shorter than the window: over its own length
	w.Add(104.0, 2000);
	assert(std::fabs(w.PerSecond(104.95) - 1000.0) < 1.0);  // 5000 over the full 5 s window
	assert(std::fabs(w.PerSecond(105.5) - 800.0) < 1.0);    // the hit at 100 s has left the window
	assert(w.PerSecond(110.0) == 0.0);                      // a whole window with no damage
	w.Add(200.0, 500);
	assert(w.PerSecond(200.0) == 500.0);  // a new fight starts over
	w.Add(200.0, -5);
	assert(w.PerSecond(200.0) == 500.0);  // healing never counts

	uint8_t record[0x150] {};
	assert(DamageTaken(record) == 0);
	const int32_t hit = 1234 << 8, heal = -256;
	std::memcpy(record + 0x134, &hit, sizeof(hit));
	assert(DamageTaken(record) == 0);  // a miss: result bit 0 clear
	record[4] = 3;
	assert(DamageTaken(record) == 1234 << 8);
	std::memcpy(record + 0x134, &heal, sizeof(heal));
	assert(DamageTaken(record) == 0);

	// Who a hit counts for (PD2's owner walk): units here are {type, id, owner}.
	struct U {
		uint32_t type;
		uint32_t id;
		U* owner;
	};
	const auto typeOf = [](U* u) { return u->type; };
	const auto ownerOf = [](U* u) { return u->owner; };
	U me {UnitPlayer, 7, nullptr}, guest {UnitPlayer, 9, nullptr};
	U merc {UnitMonster, 100, &me}, skeleton {UnitMonster, 101, &me}, guestMerc {UnitMonster, 102, &guest};
	U minion {UnitMonster, 103, &skeleton};  // a summon's own minion
	U arrow {UnitMissile, 200, &merc}, mageBolt {UnitMissile, 201, &skeleton}, myBolt {UnitMissile, 202, &me};
	U wild {UnitMonster, 300, nullptr}, wildBolt {UnitMissile, 301, &wild};
	U deep {UnitMissile, 400, &minion};  // three owners up: past PD2's walk
	U nested {UnitMissile, 401, &myBolt};  // a missile's missile: PD2 walks on only from a monster
	U item {4, 500, &me};
	for (U* u : {&me, &merc, &skeleton, &minion, &arrow, &mageBolt, &myBolt}) {
		assert(OwningPlayer(u, typeOf, ownerOf) == &me);
	}
	assert(OwningPlayer(&guestMerc, typeOf, ownerOf) == &guest);
	for (U* u : {&wild, &wildBolt, &deep, &nested, &item, static_cast<U*>(nullptr)}) {
		assert(OwningPlayer(u, typeOf, ownerOf) == nullptr);
	}
	assert(CountsFor(7, 7) && !CountsFor(9, 7));  // a guest's damage never shows on the host's meter
	assert(!CountsFor(7, NoPlayer) && !CountsFor(NoPlayer, NoPlayer));  // no game: nothing counts

	lan::Totals delta {};
	const lan::Totals first {1024, 2, 0}, next {1792, 4, 1};
	assert(lan::Difference(first, {}, delta));
	assert(delta.life == 1024 && delta.hits == 2 && delta.credits == 0);
	assert(lan::Difference(next, first, delta));
	assert(delta.life == 768 && delta.hits == 2 && delta.credits == 1);
	assert(lan::Difference(next, next, delta));
	assert(delta.life == 0 && delta.hits == 0 && delta.credits == 0);
	assert(!lan::Difference(first, next, delta));  // stale reply cannot replay damage
	assert(!lan::Difference({UINT64_MAX, 1, 1}, {}, delta));  // bad amount cannot overflow the local window

	char text[32];
	FormatDps(0.4, text, sizeof(text));
	assert(text[0] == '\0');
	FormatDps(999.0, text, sizeof(text));
	assert(std::strcmp(text, "DPS: 999") == 0);
	FormatDps(1234567.0, text, sizeof(text));
	assert(std::strcmp(text, "DPS: 1,234,567") == 0);

	Pattern p {};
	assert(ParsePattern("40 53 ?? E8", &p) && p.size == 4 && p.wild[2]);
	assert(!ParsePattern("?? 53", &p) && !ParsePattern("4", &p));
	const uint8_t data[] = {0x00, 0x40, 0x53, 0x11, 0xE8, 0x40, 0x53, 0x22, 0xE9};
	size_t at = 0;
	assert(ParsePattern("40 53 ?? E8", &p) && FindPattern(data, sizeof(data), p, &at) == 1 && at == 1);
	// In more than 4096 bytes a sample picks the byte to search for: the only match, in the last place it fits, past a near one.
	static uint8_t big[10000];
	big[5] = big[9996] = 0x48;
	big[6] = big[9997] = 0x8B;
	big[9999] = 0x05;
	assert(ParsePattern("48 8B ?? 05", &p) && FindPattern(big, sizeof(big), p, &at) == 1 && at == 9996);
	// Against a plain compare at every offset; few byte values make many near matches, overlaps and matches at both ends.
	uint32_t random = 1;
	const auto roll = [&](uint32_t limit) { return (random = random * 1103515245u + 12345u) / 65536u % limit; };
	for (int round = 0; round < 2000; ++round) {
		const size_t size = 1 + roll(round % 50 == 0 ? sizeof(big) : 60);
		for (size_t i = 0; i < size; ++i) {
			big[i] = static_cast<uint8_t>(roll(4));
		}
		p.size = 1 + roll(6);
		for (size_t i = 0; i < p.size; ++i) {
			p.wild[i] = i > 0 && roll(3) == 0;
			p.bytes[i] = static_cast<uint8_t>(roll(5));
		}
		int count = 0;
		size_t want = 0;
		for (size_t offset = 0; offset + p.size <= size && count < 2; ++offset) {
			size_t i = 0;
			while (i < p.size && (p.wild[i] || big[offset + i] == p.bytes[i])) {
				++i;
			}
			if (i == p.size && count++ == 0) {
				want = offset;
			}
		}
		at = 0;
		assert(FindPattern(big, size, p, &at) == count && at == want);
	}
	return 0;
}
