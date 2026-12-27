// nxmem (2026-12-22): guest memory window for an NRO (no system resource). Platform-neutral parts, unit-tested on
// the host (platform/switch/tests/nx_guest_window_test.cpp); the svc calls are in nx_platform.cpp.
//
// Why: an hbmenu NRO under title takeover runs with the taken-over title's NPDM, system resource 0, so
// svcMapPhysicalMemory is refused and memory.cpp falls back to its paged store: every guest access goes out of
// line through an 8 MiB page table. The arena (attribute table + 4 GiB, base + offset, inline accessors like the
// Mac) only needs *some* way to back pieces of a reserved range. Without a system resource the way is code memory,
// as the XenonRecomp "-nx" ports and SwitchWakerHD do: heap memory (the libnx heap holds all free memory under
// hbloader) is aliased into a reserved range of the code region with svcMapProcessCodeMemory and made RW with
// svcSetProcessMemoryPermission. Physical memory is not double counted: the heap pages are moved, not copied.
//
// Words (env.txt):
//   NWIIU_NX_GUEST_WINDOW = 0 (default: old behaviour) | 1 / auto (svcMapPhysicalMemory if there is a system
//                           resource, else code memory) | codemem (code memory only) | physical (physical only)
//   NWIIU_NX_WINDOW_COMMIT = touch (default with the word on: back 2 MiB granules on first use) | map (back every
//                           guest mapping whole at map(): the nxm1 behaviour, ~1.35 GiB for Yoshi) | hybrid
//                           (nxfaultheap: map, except host-only ranges such as the 256 MiB GX2 replay scratch, which
//                           are backed on first use: for fault codegen on hosts without data aborts, memory_commit.h)
// The word on implies NWIIU_GMEM_FAST=1 (fast arena) unless env.txt sets it, and NWIIU_NX_WINDOW=none is ignored.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace nwii::nx {

enum class GuestWindowKind : uint8_t { off, automatic, codemem, physical };

struct GuestWindowConfig {
    GuestWindowKind kind{GuestWindowKind::off};
    bool commit_on_touch{false};  // memory_commit.h policy touch (else map)
    bool commit_hybrid{false};    // nxfaultheap: policy hybrid (commit_on_touch is then false)
    bool try_physical() const { return kind == GuestWindowKind::automatic || kind == GuestWindowKind::physical; }
    bool try_codemem() const { return kind == GuestWindowKind::automatic || kind == GuestWindowKind::codemem; }
    bool on() const { return kind != GuestWindowKind::off; }
};

inline GuestWindowConfig parse_guest_window(const char* word, const char* commit) {
    GuestWindowConfig c;
    if (word == nullptr || word[0] == '\0' || std::strcmp(word, "0") == 0 || std::strcmp(word, "off") == 0) {
        c.kind = GuestWindowKind::off;
    } else if (std::strcmp(word, "codemem") == 0) {
        c.kind = GuestWindowKind::codemem;
    } else if (std::strcmp(word, "physical") == 0) {
        c.kind = GuestWindowKind::physical;
    } else {
        c.kind = GuestWindowKind::automatic;  // "1", "auto", anything else that is not off
    }
    // Off: the old nxm1 window (NWIIU_NX_WINDOW=eager with a system resource) keeps committing whole mappings.
    c.commit_hybrid = c.on() && commit != nullptr && std::strcmp(commit, "hybrid") == 0;
    c.commit_on_touch = c.on() && !c.commit_hybrid && !(commit != nullptr && std::strcmp(commit, "map") == 0);
    return c;
}

// Backing memory for code-memory commits: 2 MiB-aligned pieces carved in order out of large heap slabs, so the
// source side of consecutive commits stays one contiguous heap range (fewer kernel memory blocks than one
// allocation per granule; the kernel merges neighbouring blocks with equal state). Slabs are never returned to the
// heap while the window lives (the kernel owns their pages once aliased). Alloc = void*(size_t align, size_t bytes).
template <typename Alloc>
class BackingSlab {
public:
    BackingSlab(Alloc alloc, uint64_t granule, uint64_t slab_bytes)
        : alloc_(alloc), granule_(granule), slab_(slab_bytes < granule ? granule : slab_bytes) {}

