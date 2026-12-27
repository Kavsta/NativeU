// nxrbr0: counters of NWIIU_NX_DL_XFER=profile and NWIIU_NX_DRAW_PACKET=profile (both default off). Measure how
// often a display list / a draw site starts from the same GX2 bind state as the last time, the number that decides
// whether a list transfer memo / persistent draw packets are worth building (nxslow "fableRBR"). No behaviour
// change. Guest thread(s), under the same lock discipline as the dlmemo counters.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nwii::runtime {

// Hash of the W region of a Gx2State (gx2_state_regions.h): `bind` = everything but last_draw, `draw` = last_draw.
struct Gx2StateKey {
    uint64_t lo{}, hi{}, draw{};
    bool same_bind(const Gx2StateKey& o) const { return lo == o.lo && hi == o.hi; }
    bool operator==(const Gx2StateKey&) const = default;
};

struct RbrProfile {
    bool xfer{}, pkt{};
    struct Site {
        uint64_t rec_id{};  // 0 = immediate draw
        uint32_t index{};
        bool stable{};  // the replay took the DL_MEMO skip (payload bytes unchanged)
    } site;
    bool so_draw{};  // a stream-out draw was notified since the walk cleared it

    struct Xfer {
        uint64_t lists{}, elig{}, hit{};
        uint64_t miss_hash{}, miss_inelig{}, miss_block{}, miss_barrier{};
        uint64_t hit_bind{};  // of miss_hash: equal but for last_draw
        uint64_t cmds_in_hit{}, draws_in_hit{};
    } x;
    struct Pkt {
        uint64_t draws{}, site{}, hit{}, stable{};  // stable = hits whose replay took the memo skip
    } p;
    struct Seen {
        Gx2StateKey key;
        uint64_t swap{};
    };
    std::unordered_map<uint64_t, Seen> sites;  // (rec_id, index)
    // nxhit0: which state members moved between two entries of one recording (names = stateregions::w_names).
    struct Entry {
        std::vector<uint64_t> hashes;
        uint64_t swap{};
    };
    std::unordered_map<uint64_t, Entry> entries;  // rec_id
    std::vector<uint64_t> moved;                  // per member, since the last report
    const char* const* names{};

    void entry(uint64_t rec_id, std::vector<uint64_t>& hashes, uint64_t swap) {
        auto& e = entries[rec_id];
        if (e.hashes.size() == hashes.size()) {
            moved.resize(hashes.size());
            for (size_t i = 0; i < hashes.size(); ++i) moved[i] += e.hashes[i] != hashes[i];
        }
        e.hashes.swap(hashes);
        e.swap = swap;
    }

    void draw(const Gx2StateKey& key, uint64_t swap) {
        ++p.draws;
        if (site.rec_id == 0) return;
        ++p.site;
        auto [it, fresh] = sites.try_emplace(site.rec_id << 24 | (site.index & 0xFFFFFFu));
        if (!fresh && it->second.key == key) {
            ++p.hit;
            p.stable += site.stable;
        }
        it->second = {key, swap};
    }
    // Lines for the frames since the last report; resets the counters and drops sites not drawn lately.
    std::string report(uint64_t swap, double frames) {
        std::string out;
        char text[320];
        const double f = frames > 0 ? frames : 1;
        if (xfer) {
            std::snprintf(text, sizeof text,
                "xfer-prof: swap=%llu lists/f=%.1f elig/f=%.1f hit/f=%.1f hit%%=%.1f miss/f(hash=%.1f inelig=%.1f "
                "block=%.1f barrier=%.1f) hash_but_last_draw/f=%.1f cmds_in_hit/f=%.0f draws_in_hit/f=%.0f\n",
                static_cast<unsigned long long>(swap), x.lists / f, x.elig / f, x.hit / f,
                x.elig ? 100.0 * x.hit / x.elig : 0.0, x.miss_hash / f, x.miss_inelig / f, x.miss_block / f,
                x.miss_barrier / f, x.hit_bind / f, x.cmds_in_hit / f, x.draws_in_hit / f);
            out += text;
            x = {};
            out += "xfer-prof-moved/f:";
            std::vector<std::pair<uint64_t, size_t>> top;
            for (size_t i = 0; i < moved.size(); ++i)
                if (moved[i] != 0) top.emplace_back(moved[i], i);
            std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            for (size_t i = 0; i < top.size() && i < 12; ++i) {
                std::snprintf(text, sizeof text, " %s=%.1f", names[top[i].second], top[i].first / f);
                out += text;
            }
            out += '\n';
            moved.clear();
        }
        if (pkt) {
            std::snprintf(text, sizeof text,
                "pkt-prof: swap=%llu draws/f=%.1f site/f=%.1f hit/f=%.1f hit%%=%.1f stable/f=%.1f\n",
                static_cast<unsigned long long>(swap), p.draws / f, p.site / f, p.hit / f,
                p.draws ? 100.0 * p.hit / p.draws : 0.0, p.stable / f);
            out += text;
            p = {};
        }
        std::erase_if(sites, [swap](const auto& e) { return e.second.swap + 2 < swap; });
        std::erase_if(entries, [swap](const auto& e) { return e.second.swap + 2 < swap; });
        return out;
    }
};
}
