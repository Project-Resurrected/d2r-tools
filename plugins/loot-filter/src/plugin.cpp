#include "crash_guard.h"
#include "audio.h"
#include <Xinput.h>
#include "view.h"
#include <fstream>
#include <regex>
#include <chrono>
#include <sstream>

namespace {
using namespace loot;
namespace fs=std::filesystem;
namespace O=D2RL::Overlay;
namespace I=D2RL::Input;
using Clock=std::chrono::steady_clock;
constexpr D2RL::PluginInfo info{
    .infoSize=D2RL::PluginInfoSize, .abiVersion=D2RL_PLUGIN_ABI_VERSION,
    .id="loot-filter", .name="Loot Filter", .version="0.1.0", .author="Synpoo",
    .description="Shows filtered nearby drops, icons and optional beams in a client overlay.",
    .flags=D2RL::PluginFlags::Client,
};

struct Settings {
    std::string name;
    bool enabled=true, icons=true, sounds=true, beams=true, reload=true;
};
struct Runtime {
    fs::path config,excel,sounds;
    Tables tables;
    Settings settings;
    Profile profile;
    Ground ground;
    Audio audio;
    const D2RL::ThreadService* threads{};
    const D2RL::OverlayService* overlay{};
    const D2RL::InputService* input{};
    O::CallbackHandle frame{};
    I::ActionHandle action{};
    std::atomic<bool> held{};
    std::mutex mutex;
    std::unordered_set<uint32_t> previous;
    std::vector<Label> labels;
    std::vector<int> ids;
    Counts counts;
    bool showing=false;
    uint64_t micros=0, scans=0;
    Clock::time_point queued{}, updated{}, checked{};
    fs::file_time_type stamp{};
    explicit Runtime(fs::path configPath,fs::path data):config(configPath),excel(data/"global/excel"),
        sounds(data/"hd/global/sfx/item"),tables(excel) {}

    fs::path path(const Settings& s) const {
        if (s.name.empty()) return {};
        auto name=fs::u8path(s.name);
        if (name.filename()!=name || name.extension()!=".json" ||
            s.name.find_first_of("\\/:\"\r\n")!=std::string::npos) throw std::runtime_error("invalid profile filename");
        return config/"filter"/name;
    }

