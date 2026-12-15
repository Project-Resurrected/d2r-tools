#include "crash_guard.h"
#include "profile.h"

namespace {
constexpr D2RL::PluginInfo info{
    .infoSize = D2RL::PluginInfoSize,
    .abiVersion = D2RL_PLUGIN_ABI_VERSION,
    .id = "loot-filter",
    .name = "Loot Filter",
    .version = "0.1.0",
    .author = "Synpoo",
    .description = "Validates the selected loot filter profile without changing ground items.",
    .flags = D2RL::PluginFlags::Client,
};
}

D2RL_PLUGIN_EXPORT auto D2RLoaderGetPluginInfo() noexcept -> const D2RL::PluginInfo* {
    return &info;
}

D2RL_PLUGIN_EXPORT auto D2RLoaderLoadPlugin(const D2RL::PluginContext* ctx) noexcept -> bool {
    if (!D2RL::HasContext(ctx) || !ctx->pluginConfigPath) return false;
    plog::Init(ctx, info.id);
    crash_guard::Install(info.version, ctx->exeBase);
    try {
        namespace fs = std::filesystem;
        auto config = fs::path(ctx->pluginConfigPath).parent_path();
        auto root = config.parent_path().parent_path();
        auto excel = root / "data/global/excel";
        if (ctx->activeMod && *ctx->activeMod) {
            auto loose = root / (std::string(ctx->activeMod) + ".mpq") / "data/global/excel";
            if (fs::is_directory(loose)) excel = loose;
        }
        auto profile = loot::selected(config, excel);
        plog::Info("Validation only, %zu rules. Ground rendering is inactive.", profile.rules.size());
    } catch (const std::exception& error) {
        plog::Warn("Profile unavailable: %s", error.what());
    }
    return true;
}

D2RL_PLUGIN_EXPORT void D2RLoaderUnloadPlugin() noexcept {
    crash_guard::Remove();
}
