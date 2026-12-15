#pragma once
#include <filesystem>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace loot {
// Decode and play local audio on a worker. Coalesce simultaneous notifications.
class Audio {
    std::mutex mutex;
    std::condition_variable ready;
    std::filesystem::path pending;
    bool quit=false;
    std::thread worker;
    void run();
public:
    void notify(const std::filesystem::path& base, const std::string& sound);
    ~Audio();
};
}
