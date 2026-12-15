# Death Recap validation

## Local checks

Run `tools/build.ps1 -Plugin death-recap -Test` on Windows. Confirm CTest runs
the core, adapter, native, layout and view executables plus both modes of the exit
executable. Compilation alone misses assertions. The native test checks relay
targets and execute-read protection. The layout test checks current and stale loose and compressed MPQ entries. The adapter checks that an unreadable or
unsupported history cannot be overwritten.

The exit fixture loads the built DLL with a stub host. It exits the process after
writer startup or rejects registration and unloads explicitly. The previous DLL
returned 0xc0000409 on process exit and zero on cleanup. The crash dump traced
the fast fail to the joinable writer destructor. Require zero on both paths.
Orderly unload drains pending writes and joins the worker. Process termination
can discard a pending write when the loader skips unload.

## Player checks

Install the DLL after gameplay plugins and include the matching HD layout as described
in [the installation instructions](README.md). Use an isolated offline save. Keep full
resolution captures, exports and logs private.

1. Enter a game from character selection and die outside town. Check that the world
   remains visible, the native death message is present and only the chart appears
   beside Continue. Verify the chart's normal, hover and controller focus states.
2. Click the chart. Check the frame center against the viewport center and verify the
   title, subtitle, Damage Taken, Attackers, Hits Taken and Debuffs. Inspect a source and type,
   close with X, reopen and use native Continue. Compare the subtitle with measured
   life loss and the retained event interval. Missing values must stay unknown.
3. After revival try the former keyboard shortcut, console open and preview commands
   and the chart position. None should open a panel. Verify saved bindings are unchanged.
4. Repeat in another game with a harness controller. Check RB, D-pad navigation,
   LB, native Start and no panel after revival. Confirm the HUD and XInput counters.
5. At 1920x1080 and 1600x900, check that each strip clears both column rails
   and the footer stays attached in both states. Check the last row, ring edges,
   long labels, empty amounts and tooltip clearance. While dead, switch from
   mouse to a neutral controller and press RB once for 150 ms. Verify the first
   press opens the summary, LB clears focus and reopening shows no stale tooltip.
6. Compare the closed banner in Normal and Hell at both sizes. Check the skull,
   headline, native Continue glyph, optional experience line and footer edges.
   On a repeat death with the controller already connected, verify that opening
   still requires a fresh press, even if the last summary was open on revival.
7. Check clean shutdown, partial hook status and the two distinct death records.
   See [outstanding coverage](HANDOFF.md) for broader validation.

## Applied damage

Capture at least one full window before death with activity on both sides of the
cutoff. Check the recorded interval, boundary, sequence, drop and rejection flags.
Compare against an intentionally short capture. Keep raw values in 1/256 HP until
display. Independently sum by attacker instance, including unnamed sources.

- Start with known HP. For every isolated direct debit, check before minus after
  against attempted impact minus overkill plus any final fraction cleared.
  Confirm that the pre-cap bars agree with the complete setter operands. Check
  an exact lethal hit with no Overkill row and a mixed lethal hit with positive
  Overkill. Repeat with mouse and controller at 1920x1080 and 1600x900. Compare
  the ring and tooltips against per-instance HP loss and pre-cap components.
  Confirm that only the duration uses decimals and that sub-one amounts stay
  below one. Inspect the six reliefs at both texture scales, including their
  recessed edges, with and without a highlight. Verify one decimal place
  for seconds, no Life Changes section, and a persistent Debuffs heading.
  Compare displayed debuffs against the active state bits at death, including
  poison and open wounds together. No active state means no invented entry.
- Compare melee and ranged attacks, multiple attackers in one frame, repeated
  writes, mana-only damage, full prevention and a shield block. Only the first
  positive life loss per hit counts. Never pair Effects by time or attacker.
- Include controlled restoration between hits, absorb with and without room to
  heal, and poison with persistent ticks. Check initial HP plus isolated gains
  and other net increases minus direct loss and other net decreases against final
  HP. An absorb offer alone cannot establish a gain.
- Verify the direct setter signature and register contract on each supported
  image. Test with competing hooks. Check local, hosting and joined sessions
  separately. Replicated snapshots cannot establish applied types or hit counts.

## Periodic damage and capture pressure

Check the rate before the setter against each signed contribution on the same
frame. Include a stronger poison replacing a weaker one, an equal refresh,
a rejected weaker offer, independent wound lists, simultaneous healing and
a zero net rate. Compare owner identity with the accepted application even
when the list retains an earlier creator. Reject ambiguous same-frame attribution.
Verify that a periodic debit adds no hit. Test burn with a real timed state
rather than an immediate fire component. Inspect both sides of a clipped tick.

Exercise the rolling window exactly at its inclusive cutoff and one event past
capacity. Confirm a rejected feed write creates a visible sequence gap on the
next delivery and that the death marker survives pressure. A balanced resource
ledger alone cannot prove a complete capture.

For the layout guard, check an absent layout and an older version without
the bridge marker. Expect the stock Continue action and no recap controls.
For loopback play, use separate disposable saves with identical trusted mods
and matching gameplay fingerprints. Confirm that a local death adds no report
on the other client, then compare isolated local loss against replicated
net change. Recheck both characters after resurrection.
