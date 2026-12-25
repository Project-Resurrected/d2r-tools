#undef NDEBUG  // asserts are the test, also in Release
#include "lca_logic.h"

#include <cassert>
#include <cstdio>

int main() {
	using namespace lca;

	const Settings defaults = ParseSettings(nullptr);
	assert(defaults.enabled && defaults.leftSlotAuras && defaults.singleEmanation && defaults.moveOnlyClicks && defaults.controllerAuras);
	const Settings s = ParseSettings("# x\r\n[leftclickauras]\r\nleft_slot_auras = false\nsingle_emanation=false\n"
	                                 "move_only_clicks = maybe\ncontroller_auras = false\n# enabled = false\n");
	assert(s.enabled && !s.leftSlotAuras && !s.singleEmanation && s.moveOnlyClicks && !s.controllerAuras);

	// Only a left-bound aura can widen a right-side query, with no server game.
	const auto bound = [] { return true; };
	const auto unbound = [] { return false; };
	constexpr uint8_t AuraMask = 0x08;
	constexpr int16_t Might = 98;
	uint8_t clientRow[RecFlags + 1] {};
	uint8_t replacementRow[RecFlags + 1] {};
	std::memcpy(clientRow, &Might, sizeof(Might));
	std::memcpy(replacementRow, &Might, sizeof(Might));
	clientRow[RecFlags] = AuraMask;
	const uint8_t* activeRow = clientRow;
	const auto lookup = [&] { return activeRow; };
	assert(KeepControllerAura(0, Might, AuraMask, bound, lookup));
	assert(!KeepControllerAura(1, Might, AuraMask, bound, lookup));
	assert(!KeepControllerAura(0, Might, AuraMask, unbound, lookup));
	assert(!KeepControllerAura(0, Might + 1, AuraMask, bound, lookup));
	assert(!KeepControllerAura(0, 0, AuraMask, bound, lookup));
	assert(!KeepControllerAura(0, -1, AuraMask, bound, lookup));
	assert(!KeepControllerAura(0, INT16_MAX + 1, AuraMask, bound, lookup));
	assert(!KeepControllerAura(0, Might, 0, bound, lookup));
	activeRow = nullptr;  // leaving the game or losing the skill on weapon swap
	assert(!KeepControllerAura(0, Might, AuraMask, bound, lookup));
	activeRow = replacementRow;  // same ID in the new context, now a non-aura
	assert(!KeepControllerAura(0, Might, AuraMask, bound, lookup));
	replacementRow[RecFlags] = AuraMask;
	assert(KeepControllerAura(0, Might, AuraMask, bound, lookup));

	// Might (98, state 33) on the left, Fanaticism (122, state 49) on the right
	TickInput in {98, true, false, 0, 122, true, -1, 33, 49, true};
	TickPlan p = PlanTick(in);
	assert(p.cast && p.rearm && !p.removeRanState);
	// The same aura on both skills: one emanation, or two with single_emanation off
	in.right = 98;
	in.rightState = 33;
	assert(!PlanTick(in).cast && PlanTick(in).rearm);
	in.singleEmanation = false;
	assert(PlanTick(in).cast);
	// Left switched from Might to Holy Fire (102, state 35): Might's state goes, unless the right aura still holds it
	in = {102, true, false, 98, 122, true, 33, 35, 49, true};
	p = PlanTick(in);
	assert(p.removeRanState && p.cast && p.rearm);
	in.right = 98;
	in.rightState = 33;
	assert(!PlanTick(in).removeRanState);
	// Left is no aura any more: the timer ends and takes its state off
	in = {0, false, false, 98, 122, true, 33, -1, 49, true};
	p = PlanTick(in);
	assert(p.removeRanState && !p.cast && !p.rearm);
	// Dead: no cast, but the timer keeps going for a resurrection
	in = {98, true, true, 98, 122, true, 33, 33, 49, true};
	p = PlanTick(in);
	assert(!p.cast && p.rearm && !p.removeRanState);

	// Vanilla's grid: a multiple of the delay plus one, the delay at least 5
	assert(NextTickFrame(100, 25) == 101);
	assert(NextTickFrame(101, 25) == 126);
	assert(NextTickFrame(10, 1) == 11);

	Pattern pat;
	assert(ParsePattern("48 ?? C3", &pat) && pat.size == 3);
	const uint8_t data[] = {0x90, 0x48, 0x11, 0xC3, 0x48, 0x22, 0xC3};
	size_t first = 0;
	assert(FindPattern(data, sizeof(data), pat, &first) == 2 && first == 1);
	// In more than 4096 bytes a sample picks the byte to search for: the only match, in the last place it fits, past a near one.
	static uint8_t big[10000];
	big[5] = big[9996] = 0x48;
	big[6] = big[9997] = 0x8B;
	big[9999] = 0x05;
	assert(ParsePattern("48 8B ?? 05", &pat) && FindPattern(big, sizeof(big), pat, &first) == 1 && first == 9996);
	const uint8_t call[] = {0xE8, 0x10, 0x00, 0x00, 0x00};
	assert(CallTarget(call) == call + 0x15);
	assert(!ParsePattern("4", &pat));
	std::puts("lca_logic_test: ok");
	return 0;
}