    void apply(Settings s, const D2RL::PluginContext* save=nullptr) {
        auto file=path(s);
        Profile next;
        fs::file_time_type modified{};
        if (s.enabled && !file.empty()) {
            next=loadProfile(file,tables);
            modified=fs::last_write_time(file);
        }
        std::unordered_set<int> needed{14,70,194};
        for (const auto& r:next.rules) for (const auto& test:r.stats) {
            if (test.id==-1) needed.insert({39,41,43,45});
            else needed.insert(test.id);
        }
        std::vector<int> nextIds(needed.begin(),needed.end());
        if (save) {
            // Only our own file is written. Refuse to overwrite a hand-maintained configuration.
            auto own=config/"loot-filter.toml";
            if (fs::exists(own)) {
                std::ifstream input(own);
                std::string line;
                if (!std::getline(input,line) || line!="# Managed by /loot-filter")
                    throw std::runtime_error("edit your custom loot-filter.toml directly");
            }
            std::ostringstream out;
            out<<"# Managed by /loot-filter\n[loot-filter]\n"<<std::boolalpha
               <<"enabled = "<<s.enabled<<"\nselected_filter = \"filter/"<<s.name<<"\"\n"
               <<"minimap_icons = "<<s.icons<<"\ndrop_sounds = "<<s.sounds
               <<"\nlight_beams = "<<s.beams<<"\nauto_reload = "<<s.reload<<"\n";
            if (!save->WriteConfig(out.str().c_str())) throw std::runtime_error("settings write failed");
        }
        settings=std::move(s);
        profile=std::move(next);
        ids=std::move(nextIds);
        stamp=modified;
        labels.clear();
    }
    void read() {
        Settings s;
        auto file=config/"loot-filter.toml";
        if (!fs::exists(file)) file=config/"pyre-lootfilter.toml";
        std::ifstream input(file);
        std::string line;
        std::smatch m;
        const std::regex pair(R"re(^\s*(\w+)\s*=\s*(true|false|"[^"]*")\s*(#.*)?$)re");
        while (std::getline(input,line)) {
            if (!std::regex_match(line,m,pair)) continue;
            auto value=m[2].str();
            if (m[1]=="selected_filter" && value.starts_with("\"filter/")) s.name=value.substr(8,value.size()-9);
            if (m[1]=="enabled") s.enabled=value=="true";
            if (m[1]=="minimap_icons") s.icons=value=="true";
            if (m[1]=="drop_sounds") s.sounds=value=="true";
            if (m[1]=="light_beams") s.beams=value=="true";
            if (m[1]=="auto_reload") s.reload=value=="true";
        }
        apply(s);
    }
};
std::unique_ptr<Runtime> state;

void __cdecl sample(const D2RL::PluginContext*,void*) noexcept {
    if (!state) return;
    auto& r=*state;
    std::lock_guard lock(r.mutex);
    r.queued={};
    try {
        auto start=Clock::now();
        if (r.profile.rules.empty()) return;
        std::vector<Drop> drops;
        if (!r.ground.scan(r.tables,r.ids,drops)) {
            r.labels.clear();
            r.previous.clear();
            return;
        }
        std::vector<Label> labels;
        std::unordered_set<uint32_t> present;
        for (auto& d:drops) {
            auto label=describe(d,r.profile.evaluate(d.item));
            if (r.settings.sounds && !r.previous.contains(d.id) && !label.sound.empty())
                r.audio.notify(r.sounds,label.sound);
            present.insert(d.id);
            labels.push_back(std::move(label));
        }
        r.previous.swap(present);
        r.labels.swap(labels);
        r.updated=Clock::now();
        r.micros=std::chrono::duration_cast<std::chrono::microseconds>(r.updated-start).count();
        ++r.scans;
    } catch (...) { r.labels.clear(); }
}

void __cdecl render(const D2RL::PluginContext* ctx,const O::Frame* frame,void*) noexcept {
    if (!state || !frame) return;
    auto& r=*state;
    std::unique_lock lock(r.mutex,std::try_to_lock);
    if (!lock) return;
    auto now=Clock::now();
    if (r.settings.reload && r.settings.enabled && !r.settings.name.empty() &&
        now-r.checked>std::chrono::seconds(2)) {
        r.checked=now;
        try {
            auto stamp=fs::last_write_time(r.path(r.settings));
            if (stamp!=r.stamp) { r.stamp=stamp; r.apply(r.settings); }
        } catch (...) { /* keep the last successfully parsed profile */ }
    }
    // Mirror the existing ground-label modifier. Never claim an input or inject a pickup.
    XINPUT_STATE pad{};
    r.showing=r.held || (GetAsyncKeyState(VK_CONTROL)&0x8000) ||
        (XInputGetState(0,&pad)==ERROR_SUCCESS && (pad.Gamepad.wButtons&XINPUT_GAMEPAD_LEFT_SHOULDER));
    if (now-r.updated<std::chrono::milliseconds(400))
        r.counts=draw(ctx,r.overlay,*frame,r.labels,r.showing,r.settings.icons,r.settings.beams);
    else { r.counts={}; r.previous.clear(); }
    if (!r.profile.rules.empty() && now-r.updated>std::chrono::milliseconds(60) &&
        (r.queued==Clock::time_point{} || now-r.queued>std::chrono::seconds(1))) {
        r.queued=now;
        r.threads->runOnGameThread(ctx,sample,nullptr);
    }
}

I::ActionResult __cdecl reveal(const D2RL::PluginContext*,const I::ActionEvent* e,void*) noexcept {
    if (state && e) state->held=e->kind==I::ActionEventKind::Pressed;
    return I::ActionResult::Ignored;
}

D2RL::ConsoleCommandResult __cdecl command(D2R::Game::Client*,const D2RL::ConsoleCommandContext* c,void*) noexcept {
    if (!state || !c || !c->plugin) return D2RL::ConsoleCommandResult::Failed;
    auto& r=*state;
    std::lock_guard lock(r.mutex);
    try {
        std::string arg(c->args?c->args:"",c->args?c->argsLength:0);
        auto s=r.settings;
        if (arg=="reload") r.read();
        else if (arg=="list") {
            for (auto& f:fs::directory_iterator(r.config/"filter"))
                if (f.path().extension()==".json") c->plugin->WriteConsoleMessage(f.path().filename().string().c_str());
        } else if (!arg.empty() && arg!="status") {
            if (arg.starts_with("use ")) {s.name=arg.substr(4); s.enabled=true;}
            else if (arg=="on" || arg=="off") s.enabled=arg=="on";
            else if (arg=="icons") s.icons=!s.icons;
            else if (arg=="sound") s.sounds=!s.sounds;
            else if (arg=="beams") s.beams=!s.beams;
            else throw std::runtime_error("list | use <file.json> | on | off | reload | icons | sound | beams | status");
            r.apply(s,c->plugin);
        }
        char report[512];
        std::snprintf(report,sizeof(report),"%s: %zu rules, %zu nearby, %u labels, %u beams, %u icons, %u rejected, %llu scans, %llu us, reveal=%d",
            r.settings.name.c_str(),r.profile.rules.size(),r.labels.size(),r.counts.labels,r.counts.beams,r.counts.icons,
            r.counts.rejected,r.scans,r.micros,int(r.showing));
        c->plugin->WriteConsoleMessage(report);
        plog::Info("%s",report);
        return D2RL::ConsoleCommandResult::Handled;
    } catch (const std::exception& e) {
        c->plugin->WriteConsoleMessage(e.what());
        return D2RL::ConsoleCommandResult::Failed;
    }
}

void start(const D2RL::PluginContext* ctx,Runtime& r) {
    if (ctx->QueryService(&r.overlay)!=D2RL::ServiceQueryResult::Success ||
        !D2RL::HasOverlayServiceField(r.overlay,D2RL::OverlayServiceRequiredSize) ||
        ctx->QueryService(&r.threads)!=D2RL::ServiceQueryResult::Success ||
        !D2RL::HasThreadServiceField(r.threads,D2RL::ThreadServiceRequiredSize)) return;
    if (!r.ground.bind(ctx->exeBase)) {plog::Warn("Ground reader unavailable");return;}
    O::CallbackRegistration reg{sizeof(reg),0,O::Phase::AfterGameUi,0,render};
    if (r.overlay->registerFrameCallback(ctx,&reg,&r.frame)!=O::Result::Success) return;
    if (ctx->QueryService(&r.input)==D2RL::ServiceQueryResult::Success &&
        D2RL::HasInputServiceField(r.input,D2RL::InputServiceRequiredSize)) {
        I::ActionRegistration act{sizeof(act),0,"reveal","Reveal filtered drops","Loot Filter",{},{},reveal};
        if (r.input->registerAction(ctx,&act,&r.action)!=I::Result::Success) r.action=0;
    }
}
const D2RL::PluginContext* context{};
}

D2RL_PLUGIN_EXPORT auto D2RLoaderGetPluginInfo() noexcept -> const D2RL::PluginInfo* { return &info; }
D2RL_PLUGIN_EXPORT auto D2RLoaderLoadPlugin(const D2RL::PluginContext* ctx) noexcept -> bool {
    if (!D2RL::HasContext(ctx) || !ctx->pluginConfigPath) return false;
    context=ctx;
    plog::Init(ctx,info.id);
    crash_guard::Install(info.version,ctx->exeBase);
    try {
        auto config=fs::path(ctx->pluginConfigPath).parent_path();
        auto root=config.parent_path().parent_path();
        if (GetModuleHandleW(L"pyre-lootfilter.dll") ||
            fs::exists(config.parent_path()/"plugins/pyre-lootfilter.dll") ||
            (ctx->modDirectory && fs::exists(fs::path(ctx->modDirectory)/"d2rloader/plugins/pyre-lootfilter.dll"))) {
            plog::Warn("Another loot filter is installed. No callbacks registered.");
            crash_guard::Remove();
            return false;
        }
        auto data=root/"data";
        if (ctx->activeMod && *ctx->activeMod) {
            auto loose=root/(std::string(ctx->activeMod)+".mpq")/"data";
            if (fs::is_directory(loose/"global/excel")) data=loose;
        }
        state=std::make_unique<Runtime>(config,data);
        if (!ctx->RegisterConsoleCommand(info.id,command,"Nearby loot and filter settings."))
            plog::Warn("Profile command unavailable");
        try { state->read(); }
        catch (const std::exception& error) {
            start(ctx,*state);
            plog::Warn("Profile unavailable: %s",error.what());
            return true;
        }
        start(ctx,*state);
        plog::Info("image=%08x, overlay=%d, reveal=%d, %zu bases, %zu rules",crash_guard::g_stamp,
                   !!state->frame,!!state->action,state->tables.items.size(),state->profile.rules.size());
    } catch (const std::exception& error) { plog::Warn("Profile unavailable: %s",error.what()); }
    return true;
}
D2RL_PLUGIN_EXPORT void D2RLoaderUnloadPlugin() noexcept {
    if (state && state->frame) state->overlay->unregisterFrameCallback(context,state->frame);
    if (state && state->action) state->input->unregisterAction(context,state->action);
    state.reset();
    context=nullptr;
    crash_guard::Remove();
}
