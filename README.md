# d2r-tools

Tools and plugins for Diablo II: Resurrected, built on [D2RLoader](https://github.com/D2RLoader) and its [PluginSDK](https://github.com/D2RLoader/PluginSDK); each lives in its own folder and builds on its own.

## Plugins

| Plugin | Version | Description |
|---|---|---|
| [better-xp-bar](plugins/better-xp-bar) | 1.0.1 | HUD panel with level, XP, session gain and XP per hour. |
| [bind-and-summon](plugins/bind-and-summon) | 1.0.1 | Keeps your summons and bound demons between games; optional corpse-free skeletons. |
| [cartographer](plugins/cartographer) | 0.1.3 | Opens generated maps from map items in mods configured for Cartographer. |
| [cast-triggers](plugins/cast-triggers) | 1.2.0 | Triggers item skills after eligible spells and configured combat outcomes. |
| [death-recap](plugins/death-recap) | 0.1.0-alpha.2 | Open a death-only summary of damage, attackers and active debuffs. Requires the HD layout. |
| [dps-counter](plugins/dps-counter) | 1.1.0 | Damage per second you deal to monsters, just above the life globe. |
| [left-click-auras](plugins/left-click-auras) | 0.1.1 | Runs an aura on the left skill beside the right skill's aura, with mouse or controller in single player or TCP/IP. |
| [multispec](plugins/multispec) | 1.0.1 | Keeps several skill setups per character and switches between them in town, without a respec token. |
| [player-bars](plugins/player-bars) | 1.0.0 | Health and mana bars above your character, replacing the orbs. |
| [potion-counter](plugins/potion-counter) | 1.0.1 | Shows the potions and scrolls in your belt as small pictures above each belt slot. |
| [quick-npc](plugins/quick-npc) | 1.0.1 | Ctrl+click an NPC to skip the dialog: trade, identify, resurrect your mercenary or travel. |
| [scrollable-waypoints](plugins/scrollable-waypoints) | 1.0.1 | Mouse wheel switches the waypoint panel's Act tabs. |

Each plugin's README has its features, config and tested game version; its `CHANGELOG.md` lists releases.

## Installation

Requires Diablo II: Resurrected and D2RLoader 1.4.x. The plugins are built for plugin ABI 5, which D2RLoader 1.3.1 and older cannot load. Each plugin's README says which versions it was tested on, and whether offline or in TCP/IP.

1. Download a plugin's `<plugin>-X.Y.Z.zip` (or the bundle with every plugin) from the latest
   [release](../../releases/latest), and extract the DLL.
2. Close the game. Copy the DLL to `<game>\d2rloader\plugins\` (works with every mod), or to
   `<game>\mods\<Mod>\d2rloader\plugins\` for one mod only. Install Cast Triggers and Left Click Auras in the mod folder. Use one location per plugin.
3. Start the game through D2RLoader. The plugin README lists its config filename. A mod-scoped plugin uses the mod’s d2rloader/config folder. A game-wide plugin uses the game’s d2rloader/config folder. Restart after editing the config.

To update, replace the DLL. Plugins that change shared game state must be the same version on every player in a
multiplayer game; the plugin README says which. Plugins have no version gate of their own: each attempts to load and run on any game version and on any D2RLoader that accepts plugin ABI 5. After a game update one can crash; the cause is written to that plugin's log.

## Bug Reports

Open an issue on [GitHub Issues](../../issues). Please include:

- the plugin and its version (see the log's `<plugin>: x.y.z loaded` line),
- the game version and build, D2RLoader version, and the mod and mod version, if any,
- offline, TCP/IP host or TCP/IP client,
- steps to reproduce, what you expected and what happened,
- the plugin log from `<game>\d2rloader\logs\` (or `mods\<Mod>\d2rloader\logs\`), with personal paths and account
  names removed. Do not attach saves, game files or credentials.

## Building

Windows x64, Visual Studio 2022 (C++ workload), CMake 3.29+.

```powershell
git clone --recurse-submodules https://github.com/Project-Resurrected/d2r-tools
cd d2r-tools
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Plugin better-auras   # omit -Plugin for all; add -Test for tests
```

DLLs land in `dist\<plugin>\`. Layout, tests and release steps: [CONTRIBUTING.md](CONTRIBUTING.md),
[docs/RELEASING.md](docs/RELEASING.md). Notes for coding agents: [AGENTS.md](AGENTS.md).

```
plugins/<name>/          one plugin each: sources, tests, README.md, CHANGELOG.md
third_party/PluginSDK/   D2RLoader PluginSDK submodule, pinned once for every plugin
tools/build.ps1          build (and test) one or all plugins
docs/                    RELEASING.md, reverse-engineering/ (native addresses and evidence)
.github/workflows/       ci (build matrix), release (suite release, run by hand)
```

## License

The plugins and tools in this repository are released under the [MIT License](LICENSE). Third-party code stays under its own license: the D2RLoader PluginSDK submodule (MIT), the doctest test framework bundled with Cartographer (MIT), and code adapted from the d2rAI-toolkit plugin template (MIT, see the notices in Better XP Bar and Quick NPC).

Not affiliated with or endorsed by Blizzard Entertainment. Diablo is a trademark of Blizzard Entertainment. Provided as is, without warranty; use at your own risk.
