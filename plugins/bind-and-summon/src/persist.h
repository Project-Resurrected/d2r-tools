// bind-and-summon: keeps summons and bound demons across games, and lets skeletons rise without a corpse.
#pragma once

#include <D2RLPlugin/api.h>

#include <cstddef>

// Finds the engine code, reads the settings and installs the hooks. One line per part goes to `report`.
auto InstallPersist(const D2RL::PluginContext* context, char* report, size_t size) noexcept -> bool;
void UninstallPersist() noexcept;
void PersistStatus(char* out, size_t size) noexcept;
