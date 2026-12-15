// Exercise the built DLL in its own process. The first service query follows
// storage startup but precedes any game hooks. Exit without a loader unload,
// or reject registration to exercise the synchronous cleanup path.
#define NOMINMAX
#include <windows.h>
#include <D2RLPlugin/api.h>
#include <string_view>

namespace {
bool processExit = false;
bool queried = false;
bool Register(const D2RL::PluginContext*, const D2RL::ConsoleCommandRegistration*) noexcept { return true; }
D2RL::ServiceQueryResult Query(const D2RL::PluginContext*, D2RL::ServiceId, uint32_t, const void**) noexcept {
	queried = true;
	if (processExit) ExitProcess(0);
	return D2RL::ServiceQueryResult::Unavailable;
}
}

int wmain(int argc, wchar_t** argv) {
	if (argc != 3) return 1;
	processExit = std::wstring_view(argv[2]) == L"exit";
	SetErrorMode(SEM_NOGPFAULTERRORBOX);
	// Never read a player's real report history.
	if (!SetEnvironmentVariableW(L"LOCALAPPDATA", L"exit-test-local")) return 2;
	HMODULE dll = LoadLibraryW(argv[1]);
	if (!dll) return 3;
	auto load = reinterpret_cast<D2RL::LoadPluginFn>(GetProcAddress(dll, "D2RLoaderLoadPlugin"));
	if (!load) return 4;
	D2RL::PluginApi api{};
	api.apiSize = sizeof(api);
	api.registerConsoleCommand = Register;
	api.queryService = Query;
	D2RL::PluginContext ctx{};
	ctx.contextSize = sizeof(ctx);
	ctx.abiVersion = D2RL_PLUGIN_ABI_VERSION;
	ctx.api = &api;
	ctx.exeBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
	if (load(&ctx) || !queried || processExit) return 5;
	return FreeLibrary(dll) ? 0 : 6;
}
