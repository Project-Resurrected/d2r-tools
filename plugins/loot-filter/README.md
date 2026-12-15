# Loot Filter (development)

This client plugin checks the selected JSON at startup. It has no game rendering hooks yet.
Keep it out of release packages and use only one filter DLL at a time.

Build with `tools/build.ps1 -Plugin loot-filter -Test`. CMake downloads the SHA-256 pinned
[nlohmann/json 3.12.0](https://github.com/nlohmann/json/tree/v3.12.0) header (MIT).
Pass a config directory and its matching Excel directory to `profile_tests.exe` to exercise
the seven PD2R profiles locally. No game files are bundled.

The validator reads a double-quoted `selected_filter = "filter/example.json"` in loot-filter.toml,
falling back to pyre-lootfilter.toml when absent. It never writes either file.
Provide itemstatcost.txt in the loose mod Excel folder or in the mod-root data/global/excel
sidecar for packed installs. Numeric IDs work without a table.

The host evaluator takes resolved item facts, including inherited types. It processes show/hide
rules in order, stopping at the first match unless a v3 action sets `continue`. Styles merge by
field. The optional `"lightBeam":{"color":"RGBA(255,160,0,1)","width":6,"height":80}`
is a presentation request only. Revealing a hidden item does not qualify it for a beam.

## Release blockers

Compare real v1/v2 filters, stat and skill syntax, and v3 continuation with the pinned reference.
Exercise the six lookup tables and sounds in packed and loose games, including standalone.
Verify native filter precedence, profile switching and reload, name and stack formatting, minimap
and audio. Validate guarded client draw sites, more than 32 simultaneous labels, hidden models,
keyboard and controller reveal, unchanged pickup and save state, beam placement and frame cost.
Host timing excludes drawing and game reads. No PyreFly source or assets are included.
