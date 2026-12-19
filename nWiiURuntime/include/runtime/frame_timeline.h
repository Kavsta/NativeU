#pragma once

// Optional, bounded capture. One file per process in the caller's private CWD.
// Readers join by serial and ticket, never by event order across threads.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <new>
#include <mutex>
#include <vector>

namespace nwii::runtime::timeline {
inline uint64_t now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline uint64_t cpu() {
#if defined(CLOCK_THREAD_CPUTIME_ID)
    timespec t{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) == 0)
        return uint64_t(t.tv_sec) * 1000000000ull + t.tv_nsec;
#endif
    return 0;
}
struct Tag { uint64_t frame{}, ticket{}; };
inline thread_local Tag current{};
struct Scope {
    Tag saved;
    explicit Scope(Tag tag) : saved(current) { current = tag; }
    ~Scope() { current = saved; }
};
struct Event {
    const char* kind;
    Tag tag;
    uint64_t when, x, y, z;
};
struct Slot {
    std::atomic<bool> ready{false};
    Event data{};
};
class Trace {
    Slot* slots_;
    size_t limit_;
    std::atomic<size_t> count_{0};
    std::atomic<bool> closed_{false};
public:
    Trace(Slot* slots, size_t limit) : slots_(slots), limit_(limit) {}
    void push(Event e) {
        const auto n = count_.fetch_add(1, std::memory_order_relaxed);
        if (n >= limit_) return;
        slots_[n].data = e;
        slots_[n].ready.store(true, std::memory_order_release);
    }
    void dump(FILE* fp) {
        if (!fp || closed_.exchange(true)) return;
        const size_t n = count_.load();
        size_t written = 0;
        std::fprintf(fp,"kind,frame,ticket,ns,x,y,z\n");
        for (size_t i=0; i<n && i<limit_; ++i) {
            if (!slots_[i].ready.load(std::memory_order_acquire)) continue;
            const Event& e = slots_[i].data;
            std::fprintf(fp,"%s,%llu,%llu,%llu,%llu,%llu,%llu\n",e.kind,
                         (unsigned long long)e.tag.frame,(unsigned long long)e.tag.ticket,
                         (unsigned long long)e.when,(unsigned long long)e.x,
                         (unsigned long long)e.y,(unsigned long long)e.z);
            ++written;
        }
        std::fprintf(fp,"end,0,0,0,%zu,%zu,0\n",written,n-written);
    }
};
inline bool enabled() {
    static const bool on = [] {
        const char* p = std::getenv("NWIIU_FRAME_TIMELINE");
        return p && *p == '1' && !p[1];
    }();
    return on;
}
inline void flush();
inline Trace* trace() {
    // Process lifetime. Late asynchronous driver callbacks must never observe
    // a freed ring, including after the last swap. Dump once, without waiting.
    static Trace* const instance = []() -> Trace* {
        if (!enabled()) return nullptr;
        constexpr size_t capacity = 524288;
        auto* slots = new (std::nothrow) Slot[capacity];
        if (!slots) return nullptr;
        static Trace storage(slots, capacity);
        std::atexit(flush);
        return &storage;
    }();
    return instance;
}
inline void flush() {
    static std::atomic<bool> done{};
    if (auto* t = trace(); t && !done.exchange(true)) {
        if (auto* fp = std::fopen("frame-timeline.csv","wx")) {
            t->dump(fp);
            std::fclose(fp);
        } else std::perror("frame-timeline.csv");
    }
}
inline void log(const char* kind, Tag tag, uint64_t x=0, uint64_t y=0, uint64_t z=0) {
    static const uint64_t first = [] {
        const char* s = std::getenv("NWIIU_TIMELINE_FROM");
        return s ? std::strtoull(s, nullptr, 10) : 0ull;
    }();
    if (tag.frame && tag.frame < first) return;
    if (auto* t=trace()) t->push({kind,tag,now(),x,y,z});
}

// Match only sleepers, even when multiple owners wait during one swap.
// The diagnostic map is shared so a migrated thread retains its identity.
struct Wait {
    const void* machine;
    uint32_t owner;
    Tag tag;
    uint64_t due;
};
struct Sleepers {
    std::mutex mutex;
    std::vector<Wait> waits;
    std::atomic<bool> pending{false};
};
inline Sleepers& sleepers() {
    static auto* s = new Sleepers;
    return *s;
}
inline void arm(const void* machine, uint32_t owner, Tag tag, uint64_t due) {
    auto& s = sleepers();
    std::lock_guard lock(s.mutex);
    for (auto& w : s.waits) {
        if (w.machine == machine && w.owner == owner) {
            log("superseded", w.tag, owner, w.due);
            w = {machine, owner, tag, due};
            return;
        }
    }
    s.waits.push_back({machine, owner, tag, due});
    s.pending.store(true, std::memory_order_release);
}
inline void dispatched(const void* machine, uint32_t owner) {
    if (!enabled()) return;
    auto& s = sleepers();
    if (!s.pending.load(std::memory_order_acquire)) return;
    std::lock_guard lock(s.mutex);
    for (auto& w : s.waits) {
        if (w.machine != machine || w.owner != owner) continue;
        log("dispatch", w.tag, owner, w.due, cpu());
        w = s.waits.back();
        s.waits.pop_back();
        s.pending.store(!s.waits.empty(), std::memory_order_release);
        return;
    }
}
}  // namespace nwii::runtime::timeline
