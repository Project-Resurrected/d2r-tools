#pragma once
#define NOMINMAX
#include <windows.h>
#include <Xinput.h>
namespace recap {
// The pinned Input service exposes keyboard actions only. Observe controller
// edges while our panel is open; never intercept or consume revive controls.
class Controller {
	WORD previous_ = 0;
	bool connected_ = false;
	ULONGLONG retryAt_ = 0;
public:
	bool Connected() const noexcept { return connected_; }
	uint32_t Poll(bool panelOpen) noexcept {
		if (!connected_ && GetTickCount64() < retryAt_) return 0;
		XINPUT_STATE state {};
		bool connected = false;
		for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) if (XInputGetState(i, &state) == ERROR_SUCCESS) { connected = true; break; }
		connected_ = connected;
		if (!connected) { previous_ = 0; retryAt_ = GetTickCount64() + 500; return 0; }
		const WORD pressed = state.Gamepad.wButtons & ~previous_; previous_ = state.Gamepad.wButtons;
		if (!panelOpen) return 0;
		if (pressed & XINPUT_GAMEPAD_B) return 8;
		if (pressed & XINPUT_GAMEPAD_A) return 11;
		if (pressed & XINPUT_GAMEPAD_LEFT_SHOULDER) return 4;
		if (pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) return 5;
		if (pressed & XINPUT_GAMEPAD_DPAD_LEFT) return 12;
		if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT) return 13;
		if (pressed & XINPUT_GAMEPAD_DPAD_UP) return 2;
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN) return 3;
		return 0;
	}

};
}
