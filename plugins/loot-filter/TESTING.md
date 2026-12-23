# Development checks

At 056d373 (Windows x64, D2RLoader 1.4.0 beta), build and CTest passed.
The optional host run loaded all seven external JSON profiles (591 rules). The synthetic
rune and gold workload took 70–114 ms per 100,000 evaluations per profile, excluding game reads
and drawing. It checks a high rune and reports visibility counts. This is not full parity evidence.

With the reference DLL removed, the matching candidate DLL reported 82 Starter rules in a loose
mod. A level 99 Warlock entered Hell with a mercenary present. Both processes exited cleanly.
A separate controller plugin reported a patch byte mismatch. No controller proof is claimed.
Rendering was inactive. The README lists outstanding checks.

The load_profiles host test loads the DLL with a mock SDK context, synthetic profiles and
temporary directories. It covers numeric stats without a table, unresolved named stats,
standalone and packed sidecars, loose precedence and disabled selection. The archive is an empty
stand-in for a file, not a game-readable MPQ. The DLL SHA-256 after adding the tests still matched
the live run (64d2a39f3c3ae49892befe537e23e76aeef834327ef49bae3c88cdafefac26da).
