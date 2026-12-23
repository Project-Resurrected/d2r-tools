#define NOMINMAX
#include <windows.h>
#include <utility>
#include <mfplay.h>
#include "audio.h"
#include "log.h"

namespace loot {
void Audio::notify(const std::filesystem::path& base,const std::string& sound) {
    if (sound.empty() || sound.size()>100 ||
        sound.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_ ")!=std::string::npos) return;
    std::lock_guard lock(mutex);
    pending=base/(sound+".flac");
    if (!worker.joinable()) worker=std::thread([this]{ run(); });
    ready.notify_one();
}
Audio::~Audio() {
    {
        std::lock_guard lock(mutex);
        quit=true;
    }
    ready.notify_one();
    if (worker.joinable()) worker.join();
}
void Audio::run() {
    if (FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) return;
    IMFPMediaPlayer* player=nullptr;
    bool warned=false;
    for (;;) {
        std::unique_lock lock(mutex);
        ready.wait(lock,[&]{return quit || !pending.empty();});
        if (quit) break;
        auto path=std::exchange(pending,{});
        lock.unlock();
        if (player) {
            player->Shutdown();
            player->Release();
            player=nullptr;
        }
        auto hr=MFPCreateMediaPlayer(path.c_str(),TRUE,MFP_OPTION_FREE_THREADED_CALLBACK,nullptr,nullptr,&player);
        if (FAILED(hr) && !warned) {
            plog::Warn("Sound playback unavailable (0x%08x)",unsigned(hr));
            warned=true;
        }
    }
    if (player) {
        player->Shutdown();
        player->Release();
    }
    CoUninitialize();
}
}
