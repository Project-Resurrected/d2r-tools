#include "ground.h"
#include "log.h"
#define NOMINMAX
#include <windows.h>
#include <cstring>
#include <algorithm>

namespace loot {
namespace {
// The SDK has no client ground-item iterator. Resolve the toolkit's signed
// call sites, never install a hook. See docs/reverse-engineering/loot-filter.md.
template<typename T> T field(uintptr_t p, size_t offset) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(p+offset), sizeof(value));
    return value;
}
uintptr_t relative(uintptr_t p, size_t offset) {
    return p + offset + 4 + field<int32_t>(p,offset);
}
uintptr_t unique(uintptr_t image, std::initializer_list<int> pattern) {
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image + field<int32_t>(image,0x3c));
    auto section = IMAGE_FIRST_SECTION(nt);
    uintptr_t match = 0;
    for (unsigned i=0; i<nt->FileHeader.NumberOfSections; ++i, ++section) {
        if (!(section->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        auto start = reinterpret_cast<const uint8_t*>(image + section->VirtualAddress);
        auto end = start + section->Misc.VirtualSize;
        auto next = start;
        while (size_t(end-next) >= pattern.size()) {
            auto p = static_cast<const uint8_t*>(std::memchr(next,*pattern.begin(),end-next-pattern.size()+1));
            if (!p) break;
            next = p+1;
            if (!std::equal(pattern.begin(),pattern.end(),p,[](int a,uint8_t b){return a<0 || a==b;})) continue;
            if (match) return 0;
            match = reinterpret_cast<uintptr_t>(p);
        }
    }
    return match;
}
struct Entry { uint16_t layer, id; int32_t value; };
struct Facts {
    uintptr_t unit, next;
    uint32_t id, quality, flags, code;
    int x, y, level;
};
bool player(const Ground& g, int& x, int& y) {
    __try {
        auto index = field<uint32_t>(g.slot,0);
        if (index>=8) return false;
        auto id = field<uint32_t>(g.buckets-32,index*4);
        if (id==UINT32_MAX) return false;
        auto u = field<uintptr_t>(g.buckets,(id&127)*8);
        for (int n=0; u && n<256; ++n,u=field<uintptr_t>(u,0x158)) {
            if (field<uint32_t>(u,0)!=0 || field<uint32_t>(u,8)!=id) continue;
            auto path = field<uintptr_t>(u,0x38);
            if (!path) return false;
            x = field<uint16_t>(path,2);
            y = field<uint16_t>(path,6);
            return x && y;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    return false;
}

bool readDrop(const Ground& g, unsigned bucket, Facts& f) {
    __try {
        auto u = f.next ? f.next : field<uintptr_t>(g.buckets+4*0x400,bucket*8);
        f.unit=0;
        if (!u || field<uint32_t>(u,0)!=4) return false;
        f.id=field<uint32_t>(u,8);
        if ((f.id&127)!=bucket) return false;
        f.next=field<uintptr_t>(u,0x158);
        if (f.next==u) return false;
        if (field<int>(u,12)!=3) return true;
        auto data=field<uintptr_t>(u,0x10), path=field<uintptr_t>(u,0x38);
        if (!data || !path) return true;
        f.x=field<int>(path,0x10);
        f.y=field<int>(path,0x14);
        f.quality=field<uint32_t>(data,0);
        f.flags=field<uint32_t>(data,0x18);
        f.level=field<int>(data,0x38);
        if (f.quality>9 || f.x<=0 || f.y<=0 || f.x>65535 || f.y>65535) return true;
        f.code=reinterpret_cast<uint32_t(*)(uintptr_t)>(g.code)(u);
        if (f.code && field<uint32_t>(u,8)==f.id) f.unit=u;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

int readStat(const Ground& g, const Facts& f, int id, Entry* out) {
    __try {
        if (field<uint32_t>(f.unit,8)!=f.id || !field<uintptr_t>(f.unit,0x88)) return 0;
        return reinterpret_cast<int(*)(uintptr_t,int,Entry*,int)>(g.entries)(f.unit,id,out,64);
    } __except(EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
}

bool Ground::bind(uintptr_t image) {
    auto find = unique(image,{0xe8,-1,-1,-1,-1,0x48,0x85,0xc0,0x75,0x0e,0x48,0x8b,0x7c,0x24,0x20});
    auto local = unique(image,{0xe8,-1,-1,-1,-1,0x41,0x39,0x44,0x24,0x0c});
    auto item = unique(image,{0xe8,-1,-1,-1,-1,0x3d,0x71,0x66,0x32,0x20});
    entries = unique(image,{0x48,0x89,0x5c,0x24,8,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,
                            0x57,0x48,0x83,0xec,0x30,0x41,0x8b,0xf9,0x49,0x8b,0xf0,0x8b,0xea});
    if (!find || !local || !item || !entries) {
        plog::Warn("Ground signatures unique: lookup=%d player=%d code=%d stats=%d",!!find,!!local,!!item,!!entries);
        return false;
    }
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image + field<int32_t>(image,0x3c));
    auto inside = [&](uintptr_t p,size_t n){return p>=image && p<=image+nt->OptionalHeader.SizeOfImage-n;};
    find=relative(find,1);
    local=relative(local,1);
    code=relative(item,1);
    if (!inside(find,32) || !inside(local,7) || !inside(code,16) ||
        memcmp(reinterpret_cast<void*>(find),"\x4c\x63\xca\x48\x8d\x05",6) ||
        field<uint16_t>(local,0)!=0x058b || field<uint8_t>(local,6)!=0xc3 ||
        memcmp(reinterpret_cast<void*>(code),"\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x20",10)) return false;
    slot=relative(local,2);
    buckets=relative(find,6);
    return inside(slot,4) && inside(buckets-32,32+5*0x400);
}

bool Ground::scan(const Tables& tables,const std::vector<int>& stats,std::vector<Drop>& result) const {
    int x,y;
    if (!player(*this,x,y)) return false;
    static constexpr const char* qualities[]={"","inferior","normal","superior","magic","set","rare","unique","crafted","tempered"};
    for (unsigned bucket=0; bucket<128; ++bucket) {
        Facts f{};
        for (int count=0;count<256;++count) {
            if (!readDrop(*this,bucket,f)) break;
            if (f.unit && abs(f.x-x)<=45 && abs(f.y-y)<=45) {
                std::string code(reinterpret_cast<char*>(&f.code),4);
                while (!code.empty() && (code.back()==' ' || !code.back())) code.pop_back();
                Item i;
                if (auto row=tables.items.find(code); row!=tables.items.end()) i=row->second;
                i.code=code;
                i.rarity=qualities[f.quality];
                i.identified=(f.flags&0x10)!=0;
                i.ethereal=(f.flags&0x400000)!=0;
                i.itemLevel=f.level;
                for (auto id:stats) {
                    Entry values[64]{};
                    int n=readStat(*this,f,id,values);
                    if (n<0 || n>64) return false;
                    for (int j=0;j<n;++j) {
                        auto e=values[j];
                        if (e.id!=id) return false;
                        i.layers[id][e.layer]=e.value;
                        if (!i.stats.contains(id) || e.value>i.stats[id]) i.stats[id]=e.value;
                    }
                }
                i.quantity=code=="gld" ? uint32_t(i.stats[14]) : uint32_t(i.stats[70]);
                i.sockets=i.stats[194];
                result.push_back({f.id,f.x-x,f.y-y,std::move(i)});
            }
            if (!f.next) break;
        }
    }
    return true;
}
}
