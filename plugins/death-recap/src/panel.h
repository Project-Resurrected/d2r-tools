#pragma once
#include <D2RLPlugin/api.h>
#include "history.h"
namespace recap::panel {
bool Install(const D2RL::PluginContext*) noexcept;
void PadConnected(bool connected) noexcept;
void DeathPrompt(bool active) noexcept;
bool AtDeath() noexcept;
void Show(bool toggle = false) noexcept;
void Close() noexcept;
void Update(const Reports &, size_t selected, size_t &page, bool preview = false) noexcept;
bool Open() noexcept;
void Input(uint32_t command) noexcept;
void Stop() noexcept;
size_t Pages() noexcept;
}