    // `bytes` (a multiple of the granule) of backing, granule-aligned; nullptr when the heap is out of memory.
    uint8_t* take(uint64_t bytes) {
        if (bytes == 0 || bytes % granule_ != 0) return nullptr;
        if (cursor_ == nullptr || left_ < bytes) {
            // A new slab: the usual size, or exactly the request when it is larger or the usual size does not fit.
            uint64_t want = bytes > slab_ ? bytes : slab_;
            auto* fresh = static_cast<uint8_t*>(alloc_(static_cast<size_t>(granule_), static_cast<size_t>(want)));
            if (fresh == nullptr && want != bytes) {
                want = bytes;
                fresh = static_cast<uint8_t*>(alloc_(static_cast<size_t>(granule_), static_cast<size_t>(want)));
            }
            if (fresh == nullptr) return nullptr;
            slabs_.push_back({fresh, want});
            wasted_ += left_;  // the tail of the previous slab stays unused (still heap, never aliased)
            cursor_ = fresh;
            left_ = want;
        }
        uint8_t* out = cursor_;
        cursor_ += bytes;
        left_ -= bytes;
        taken_ += bytes;
        return out;
    }
    // nxfaultheap: up to `bytes` (a multiple of the granule) of backing. When the current slab still holds at least
    // one granule but less than `bytes`, its tail is handed out first (*got < bytes; the caller asks again for the
    // rest) instead of being left unused behind a new slab: touch runs held ~128 MiB of such tails (backing 1008 MiB
    // for 880 MiB committed). Otherwise as take(): *got = bytes, or nullptr / *got = 0 when out of memory.
    uint8_t* take_some(uint64_t bytes, uint64_t* got) {
        *got = 0;
        if (bytes == 0 || bytes % granule_ != 0) return nullptr;
        if (cursor_ != nullptr && left_ >= granule_ && left_ < bytes) {
            const uint64_t part = left_ / granule_ * granule_;
            uint8_t* out = cursor_;
            cursor_ += part;
            left_ -= part;
            taken_ += part;
            *got = part;
            return out;
        }
        uint8_t* out = take(bytes);
        if (out != nullptr) *got = bytes;
        return out;
    }
    // A piece that could not be mapped goes back if it is the last one taken (the common failure case).
    void give_back(uint8_t* piece, uint64_t bytes) {
        if (piece + bytes == cursor_) {
            cursor_ = piece;
            left_ += bytes;
            taken_ -= bytes;
        }
    }
    struct Slab {
        uint8_t* base;
        uint64_t bytes;
    };
    const std::vector<Slab>& slabs() const { return slabs_; }
    uint64_t taken_bytes() const { return taken_; }
    uint64_t reserved_bytes() const {
        uint64_t total = 0;
        for (const Slab& s : slabs_) total += s.bytes;
        return total;
    }
    uint64_t wasted_bytes() const { return wasted_; }

private:
    Alloc alloc_;
    uint64_t granule_;
    uint64_t slab_;
    uint8_t* cursor_{};
    uint64_t left_{};
    uint64_t taken_{};
    uint64_t wasted_{};
    std::vector<Slab> slabs_;
};

// nxwindow (2026-12-23): commit granule of the code-memory window, NWIIU_NX_WINDOW_GRANULE_KB = 64..2048, a power
// of two (default 2048 = 2 MiB, the nxmem behaviour). Smaller granules back closer to the touched set (2 MiB held
// 3-4x the touched bytes in nxmem's Ryujinx runs: ~880 MiB at 1-1) at the cost of more svcMapProcessCodeMemory calls;
// the kernel merges neighbouring blocks of equal state and the slab keeps the sources contiguous, so the kernel
// memory-block count does not grow with the piece count. The physical backend always uses 2 MiB.
constexpr uint64_t kWindowGranuleDefault = uint64_t{2} << 20;
constexpr uint64_t kWindowGranuleMin = uint64_t{64} << 10;
inline uint64_t parse_window_granule(const char* kb) {
    if (kb == nullptr || kb[0] == '\0') return kWindowGranuleDefault;
    uint64_t v = 0;
    for (const char* p = kb; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9' || v > (uint64_t{1} << 20)) return kWindowGranuleDefault;
        v = v * 10 + static_cast<uint64_t>(*p - '0');
    }
    const uint64_t bytes = v << 10;
    if (bytes < kWindowGranuleMin || bytes > kWindowGranuleDefault || (bytes & (bytes - 1)) != 0) {
        return kWindowGranuleDefault;
    }
    return bytes;
}

