#pragma once
#include <D2RLPlugin/api.h>
#include "history.h"
namespace recap::panel {
bool CompatibleLayout(const D2RL::PluginContext*) noexcept;
bool Install(const D2RL::PluginContext*) noexcept;
void PadConnected(bool connected) noexcept;
void DeathPrompt(bool active) noexcept;
bool AtDeath() noexcept;
void Update(const Report &) noexcept;
void Input(uint32_t command) noexcept;
void Stop() noexcept;
}
