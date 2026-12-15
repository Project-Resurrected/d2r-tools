// The byte patch that lets the map use keep its item when no portal opened (d2r-tools#592). Pure, so the tests check it.
//
// D2R's item-use handler (0x4f40c0, build 93847) calls ItemSpellUse (void) and then removes the item when byte +1 of its
// use descriptor is set (docs/reverse-engineering/cartographer/03-phase1-parts.md, "Keeping the map"):
//   +0  48 8B 44 24 78        mov rax, [rsp+0x78]       ; the descriptor
//   +5  44 88 65 A0           mov [rbp-0x60], r12b      ; r12 is 0 here: clears the handler's portal guard flag
//   +9  44 38 60 01           cmp [rax+1], r12b
//   +13 0F 84 rel32           je  keep                  ; skips the removal block
// The patch keeps the guard clear and also skips the removal when the hook returned al = 0 (al = 0xFF consumes):
//   +0  44 88 65 A0           mov [rbp-0x60], r12b
//   +4  48 8B 4C 24 78        mov rcx, [rsp+0x78]       ; rcx is written again on every path before it is read
//   +9  22 41 01              and al, [rcx+1]
//   +12 0F 84 rel32+1         je  keep                  ; same target, one byte earlier
//   +18 90
#pragma once

#include <cstdint>
#include <cstring>

namespace carto {

inline constexpr const char* UseConsumeSignature = "48 8B 44 24 78 44 88 65 A0 44 38 60 01 0F 84 ?? ?? ?? ?? 8B 45 F0 85 C0";
inline constexpr uint32_t UseConsumePatchSize = 19;
inline constexpr uint8_t UseConsumeKeep = 0x00;     // ItemSpellUse's al: leave the item
inline constexpr uint8_t UseConsumeRemove = 0xFF;   // ItemSpellUse's al: the game removes the item as before

// Fills `out` from the live bytes at the site; false when they are not the recorded instructions (the part is then left off).
inline auto MakeUseConsumePatch(const uint8_t* live, uint8_t* out) noexcept -> bool {
	static const uint8_t head[] = {0x48, 0x8B, 0x44, 0x24, 0x78, 0x44, 0x88, 0x65, 0xA0, 0x44, 0x38, 0x60, 0x01, 0x0F, 0x84};
	if (live == nullptr || out == nullptr || std::memcmp(live, head, sizeof(head)) != 0) {
		return false;
	}
	int32_t rel = 0;
	std::memcpy(&rel, live + 15, sizeof(rel));
	if (rel < 0 || rel == INT32_MAX) {
		return false;  // the removal block follows the je: the target is forward
	}
	const uint8_t body[] = {0x44, 0x88, 0x65, 0xA0, 0x48, 0x8B, 0x4C, 0x24, 0x78, 0x22, 0x41, 0x01, 0x0F, 0x84};
	std::memcpy(out, body, sizeof(body));
	const int32_t moved = rel + 1;
	std::memcpy(out + 14, &moved, sizeof(moved));
	out[18] = 0x90;
	return true;
}

}  // namespace carto