// pmwin (2026-12-23): validate-time commit words of the window (memory_commit.h ArenaCheckOnly / log_big_bytes).
//   NWIIU_NX_WINDOW_CHECK_ONLY = 1 (default) | 0: heap creation and cache-range hints back nothing at validate time
//     (0 = the nxmem behaviour: MEMCreateExpHeap over a 1 GiB MEM2 arena backs the whole GiB).
//   NWIIU_NX_WINDOW_LOG_BIG_MB = n (default 64, 0 = off): log a validate that backs / skips >= n MiB (first 32).
struct WindowCheckConfig {
    bool check_only{true};
    uint64_t log_big_bytes{uint64_t{64} << 20};
};
inline WindowCheckConfig parse_window_check(const char* check_only, const char* log_big_mb) {
    WindowCheckConfig c;
    if (check_only != nullptr && (std::strcmp(check_only, "0") == 0 || std::strcmp(check_only, "off") == 0))
        c.check_only = false;
    if (log_big_mb != nullptr && log_big_mb[0] != '\0') {
        uint64_t v = 0;
        bool ok = true;
        for (const char* p = log_big_mb; *p != '\0'; ++p) {
            if (*p < '0' || *p > '9' || v > 4096) { ok = false; break; }
            v = v * 10 + static_cast<uint64_t>(*p - '0');
        }
        if (ok) c.log_big_bytes = v << 20;
    }
    return c;
}

// pmwin: the codemem window's backing is heap memory (BackingSlab), so it counts inside mallinfo arena: guest pages
// are held once (window) and the paged store's 4 KiB pages are not allocated with an arena. nxm4 splits the arena.
struct WindowBudget {
    uint64_t arena{0};           // mallinfo arena (includes window backing)
    uint64_t window_backing{0};  // BackingSlab bytes (inside arena)
    uint64_t non_window() const { return arena > window_backing ? arena - window_backing : 0; }
};

// Window layout (memory.cpp's arena): attribute table (1 MiB) first, then the 4 GiB guest space, so guest address
// `a` lives at window offset 1 MiB + a (host = base + 1 MiB + a, the same flat formula as the Mac arena: the
// generated code needs no change). Helpers for the commit bookkeeping and its tests.
constexpr uint64_t kWindowAttrBytes = uint64_t{1} << 20;
constexpr uint64_t window_offset_of_guest(uint32_t guest) { return kWindowAttrBytes + guest; }
// First and last granule index that back guest bytes [guest, guest + size) (size > 0).
struct GranuleSpan {
    uint64_t first{};
    uint64_t last{};
};
constexpr GranuleSpan guest_granules(uint32_t guest, uint64_t size, uint64_t granule) {
    const uint64_t at = window_offset_of_guest(guest);
    return {at / granule, (at + size - 1) / granule};
}

// One svcMapProcessCodeMemory piece (for svcUnmapProcessCodeMemory at release).
struct CodeMemPiece {
    uint64_t dst;  // window address
    uint64_t src;  // heap backing
    uint64_t bytes;
};

// nxwin-s1 (PPSSPP MemArenaHorizon): virtmemFindCodeMemory does not skip the kernel's stack region (ASLR-placed),
// and svcMapProcessCodeMemory refuses a range that overlaps it. A 4 GiB+ window is likely to cross it, and a test map
// of the first granule does not prove the rest. Check the whole candidate against the regions it must not touch.
struct VaRegion { uint64_t base{0}, size{0}; };
inline bool va_overlap(uint64_t a, uint64_t a_size, uint64_t b, uint64_t b_size) {
    if (a_size == 0 || b_size == 0) return false;
    return a < b + b_size && b < a + a_size;
}
// Index of the first region the candidate overlaps, or -1 when it is clear of all of them.
inline int window_conflict(uint64_t base, uint64_t size, const VaRegion* regions, int n) {
    for (int i = 0; i < n; ++i)
        if (va_overlap(base, size, regions[i].base, regions[i].size)) return i;
    return -1;
}
inline constexpr int kWindowFindTries = 16;

}  // namespace nwii::nx
