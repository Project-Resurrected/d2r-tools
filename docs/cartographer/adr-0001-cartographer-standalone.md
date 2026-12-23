# Cartographer is standalone, one map per game, and simple to author

Cartographer is a D2RLoader plugin for procedurally laid-out maps (plan: [`plans/cartographer-plugin.md`](plans/cartographer-plugin.md), epic [d2r-tools#19](https://github.com/Project-Resurrected/d2r-tools/issues/19)). It is a separate product from `core-maps`, the map plugin that lives in the PD2-Resurrected repository, and any D2R mod can drop it in.

- **Fully standalone.** It carries no PD2 content and does not link another plugin's code. Its only interface for other plugins is the content services in the amendment below. It does not link `pd2_engine.h`. PD2-Resurrected's content does not move onto it; `core-maps` keeps its own map code.
- **Owner exception to the global-plugin rule (2026-11-11).** AGENTS.md says plugins are global by default and do not depend on the active mod's files. Cartographer may read the mod's `maps.txt` and other tables, and its installer (if one ships) may add rows to the mod's `levels.txt` and `misc.txt`. No other mod file is changed; the slot row's monster columns are written in memory when the map opens, not on disk. Research found no D2RLoader row injection for vanilla tables, so the installer is the current plan (plan section 3.4).
- **Never loaded together with `core-maps`.** Both hook item spell 16 and the same spawn functions. A mod ships one or the other.
- **One map per game.** A map item used in Harrogath opens a red portal into the map. Once a map is open, any further map is refused for the rest of the game.
- **Simplicity is a release requirement.** The author side follows the rules in plan section 3.0: one required file (`maps.txt`), plain words only, blank means default, no edits to vanilla tables (the one exception is the advanced option C, where an expert adds `LvlPrest` rows for their own room pieces), plain-English errors, and a familiar tab-separated format. Every new column needs a default and a plain-English check. The phase 8 novice test gates the release: a fresh agent with no project context, given only the release zip and the README, adds a new map to a clean mod and opens it in game without reading any code.

## Considered Options

- Move `core-maps` onto Cartographer: one map system, but it ties a general plugin to PD2 content and its scripted events.
- Load both together: both hook item spell 16 and the same spawn functions.
- A content interface for other plugins: scripted events (puzzles, stages) would then be possible, but the plugin would stop being drop-in.

## Consequences

- Two map systems live in the repo. A fix to a shared idea is made twice.
- Events are limited to five generic kinds driven by data. Scripted events stay in `core-maps`.
- Release is blocked until the novice test passes, even if every feature works.

## Amendment (2026-11-15): content services for other plugins

Cartographer may publish content services that other plugins call: `cartographer.arena.v1` (a fixed arena level declared in `arenas.txt`: its level, size, entry and named spots) and `cartographer.room-populate.v1` (a callback for every room the game populates, with a flag to skip that room's own monsters) and `cartographer.map-drop.v1` (a callback for every item a map monster drops, #538). They are versioned, read-only for the caller and optional: a mod that never loads another plugin, or a plugin that never asks, sees no change, and Cartographer still loads, hooks and builds without any consumer. What stays: no PD2 content or `pd2_engine.h` in Cartographer, no plugin code shared across plugins, and a drop-in mod still needs only `maps.txt`. This narrows only the "no content interface" line; the one-map-per-game, never-with-`core-maps` and simplicity rules are unchanged. The first user is a fixed Mesa arena (d2r-tools#486, which adds `arenas.txt`); the services themselves follow in #487 and #488.
