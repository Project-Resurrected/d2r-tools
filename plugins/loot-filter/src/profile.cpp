#include "profile.h"
#include <fstream>
#include <sstream>
#include <charconv>
#include <regex>

namespace loot {
namespace fs = std::filesystem;
namespace {
void require(bool ok, const std::string& error) {
    if (!ok) throw std::runtime_error(error);
}

Names names(const Json& c, const char* field) {
    Names result;
    if (c.contains(field)) {
        for (const auto& v : c.at(field)) {
            require(v.is_string() && !v.get_ref<const std::string&>().empty(), field);
            result.insert(v.get<std::string>());
        }
        require(!result.empty() && !c.at(field).is_object(), field);
    }
    return result;
}

int64_t integer(const Json& v) {
    require(v.is_number_integer() && (!v.is_number_unsigned() || v.get<uint64_t>() <= INT64_MAX),
            "expected signed integer");
    return v.get<int64_t>();
}

Range range(const Json& v) {
    if (v.is_number_integer()) return {integer(v), integer(v)};
    require(v.is_object() && !v.empty(), "invalid range");
    Range r;
    for (auto& [op, value] : v.items()) {
        const auto n = integer(value);
        if (op == "gte" || op == "eq") r.low = std::max(n, r.low);
        else if (op == "gt" && n < INT64_MAX) r.low = std::max(n + 1, r.low);
        else if (op == "lt" && n > INT64_MIN) r.high = std::min(n - 1, r.high);
        else if (op != "lte") throw std::runtime_error("invalid comparison " + op);
        if (op == "lte" || op == "eq") r.high = std::min(n, r.high);
    }
    require(r.low <= r.high, "empty range");
    return r;
}

int statId(const std::string& key, const Stats& stats) {
    int id;
    auto end = key.data() + key.size();
    auto [ptr, error] = std::from_chars(key.data(), end, id);
    if (error == std::errc{} && ptr == end && id >= 0 && id <= UINT16_MAX) return id;
    require(stats.contains(key), "unknown stat " + key);
    return stats.at(key);
}
}

Stats readStats(const fs::path& excel) {
    std::ifstream file(excel / "itemstatcost.txt");
    std::string line, name, id;
    Stats result;
    if (!std::getline(file, line)) return result;
    require(line.starts_with("Stat\t*ID\t") || line.starts_with("Stat\tID\t"), "unexpected stat table");
    while (std::getline(file, line)) {
        std::istringstream row(line);
        if (std::getline(row, name, '\t') && std::getline(row, id, '\t') && !name.empty() && !id.empty())
            result.emplace(name, statId(id, {}));
    }
    return result;
}

bool StatTest::matches(const Item& item) const {
    if (id == -1) {
        int64_t minimum = INT64_MAX;
        for (int resist : {39,41,43,45}) {
            auto it = item.stats.find(resist);
            minimum = std::min<int64_t>(minimum, it == item.stats.end() ? 0 : it->second);
        }
        return bounds.contains(minimum);
    }
    if (layers.empty()) return item.stats.contains(id) && bounds.contains(item.stats.at(id));
    auto it = item.layers.find(id);
    if (it == item.layers.end()) return false;
    for (auto key : layers)
        if (it->second.contains(key) && bounds.contains(it->second.at(key))) return true;
    return false;
}

static int resolve(const Json& value, const Stats& names) {
    if (value.is_string()) return statId(value.get<std::string>(), names);
    return statId(std::to_string(integer(value)), names);
}

Profile compile(const Json& doc, const Stats& stats, const Stats& skills) {
    const auto version = integer(doc.at("version"));
    require(version >= 1 && version <= 3 && doc.at("rules").is_array(), "unsupported profile");
    Profile p;
    for (const auto& entry : doc.at("rules")) {
        require(entry.is_object() && entry.size() == 1 && (entry.contains("show") || entry.contains("hide")),
                "expected show or hide");
        Rule r{};
        r.show = entry.contains("show");
        auto& action = entry.begin().value();
        require(action.is_object(), "invalid action");
        r.more = action.value("continue", false);
        require(!r.more || version == 3, "continue requires v3");
        auto c = action.value("conditions", Json::object());
        require(c.is_object(), "invalid conditions");
        r.codes = names(c,"code");
        r.bases = names(c,"baseName");
        r.types = names(c,"itemType");
        r.rarities = names(c,"rarity");
        r.tiers = names(c,"tier");
        for (auto& [key, v] : c.items()) {
            if (key == "sockets") r.sockets = range(v);
            else if (key == "quantity") r.quantity = range(v);
            else if (key == "itemLevel") r.itemLevel = range(v);
            else if (key == "sellPrice") r.sellPrice = range(v);
            else if (key == "identified") r.identified = v.get<bool>();
            else if (key == "ethereal") r.ethereal = v.get<bool>();
            else if (key == "stats") {
                require((v.is_object() || v.is_array()) && !v.empty(), "invalid stats");
                if (v.is_object()) {
                    for (auto& [stat,test] : v.items()) r.stats.push_back({statId(stat,stats), range(test), {}});
                    continue;
                }
                for (auto test : v) {
                    require(test.is_object() && (test.contains("id") != test.contains("stat")), "expected id or stat");
                    auto field = test.contains("id") ? "id" : "stat";
                    auto id = test.at(field) == "allResist" ? -1 : resolve(test.at(field), stats);
                    test.erase(field);
                    StatTest predicate{id, {}, {}};
                    for (auto selector : {"skill","tab"}) {
                        if (!test.contains(selector)) continue;
                        const bool skill = std::string_view(selector) == "skill";
                        require((skill && id == 107) || (!skill && id == 188), "incompatible selector");
                        for (auto& layer : test.at(selector))
                            predicate.layers.push_back(skill ? resolve(layer, skills) : resolve(layer, {}));
                        require(!predicate.layers.empty(), "empty selector");
                        test.erase(selector);
                    }
                    predicate.bounds = range(test);
                    r.stats.push_back(std::move(predicate));
                }
            } else require(key=="code" || key=="baseName" || key=="itemType" || key=="rarity" ||
                           key=="tier", "unknown condition " + key);
        }
        r.style = Json::object();
        for (auto key : {"name","tooltip","dropSound","minimapIcon","lightBeam"})
            if (action.contains(key)) r.style[key] = action.at(key);
        if (r.style.contains("lightBeam")) {
            auto& beam = r.style.at("lightBeam");
            require(beam.is_object() && beam.at("color").is_string(), "invalid beam color");
            for (auto key : {"width","height"}) {
                auto n = integer(beam.at(key));
                require(n > 0 && n <= 1024, "invalid beam size");
            }
        }
        p.rules.push_back(std::move(r));
    }
    return p;
}

bool Rule::matches(const Item& i) const {
    if ((!codes.empty() && !codes.contains(i.code)) || (!bases.empty() && !bases.contains(i.baseName)) ||
        (!rarities.empty() && !rarities.contains(i.rarity)) || (!tiers.empty() && !tiers.contains(i.tier)) ||
        (identified && *identified != i.identified) || (ethereal && *ethereal != i.ethereal) ||
        !sockets.contains(i.sockets) || !quantity.contains(i.quantity) ||
        !itemLevel.contains(i.itemLevel) || !sellPrice.contains(i.sellPrice)) return false;
    if (!types.empty() && std::none_of(i.types.begin(), i.types.end(),
        [&](auto& t){ return types.contains(t); })) return false;
    for (const auto& test : stats) if (!test.matches(i)) return false;
    return true;
}

Decision Profile::evaluate(const Item& item) const {
    Decision result;
    for (auto& r : rules) {
        if (!r.matches(item)) continue;
        result.visible = r.show;
        result.style.merge_patch(r.style);
        if (!r.more) break;
    }
    return result;
}

Profile selected(const fs::path& config, const fs::path& excel) {
    auto path = config / "loot-filter.toml";
    if (!fs::exists(path)) path = config / "pyre-lootfilter.toml";
    std::ifstream file(path);
    const std::regex selection(R"re(^\s*selected_filter\s*=\s*"filter/([^/\\:"]+\.json)"\s*(#.*)?$)re");
    std::string line, profile;
    while (std::getline(file, line)) {
        std::smatch m;
        if (std::regex_match(line, m, selection)) profile = m[1];
        if (std::regex_match(line, std::regex(R"(^\s*enabled\s*=\s*false\s*(#.*)?$)"))) return {};
    }
    if (profile.empty()) return {};
    return loadProfile(config / "filter" / fs::u8path(profile), Tables(excel));
}

Profile loadProfile(const fs::path& path, const Tables& tables) {
    std::ifstream input(path);
    require(input.good(), "profile unavailable");
    return compile(Json::parse(input), tables.stats, tables.skills);
}
}
