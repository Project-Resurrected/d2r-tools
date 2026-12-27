# Bind And Summon

A D2RLoader plugin for Diablo II: Resurrected that keeps your summons and bound demons when you leave a game and brings
them back when you enter the next one. It can also let Raise Skeleton and Raise Skeletal Mage work without a corpse.
MIT licensed.

An independent rewrite of the behaviour of yinyin333333's Bind And Summon plugin (D2RLoader hub). No code of the
original is used; its settings file `bindandsummon.toml` is still read. See [NOTICE.md](NOTICE.md).

## Features

- **Summons come with you**: skeletons, golems, Valkyries, wolves, spirits, ravens, vines, shadows and the Warlock's
  demons are kept when you leave a game (also when you close it) and summoned next to you in the next game, at your
  current skill level. Each is summoned by its own skill, as a cast does; skeletons keep their gear and Skeletal Mages
  their element. They come back as you enter the game, also after the game was closed.
- **More than one bound demon**: D2R itself keeps one bound demon; the rest come back too.
- **Any class**: bound demons are kept for other classes too (Bind Demon from an item).
- **Skeletons without a corpse** (optional).

Iron Golem is left to D2R (it already keeps it), Revive is not kept (it expires), and pets that do not follow you
(traps, Hydras, Blade Sentinels, Dopplezons) are not kept. Summons from a skill this plugin does not know (a mod's own
summon function) are not kept either.

Kept pets are written once when you leave, to `<character>.pets` next to `<character>.d2s` in your save folder (a
character with no save there, such as a TCP/IP guest, uses `<game>\d2rloader\config\bind-and-summon\<character>.pets`).
The file is deleted when they come back. A damaged file is ignored.

## Requirements

- Diablo II: Resurrected 3.3 or later (Battle.net or Steam). Other versions are attempted.
- D2RLoader 1.4.x. D2RLoader 1.3.1 and older cannot load this version.
- Tested in game on D2RLoader 1.4.0, with an earlier version of the plugin

Works in games you host (single player, or a TCP/IP game you created).

## Installation

1. Close the game.
2. Copy `bind-and-summon.dll` to `<game>\d2rloader\plugins\`.
3. Start the game through D2RLoader.

The first start writes the settings file `<game>\d2rloader\config\bind-and-summon.toml`. If the original plugin's
`bindandsummon.toml` is in the same folder, that file is used instead.

## Configuration

Edit `<game>\d2rloader\config\bind-and-summon.toml`, then restart the game. Each class option follows the summon
skill's Skills.txt charclass, whoever casts it.

```toml
[bindandsummon]
bind-demon-multiple = true              # keep more than one bound demon
bind-demon-all-classes = true           # keep bound demons for every class, not only the Warlock
necromancer-summon-persistence = true   # also amazon-, sorceress-, paladin-, barbarian-, druid-, assassin-, warlock-
nonclass-summon-persistence = true      # summon skills with no charclass
corpse-free-skeleton-summon = true      # false keeps the corpse requirement
```

`bind-and-summon` in the console prints what was kept and brought back.

## License

[MIT](LICENSE) © Synpoo.

Diablo® II: Resurrected is a trademark of Blizzard Entertainment, Inc. This project is not affiliated with or
endorsed by Blizzard Entertainment.
