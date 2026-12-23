#pragma once
#include "profile.h"
namespace loot {
struct Drop {
    uint32_t id;
    int dx, dy;
    Item item;
};
struct Ground {
    uintptr_t buckets{}, slot{}, code{}, entries{};
    bool bind(uintptr_t image);
    bool scan(const Tables&, const std::vector<int>& stats, std::vector<Drop>& result) const;
};
}
