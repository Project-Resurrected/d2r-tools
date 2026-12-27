# Left Click Auras

A D2RLoader plugin for Diablo II: Resurrected that lets an aura on the left skill run, beside the aura on the right
skill. MIT licensed.

A clean-room rewrite of the behaviour of CelestialRayOne's Left Click Auras plugin. No code of the original is used.
See [NOTICE.md](NOTICE.md).

## Features

- **Left slot auras**: an aura put on the left skill runs with a timer of its own, as the right skill's aura does: it
  starts when you select it, follows your current skill level each tick, stops when you select another left skill,
  and starts again after a weapon swap or when you enter a game.
- **One emanation**: the same aura on both skills performs once (optional).
- **Move-only clicks**: a left click on a monster with an aura on the left skill walks to it (D2R does nothing).
- **Controller auras**: a controller button bound to a left skill aura starts it. Without this D2R sets the skill back
  to Attack right after the press. The plugin checks the skill on your own client, including when you join a TCP/IP game.

The game lets you put an aura on the left skill only when its Skills.txt row has `leftskill=1`. This plugin does not
change game data: a mod sets that column for the auras it wants on the left.

## Requirements

- Diablo II: Resurrected 3.4 (Battle.net or Steam). Other versions are attempted.
- D2RLoader 1.4.x. D2RLoader 1.3.1 and older cannot load this version.
- Tested in game on D2RLoader 1.4.0-beta, with an earlier version of the plugin

For TCP/IP, use the same mod and plugin versions on the host and every client. The host runs the aura effect.

## Installation

The plugin is mod-scoped (`ModScopedOnly`): it loads only from a mod's plugin folder, for that mod.

1. Close the game.
2. Copy `left-click-auras.dll` to `<game>\mods\<Mod>\d2rloader\plugins\`.
3. Start the game through D2RLoader with that mod.

Do not load it together with the original Left Click Auras (`d2rl-celestialrayone-left-click-auras.dll`): both change
the same skills. If the original is there, this plugin's move-only clicks turn themselves off.

## Configuration

Edit `<game>\mods\<Mod>\d2rloader\config\left-click-auras.toml`, then restart the game.

```toml
[leftclickauras]
enabled = true            # false turns the whole plugin off
left_slot_auras = true    # an aura on the left skill runs
single_emanation = true   # the same aura on both skills performs once
move_only_clicks = true   # a left click on a monster with a left aura walks to it
controller_auras = true   # a controller button bound to a left aura starts it
```

`left-click-auras` in the console prints which parts are on and how often the left aura started, ticked and cast.

## How it works

Each part finds the game code it needs by byte signature and installs through D2RLoader's MutationService. A part
whose signature is not found, or whose code another plugin already changed, stays off and says so in
`<game>\mods\<Mod>\d2rloader\logs\left-click-auras.log`; the other parts still work.

## Not included

- The original's `level_up_in_place` and `takeover_in_place` options.
- Auras toggled off by another plugin: with one emanation on, a left aura that matches the right aura does not
  perform even if another plugin (such as better-auras) has switched the right one off.

## License

[MIT](LICENSE) © Synpoo.

Diablo® II: Resurrected is a trademark of Blizzard Entertainment, Inc. This project is not affiliated with or
endorsed by Blizzard Entertainment.
