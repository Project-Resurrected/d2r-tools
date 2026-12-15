#pragma once
#include <D2RLPlugin/api.h>
#include <cstddef>
namespace RuffnecKk::CastTriggers { class NativeMutation; }
namespace RuffnecKk::CastTriggers::ProcPresentation {
struct Options { bool serverAim{true}; bool clientAim{true}; bool missileRewind{true}; };
// Prepare checks every selected native witness and allocates relays before any patch.
bool Prepare(const D2RL::PluginContext*, Options) noexcept;
bool Stage(NativeMutation&) noexcept;
void Enable() noexcept;
void AbortStaging() noexcept;
void Stop() noexcept;
void Describe(char*, std::size_t) noexcept;
}
