#pragma once
// yoshirdv diag (2026-12-26): NWIIU_NX_RDV_RING=1 keeps the last 16384 rendezvous / MP task-queue / rendezvous_direct
// events in a ring (lock-free slot claim; writers are gated handlers and the ungated MP paths). Machine::dump_threads
// (watchdog, SIGUSR2) prints them oldest first as "RDVRING" lines. Default off: one cached flag test per event site.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ostream>

namespace nwii::runtime::rdvring {

struct Event {
    std::atomic<uint64_t> seq{0};  // 0 = empty slot; written last
    uint32_t tag{};
    uint32_t thread{};
    uint32_t core{};
    uint32_t worker{};
    uint32_t a{}, b{}, c{}, d{}, e{}, f{};
};

constexpr uint32_t kSize = 16384;

inline bool on() {
    static const bool v = [] {
        const char* w = std::getenv("NWIIU_NX_RDV_RING");
        return w != nullptr && std::atoi(w) != 0;
    }();
    return v;
}
inline Event* ring() {
    static Event* r = new Event[kSize];
    return r;
}
inline std::atomic<uint64_t>& next() {
    static std::atomic<uint64_t> n{0};
    return n;
}
inline thread_local uint32_t t_worker = 99;

// Tags (4 chars) for the dump.
constexpr uint32_t tag(const char (&s)[5]) {
    return uint32_t(uint8_t(s[0])) | uint32_t(uint8_t(s[1])) << 8 | uint32_t(uint8_t(s[2])) << 16 |
           uint32_t(uint8_t(s[3])) << 24;
}

inline void note(uint32_t tg, uint32_t thread, uint32_t core, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0,
                 uint32_t d = 0, uint32_t e = 0, uint32_t f = 0) {
    const uint64_t s = next().fetch_add(1, std::memory_order_relaxed) + 1;
    Event& ev = ring()[s % kSize];
    ev.seq.store(0, std::memory_order_relaxed);
    ev.tag = tg;
    ev.thread = thread;
    ev.core = core;
    ev.worker = t_worker;
    ev.a = a;
    ev.b = b;
    ev.c = c;
    ev.d = d;
    ev.e = e;
    ev.f = f;
    ev.seq.store(s, std::memory_order_release);
}

inline void dump(std::ostream& out) {
    if (!on()) return;
    const uint64_t end = next().load(std::memory_order_acquire);
    const uint64_t begin = end > kSize ? end - kSize + 1 : 1;
    char buf[256];
    for (uint64_t s = begin; s <= end; ++s) {
        const Event& ev = ring()[s % kSize];
        if (ev.seq.load(std::memory_order_acquire) != s) continue;
        const char t[5] = {char(ev.tag), char(ev.tag >> 8), char(ev.tag >> 16), char(ev.tag >> 24), 0};
        std::snprintf(buf, sizeof buf, "RDVRING %llu %s th=%08X c=%u w=%u %08X %08X %08X %08X %08X %08X\n",
                      static_cast<unsigned long long>(s), t, ev.thread, ev.core, ev.worker, ev.a, ev.b, ev.c, ev.d,
                      ev.e, ev.f);
        out << buf;
    }
}

}  // namespace nwii::runtime::rdvring
