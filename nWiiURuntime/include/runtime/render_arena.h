#pragma once

// nxdrawalloc (2026-12-24) NWIIU_NX_RENDER_ARENA=1: render-thread allocation cuts (default off).
//
// HW (nxslow hw46ana, best24-map, late level ~500 draws/f): render-thread malloc + free 4.5 -> 24 ms/f, ~14-16k
// malloc-lock calls/f of which ~5-6k operator new. Symbolised census new_top sites (best24 .elf) and what the word
// does with them; every cut keeps the same values, only the heap traffic changes:
//   drawpkt::geom_slot   the input image `after` re-read and the probe's span list were fresh vectors per miss, and
//                        the store swapped the scratch image into the packet (scratch then regrew from 0 by
//                        doubling: vector<u64>::emplace_back ~1.7-2.2k/f, PktGeomSide::slow ~1.0-1.3k/f). On:
//                        both temporaries are reused members (GeomReuse) and the packet gets a copy (assign).
//   drawpkt::Table       a new site started from Payload{} (tex list 1,2,4 growth: tex_slot ~0.3-0.5k/f; the
//                        geom image / spans of the packet). On: payloads of swept sites are recycled with their
//                        capacity (Payload::reset_keep), bounded by the table's capacity, and the sweep reuses
//                        its spare slot vector.
//   gpu_draw streams     each vertex stream's bytes were a fresh vector per draw (vector<u8> copy / ctor
//                        ~0.6k/f). On (with NWIIU_DRAW_SCRATCH, implied by NWIIU_NX_MALLOC): the byte buffers of
//                        the last draw's streams go back to a BufPool and the next streams take them.
//   legacy index path    draw_indices / triangle_indices returned fresh vectors per non-range draw. On: they
//                        fill reused members.
// Nothing here outlives its owner differently: cached packets, pipelines, textures and prep records keep using
// the heap exactly as before; only temporaries and recycled empty buffers move.
//
// The counter line "ralloc:" (every 300 swaps, render thread, word on) gives per frame: render malloc-lock calls
// and operator new (NX: counted by nx_malloc_wrap.cpp through set_malloc_probe; host: "-"), pool reuse count and
// bytes, pool fallbacks (take from an empty pool = a heap buffer; give of a buffer above the cap = freed), and the
// packets recycled.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace nwii::runtime::rarena {

inline int parse_mode(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0' ? 1 : 0; }

inline std::atomic<int>& mode_ref() {
    // Read once, at the first use (the NX platform applied env.txt long before the renderer exists).
    static std::atomic<int> m{parse_mode(std::getenv("NWIIU_NX_RENDER_ARENA"))};
    return m;
}
inline bool on() { return mode_ref().load(std::memory_order_relaxed) != 0; }
inline void set_mode_for_test(int mode) { mode_ref().store(mode, std::memory_order_relaxed); }

// Per-frame counters (render thread only; plain integers).
struct Counters {
    uint64_t pool_hits{}, pool_bytes{}, fallbacks{}, recycled{}, recycle_dropped{};
};
inline Counters& counters() {
    static Counters c;
    return c;
}

// Platform probe: cumulative render-thread malloc-lock calls and operator new calls (NX: nx_malloc_wrap.cpp).
using MallocProbe = bool (*)(uint64_t& locks, uint64_t& news);
inline std::atomic<MallocProbe>& malloc_probe_ref() {
    static std::atomic<MallocProbe> p{nullptr};
    return p;
}
inline void set_malloc_probe(MallocProbe p) { malloc_probe_ref().store(p, std::memory_order_release); }

// A pool of empty byte / element buffers that keep their capacity. take() hands out the most recently given
// buffer (warm in cache), empty; give() keeps a buffer when its capacity is at most `max_cap` elements and the pool
// holds fewer than `max_n`, else frees it (counted as a fallback). A take() from an empty pool returns a fresh
// empty vector (the heap allocates on first use: a fallback).
template <class T>
class BufPool {
public:
    explicit BufPool(size_t max_n = 64, size_t max_cap = size_t{256} << 10) : max_n_(max_n), max_cap_(max_cap) {}
    std::vector<T> take() {
        if (free_.empty()) {
            ++counters().fallbacks;
            ++stats_.fresh;
            return {};
        }
        std::vector<T> v = std::move(free_.back());
        free_.pop_back();
        ++counters().pool_hits;
        counters().pool_bytes += v.capacity() * sizeof(T);
        ++stats_.reused;
        return v;
    }
    void give(std::vector<T>&& v) {
        if (v.capacity() == 0) return;
        if (v.capacity() > max_cap_ || free_.size() >= max_n_) {
            ++counters().fallbacks;
            ++stats_.dropped;
            std::vector<T>().swap(v);
            return;
        }
        v.clear();
        if (free_.capacity() == 0) free_.reserve(max_n_);
        free_.push_back(std::move(v));
    }
    // Frame boundary: buffers beyond `keep` are freed (a burst frame does not pin its peak forever).
    void trim(size_t keep) {
        while (free_.size() > keep) free_.pop_back();
    }
    size_t size() const { return free_.size(); }
    size_t held_bytes() const {
        size_t n = 0;
        for (const auto& v : free_) n += v.capacity() * sizeof(T);
        return n;
    }
    struct Stats {
        uint64_t reused{}, fresh{}, dropped{};
    };
    const Stats& stats() const { return stats_; }

private:
    size_t max_n_, max_cap_;
    std::vector<std::vector<T>> free_;
    Stats stats_{};
};

// "ralloc: swap=N render_mlock/f=.. render_new/f=.. pool_hits/f=.. pool_kb/f=.. fallbacks/f=.. recycled/f=..
// recycle_drop/f=..". `last_*` hold the probe values of the previous line (updated).
inline std::string report(uint64_t swap, double frames, uint64_t& last_locks, uint64_t& last_news) {
    const double f = frames > 0 ? frames : 1.0;
    char probe[96] = "render_mlock/f=- render_new/f=-";
    if (MallocProbe p = malloc_probe_ref().load(std::memory_order_acquire)) {
        uint64_t locks = 0, news = 0;
        if (p(locks, news)) {
            std::snprintf(probe, sizeof probe, "render_mlock/f=%.0f render_new/f=%.0f",
                          static_cast<double>(locks - last_locks) / f, static_cast<double>(news - last_news) / f);
            last_locks = locks;
            last_news = news;
        }
    }
    Counters& c = counters();
    char text[320];
    std::snprintf(text, sizeof text,
                  "ralloc: swap=%llu %s pool_hits/f=%.1f pool_kb/f=%.1f fallbacks/f=%.1f recycled/f=%.1f "
                  "recycle_drop/f=%.1f\n",
                  static_cast<unsigned long long>(swap), probe, static_cast<double>(c.pool_hits) / f,
                  static_cast<double>(c.pool_bytes) / 1024.0 / f, static_cast<double>(c.fallbacks) / f,
                  static_cast<double>(c.recycled) / f, static_cast<double>(c.recycle_dropped) / f);
    c = Counters{};
    return text;
}

}  // namespace nwii::runtime::rarena
