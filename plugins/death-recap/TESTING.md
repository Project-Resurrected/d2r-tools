# Death Recap validation

## Local checks

Run `tools/build.ps1 -Plugin death-recap -Test` on Windows. Confirm CTest runs
the core, adapter, native and view executables plus both modes of the exit
executable. Compilation alone misses assertions. The native test checks relay
targets and execute-read protection. The adapter checks that an unreadable or
unsupported history cannot be overwritten.

The exit fixture loads the built DLL with a stub host. It exits the process after
writer startup or rejects registration and unloads explicitly. The previous DLL
returned 0xc0000409 on process exit and zero on cleanup. The crash dump traced
the fast fail to the joinable writer destructor. Require zero on both paths.
Orderly unload drains pending writes and joins the worker. Process termination
can discard a pending write when the loader skips unload.

## Player checks

Use an isolated offline game on D2R 3.4 with D2RLoader 1.4.0-beta and the normal
PD2R companions. Record the actual hook status and companion startup logs.
Load the diagnostic after gameplay plugins to avoid taking exclusive hooks.
Compare Exit Diablo II and harness stop with and without the plugin. Record
both process exit codes, check for forced stops and inspect fresh dumps.
Keep screenshots and exports private. The PR records results by tested head.

1. Enter through character selection. Travel outside town and check the area.
   Die to real enemies. Confirm the chart button appears beside Continue and the
   summary stays hidden. Open, inspect a source and damage type, hide and reopen.
   At 1920x1080 verify the entire legend above the belt. Escape should perform
   native Continue while dead. Check that resurrection leaves the panel closed.
2. After revival in keyboard mode, check that plain F8 leaves the recap closed
   with Controller QoL using its aim toggle. Press Ctrl+F8, check the latest
   report and dismiss with Escape. Use a keyboard chord that delivers both the
   modifier state and key messages. Keep the original bindings file unchanged.
   For a saved override, verify the key assigned in Controls. Save and exit, then
   enter a second game. Release mouse automation before enabling the harness pad.
   Verify XInput counters and actual on-screen response. Use RB to show, up/down
   for sources, left/right for elements, LB to hide and native Start to continue.
   Check the controller belt separately. Turn off the pad after the test.
3. Compare exported observations against the displayed values. Check distinct
   areas, sessions, source names and damage types, one saved record per death,
   loss flags and persistence after restart. Keep unobserved values unknown.
   See [remaining scenarios](HANDOFF.md).

The SDK switcher requires an inventory pair and rejected an independent route
as Unsupported. The death controls use direct input and register no switcher.
AssetKit and the toolkit sprite reader can preview stock artwork offline.
Verify layering and controls in the game. No extracted art is distributed.

## Synthetic preview

`death-recap preview` opens a labeled fixture without changing game resources,
the death latch or saved history. Ctrl+F8 returns to real history. A preview cannot
verify capture, resurrection or input at death.
