# Cast Triggers on D2RLoader 1.4

## Origin and compatibility

Imported from [RuffnecKk's MIT-licensed suite at 0c934d695c11](https://github.com/RuffDood/RuffnecKk-D2RLoader-Suite/tree/0c934d695c11/plugins/cast-triggers). Its last feature commit, [6088ca6755e3](https://github.com/RuffDood/RuffnecKk-D2RLoader-Suite/commit/6088ca6755e3), integrates CelestialRayOne's proc presentation fixes. The source still identifies as 1.1.12. The upstream GitHub suite release v1.4.2 supplies Cast Triggers 1.1.1. PD2R pinned 1.1.12 from the Hub.

| Contract | D2RLoader 1.4.0-beta evidence | Admission |
| --- | --- | --- |
| Native unit-stat dispatcher | Game build 95032, loaded PE stamp 0x69a774a9, D2R+0x44D570; five arguments: game, event, owner, target, damage | Match the unique executable prologue tail, caller setup and continuation. Require the original entry or a five-byte SDK-tracked core-rules inline hook with call-through. |
| PD2R Thorns coexistence | Plugin-free 1.4 image has the original entry. A full PD2R capture has the tracked jump shape and both known Thorns missile relays. The prior full-stack control log identifies ThornsUnitEvent at this entry. | For PD2R's cast/block settings, call the validated entry without claiming it. Unknown ownership or pre-existing edits refuse activation. |
| Core wide-effect dispatcher | Game call at 0x44D5F2 targets the 0x5881E0 thunk; its 1.4 pointer slot is 0x3E2A800. D2RCore SHA-256 ee2ad5b74b4c2bd2bb76b7dbcf3a6c24e7bb5bad005987995655ccd8e4517d2a. | Verify the thunk routes to the actual DispatchWideEffects export. Verify the export at 0xA2BA40 and the 612-byte borrowed callback body at 0x4B68A0. |
| Core callbacks 15, 16, 20 | Native registration table Core+0x7A2520 selects 0x4B37B0, 0x4B3930, 0x4B3F70. Effect 20 forwards to 0x4C42B0. Compared to the 1.3.1 implementation, Core 1.4 adds effect and proc notifications. | Check the table pointers and exact function bodies. The callback bridge invokes the admitted Core handlers to preserve their notifications and result. |
| Player cast and position input | 1.4 clean and full-stack image byte comparisons match the pristine SkillHandler and PlayerSkillPositionInput entries at 0x43ACB0 and 0x4FDB40. The old call windows at 0x599D53, 0x4ACF53, 0x4AD212 and 0x4AD303 are all INT3 padding. | For this Core contract, use the two guarded entries. Verify the retired windows and the retained legacy witnesses. Require exclusive access to these two entries on 1.4. |
| Teleport position-proc packet | D2R+0x22BCAB0 routes packet 0x9A to Core DispatchImageServerCommand at 0xA16930 via D2R+0x3E2C7EA. Core receiver 0x4437A0 forwards to the original client relocation and cast routines. | Check the table row and pointer, export, Core receiver and table initialization code, packet length and native helper descriptors. |
| Block and proc presentation | The 1.4 image preserves the upstream block reporting/flags witnesses, item caster entries, and selected presentation guards. | Keep upstream native checks for each installed part. Perform changes together through MutationService during DataTablesLoaded. |

The migration's PD2R config uses ordinary eligible spell casts, block stat 379 and the three proc-presentation options. Its other combat mappings are zero. A custom critical-strike mapping requires a separate qualified stat and mastery provider. Custom critical strike, crushing blow and open wounds depend on the native outcome observer and require an unowned dispatcher. The older 1.3.1 provider retains its existing fingerprint and call sites.

## Validation

The x64 Release build and all eight host tests passed. The provider test checks each 1.4 body and a callback table entry with deliberate single-byte changes. Static evidence came from comparing the unpacked 1.4 image to upstream witnesses and disassembling the Core export, body and effect entries. It covers the native call shape and bytes. Slot4 game startup on D2R 3.4.0 build 95032 and D2RLoader 1.4.0-beta activated the port after DataTablesLoaded and still reported the dispatcher as owned by core-rules. The log confirmed on-block stat 379. Cast, block and Teleport behavior still need in-game verification.

## Runtime checks

Use a named PD2R test slot with the full migration companion set, loader 1.4.0-beta, and a level-99 Hell test character.

1. Load a game and run cast-triggers in the loader console. Confirm active after DataTablesLoaded and only one Cast Triggers DLL is present in the loaded plugin list. Check the core-rules log for Thorns and verify it retains its original dispatcher ownership.
2. Equip Ormus' Robes rolled with item_skilloncast. Make an eligible spell cast at a monster and at a ground point. Use a 100% trigger fixture if the item's chance makes a short run inconclusive. Check one proc per eligible cast, no recursive proc, and correct target/first missile frame. Repeat with Teleport and verify the proc uses the destination while being dispatched before movement, matching the upstream ordering.
3. Equip an item with a known on-block proc on stat 379 and block a physical hit. Check one proc for a real block and zero for a non-blocked hit. Confirm it targets the attacker as the previous companion intended.
4. Save and exit, re-enter, and check the same counters again. Repeat the targeted cast and block on a controller and in a hosted TCP/IP game when those paths are available.
