# DPS Counter: native findings

Build: D2R 3.3 build 93847 under D2RLoader 1.3.1, image stamp `0x6ab3782c`. Evidence: the in-memory dump
`D2RLoader_6ab3782c_dump.exe` (file offset = RVA) and d2rAI-toolkit's Ghidra project of it.

| RVA | Signature | Contract | Evidence | Guard / failure |
|---|---|---|---|---|
| `0x44a9b0` | `40 53 55 57 41 56 48 81 EC 88 00 00 00 49 8B D9 49 8B F8 4C 8B F2 48 8B E9 E8 ?? ?? ?? ?? 85 C0 75 0C F7 03 00 10 00 00 0F 84` (1 match) | hit results `(game, attacker, victim, &damage)`, run after the life is taken; `damage+0x134` is the hit's total damage in 1/256 life; **hooked** (first 25 bytes, no relative operand) | Ghidra: asserts name `D2Game\src\Unit\SUnitDmg.cpp`; 35 call sites by byte scan, among them melee `0x44b2b0`, area `0x436e90`, missile hit `0x464610`, damage auras `0x561280`. Callers run `0x44ce80` (the damage itself) first, then it (melee `0x44b2b0`, `0x4395e0`); inside, `0x451fb0` reads `+0x134 >> 8` against max life (stat 7 `>> 8`) | signature or hook refused: the plugin stays off, logged |
| `0x490300` | `48 89 74 24 18 57 48 83 EC 20 48 8B FA 48 8B F1 48 85 D2 75 20 48 8D 4C 24 38 88 54 24 38 E8 ?? ?? ?? ?? 84 C0 74 1F CC` (1 match) | `(game, missile) -> owner`; called only for a type 3 attacker | d2rAI-toolkit `knowledge/d2r-93847-addresses.md` | off with the hook |
| `0x48fe80` | `48 89 5C 24 08 48 89 74 24 18 57 48 83 EC 20 41 8B D8 8B F2 48 8B F9 48 85 C9 75 13 88 4C 24 38 48 8D 4C 24 38 E8 ?? ?? ?? ?? 84 C0 74 01 CC 83 FE 05 75 09` (1 match in the loader 1.3.1 (`0x6ab3782c`) and loader 1.4.0 (`0x69a774a9`) dumps; its first 39 bytes also start `0x123de60`) | FindUnit `(game, type, id) -> unit` | the tail of D2R's AI owner getter `0x4a53c0` calls it with the AI owner's type and id (loader 1.3.1 and 1.4.0 dumps, same bytes) | off with the hook |
| struct | unit `+0x10` data -> monster AI `+0x30` -> game `+0x60`, owner id `+0x68`, owner type `+0x6c` | a monster's owner (hireling, summon: their player; a minion: its monster) | `0x4a53c0` reads these and checks the unit is a monster (both dumps) | a missing link: the hit is not counted |
| `0x846170`, `0x856220` | player-bars' FindPanel and FindChild signatures | the text widget | player-bars.md | off with the hook |
| `0x86dd50` | `48 81 C1 88 00 00 00 E8 ?? ?? ?? ?? 48 8B CB 48 83 C4 20 5B E9` at entry + 16 (1 match, at `0x86dd60`) | TextBoxWidget::SetText `(box, {text, size}*)`; called, never hooked | player-bars.md; the dump. The entry signature found 0 matches when another plugin hooks this entry (PD2 Resurrected core-ui, 13 bytes; #577), so the match skips the first 16 bytes | off with the hook |

The hook counts the record's total at `+0x134` (reading the victim's life around the call gave 0: the life is already
taken when `0x44a9b0` runs). It counts a hit on a monster (unit type 1 at `+0`) for the player who owns the attacker, as
PD2's meter does (PD2 Resurrected issue 3386): the attacker itself when it is a player; a missile's owner
(`0x490300`); a monster's AI owner (above); then that owner's owner, so a hireling, a summon, their missiles and a
summon's minion reach their player. That is PD2's walk `ProjectDiablo.dll 0x10374a60 (unit, 1)`, which its damage step
`0x10302cb0` runs before crediting the player's meter (PlayerData `+0x1a8`, `0x10302e5a`). PD2 keeps one meter per
player; this machine shows only its own player's (the unit id from D2RLoader's `LocalPlayerReady`), so a guest's hits
in a hosted game never reach the host's number.

Damage that never passes `0x44a9b0` comes in through the published `dps-counter.credit.v1` service
(`src/credit_service.h`): PD2 Resurrected credits open wounds there, as PD2 credits them by hand (`0x10346846`).

Not validated: in game. Poison and other damage over time do not pass through `0x44a9b0` and are not counted (not
traced). Whether missile hits pass the missile or its owner as the attacker is not traced; both are handled.

## TCP/IP guest meter
On Loader 1.4.0-beta, the optional NetworkService channel has a one-byte poll and a fixed three-counter reply. Polls
carry no unit or meter ID. The host resolves its sender with GetPeerPlayer, then uses a native command observer's
sender handle during the callback to bind that peer to its server client ID. A peer's binding is checked against
the live unit on each reply. No command is wrapped, replaced, or sent by the plugin. A patched client cannot choose
another player's ledger by changing a payload field. The host's own meter is never fed by a guest.

The native readings are the same guarded pattern families as PD2R's Loader 1.4 cache: GameKey at
\`0x4061e0\`, GameById at \`0x4062f0\`, and ClientUnit at \`0x484c90\`, with game ID \`+0x08\`, server-client list
\`+0x138\`, and next-client link \`+0x628\`. They are used on the authoritative game thread; if any signature is
missing or ambiguous, or if the network/observer services are unavailable, the solo and host meter remain local.
The shorter cached ClientUnit prologue had seven matches in the loader dump; the signature includes the next branch.
