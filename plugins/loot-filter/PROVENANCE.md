# Loot Filter provenance

The plugin is covered by the repository MIT license. The release script includes that license
and THIRD_PARTY_NOTICES.txt. No third-party loot filter implementation or assets are included.

| Component | Source |
| --- | --- |
| profile.h, profile.cpp | New implementation from the public JSON vocabulary, local profile inputs and synthetic examples. JSON decoding uses nlohmann/json. No implementation source from PyreFly or Unhoarder was consulted or translated. |
| profile_tests.cpp | Handwritten inputs and expected decisions. Optional external checks read local profile files and stat records, which stay outside this repository. The stats object syntax is experimental until compared to real legacy inputs. |
| plugin.cpp, CMakeLists.txt | New integration following the project's Better Auras entry point, SDK conventions and toolkit build patterns. |
| crash_guard.h, log.h, log.cpp, plugin.rc | Unmodified Better Auras files from d2r-tools a02082616bee2c9f0b4a2488f292593d40d26977. Crash guard introduced at 9a0c27e6, other files imported at e0596515. Toolkit template notice retained. |
| SDK | D2RLoader PluginSDK submodule 717f727a0ec52912d1558764345f8fa3453a2bd6, MIT. |
| JSON | nlohmann/json v3.12.0, MIT. CMake verifies the single header by SHA-256. |

Format references were the pinned Pyre Loot Filter 1.4.0 rev.0 README (release-2026.12.02.1)
and the seven PD2R JSON inputs at b1fdc58f. The pinned license is proprietary.
Distribution of a companion does not establish source reuse rights.

The DLL load test is an original host fixture using the pinned SDK lifecycle callbacks. Its
JSON, TOML and small table rows are synthetic. No game files or third-party fixtures are bundled.

The table, rendering, audio and runtime code and new fixtures are original. The new selector
vocabulary comes from the seven external profile inputs at PD2R 9a436d1d. The known Flail and
Bone Wand outcomes are from the public test report on PD2R PR 3447. Ground lookup patterns
and field descriptions come from the MIT toolkit shared.inc and address registry at 39a33e97,
the MIT Better XP Bar notes and independent read-only disassembly. No third-party implementation,
art or audio was imported. Audio uses system Media Foundation and pad state uses Windows XInput.
