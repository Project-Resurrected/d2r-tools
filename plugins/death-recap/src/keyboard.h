#pragma once
#include <D2RLPlugin/api.h>

namespace recap {
struct KeyboardAction {
	const char* id;
	const char* label;
	uintptr_t command;
	D2RL::Input::Binding primary;
};

// Keep logical IDs stable so the loader preserves player overrides. Plain F8
// belongs to Controller QoL's aim toggle in the companion configuration.
inline constexpr KeyboardAction KeyboardActions[]{
	{"reopen", "Toggle latest death recap", 1, {D2RL::Input::Key::F8, D2RL::Input::Modifier::Control}},
	{"section-up", "Previous recap section", 2, {D2RL::Input::Key::W, D2RL::Input::Modifier::None}},
	{"section-down", "Next recap section", 3, {D2RL::Input::Key::S, D2RL::Input::Modifier::None}},
	{"details-up", "Previous detail page", 4, {D2RL::Input::Key::PageUp, D2RL::Input::Modifier::None}},
	{"details-down", "Next detail page", 5, {D2RL::Input::Key::PageDown, D2RL::Input::Modifier::None}},
	{"expand", "Expand recap section", 11, {D2RL::Input::Key::Enter, D2RL::Input::Modifier::None}},
	{"scroll-up", "Scroll recap up", 12, {D2RL::Input::Key::Home, D2RL::Input::Modifier::None}},
	{"scroll-down", "Scroll recap down", 13, {D2RL::Input::Key::End, D2RL::Input::Modifier::None}},
};
}
