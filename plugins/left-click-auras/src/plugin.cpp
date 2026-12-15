// left-click-auras: D2RLoader plugin entry point. Mod-scoped: loads only for the mod that lists it.
//
// Console command "left-click-auras" prints the live state.
#include <D2RLPlugin/api.h>

#include "auras.h"
#include "crash_guard.h"
#include "log.h"

#include <cstdio>

namespace {

constexpr const char* PluginName = "left-click-auras";
constexpr const char* PluginVersion = "0.1.1";  // PluginInfo::version too; CHANGELOG.md

const D2RL::PluginContext* g_context = nullptr;

constexpr D2RL::PluginInfo Info {
	.infoSize    = D2RL::PluginInfoSize,
	.abiVersion  = D2RL_PLUGIN_ABI_VERSION,
	.id          = "left-click-auras",
	.name        = "Left Click Auras",
	.version     = PluginVersion,
	.author      = "Synpoo",
	.description = "Runs an aura put on the left skill, beside the right skill's aura.",
	.flags       = D2RL::PluginFlags::Shared | D2RL::PluginFlags::NativeHooks | D2RL::PluginFlags::ModScopedOnly,
};

auto StatusCommand(D2R::Game::Client* client, const D2RL::ConsoleCommandContext* command, void* userData) noexcept
	-> D2RL::ConsoleCommandResult {
	(void)client;
	(void)userData;
	if (command == nullptr || command->plugin == nullptr) {
		return D2RL::ConsoleCommandResult::Failed;
	}
	char image[200];
	crash_guard::Describe(image, sizeof(image), g_context != nullptr ? D2RL::GetBuildVersion(g_context) : nullptr);
	char state[600];
	AurasStatus(state, sizeof(state));
	char line[900];
	std::snprintf(line, sizeof(line), "%s %s | %s | %s", PluginName, PluginVersion, image, state);
	command->plugin->WriteConsoleMessage(line);
	plog::Info("%s", line);
	return D2RL::ConsoleCommandResult::Handled;
}

}  // namespace

D2RL_PLUGIN_EXPORT auto D2RLoaderGetPluginInfo() noexcept -> const D2RL::PluginInfo* {
	return &Info;
}

D2RL_PLUGIN_EXPORT auto D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept -> bool {
	if (context == nullptr) {
		return false;
	}
	g_context = context;
	plog::Init(context, PluginName);
	crash_guard::Install(PluginVersion, context->exeBase);
	char image[200];
	crash_guard::Describe(image, sizeof(image), D2RL::GetBuildVersion(context));
	plog::Info("%s loaded (mod %s, %s)", PluginVersion, context->activeMod != nullptr ? context->activeMod : "none", image);
	static char toml[4096];
	lca::Settings settings;
	if (context->ReadConfig(toml, sizeof(toml) - 1)) {
		settings = lca::ParseSettings(toml);
	} else {
		plog::Warn("config not readable; using defaults");
	}
	char report[400];
	if (settings.enabled) {
		if (!InstallAuras(context, settings, report, sizeof(report))) {
			plog::Error("%s; a change could not be undone, so the plugin does not load (the loader takes its changes back)", report);
			crash_guard::Remove();
			return false;
		}
	} else {
		std::snprintf(report, sizeof(report), "off: enabled = false");
	}
	plog::Info("%s", report);
	// Stay loaded even when every part is off, so the status command can say why.
	return context->RegisterConsoleCommand(PluginName, StatusCommand, "Status of Left Click Auras.");
}

D2RL_PLUGIN_EXPORT void D2RLoaderUnloadPlugin() noexcept {
	crash_guard::Remove();
	g_context = nullptr;
}
