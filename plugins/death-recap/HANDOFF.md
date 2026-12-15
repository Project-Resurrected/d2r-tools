# Death Recap implementation handoff

Read [player controls and attribution](README.md), [testing](TESTING.md),
[implementation evidence](../../docs/reverse-engineering/death-recap-implementation.md)
and [verified contracts](../../docs/reverse-engineering/death-recap-static.md).
The death screen starts with a chart button beside Continue. Opening is always manual.
Keep the game in control of resurrection. The living panel is available through Ctrl+F8.

## Outstanding coverage

Use active game tables and isolated offline saves. Compare start and end HP and mana
independently against observed gains, losses and unresolved changes. Agreement alone
cannot establish coverage. Check each element, mixed hits, avoid and block, resistance,
shield with insufficient mana, same-frame healing and damage, overkill, nested hits,
persistent effects, max-resource changes and despawned sources. Include remote deaths,
non-hit deaths, respawn, rejoin, feed overflow, signature failures and explicit unload.
Expect one report per local death. Never infer an attacker, skill, mitigation or fatal
hit from timing alone. Joined clients only have replicated snapshots.

Keep the game dump, extracted assets, saves, exports and captures private. Record
the tested commit, loader, companion order and remaining gaps on the pull request.
