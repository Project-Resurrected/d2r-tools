# Bind And Summon: native findings

Game: D2R 3.4.0, build name 95032 (the game's own version, the same under every loader). The RVAs are for the D2R.exe image as D2RLoader 1.3.1 rebuilds it (PE stamp `0x6ab3782c`); 1.4.0 rebuilds it as `0x69a774a9`, where every signature below also matched once (in game, 2026-12-02), so the plugin keys on the signatures, never on the stamp. Evidence: the in-memory dump `D2RLoader_6ab3782c_dump.exe` (file
offset = RVA) and d2rAI-toolkit's Ghidra project of it. Every signature below matched once in that dump
(`plugins/bind-and-summon/src/persist.cpp` holds the patterns); each call target was checked against Ghidra.

| RVA | Found by | Contract | Evidence |
|---|---|---|---|
| `0x4feec0` | pattern at entry + 14 | pet table free `(game, player)`; **hooked** (17 bytes: PUSH RBP/RSI/R14/R15, SUB RSP,0x38, two MOVs) | `D2Game\src\Player\PlayerPets.cpp`; callers: player free `0x424f60`, client removal `0x485ab0` (pets still in the game). Walks pet types 1.., `0x501120` frees each, then `PlayerData+0x98 = 0` |
| `0x500a40` | pattern at entry + 14 | pet warp `(game, player, x, y)`; **hooked** (18 bytes, two MOVs and five PUSHes) | places pets whose pet type byte `+4` has bit 0 (warp) next to x/y and frees the rest; called on act changes (not when a character enters a game) |
| `0x531510` | pattern at entry | the save loader's bound demon record `(game, player, &cursor, end, size)`; **hooked** (18 bytes: three PUSHes, LEA RBP, SUB RSP) | called from the save loader at `0x52efc8` after the Iron Golem record `0x5331f0`, once per character entering a game; the player has no path room yet, so pets come back on a later game update (SDK thread service) once `0x34b440` gives a room |
| `0x48fe80` | pattern at entry + 15 | FindUnit `(game, type, id)` | Ghidra |
| `0x33d1e0` | pattern at entry + 14 | skill level `(unit, skill, 1, 0)` | Ghidra; native bound-demon load calls it |
| `0x55e440` | pattern at entry + 20; slot 31 of the do table | Raise Skeleton's do function `(game, owner, skill, level)` | srvdo table `0x238ea00` slot 31. Its calls give the skill record `0x97790`, summon class `0x433800 (owner, 0, skill, level, &mode, 0, 0)`, pet type count `0x2b4420` (data tables `0x300a90` from its call at +6), and in its tail EvalCalc `0x3b5160`, the summon `0x4350e0 (game, &params 0x30)`, pet level `0x55fb50`, skeleton bonus `0x55a5d0`, the owner's `+0x12c` getter `0x34b6c0`, skills to pet `0x55ef80`, `0x55ec60`, the owner's `+0x130` getter `0x34b8b0`, pet AI `0x58d950`, RemoveUnit `0x48faa0` |
| `0x560430` | slot 15 of the start table | Raise Skeleton's start: 0 with no corpse target | srvst table `0x238e710` |
| `0x4350e0` | Raise Skeleton's tail, call at +0x1a; **hooked** (18 bytes: two MOVs, five PUSHes), acting only while a pet is brought back by its own do function: sets params `+0` bit 0 and `+0x1c`/`+0x20` to the warp point | with bit 0 clear it summons at the owner's target unit, else at the owner's target point (`0x34ae80`). Callers include srvdo 16 `0x558000`, 49 `0x5710c0`, 56 `0x55c080`, 114 `0x576f70`, 115 `0x575bc0` and 119 `0x575990`, which then set the pet up themselves; Raven's do tolerates no target; 119 gives up at `0x432b70` (target unit, else the owner's path target point `+0x10`/`+0x12` via `0x341cc0`/`0x341cd0`) when that point is 0, so it is set to the warp point for the call | Ghidra; in game: wolves, Oak Sage and Grizzly came back only with it set |
| `0x4350e0` (inside) | pattern at its room lookup | inside: unit room `0x34b440`, room at x/y `0x38dfb0`, SpawnMonster `0x492cf0 (game, room, x, y, monster, mode, -1 or 4, 0x42)`, unit flag `0x34e190` | Ghidra |
| `0x520cf0` | pattern after its roll | Bind Demon's do (srvdo 158): `0x4a4020`, `0x509590(game+0x1d0)`, `0x515640`, `0x4a5240(mon+0xc0)`, `0x34ece0(mon,0)`, `0x4371e0`, bind `0x51ef90 (game, player, mon, skill, level, owner+0x12c, 1)`, then `0x34e830(mon,1)`, `0x543870(mon,8,1)`, `0x38ebf0` | Ghidra; the native save's demon (`0x531790`) goes through `0x51e0f0` → `0x51ef90` with 0 |
| `0x238e710`, `0x238ea00` | the LEA in the start (`0x433b33`) and do (`0x4354b3`) dispatchers | skill start / do tables; slots 15 and 31 wrapped with `PatchWriteU64`, only when slot 31 still holds `0x55e440` | byte scan |

Data: unit `+0` type, `+4` class, `+0x10` player data (`+0` name char[16], `+0x98` pet table: `[0]` 0x20-byte entries by
pet type, node `+0` flags, `+4` unit id, `+0x18` next), `+0x100` skill list (`+0` first, node `+0` record, `+8` next).
Skill record: `+0` id, `+0x2c` charclass (negative = blank, `0x337d80`), `+0x4c` srvst (`0x433b26`), `+0x4e` srvdo,
`+0x110` summon, `+0x112` pet type, `+0x114` petmax calc. Data tables `+0x12d8` pet types (200 bytes each), `+0x12e0`
their count. The record layout is checked in game on Raise Skeleton (70) before any pet is kept.

Kept pets: one file per character, `<name>.pets` next to `<name>.d2s` in the save folder (modinfo.json savepath under
Saved Games), else `<config folder>\bind-and-summon\<name>.pets` (`BAS1`, count, 32 bytes per pet: monster, skill, level, demon flag, and the monster's components, monster data
`+0x08` 16 bytes: a skeleton's gear, a Skeletal Mage's element at bytes 11-12), written at the first pet table free
that sees pets (D2R frees the table about 28 times as a player leaves; later calls see none), read and deleted when the
pets come back.

D2R keeps one bound demon (`lf` save record, `0x531510`) and the Iron Golem (`kf`, `0x5331f0`) itself.
