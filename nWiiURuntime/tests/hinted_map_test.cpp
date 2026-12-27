// nxrdiet HintedMap against a plain std::map: random finds, inserts, erases (all forms) with the hints on.
#include "runtime/hinted_map.h"
#include "runtime/render_diet.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <utility>

static void require(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); std::exit(1); }
}

int main() {
    using namespace nwii::runtime;
    {
        using namespace renderdiet;
        require(parse(nullptr) == 0 && parse("") == 0 && parse("0") == 0 && parse("off") == 0, "off");
        require(parse("all") == kAll && parse("1") == kAll, "all");
        require(parse("hash") == kHash && parse("maps,use") == (kMaps | kUse) && parse("flags,x,hash") == (kFlags | kHash) &&
                    parse("mapsx") == 0, "list");
    }
    using Key = std::pair<std::array<uint32_t, 8>, uint32_t>;
    HintedMap<std::map<Key, int>, 16> hinted;  // 16 slots: constant collisions
    hinted.set_hints(true);
    std::map<Key, int> model;
    std::mt19937 rng(7);
    const auto key = [&] {
        Key k{};
        k.first[0] = rng() % 40;
        k.second = rng() % 3;
        return k;
    };
    for (int i = 0; i < 400000; ++i) {
        const Key k = key();
        switch (rng() % 16) {
        case 0: hinted[k] = i; model[k] = i; break;
        case 1: require(hinted.try_emplace(k, i).second == model.try_emplace(k, i).second, "try_emplace"); break;
        case 2: require(hinted.erase(k) == model.erase(k), "erase key"); break;
        case 3:
            if (auto it = hinted.find(k); it != hinted.end()) { hinted.erase(it); model.erase(k); }
            break;
        case 4:
            if (rng() % 200 == 0) { hinted.clear(); model.clear(); }
            break;
        case 5:
            if (rng() % 50 == 0) {
                const auto odd = [](const auto& kv) { return kv.second % 2 != 0; };
                require(erase_if(hinted, odd) == std::erase_if(model, odd), "erase_if");
            }
            break;
        case 6:
            if (auto it = hinted.lower_bound(k); it != hinted.end() && rng() % 4 == 0) {
                auto last = it;
                ++last;
                const Key gone = it->first;
                hinted.erase(it, last);
                model.erase(gone);
            }
            break;
        default: {
            const auto a = hinted.find(k);
            const auto b = model.find(k);
            require((a == hinted.end()) == (b == model.end()), "found");
            if (b != model.end()) require(a->first == k && a->second == b->second, "value");
            require(hinted.contains(k) == model.contains(k) && hinted.count(k) == model.count(k), "contains");
        }
        }
        require(hinted.size() == model.size(), "size");
    }
    require(hinted.hint_hits() > 1000, "the hints are used");
    hinted.set_hints(false);
    const uint64_t hits = hinted.hint_hits();
    hinted[Key{}] = 1;
    (void)hinted.find(Key{});
    (void)hinted.find(Key{});
    require(hinted.hint_hits() == hits, "hints off");
    std::puts("hinted_map_test ok");
    return 0;
}
