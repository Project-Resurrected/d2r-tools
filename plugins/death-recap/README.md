# Death Recap

Inspect measured damage while your character is dead. The death screen starts with
a chart button beside Continue. Opening the summary is always your choice.

## Controls

| Action | Mouse | Controller |
|---|---|---|
| Show the summary | Click the chart | RB |
| Inspect an attacker | Hover a ring segment | D-pad up / down |
| Inspect a damage type | Hover a damage bar | D-pad left / right |
| Hide the summary | Click the chart or X | LB |
| Continue | Click Continue or press Escape | Start |

D2R handles resurrection. The panel closes on revival and cannot be reopened while alive.
The plugin registers no keyboard bindings. Old saved bindings are left alone.

## Reading the report

The subtitle and attacker ring show gross HP lost to recorded hits and verified periodic damage. Healing
between hits does not reduce this figure. Hits Taken counts each observed hit that removes HP once. Confirmed hits
is a subtotal when recording or hit evidence is incomplete. Mana changes, blocked attacks and regeneration ticks add no hits.
Attackers with the same localized name keep separate totals.

**Damage Taken** lists the impact of each type **before overkill**. A 120-point
hit against 85 HP contributes 120 to the bars, 85 to measured HP loss and 35
to **Overkill**. The game caps the combined hit, so there is no applied split
of those 85 HP across types. The panel shows Overkill only when positive.
The game also clears a positive remainder below one HP. Type details list
that amount separately. The panel uses whole HP, including in details. It balances
rounding across type rows when all terms are available in whole points.
A positive amount below one HP appears as `<1`. Only exports retain fractions.

The attacker's details follow the same rule. A missing component stays blank.
When a complete split cannot be verified, the type tooltip identifies how much
damage lacks a split. The export preserves the operands and the measured writes
separately. An absorption offer alone cannot establish healing.

The initial poison component belongs to the impact. Subsequent ticks are
measured separately. For example, a tick draining 4 HP while restoring 1 HP
adds 4 to the subtitle even though the life orb falls by 3. The recap checks
poison, burning and open wounds against the combined rate and observed HP.
A refreshed effect can have a different attacker. Only confirmed sources get
credit. A measured amount without a confirmed attacker still counts toward loss.

When a combined tick clips at a life limit, its individual applied amounts
can be indeterminate. Unverified net drops appear separately in type details
and do not enter gross totals. A full life orb or an unchanged orb alone
cannot establish the damage or healing that took place.

The subtitle reports the measured subtotal. Partial window means the cutoff
or endpoint was uncertain. Partial damage indicates unresolved HP changes,
including a net gain that could hide loss. The separate net HP change covers
only those unresolved transitions. Never add it to gross damage as a hit.
HP unassigned is already included in the measured amount. On a joined client
the report can show a net HP drop without any verified hits or attackers.

**Debuffs** shows supported harmful states confirmed at the transition to
death. It does not infer an effect from a damage type or an earlier hit.
State coverage depends on the active tables and reader. A blank list does
not establish that the character was immune. Duration uses one decimal place.

Hit counts cover recorded events only. The export flags a short recording, a
cutoff between observations, a feed gap or an unknown death endpoint. The configured interval can extend
before the first observation. Even an uninterrupted window only covers observed
writers. Tested in offline single-player and a local TCP/IP game. A host needs the same authoritative
local writes. Remote guests with only replicated snapshots have no proven hit
counts or damage splits. No killing blow is inferred from timing.

## Installation

Needs D2RLoader 1.4.x. D2RLoader 1.3.1 and older cannot load this version.

This build requires both the DLL and its matching HD death layout in the active mod.
Back up any custom death layout before integrating. With the game closed:

1. Put `death-recap.dll` in the mod's `d2rloader/plugins/` folder after gameplay plugins.
   Keep only one copy. In a filename-ordered setup use `zz-death-recap.dll`.
2. Merge the package's `mod/data/` folder into the mod's MPQ data tree. The layout
   must resolve at `data/global/ui/layouts/youdiedmodalhd.json`. For a packed mod, include the same relative path
   in the MPQ. The panel stays off without the matching HD layout. Never edit the base game archives.
3. Restore the previous layout when removing this build.

The layout keeps D2R's death dialog, text, localized Continue button and resurrection
message. It removes the blanket tint and positions the action row below the summary.
The loader restricts plugin resources to their own namespace, so the DLL alone cannot
replace the stock death layout. The frame uses installed game artwork. The ring is drawn from generated sprite segments.

Use an isolated offline installation. Do not use Battle.net. Coverage varies with other
plugins and available native hooks. Legacy graphics remain unverified.

## Configuration

The DLL includes default settings and summary widgets. D2RLoader creates `death-recap.toml` in its config folder. Restart the game after editing it.

| Setting under `[death-recap]` | Default | Meaning |
|---|---|---|
| `enabled` | `true` | Enable observations and presentation |
| `window_seconds` | `10` | Rolling report window, range 1 to 60 seconds |
| `history_limit` | `20` | Maximum retained reports, range 1 to 100 |

Malformed settings retain their defaults. Reports and `latest-export.json` live under `%LOCALAPPDATA%/D2RLoader/death-recap/`, outside character saves. History uses a versioned numeric schema, atomic replacement and a 32 MiB disk limit; the oldest reports are omitted from disk if necessary. Missing/corrupt/unsupported history starts empty in memory and never changes a character. History format 4 retains debit evidence, hit markers, absorption offers and periodic contributions. It also reads formats 1 through 3 without inferring missing evidence. An export contains raw resource units, field evidence, events, names and defenses; unavailable amounts use JSON null. Defense stats retain native stat units. Timestamps are monotonic process/boot-relative milliseconds, not wall-clock dates.

MIT licensed.
