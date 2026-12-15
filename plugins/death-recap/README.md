# Death Recap

An unreleased D2RLoader plugin that records measured health and mana changes before your character dies and presents a native recap with local history. This is an alpha implementation with **partial coverage**, not a release or a claim of complete combat telemetry. Native UI refinement and narrow real-death/resurrection checks have passed on 3.4; the broader combat coverage matrix remains unverified.

## At death

Select the chart button beside Continue or press RB to show Death Summary. Select the chart again, use the red X or press LB to hide it. D2R retains its own Continue action. Neither death nor resurrection opens the summary automatically. Older `auto_open` settings are ignored. After revival use Ctrl+F8 for the full timeline, defenses and attacker pages.

The six rows show observed damage components. When the heading reads **After Effects**, the window includes independent damage calculations. A calculation can occur without a life debit. The ring still counts only observed life lost. Hover one to compare recorded values before and after effects. Missing stages, mitigation and damage over time stay unknown. The ring groups measured life loss by attacker, including an unknown group. Hover its sectors or use D-pad up/down to inspect sources. Small sectors can be easier to select using the pad. Life debits count observed positive losses, which can include several writes per attack. State IDs do not distinguish buffs from debuffs.

## Features

- Guarded local HP/mana commit and healing observations, separate regeneration endpoints, and one report per observed local death.
- Native recap with a killing-blow summary, sorted elemental bars, a life step graph with healing markers, and three initially collapsed detail sections. Missing attribution and amounts remain explicitly unavailable.
- Reopen the latest report, scroll and page its advanced telemetry, and retain bounded local history. Storage runs on a worker outside combat callbacks.

When the killing blow is unknown, the full panel ranks up to three sources by measured life loss alongside raw resistances and the observed state count. Bars use all measured damage-event life loss as the denominator, including unknown sources. Open Attacker Details for every source, unit ID and observed damage type. The unknown group combines events without confirmed attacker identity. A source can be a projectile or other unit. It does not establish ownership or a fatal hit.

Direct debit is the amount requested before life is clamped. It can differ from actual loss. Element percentages use only measured positive components after damage effects, before possible subsequent adjustments. Missing components are never filled from the debit, life change or resistance stats. An asterisk marks incomplete observations. A dash pair means a raw resistance was unavailable. State counts include all observed states, with a plus for truncation, and do not identify harmful effects.

## Requirements

Target: D2R 3.3 (93847) and 3.4 (95032) with the D2RLoader SDK, engine image `0x6ab3782c`; offline and supported modded TCP/IP only. Live checks used D2RLoader 1.4.0-beta on 3.4 at 1920x1080 with PD2R companions; broader compatibility remains unverified. Each capture part uses independent signatures, byte guards and SDK mutation ownership; a mismatch leaves that part off. There is no version gate. No Battle.net support.

Joined clients have no authoritative game thread. They can produce clearly labeled **replicated snapshot** reports from a local living-to-dead transition; they cannot see individual authoritative hits. If the host lacks the native mode entry, it can retain measured debits and use the observed client death transition as the report boundary. When capture itself faults the fallback is snapshots only. Neither path claims full coverage.

## Installation

Use an isolated install for this alpha. Load Death Recap **after gameplay plugins** so those plugins get first choice of exclusive hooks. With PD2R, place `death-recap.dll` alongside the mod's companions in the mod's `d2rloader/plugins/` directory and check startup order and hook status. A game-wide copy can load too early. Remove duplicate copies. The recap supplies its own panel resources.

Build from the repository root against its pinned SDK:

```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Plugin death-recap -Test
```

## Hotkeys

| Input | Action |
|---|---|
| Ctrl+F8 | Show or hide the summary while dead, otherwise toggle the latest full recap |
| Controller RB / LB while dead | Show / hide summary |
| Controller D-pad up / down while dead | Cycle through sources and the combined breakdown |
| Controller D-pad left / right while dead | Cycle through damage type tooltips |
| Mouse | Click a section to expand/collapse; use Previous / Next for detail pages and Close to dismiss |
| Mouse wheel / Home / End | Scroll the recap |
| W / S | Select previous / next section |
| Enter | Expand / collapse selected section |
| Page Up / Page Down | Previous / next detail page |
| Escape | Dismiss the living panel. While dead, D2R handles Continue. |
| Controller D-pad up / down | Select previous / next section |
| Controller A | Expand / collapse selected section |
| Controller D-pad left / right | Scroll up / down |
| Controller LB / RB | Previous / next detail page |
| Controller B | Dismiss |

To change the shortcut, open **Options > Controls** and find **Death Recap > Toggle latest death recap**. Existing installations keep saved bindings. If the action still shows F8 or is unbound, assign Ctrl+F8 or another unused shortcut to that action. Leave Controller QoL's aim toggle on F8. Avoid resetting all controls.

Keyboard actions are rebindable in the loader. Controller summary controls work directly at death. The pinned SDK only supports switcher entries paired with inventory, so the plugin leaves that route available to inventory plugins. The remaining controller controls above apply to the full recap opened with Ctrl+F8.

## Configuration

The embedded defaults are consumed at load; restart after edits.

| Setting under `[death-recap]` | Default | Meaning |
|---|---|---|
| `enabled` | `true` | Enable observations and presentation |
| `window_seconds` | `10` | Rolling report window, clamped to 1â€“60 seconds |
| `history_limit` | `20` | Maximum retained reports, clamped to 1â€“100 |

Malformed settings retain their defaults. Reports and `latest-export.json` live under `%LOCALAPPDATA%/D2RLoader/death-recap/`, outside character saves. History uses a versioned numeric schema, atomic replacement and a 32 MiB disk limit; the oldest reports are omitted from disk if necessary. Missing/corrupt/unsupported history starts empty in memory and never changes a character. History format 2 preserves level and localized area context and reads earlier format-1 reports. An export contains raw resource units, field evidence, events, names and defenses; unavailable amounts use JSON null. Defense stats retain native stat units. Timestamps are monotonic process/boot-relative milliseconds, not wall-clock dates.

## Coverage and validation

Always interpret totals as measured subtotals. Regeneration commits can combine healing and persistent damage, so only their endpoints are reported. Other resource writers, poison/Open Wounds attribution, Crushing Blow, Energy Shield, costs, projectile abilities, pet ownership and attacker modifiers are not fully captured. Unknown sources/abilities and missing element stages stay explicit. A last hit alone never establishes a confirmed killing blow. Reconciled accounting does not establish complete capture.

Source names are copied from active compiled tables and SDK localization; unavailable numeric localization uses the active `monstats:<Id>` key. Persisted names are owned by the report and do not change with the active mod. State capture is bounded and shows truncation. A lost feed event leaves a sequence gap; a saturated death marker is retried. Nested mutations are not added twice.

Windows x64 DLL build and five host test executables (six cases) pass with the installed VS2019/MSVC 19.29 toolchain. The dump checker passes all 26 capture/UI/context witnesses. VS2022 is unavailable on this machine. Native UI checks include synthetic multi-element/healing reports and actual deaths, captured level/area context, repeated reports, dismissal, reopening, expansion, paging and resurrection. Validation details and remaining platform/input gaps are in [TESTING.md](TESTING.md).

See [native implementation evidence](../../docs/reverse-engineering/death-recap-implementation.md), [static contracts](../../docs/reverse-engineering/death-recap-static.md), and [handoff](HANDOFF.md) for remaining acceptance work.

MIT licensed.
