#pragma once

// Included by selected generated blocks only. Each host thread owns one
// bounded table for the lifetime of the process, even after the thread exits.
// This profiles the static RPX, not dynamically linked or reloaded RPLs.
#include <array>
#include <atomic>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace nwii::runtime::edges {

// One outcome and at most one reason for leaving the chain. A fault may
// terminate a block before it chooses a successor. See tools/native_edges.py.
enum class Kind : uint32_t {
    direct = 1, taken = 2, fallthrough = 3, indirect = 4,
    guard = 0x10, budget = 0x20, import_exit = 0x30,
    interpreter = 0x40, dispatch_exit = 0x50, fault = 0x60
};

constexpr Kind operator|(Kind a, Kind b) noexcept {
    return static_cast<Kind>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

namespace detail {
static_assert(std::atomic<uint64_t>::is_always_lock_free);

struct Entry {
    uint32_t from{}, to{};
    std::atomic<Kind> kind{};
    std::atomic<uint64_t> hits{};
};

template<size_t Capacity>
struct Table {
    static_assert(Capacity >= 8 && (Capacity & (Capacity - 1)) == 0);
    std::array<Entry, Capacity> entries{};
    std::atomic<uint64_t> dropped{};

    void hit(uint32_t from, uint32_t to, Kind kind) noexcept {
        // Mix high and low bits (aligned PCs often share many low bits).
        uint32_t key = from * 0x9e3779b9u ^ to * 0x85ebca6bu ^
                       static_cast<uint32_t>(kind) * 0xc2b2ae35u;
        key ^= key >> 16;
        for (unsigned i = 0; i < 8; ++i) {
            auto& e = entries[(key + i) & (Capacity - 1)];
            const auto tag = e.kind.load(std::memory_order_relaxed);
            if (tag == kind && e.from == from && e.to == to) {
                // Single writer. No atomic RMW or fence on a repeated edge.
                const auto n = e.hits.load(std::memory_order_relaxed);
                if (n == UINT64_MAX) break;
                e.hits.store(n + 1, std::memory_order_relaxed);
                return;
            }
            if (tag == Kind{}) {
                e.from = from;
                e.to = to;
                e.hits.store(1, std::memory_order_relaxed);
                e.kind.store(kind, std::memory_order_release);
                return;
            }
        }
        dropped.store(dropped.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    }
};

using Local = Table<16384>;
struct Profile {
    std::array<Local, 16> threads{};
    std::atomic<unsigned> next{};
    std::atomic<uint64_t> excess{};
    std::atomic_flag flushed{};

    Local* attach() noexcept {
        const auto i = next.fetch_add(1, std::memory_order_relaxed);
        return i < threads.size() ? &threads[i] : nullptr;
    }

    // Render-thread EXIT_SWAP may race the final guest transitions. Each
    // record is coherent, though the end of the window can differ by entry.
    // Only publish complete captures to the planner (it checks the footer).
    bool write(std::FILE* out, const char* token) const noexcept {
        uint64_t total = 0, drops = excess.load(std::memory_order_relaxed);
        unsigned rows = 0;
        std::fprintf(out, "NWIIU-EDGES 1 %s\n", token);
        for (unsigned i = 0; i < threads.size(); ++i) {
            auto& t = threads[i];
            for (const auto& e : t.entries) {
                const auto kind = e.kind.load(std::memory_order_acquire);
                if (kind == Kind{}) continue;
                const auto count = e.hits.load(std::memory_order_relaxed);
                std::fprintf(out, "%u %08" PRIX32 " %08" PRIX32 " %02" PRIX32 " %" PRIu64 "\n",
                             i, e.from, e.to, static_cast<uint32_t>(kind), count);
                ++rows;
                total += count;
            }
            drops += t.dropped.load(std::memory_order_relaxed);
        }
        std::fprintf(out, "END %u %" PRIu64 " %" PRIu64 "\n", rows, total, drops);
        return std::ferror(out) == 0;
    }
};

inline Profile profile;
#ifdef NWIIU_EDGE_TOKEN
inline constexpr char token[] = NWIIU_EDGE_TOKEN;
static_assert(sizeof(token) == 65);
#else
// Standalone recompiler diagnostics have no verified build identity.
// The planner refuses these captures.
inline constexpr char token[] = "unbound";
#endif
}  // namespace detail

// Normal process termination and the renderer's explicit _Exit path.
// Never overwrite an earlier run or an existing file.
inline void flush() noexcept {
    const char* path = std::getenv("NWIIU_NATIVE_EDGES");
    auto& p = detail::profile;
    if (!path || !*path || p.flushed.test_and_set()) return;
    auto* out = std::fopen(path, "wx");
    if (out) {
        const bool ok = p.write(out, detail::token);
        if (std::fclose(out) == 0 && ok) return;
    }
    std::fprintf(stderr, "Failed to write NWIIU_NATIVE_EDGES to a new file: %s\n", path);
}

inline void hit(uint32_t from, uint32_t to, Kind kind) noexcept {
    static thread_local auto* const local = []() -> detail::Local* {
        static const bool enabled = [] {
            const char* path = std::getenv("NWIIU_NATIVE_EDGES");
            if (!path || !*path) return false;
            std::atexit(flush);
            return true;
        }();
        return enabled ? detail::profile.attach() : nullptr;
    }();
    if (local) local->hit(from, to, kind);
    else if (detail::profile.next.load(std::memory_order_relaxed) > detail::profile.threads.size())
        detail::profile.excess.fetch_add(1, std::memory_order_relaxed);
}
}  // namespace nwii::runtime::edges
