#pragma once
#include <json.hpp>
#include <optional>
#include <filesystem>
#include <unordered_set>
#include <unordered_map>

namespace loot {
using Json = nlohmann::json;
using Stats = std::unordered_map<std::string, int>;
using Names = std::unordered_set<std::string>;
struct Item {
    std::string code, baseName, rarity, tier;
    Names types;
    bool ethereal{}, identified{};
    int64_t sockets{}, quantity{}, itemLevel{}, sellPrice{};
    std::unordered_map<int, int64_t> stats;
    std::unordered_map<int, std::unordered_map<int,int64_t>> layers;
};
struct Tables {
    Stats stats, skills;
    std::unordered_map<std::string,Item> items;
    explicit Tables(const std::filesystem::path& excel);
};
struct Range {
    int64_t low = INT64_MIN, high = INT64_MAX;
    bool contains(int64_t n) const { return low <= n && n <= high; }
};
struct StatTest {
    int id;
    Range bounds;
    std::vector<int> layers;
    bool matches(const Item&) const;
};
struct Rule {
    Names codes, bases, rarities, tiers, types;
    std::optional<bool> ethereal, identified;
    Range sockets, quantity, itemLevel, sellPrice;
    std::vector<StatTest> stats;
    bool show, more;
    Json style;
    bool matches(const Item&) const;
};
struct Decision {
    bool visible = true;
    Json style = Json::object();
    bool draw(bool reveal) const { return visible || reveal; }
    bool beam() const { return visible && style.contains("lightBeam"); }
};
struct Profile {
    std::vector<Rule> rules;
    Decision evaluate(const Item&) const;
};
Profile compile(const Json&, const Stats& = {}, const Stats& skills = {});
Stats readStats(const std::filesystem::path& excel);
Profile loadProfile(const std::filesystem::path&, const Tables&);
Profile selected(const std::filesystem::path& config, const std::filesystem::path& excel);
}
