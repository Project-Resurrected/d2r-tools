#pragma once
#define NOMINMAX
#include <windows.h>
#include <Xinput.h>
#include <array>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace recap {
// A native input-mode change can span a whole button press between UI
// frames. Sample XInput independently while dead and retain edges in order.
// Only the UI thread applies them. Continue stays entirely with the game.
struct PadEdges {
	WORD previous = 0;
	std::array<unsigned, 16> commands{};
	size_t first = 0, count = 0;

	void Sample(WORD buttons) noexcept {
		const WORD pressed = buttons & ~previous;
		previous = buttons;
		if (count == commands.size() || (pressed & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_START))) return;
		for (const auto &[mask, command] : {std::pair{XINPUT_GAMEPAD_LEFT_SHOULDER, 4}, {XINPUT_GAMEPAD_RIGHT_SHOULDER, 5},
		                                   {XINPUT_GAMEPAD_DPAD_LEFT, 12}, {XINPUT_GAMEPAD_DPAD_RIGHT, 13},
		                                   {XINPUT_GAMEPAD_DPAD_UP, 2}, {XINPUT_GAMEPAD_DPAD_DOWN, 3}}) {
			if (!(pressed & mask)) continue;
			commands[(first + count++) % commands.size()] = command;
			break;
		}
	}
	unsigned Take() noexcept {
		if (!count) return 0;
		--count;
		const auto command = commands[first];
		first = (first + 1) % commands.size();
		return command;
	}
};
class Controller {
	std::mutex mutex;
	std::condition_variable wake;
	bool active = false, stop = false, connected = false;
	PadEdges edges;
	std::thread thread;

	WORD ReadButtons() noexcept {
		XINPUT_STATE state{};
		for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) {
			if (XInputGetState(i, &state) != ERROR_SUCCESS) continue;
			connected = true;
			return state.Gamepad.wButtons;
		}
		connected = false;
		return 0;
	}
	void Run() noexcept {
		std::unique_lock lock(mutex);
		while (!stop) {
			wake.wait(lock, [&] { return stop || active; });
			if (stop) break;
			edges.Sample(ReadButtons());
			wake.wait_for(lock, std::chrono::milliseconds(connected ? 12 : 40), [&] { return stop || !active; });
		}
	}
public:
	Controller() : thread(&Controller::Run, this) {}
	~Controller() {
		{
			std::lock_guard lock(mutex);
			stop = true;
		}
		wake.notify_one();
		thread.join();
	}
	void SetActive(bool dead) noexcept {
		std::lock_guard lock(mutex);
		active = dead;
		edges = {};
		connected = false;
		// A shoulder already held at death is not a request to open.
		if (active) edges.previous = ReadButtons();
		wake.notify_one();
	}
	std::pair<bool, unsigned> Poll() noexcept {
		std::lock_guard lock(mutex);
		return {connected, edges.Take()};
	}
};
}
