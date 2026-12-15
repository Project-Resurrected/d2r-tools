#include "profile.h"
#include <chrono>
#include <iostream>
#include <fstream>
using namespace loot;
namespace fs = std::filesystem;

void check(bool ok) {
    if (!ok) throw std::runtime_error("unexpected evaluation");
}

int main(int argc, char** argv) try {
    Item item{};
    item.code = "r01";
    item.stats[0] = 5;
    for (int v : {1, 2, 3}) {
        for (auto stat : {"strength", "0"}) {
            Json doc = Json::parse(R"({"version":1,"rules":[{"hide":{"conditions":{"stats":{}}}},{"show":{}}]})");
            doc["version"] = v;
            doc["rules"][0]["hide"]["conditions"]["stats"][stat] = {{"gte",5},{"lt",6}};
            auto p = compile(doc, {{"strength",0}});
            auto hidden = p.evaluate(item);
            check(!hidden.draw(false) && hidden.draw(true) && !hidden.beam());
            item.stats[0] = 6;
            check(p.evaluate(item).visible);
            item.stats[0] = 5;
        }
    }
    auto profile = compile(Json::parse(R"json({"version":3,"rules":[
        {"show":{"conditions":{"code":["r01","r02"]},"continue":true,"name":"Rune",
            "tooltip":{"borderColor":"red"},"lightBeam":{"color":"RGBA(255,0,0,1)","width":6,"height":80}}},
        {"show":{"conditions":{"code":"r01"},"tooltip":{"textColor":"blue"},"dropSound":"Filter01"}},
        {"hide":{"conditions":{"quantity":{"lt":4294967295}}}}
    ]})json"));
    auto hit = profile.evaluate(item);
    check(hit.beam() && hit.style["name"] == "Rune" && hit.style["tooltip"].size() == 2 &&
          hit.style["dropSound"] == "Filter01");
    item.code = "r02";
    check(!profile.evaluate(item).beam());
    item.quantity = 4294967295LL;
    check(profile.evaluate(item).visible);
    item.code = "r03";
    check(!profile.evaluate(item).beam());
    for (auto bad : {R"({"version":4,"rules":[]})", R"({"version":3,"rules":[{"hide":{"conditions":{"typo":1}}}]})",
                     R"({"version":2,"rules":[{"hide":{"conditions":{"stats":{"missing":1}}}}]})"}) {
        try { compile(Json::parse(bad)); } catch (const std::exception&) { continue; }
        check(false);
    }
    if (argc == 3) {
        auto stats = readStats(argv[2]);
        check(stats.at("strength") == 0);
        auto active = selected(argv[1], argv[2]);
        check(!active.rules.empty());
        for (auto& f : fs::directory_iterator(fs::path(argv[1]) / "filter")) {
            if (f.path().extension() != ".json") continue;
            std::ifstream file(f.path());
            auto doc = Json::parse(file);
            auto p = compile(doc, stats);
            check(p.rules.size() == doc.at("rules").size());
            item.code = "r33";
            auto first = p.evaluate(item);
            check(first.visible && first.style["dropSound"] == "Filter06" &&
                  first.style["minimapIcon"]["shape"] == "star");
            auto start = std::chrono::steady_clock::now();
            unsigned visible = 0;
            for (int n = 0; n < 100000; ++n) {
                item.code = n % 2 ? "gld" : "r33";
                item.quantity = n % 10000;
                visible += p.evaluate(item).visible;
            }
            auto elapsed = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start);
            std::cout << f.path().filename() << " rules=" << p.rules.size() << " shown=" << visible
                      << " ms/100k=" << elapsed.count() << '\n';
        }
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
