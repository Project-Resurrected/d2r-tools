# Cast Triggers

Cast Triggers lets item skills proc after eligible player spells and on configured combat outcomes. It is maintained in d2r-tools from [RuffnecKk's Cast Triggers 1.1.12](https://github.com/RuffDood/RuffnecKk-D2RLoader-Suite/tree/0c934d695c11/plugins/cast-triggers). The [MIT license](LICENSE) and [third-party notices](THIRD_PARTY_NOTICES.md) accompany the DLL.

## Install and configure

Needs D2RLoader 1.4.x. D2RLoader 1.3.1 and older cannot load this version.

Put the DLL in the mod's d2rloader/plugins folder and put ruffneckk-cast-triggers.toml in its sibling d2rloader/config folder. The DLL and config filenames match the RuffnecKk release so an in-place update can replace it. Use one copy of the DLL per installation.

The mod's item tables define the proc spell, chance and level. The config controls eligible spells and optional stat mappings. On-block needs an actual shield or Weapon Block result and a mod-provided stat. The default config leaves optional stat mappings off. PD2 Resurrected maps block to stat 379 and uses its existing doactive item event. Restart after changing the TOML.

Use cast-triggers in the loader console to see activation and proc counters. The plugin checks the dispatcher, the Core provider and guarded native sites before applying its changes. If a guard fails, the console and log identify the inactive plugin. The optional critical-strike trigger also requires a qualified native stat provider. The three custom combat outcome mappings require an unowned dispatcher.

See the [compatibility record and runtime checks](https://github.com/Project-Resurrected/d2r-tools/blob/main/docs/reverse-engineering/cast-triggers.md) for the 1.4 migration.
