# Left Click Auras: native findings

Game: D2R 3.4.0, build name 95032. RVAs are for the D2R.exe image as D2RLoader 1.3.1 rebuilds it (PE stamp
`0x6ab3782c`); 1.4.0 rebuilds it as `0x69a774a9` with the same code layout. Every signature below matched exactly once
in both images: the 1.3.1 dump `D2RLoader_6ab3782c_dump.exe` and a 1.4.0 in-memory dump (file offset = RVA), and in
game on 1.4.0 (2026-12-03). The plugin keys on the signatures, never on the stamp or a fixed RVA. Patterns:
`plugins/left-click-auras/src/auras.cpp`. Re-check them against a new dump with
`python plugins/left-click-auras/tools/verify_dump.py <dump.exe>` (it reads the patterns from the source).

Clean-room: everything here comes from D2R itself (Ghidra on the dumps, capstone, live runs) and the PluginSDK. The
original Left Click Auras plugin was never inspected, decompiled or debugged.

## Sites

| RVA | Signature | Contract | Use |
|---|---|---|---|
| `0x437460` | 428 bytes from +0x16 (past the prologue, which better-auras hooks) | unit event 8 handler, the aura timer `(game, unit, key, a4, a5)`. key -1: the right skill's aura; key > 0: a per-skill timer; key < -1 returns at once | its callees (below); the handler itself is never hooked |
| `0x1d192b0`, `0x1d1a7a0` | data scan for the handler's address, followed by an image address (event 9, the item aura tick `0x437230`) | unit event tables (two unit types); index 8 holds `0x437460` | slot 8 of each wrapped by a MutationService byte patch (expected bytes: the handler's address); the wrapper takes key -2 and passes every other key on |
| `0x43b2b0` | 170 bytes from +0x4e | rearm `(game, unit, skill, level, a5, a6)`: delay = max(5, perdelay calc `0x3b5160 (dataFlag, unit, rec+0x180, skill, level)`), next frame on the delay's grid (`frame-1+delay` rounded down to the delay, +1), then remove and add the event | PerDelay (call at +0x29 of the match) and AddUnitEvent `0x48b720 (game, unit, 8, frame, key, a6, a7)` (+0xa5) |
| `0x438a70` | 38 bytes from the entry; +0xa..+0xe wild (better-auras hooks the body at `0x438a7a`) | server skill select `(unit, isLeft, skill, owner)`: `cmp r8d,5 / je` first; for the right hand only it stops the old aura (state list, state, event 8 key -1) and starts the new one through `0x43b680` | **hooked** at the entry (10 bytes: CMP, JE rel32); fallback at `0x438a7a` only over the game's own bytes |
| `0x102490` + 0x273 | 87 bytes | client world click: the call at +0x50 (`0x102753`) asks `0x33f770 (player, skill)` whether the skill is usable; 0 falls through to the walk / interact path | the return address +0x55 identifies this caller |
| `0x14a930` | 52 bytes (the whole function; the call's rel32 wild) | client `(bindings, side, skill)`: is `skill` bound to a controller button on `side` (0 right, 1 left), through `0x117bd0`. In 1.3.1 its only D2R.exe caller is the controller skill confirmation `0x12bbdf`; in 1.4.0 it has none (D2RCore owns that handler and calls it) | **hooked**: asked for side 0, a skill bound on side 1 also answers yes |
| `0x33f770` | 14 bytes (the whole function) | `skill ? skill+0x10 : 0` | **hooked** only when the click calls the game's own function (another plugin may have redirected the call): returns 0 for a left aura when called from the world click |

Callees of the event 8 handler (offsets from its entry): `+0x39` right skill, `+0x5a` skill id `0x33e080 (skill, file, line)`,
`+0x6e` skill level `0x33d1e0 (unit, skill, 1, 0)`, `+0x7f` skill record `0x97790 (dataFlag, id)`, `+0x94` the aura mask
(`test byte [rip+d], cl`, a byte global tested against record `+0x24`), `+0xa3` is dead `0x34c2c0`, `+0xd8` get cast id
`0x34b6c0`, `+0xe5` set cast id (a loader thunk; its RVA differs between 1.3.1 and 1.4.0), `+0xf8` unit flag `0x34e140
(unit, 0x20000000, on)`, `+0x11e` skill dispatch `0x43acb0 (game, unit, id, level, 1, 0, 0)`, `+0x164` state count
`0x2141a0`, `+0x175` state off `0x3354c0 (unit, state, 0)`, `+0x184` state list `0x2f5940`, `+0x197` detach `0x2f7920`,
`+0x1a6` free `0x2f4180 (dataFlag, list)`, `+0x1bd` remove event `0x48b890 (game, unit, 8, key)`.

The cast id functions come from D2RCore's public exports `GenerateUnitCastId` (2004) and `SetUnitCastId` (2005); the
thunk at `+0xe5` is not used.

Data: unit `+0` type (0 player), `+0xd8` game, `+0x100` skill list (`+0x08` left skill, `+0x10` right skill); skill
`+0` record. Record `+0x24` aura bit (with the mask), `+0xa0` aurastate (i16), `+0x180` perdelay calc. Game `+0x106`
data flag (byte), `+0x170` frame.

## The left aura's timer

The right aura's key -1 path, done for the left skill under key -2, with event args a4 = cast id and a5 = the aura
the timer ran last (0 at a fresh start):

1. Read the left and right skills, their records and aurastates.
2. Plan (`lca::PlanTick`, unit-tested): take the last aura's state off unless the running right aura or the new left
   aura uses it; keep the timer while the left skill is an aura (also while dead, so it returns after a
   resurrection); cast only alive, and not when the right skill runs the same aura (single emanation).
3. Cast as vanilla does: save the cast id, set the timer's, flag `0x20000000` on, dispatch, flag off, restore.
4. Rearm on vanilla's grid with the level read again (live level).

The select hook calls the original, then: a new left skill stops the old left aura's state (unless shared) and starts
the timer at the next frame with a new cast id; a new right skill re-arms a running left timer at the next frame, so a
state vanilla just took off with the old right aura comes back.

On entering a game, the save loader selects the saved skills through `0x438a70`, so the left aura starts by itself.
A weapon swap selects the other set's skills the same way.

## Checked in game (1.4.0, PD2 Resurrected, Hell, level 99 Paladin, 2026-12-03)

All parts installed with no refused patch. Prayer on the left drained mana each tick; Holy Fire on the left set
frozen zombies alight with Might on the right; with Holy Fire on both, ticks went on and casts stopped (one
emanation). Ticks came once a second. A left click on a zombie walked to it. A weapon swap stopped the left aura on
the second set and started it on swapping back; entering the game again started it by itself. With better-auras
loaded first, all three parts still installed (its own fault on 1.4.0 is d2r-tools#603). With the original plugin
loaded too, move-only clicks turned off with a warning and the left aura still ran. No fault in this plugin.

Controller (virtual XInput pad through the test harness): Vigor bound to X on the left. Without the controller part,
pressing X started Vigor and the confirmation set the skill back to Attack a tick later. With it, the aura kept
running (22 ticks, no stop, one widened answer counted); A walked to the click without changing the left skill. With
the aura-only check: Prayer chosen with the mouse, then X on the pad switched to Vigor (Prayer stopped, Vigor ran).

The 1.4.0 dump `dump140_17496.exe` was taken with the original plugin loaded: its world click calls outside the
image, so `verify_dump.py` reports that one check as failed there, as the plugin does in game.

Not checked: TCP/IP with several players, D2RLoader 1.3.1 in game.

## Not ported

- `level_up_in_place` / `takeover_in_place`: they need a loader thunk pointer, which plugins may not depend on.

## Controller confirmation

The client's skill confirmation (1.3.1: `0x12bb40`; 1.4.0: inside D2RCore, the D2R.exe copy is int3): when a
controller is active and the unit is the local player, a skill that is bound to a button (`0x14a970`) but not bound
on the right side (`0x14a930(bindings, 0, skill)`) is set back to 0 (Attack). An aura with `leftskill=1` is bound on
the left side, so every controller press of it was undone. The plugin does not touch D2RCore: it hooks the D2R.exe
query `0x14a930` instead, so the right-side question also accepts a left binding for auras only. A skill bound on no
side stays unbound, and other skills and sides are asked as before.

### Client-only classification (#606)

The old route got its data flag from server selection and timer calls. A fresh TCP/IP joiner never runs those calls,
and a client that hosted previously could reuse the wrong bank. The SDK's Skills table service requires an explicit
bank and returns `Busy` off the captured game thread. The inventory service exposes an opaque player handle and
has no skill-list reader. The controller hook instead reads the same local client player's skill list that D2R uses
for selection. The server still owns the aura timer and effects.

Verified in memory-layout dumps of D2R 3.4.0 build 95032 with Loader 1.3.1 (stamp `0x6ab3782c`) and 1.4.0-beta
(`0x69a774a9`). The XP widget and owned-skill signatures each match once in executable sections in both. The
guarded calls are read-only and the implementation adds no hook to these sites.

| RVA | Contract and witness | Runtime guard |
|---|---|---|
| `0x14cc8c0` | Stock XP widget update. Calls at `+0x1b` and `+0x22` do `slot = LocalSlot(); player = ClientUnit(slot)`, then test the unit for null. The same pair occurs in the stock controller confirmation at `0x12bbaa` on Loader 1.3.1. | Unique widget signature. Both resolved call targets must be executable game code and match their own byte guards. |
| `0x8b2d0` | `() -> u32` local client slot. `8B 05 <rip32> C3`. | Leaf opcode guard. |
| `0x9a480` | `(u32 slot) -> Unit* or null`. Checks slot below 8 and skips an empty slot before resolving the client unit. | Entry prefix through the bounds branch, with its displacement masked. |
| `0x33dd40` | `(Unit*, i32 skillId, u8 includeCharges) -> Skill* or null`. Uses `0x34b6e0` for the unit's skill list, matches the signed word at `[skill->record + 0]`, and walks via `skill + 8`. Pass 1 to consider charged entries too. `0x33ec70` also selects from the unit's owned entries using the record and owner, then writes the left slot. | Unique whole-function signature with rel32 calls masked. Require a local player and a present skill list, a positive representable ID and a matching record before testing the existing aura flag at `+0x24`. |

The controller query looks the record up again after a weapon swap, rejoin or data reload. It retains no unit,
record, classification or bank from an earlier query. Missing signatures or mismatched call targets leave the
controller part off with diagnostics. A missing client skill or a fault leaves the game's binding answer in place.
Run the same `verify_dump.py` command above to recheck both new signatures and the client lookup call targets.
