// left-click-auras: the engine side (server left aura timer, client move-only clicks).
#pragma once

#include <D2RLPlugin/api.h>

#include "lca_logic.h"

#include <cstddef>

// Finds every site and installs the parts `settings` asks for. A part whose signature or hook fails stays off and the
// rest still install. `report` gets one line naming every part's state. False: a change the loader could not undo, or a
// hook without its call-through, may be live; the plugin must fail its load so the loader takes its changes back.
auto InstallAuras(const D2RL::PluginContext* context, const lca::Settings& settings, char* report, size_t reportSize) noexcept -> bool;

// One status line for the console command.
void AurasStatus(char* out, size_t size) noexcept;
