// Exercise the real DLL entry points with a host-owned SDK context and temporary files.
#include <D2RLPlugin/api.h>
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <cstring>
#include <stdexcept>

namespace fs = std::filesystem;
static std::string message;
static D2RL::ConsoleCommandCallback invoke=nullptr;
static bool registerCommand(const D2RL::PluginContext*,const D2RL::ConsoleCommandRegistration* c) noexcept {
    invoke=c->callback;
    return true;
}
static bool write(const D2RL::PluginContext* ctx,const char* data) noexcept {
    std::ofstream out(ctx->pluginConfigPath);
    out<<data;
    return out.good();
}

static void capture(const D2RL::PluginContext*, const char* text) noexcept {
    message = text;
}

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("loot-filter-test-" + std::to_string(GetCurrentProcessId()));
    fs::path config = root / "d2rloader/config";
    fs::path profile = config / "filter/custom.json";
    fs::path selected = config / "pyre-lootfilter.toml";
    fs::path own = config / "loot-filter.toml";

    Fixture() {
        if (!fs::create_directory(root)) throw std::runtime_error("fixture directory exists");
        fs::create_directories(profile.parent_path());
        std::ofstream(selected) << "[pyre-lootfilter]\nselected_filter = \"filter/custom.json\" # selection\n";
    }
    ~Fixture() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

int main(int argc, char** argv) try {
    if (argc != 2) return 1;
    auto dll = LoadLibraryW(fs::absolute(argv[1]).c_str());
    if (!dll) throw std::runtime_error("DLL load failed");
    auto load = reinterpret_cast<D2RL::LoadPluginFn>(GetProcAddress(dll, D2RL_PLUGIN_LOAD_EXPORT));
    auto unload = reinterpret_cast<D2RL::UnloadPluginFn>(GetProcAddress(dll, D2RL_PLUGIN_UNLOAD_EXPORT));
    if (!load || !unload) throw std::runtime_error("missing entry point");
    Fixture f;
    D2RL::PluginApi api{};
    api.apiSize = sizeof(api);
    api.registerConsoleCommand=registerCommand;
    api.writeConfig=write;
    api.logInfo = api.logWarn = api.logError = capture;
    D2RL::PluginContext ctx{};
    ctx.contextSize = sizeof(ctx);
    ctx.abiVersion = D2RL_PLUGIN_ABI_VERSION;
    ctx.exeBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    ctx.pluginConfigPath = f.own.c_str();
    ctx.api = &api;
    ctx.loadScope = D2RL::LoadScope::Global;
    auto verify = [&](const char* expected) {
        message.clear();
        if (!load(&ctx)) throw std::runtime_error("load rejected");
        unload();
        if (message.find(expected) == std::string::npos) throw std::runtime_error("unexpected status " + message);
    };

    std::ofstream(f.profile) << R"({"version":1,"rules":[{"hide":{"conditions":{"stats":{"0":1}}}}]})";
    verify("1 rules");
    std::ofstream(f.profile) << R"({"version":2,"rules":[{"show":{"conditions":{"stats":{"strength":1}}}}]})";
    verify("unknown stat");
    auto sidecar = f.root / "data/global/excel";
    fs::create_directories(sidecar);
    std::ofstream(sidecar / "itemstatcost.txt") << "Stat\t*ID\tEnd\nstrength\t0\t0\n";
    verify("1 rules");
    ctx.activeMod = "Example";
    ctx.loadScope = D2RL::LoadScope::Mod;
    auto archive = f.root / "Example.mpq";
    std::ofstream(archive) << "archive placeholder";
    verify("1 rules");
    fs::remove(archive);
    auto loose = archive / "data/global/excel";
    fs::create_directories(loose);
    std::ofstream(sidecar / "itemstatcost.txt") << "stale";
    std::ofstream(loose / "itemstatcost.txt") << "Stat\tID\tEnd\nstrength\t0\t0\n";
    verify("1 rules");
    std::ofstream(f.profile.parent_path()/"second.json") << R"({"version":3,"rules":[{"show":{}},{"hide":{}}]})";
    if (!load(&ctx) || !invoke) return 2;
    auto run=[&](const char* args){
        D2RL::ConsoleCommandContext c{};
        c.contextSize=sizeof(c);
        c.plugin=&ctx;
        c.args=args;
        c.argsLength=uint32_t(std::strlen(args));
        return invoke(nullptr,&c,nullptr)==D2RL::ConsoleCommandResult::Handled;
    };
    if (!run("use second.json") || run("use ../escape.json") || run("use absent.json") || !run("icons")) return 3;
    unload();
    verify("2 rules");
    std::ofstream(f.own) << "[loot-filter]\nenabled = false\n";
    verify("0 rules");
    std::ifstream file(f.selected);
    std::string line;
    std::getline(file,line);
    std::getline(file,line);
    if (line != "selected_filter = \"filter/custom.json\" # selection") throw std::runtime_error("selection changed");
    FreeLibrary(dll);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
