# Loot Filter (development)

A client overlay for nearby drops. It adds a list, player-relative radar icons, optional beam markers
and local FLAC notifications. It does not suppress native labels or models. The radar and beams use
an estimated normal-zoom projection. Use a single filter DLL and keep this candidate out of release packages.

Build with `tools/build.ps1 -Plugin loot-filter -Test`. CMake verifies the SHA-256 of
[nlohmann/json 3.12.0](https://github.com/nlohmann/json/tree/v3.12.0) (MIT). For external host checks,
pass a profile config directory and matching Excel directory to profile_tests.exe.

Place profiles under d2rloader/config/filter. Use `loot-filter list`, `loot-filter use example.json`,
`loot-filter status`, `loot-filter on`, `loot-filter off` or `loot-filter reload` in the loader console.
The commands `loot-filter sound`, `loot-filter icons` and `loot-filter beams` toggle their respective effects.
Commands save a separate managed loot-filter.toml. A custom TOML is read-only. On first use the
plugin looks for the old pyre-lootfilter.toml and its double-quoted selected_filter setting.
A changed JSON reloads automatically unless auto_reload is false. Hold Ctrl or player-one LB to
reveal hidden entries in the list. The plugin observes the modifier without consuming it.

The loose mod data directory takes priority over the data directory beside the archive.
For complete lookups provide weapons, armor, misc, itemtypes, skills and itemstatcost as tab-separated
text under global/excel. Supply your own FLAC files in hd/global/sfx/item. No game assets are bundled.
Show and hide actions are ordered. A v3 continue action merges presentation fields with subsequent
matches. A show action may specify `"lightBeam":{"color":"RGBA(255,160,0,1)","width":6,"height":80}`.

## Release blockers

Native label and model visibility, accurate projection, map integration, UI profile selection, full
legacy compatibility, remote sessions, audio and packed and standalone gameplay require further work.
No pickup, save or drop operations are performed. See TESTING.md and PROVENANCE.md.
