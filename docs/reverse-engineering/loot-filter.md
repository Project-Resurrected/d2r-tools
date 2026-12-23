# Loot Filter client snapshot

D2R 93847 reference image 6ab3782c. The SDK has no client ground list. The reader uses no patches
or detours. It samples on the SDK game thread, skips absent players and only passes copies to the overlay.

- The MIT toolkit shared.inc ClientFindUnit call signature matches once at 8950c. The target at 9a5d0
  sign-extends the type, loads the client table by RIP-relative LEA and shifts by ten. The similar
  function at 9a5a0 uses another table. The reader verifies the target prefix and image bounds.
- LocalPlayerSlot at 8b2d0 comes from the unique toolkit call at 7aeda. Verify the MOV and RET.
  Better XP Bar documents the eight IDs immediately before the unit buckets. The toolkit unit probe
  documents 128 buckets per type and the next link at 158 hex. Check type and bucket membership.
- ItemCode at 36ef50 comes from the unique toolkit call at fa63c and must match its prologue.
  UnitStatEntries at 2f84b0 matches one extended prologue. Its output is bounded to 64 entries
  per requested stat. Each entry carries layer, ID and value. Ground mode is 3. The toolkit
  address registry supplies unit, path, item quality and flag offsets. ItemLevel at 36ccf0 reads
  item data plus 38 hex and may write a default, so the reader only copies the field.
- An absent or ambiguous match disables sampling. No fixed game addresses are used for resolution.
  The overlay callback uses the SDK render pass. All coordinates are estimates, not native anchors.
