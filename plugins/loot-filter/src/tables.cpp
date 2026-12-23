#include "profile.h"
#include <charconv>
#include <fstream>
#include <sstream>

namespace loot {
namespace {
using Row = std::unordered_map<std::string,std::string>;
template<class Fn>
void rows(const std::filesystem::path& path, Fn fn) {
    std::ifstream input(path);
    std::string line, field;
    if (!std::getline(input,line)) return;
    std::istringstream header(line);
    std::vector<std::string> keys;
    while (std::getline(header,field,'\t')) keys.push_back(field);
    while (std::getline(input,line)) {
        std::istringstream fields(line);
        Row row;
        for (auto& key : keys) {
            if (!std::getline(fields,field,'\t')) break;
            if (!field.empty()) row.emplace(key,field);
        }
        fn(row);
    }
}
}

Tables::Tables(const std::filesystem::path& excel) : stats(readStats(excel)) {
    rows(excel / "skills.txt", [&](Row& row) {
        auto& number = row.contains("*Id") ? row["*Id"] : row["Id"];
        int id = 0;
        auto end = number.data()+number.size();
        auto parsed = std::from_chars(number.data(),end,id);
        if (parsed.ec == std::errc{} && parsed.ptr == end && !row["skill"].empty())
            skills.emplace(row["skill"],id);
    });
    std::unordered_map<std::string,Names> parents;
    rows(excel / "itemtypes.txt", [&](Row& row) {
        if (row["Code"].empty()) return;
        for (auto k : {"Equiv1","Equiv2","ItemType"})
            if (!row[k].empty()) parents[row["Code"]].insert(row[k]);
    });
    for (auto file : {"weapons.txt","armor.txt","misc.txt"}) {
        rows(excel / file, [&](Row& row) {
            const auto code = row["code"];
            if (code.empty()) return;
            auto& i = items[code];
            i.code = code;
            i.baseName = row["name"];
            if (code == row["normcode"]) i.tier = "normal";
            else if (code == row["ubercode"]) i.tier = "exceptional";
            else if (code == row["ultracode"]) i.tier = "elite";
            std::vector<std::string> pending{row["type"],row["type2"]};
            if (!row["quest"].empty() && row["quest"] != "0") pending.push_back("quest");
            while (!pending.empty()) {
                auto type = pending.back();
                pending.pop_back();
                if (type.empty() || !i.types.insert(type).second) continue;
                if (auto p = parents.find(type); p != parents.end())
                    pending.insert(pending.end(),p->second.begin(),p->second.end());
            }
        });
    }
}
}
