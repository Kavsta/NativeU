#include "runtime/memory.h"
#include "runtime/memory_commit.h"
#include "runtime/fault_table.h"
#include "runtime/fault_census.h"
#include "runtime/nx_count.h"
#include "runtime/memory_watch.h"
#include "runtime/gmem_census.h"
#include "runtime/env_cache.h"
#include "runtime/write_gen.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <utility>

#include <sys/mman.h>

namespace nwii::runtime {
namespace fault {
// nxfault (fault_table.h): an image with unchecked access sites was activated. Process-wide: the generated code
// does not test pages any more, so every arena must keep "backed" == "touched" (see visit_bytes<FaultCommitted>).
std::atomic<bool> g_fault_mode{false};
bool fault_mode() { return g_fault_mode.load(std::memory_order_relaxed); }
}  // namespace fault
namespace {
// nxgen (write_gen.h): a bulk host write into guest memory bumps the write generation of its pages AFTER the bytes
// are stored (also when the write faults part way), so a reader that sees the old generation copied the old bytes.
struct GenNoteWrite {
    uint32_t address;
    uint64_t size;
    ~GenNoteWrite() { wgen::note_write(address, size, wgen::kSrcMemWrite); }
};
// nxfault: set while visit_bytes<FaultCommitted> marks the pages of a granule that was just backed (touch_page
// must not commit again from inside).
thread_local bool t_fault_marking = false;
bool fault_on() { return fault::g_fault_mode.load(std::memory_order_relaxed); }
// nxmem memory_commit.h: platform hook that backs arena ranges (Horizon). Default: none (Mac, Linux, tests).
ArenaCommitHooks g_commit_hooks{};
// nxfaultheap: host-only ranges (memory_commit.h), sorted, non-overlapping. Written at start-up only; readers load
// the count with acquire (entries are stored before the count is published).
GuestRange g_host_only[kMaxHostOnlyRanges]{};
std::atomic<size_t> g_host_only_n{0};
bool overlaps_host_only(uint64_t address, uint64_t size) {
    const size_t n = g_host_only_n.load(std::memory_order_acquire);
    for (size_t i = 0; i < n; ++i) {
        const uint64_t lo = g_host_only[i].address, hi = lo + g_host_only[i].size;
        if (address < hi && lo < address + size) return true;
    }
    return false;
}
bool hybrid_policy() {
    return g_commit_hooks.commit != nullptr && g_commit_hooks.policy == ArenaCommitPolicy::hybrid;
}
// Policy touch everywhere, or policy hybrid inside a host-only range: [address, address + size) is backed on use.
bool commit_on_touch_policy(uint64_t address, uint64_t size) {
    if (g_commit_hooks.commit == nullptr) return false;
    if (g_commit_hooks.policy == ArenaCommitPolicy::touch) return true;
    return g_commit_hooks.policy == ArenaCommitPolicy::hybrid && size != 0 && overlaps_host_only(address, size);
}
bool commit_on_touch(uint64_t address, uint64_t size) {
    const bool yes = commit_on_touch_policy(address, size);
    if (yes) cnt::add(cnt::k_cot_true);  // nxcnt
    return yes;
}
// nxtouchfix (fault mode): narrows [address, address + size) to the part from its first to its last page without
// kTouched; false = every page is touched. In fault mode a touched page is backed and its granule marked
// (visit_bytes<FaultCommitted>), so there is nothing left to commit or mark: walking the granule again on every
// access cost ~47 ms per frame on the console (GX2 display-list replay scratch under policy hybrid).
bool narrow_to_untouched(const uint8_t* attr, uint8_t bit, uint32_t& address, uint32_t& size) {
    if (size == 0) return false;
    const uint64_t end = uint64_t{address} + size;
    uint64_t first = address >> 12, last = (end - 1) >> 12;
    const auto touched = [attr, bit](uint64_t pg) {
        return (__atomic_load_n(&attr[pg], __ATOMIC_ACQUIRE) & bit) != 0;
    };
    while (first <= last && touched(first)) ++first;
    if (first > last) return false;
    while (touched(last) && last > first) --last;
    const uint64_t lo = std::max<uint64_t>(address, first << 12);
    size = static_cast<uint32_t>(std::min<uint64_t>(end, (last + 1) << 12) - lo);
    address = static_cast<uint32_t>(lo);
    return true;
}
// Calls fn(lo, size) for the parts of [address, address + size) outside (want_host_only = false) or inside (true)
// the host-only ranges, in address order.
template <class Fn>
void split_host_only(uint64_t address, uint64_t size, bool want_host_only, Fn&& fn) {
    const uint64_t end = address + size;
    uint64_t at = address;
    const size_t n = g_host_only_n.load(std::memory_order_acquire);
    for (size_t i = 0; i < n && at < end; ++i) {
        const uint64_t lo = std::max<uint64_t>(g_host_only[i].address, at);
        const uint64_t hi = std::min<uint64_t>(uint64_t{g_host_only[i].address} + g_host_only[i].size, end);
        if (lo >= hi) continue;
        if (!want_host_only && lo > at) fn(at, lo - at);
        if (want_host_only) fn(lo, hi - lo);
        at = hi;
    }
    if (!want_host_only && at < end) fn(at, end - at);
}
// Backs guest bytes [address, address + size) of the arena at `arena` (attribute table first) or throws.
void commit_guest(uint8_t* arena, uint64_t address, uint64_t size) {
    cnt::add(cnt::k_commit_guest);  // nxcnt
    cnt::add(cnt::k_commit_b, size);
    if (size == 0) return;
    if (!g_commit_hooks.commit(arena + (uint64_t{1} << 20) + address, size)) {
        throw std::runtime_error("guest memory commit failed (out of memory)");
    }
}
// pmwin memory_commit.h ArenaCheckOnly + accounting.
thread_local bool t_check_only = false;
std::atomic<uint64_t> g_validate_commits{0}, g_validate_bytes{0}, g_touch_commits{0}, g_check_only_skips{0},
    g_check_only_skipped_bytes{0}, g_largest_validate{0};
std::atomic<int> g_big_lines{0};
void log_big(const char* what, uint64_t address, uint64_t size, uint32_t pc) {
    if (g_commit_hooks.log_big_bytes == 0 || size < g_commit_hooks.log_big_bytes) return;
    if (g_big_lines.fetch_add(1, std::memory_order_relaxed) >= 32) return;
    std::fprintf(stderr, "pmwin: %s guest %08llX +%llu MiB pc=%08X\n", what, static_cast<unsigned long long>(address),
                 static_cast<unsigned long long>(size >> 20), pc);
}
// A validate (validate_slow / validate_range_slow) is about to hand the range to a caller that may dereference it.
// Returns true when it backed the bytes (false: empty or a check-only scope; nxfault marks only backed bytes).
bool commit_validated(uint8_t* arena, uint64_t address, uint64_t size, uint32_t pc) {
    if (size == 0) return false;
    if (t_check_only && g_commit_hooks.check_only_scopes) {
        g_check_only_skips.fetch_add(1, std::memory_order_relaxed);
        g_check_only_skipped_bytes.fetch_add(size, std::memory_order_relaxed);
        log_big("check-only validate (nothing backed)", address, size, pc);
        return false;
    }
    log_big("validate backs", address, size, pc);
    commit_guest(arena, address, size);
    g_validate_commits.fetch_add(1, std::memory_order_relaxed);
    g_validate_bytes.fetch_add(size, std::memory_order_relaxed);
    uint64_t seen = g_largest_validate.load(std::memory_order_relaxed);
    while (size > seen && !g_largest_validate.compare_exchange_weak(seen, size, std::memory_order_relaxed)) {
    }
    return true;
}
// Separate from the read/write flags. A touched, wholly executable page
// allows an aligned instruction fetch without a second mapping lookup.
constexpr uint8_t kFastExecute = 8;
// sogpu memory_watch.h: watched page (never gets the fast read/write bits).
// nxbest: 0x40, not 0x10: 0x10/0x20 are nxspeed's span bits (memory.h kSpanRead/kSpanWrite).
constexpr uint8_t kWatchPage = 0x40;
GuestAccessWatchFn g_watch_fn = nullptr;
void* g_watch_ctx = nullptr;
// attr = the arena's attribute table (one byte per 4 KiB page).
thread_local bool t_watch_quiet = false;
inline void watch_hit(const uint8_t* attr, uint32_t address, uint64_t size, uint32_t pc, MemoryAccess access) {
    if (attr == nullptr || size == 0 || access == MemoryAccess::execute || t_watch_quiet) return;
    const uint64_t last = (uint64_t{address} + size - 1) >> 12;
    for (uint64_t pg = address >> 12; pg <= last; ++pg) {
        if (__atomic_load_n(&attr[pg], __ATOMIC_RELAXED) & kWatchPage) {
            g_watch_fn(g_watch_ctx, address, static_cast<uint32_t>(size), pc, access == MemoryAccess::write);
            return;
        }
    }
}
void fill_pattern(uint8_t* destination, size_t size,
                  std::span<const uint8_t> pattern, size_t phase = 0) {
    if (pattern.size() == 1) {
        std::memset(destination, pattern.front(), size);
        return;
    }
    const auto dst = reinterpret_cast<uintptr_t>(destination);
    const auto src = reinterpret_cast<uintptr_t>(pattern.data());
    if (dst < src + pattern.size() && src < dst + size) {
        // Preserve sequential reads if the caller's pattern aliases the fill.
        for (size_t i = 0; i < size; ++i) {
            destination[i] = pattern[(phase + i) % pattern.size()];
        }
        return;
    }
    // Color clears repeat a small pixel across megabytes. Seed one period,
    // then copy completed periods instead of dividing once for every byte.
    const size_t seed = std::min(size, pattern.size());
    const size_t first = std::min(seed, pattern.size() - phase);
    std::memcpy(destination, pattern.data() + phase, first);
    if (seed > first) {
        std::memcpy(destination + first, pattern.data(), seed - first);
    }
    for (size_t written = seed; written < size;) {
        const size_t count = std::min(written, size - written);
        std::memcpy(destination + written, destination, count);
        written += count;
    }
}
bool permits(MemoryPermissions permissions, MemoryAccess access) {
    switch (access) {
    case MemoryAccess::read:
        return permissions.readable;
    case MemoryAccess::write:
        return permissions.writable;
    case MemoryAccess::execute:
        return permissions.executable;
    }
    return false;
}
bool overlaps_matrix_trace(uint32_t address, uint64_t size) {
    const uint64_t end = static_cast<uint64_t>(address) + size;
    return (address < 0x3B77A5C0u && end > 0x3B77A590u) ||
           (address < 0x17F80434u && end > 0x17F80404u) ||
           (address < 0x17F80708u && end > 0x17F806D8u);
}
// the write-trace hooks below only matter with their env vars set;
// one cached test keeps them off the hot slow path.
bool mem_trace_enabled() {
    static const bool enabled =
        NWII_CACHED_GETENV("NWIIU_COLOR_TABLE_TRACE") != nullptr ||
        NWII_CACHED_GETENV("NWIIU_FS_TRACE") != nullptr ||
        NWII_CACHED_GETENV("NWIIU_POOL_TRACE") != nullptr ||
        NWII_CACHED_GETENV("NWIIU_MATRIX_TRACE") != nullptr;
    return enabled;
}
void trace_color_table_write(uint32_t address, uint64_t size, uint32_t pc) {
    static const bool enabled =
        NWII_CACHED_GETENV("NWIIU_COLOR_TABLE_TRACE") != nullptr;
    static uint32_t count = 0;
    static uint32_t low_count = 0;
    constexpr uint64_t kWatchStart = 0x4DEACB80u;
    constexpr uint64_t kWatchEnd = 0x4DEACBDCu;
    const uint64_t end = static_cast<uint64_t>(address) + size;
    if (enabled && pc != 0xC0004488u && address < kWatchEnd &&
        end > kWatchStart && count++ < 512) {
        std::fprintf(stderr,
                     "COLOR_OBJECT_WRITE pc=%08X address=%08X size=%llu\n",
                     pc, address, static_cast<unsigned long long>(size));
    }
    if (enabled && address < 0x200u && end > 0 && low_count++ < 512) {
        std::fprintf(stderr,
                     "COLOR_LOW_WRITE pc=%08X address=%08X size=%llu\n",
                     pc, address, static_cast<unsigned long long>(size));
    }
}
void trace_common_bfres_write(uint32_t address, uint32_t width,
                              uint64_t value, uint32_t pc) {
    static uint32_t count = 0;
    constexpr uint64_t kWatchStart = 0x3AA9A430u;
    constexpr uint64_t kWatchEnd = 0x3AA9A460u;
    const uint64_t end = static_cast<uint64_t>(address) + width;
    if (NWII_CACHED_GETENV("NWIIU_FS_TRACE") != nullptr && address < kWatchEnd &&
        end > kWatchStart && count++ < 128) {
        std::fprintf(stderr,
                     "COMMON_BFRES_WRITE pc=%08X address=%08X width=%u value=%016llX\n",
                     pc, address, width,
                     static_cast<unsigned long long>(value));
    }
}
}

GuestFault::GuestFault(std::string reason, uint32_t address, uint32_t width,
                       uint32_t pc, MemoryAccess access)
    : std::runtime_error(std::move(reason)), address(address), width(width),
      pc(pc), access(access) {}

namespace {
// Shared never-written, all-zero attribute table for memories without an arena.
const uint8_t* zero_attr_table() {
    static const std::vector<uint8_t> table(uint64_t{1} << 20, 0);
    return table.data();
}
bool trace_env_set() {
    // Read at construction (not cached) so a test can toggle it per memory.
    return std::getenv("NWIIU_CS_SYNC_TRACE") != nullptr ||
           std::getenv("NWIIU_COLOR_TABLE_TRACE") != nullptr ||
           std::getenv("NWIIU_FS_TRACE") != nullptr ||
           std::getenv("NWIIU_POOL_TRACE") != nullptr ||
           std::getenv("NWIIU_MATRIX_TRACE") != nullptr;
}
constexpr uint64_t kArenaBytes = (uint64_t{1} << 32) + (uint64_t{1} << 20);
static_assert(kArenaBytes == kArenaReserveBytes, "memory_commit.h kArenaReserveBytes");
// nxover: the paged store's common case without a call. A legacy (no arena) memory, no access watch, a page fully
// covered by one mapping that permits the access and an access inside that page: exactly the early return of check()
// (read_touch is a no-op without an arena), so the slow accessors can load the page pointer and do the access
// themselves instead of calling check(), read_touch() and page() (GCC -Os keeps all three out of line: three calls per
// guest load on a Switch NRO, where every guest access lands here). `base` = the backing page (null = never written).
template <unsigned W>
NWII_FORCE_INLINE bool legacy_fast(const std::atomic<uint8_t>* perms, const std::atomic<uint8_t*>* table,
                                   uint32_t address, uint8_t need, uint8_t*& base) {
    if constexpr (W > 1) {
        if ((address & 0xFFFu) > 0x1000u - W) return false;
    }
    const uint8_t perm = perms[address >> 12].load(std::memory_order_relaxed);
    if ((perm & 0x80u) != 0 || (perm & need) == 0) return false;
    base = table[address >> 12].load(std::memory_order_acquire);
    return true;
}
}  // namespace

void set_arena_commit_hooks(const ArenaCommitHooks& hooks) { g_commit_hooks = hooks; }

bool declare_host_only_range(uint32_t address, uint64_t size) {
    const uint64_t end = uint64_t{address} + size;
    if (size == 0 || end > (uint64_t{1} << 32)) return false;
    size_t n = g_host_only_n.load(std::memory_order_acquire);
    GuestRange next[kMaxHostOnlyRanges + 1];
    size_t m = 0;
    uint64_t lo = address, hi = end;
    bool placed = false;
    for (size_t i = 0; i < n; ++i) {
        const uint64_t a = g_host_only[i].address, b = a + g_host_only[i].size;
        if (b < lo || a > hi) {  // disjoint and not touching
            if (!placed && a > hi) {
                next[m++] = {static_cast<uint32_t>(lo), hi - lo};
                placed = true;
            }
            next[m++] = g_host_only[i];
        } else {  // overlapping or adjacent: merge into the new range
            lo = std::min(lo, a);
            hi = std::max(hi, b);
        }
    }
    if (!placed) next[m++] = {static_cast<uint32_t>(lo), hi - lo};
    if (m > kMaxHostOnlyRanges) return false;
    for (size_t i = 0; i < m; ++i) g_host_only[i] = next[i];
    g_host_only_n.store(m, std::memory_order_release);
    return true;
}

bool host_only_overlaps(uint32_t address, uint64_t size) { return size != 0 && overlaps_host_only(address, size); }

size_t host_only_ranges(GuestRange* out, size_t max) {
    const size_t n = g_host_only_n.load(std::memory_order_acquire);
    for (size_t i = 0; i < n && i < max; ++i) out[i] = g_host_only[i];
    return n;
}

void clear_host_only_ranges() { g_host_only_n.store(0, std::memory_order_release); }
const ArenaCommitHooks& arena_commit_hooks() { return g_commit_hooks; }

ArenaCheckOnly::ArenaCheckOnly() : previous_(t_check_only) { t_check_only = true; }
ArenaCheckOnly::~ArenaCheckOnly() { t_check_only = previous_; }

ArenaCommitStats arena_commit_stats() {
    ArenaCommitStats out;
    out.validate_commits = g_validate_commits.load(std::memory_order_relaxed);
    out.validate_bytes = g_validate_bytes.load(std::memory_order_relaxed);
    out.touch_commits = g_touch_commits.load(std::memory_order_relaxed);
    out.check_only_skips = g_check_only_skips.load(std::memory_order_relaxed);
    out.check_only_skipped_bytes = g_check_only_skipped_bytes.load(std::memory_order_relaxed);
    out.largest_validate = g_largest_validate.load(std::memory_order_relaxed);
    return out;
}

void reset_arena_commit_stats() {
    for (auto* c : {&g_validate_commits, &g_validate_bytes, &g_touch_commits, &g_check_only_skips,
                    &g_check_only_skipped_bytes, &g_largest_validate})
        c->store(0, std::memory_order_relaxed);
    g_big_lines.store(0, std::memory_order_relaxed);
}

GmemMode GuestMemory::mode_from_env() {
    const char* v = std::getenv("NWIIU_GMEM_FAST");
    if (v == nullptr || v[0] == '\0' || std::strcmp(v, "0") == 0) {
        return GmemMode::legacy;
    }
    if (std::strcmp(v, "arena") == 0) {
        return GmemMode::arena;
    }
    return GmemMode::fast;
}

void GuestMemory::init_store(GmemMode mode) {
    mode_ = mode;
    trace_on_ = trace_env_set();
    fast_attr_ = const_cast<uint8_t*>(zero_attr_table());
    if (mode != GmemMode::legacy) {
        void* base = ::mmap(nullptr, kArenaBytes, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
        if (base != MAP_FAILED) {
            arena_ = static_cast<uint8_t*>(base);
            if (g_commit_hooks.created != nullptr) g_commit_hooks.created(base, kArenaBytes);
            fast_attr_ = arena_;
            fast_bits_ = mode == GmemMode::fast && !trace_env_set();
            const char* touch = std::getenv("NWIIU_GMEM_READ_TOUCH");
            read_touch_ = fast_bits_ && touch != nullptr && touch[0] == '1';
            const char* merge = std::getenv("NWIIU_GMEM_MERGE_PAGES");
            merge_pages_ = merge != nullptr && merge[0] == '1';
        }
    }
    if (arena_ == nullptr) {
        mode_ = GmemMode::legacy;
        // A homebrew loader need not expose a physical-map resource. Preserve
        // the paged store and allow a single checked scalar access on a hit.
        const char* sparse = std::getenv("NWIIU_SPARSE_FAST");
        sparse_bits_ = !trace_on_ && sparse && std::strcmp(sparse, "1") == 0;
        page_table_.reset(new std::atomic<uint8_t*>[uint64_t{1} << 20]());
    }
}

GuestMemory::GuestMemory() {
    init_store(mode_from_env());
    page_perm_.reset(new std::atomic<uint8_t>[uint64_t{1} << 20]());
}

GuestMemory::GuestMemory(GmemMode mode) {
    init_store(mode);
    page_perm_.reset(new std::atomic<uint8_t>[uint64_t{1} << 20]());
}

GuestMemory::GuestMemory(GuestMemoryCallbacks callbacks)
    : callbacks_(callbacks) {
    trace_on_ = trace_env_set();  // nxover: the write*_slow trace hooks are gated on it (external memories too)
    fast_attr_ = const_cast<uint8_t*>(zero_attr_table());
    page_table_.reset(new std::atomic<uint8_t*>[uint64_t{1} << 20]());
    page_perm_.reset(new std::atomic<uint8_t>[uint64_t{1} << 20]());
    if (callbacks.read8 == nullptr || callbacks.read16 == nullptr ||
        callbacks.read32 == nullptr || callbacks.read64 == nullptr ||
        callbacks.write8 == nullptr || callbacks.write16 == nullptr ||
        callbacks.write32 == nullptr || callbacks.write64 == nullptr ||
        callbacks.read_bytes == nullptr || callbacks.write_bytes == nullptr) {
        throw std::invalid_argument("incomplete guest memory callbacks");
    }
    // Only adopt a mapping that spans the whole 32-bit guest space; a partial
    // one would need a per-access bounds check and defeat the fast path.
    // pmgmem: with the Color Splash sync trace on, the flat mapping is not
    // adopted so every store reaches write*_slow (which carries the trace).
    if (callbacks.flat_base != nullptr &&
        callbacks.flat_size >= (uint64_t{1} << 32) &&
        std::getenv("NWIIU_CS_SYNC_TRACE") == nullptr) {
        flat_base_ = callbacks.flat_base;
    }
}

void GuestMemory::map(uint32_t address, uint32_t size,
                      MemoryPermissions permissions,
                      std::span<const uint8_t> initial) {
    if (external()) {
        throw std::logic_error("cannot map callback-backed guest memory");
    }
    if (size == 0) {
        throw std::runtime_error("zero-sized memory map");
    }
    const uint64_t end = static_cast<uint64_t>(address) + size;
    if (end > uint64_t{1} << std::numeric_limits<uint32_t>::digits) {
        throw std::runtime_error("memory map wraps address space");
    }
    if (initial.size() > size) {
        throw std::runtime_error("initial data exceeds memory map");
    }
    const std::lock_guard map_lock(map_mutex_);
    // check_mapping() holds this mutex when it reads the vector. Full pages
    // use the atomic permission cache below and do not need the vector.
    if (mappings_.capacity() < 1024) {
        mappings_.reserve(1024);
    }
    const auto next = std::lower_bound(
        mappings_.begin(), mappings_.end(), address,
        [](const Mapping& mapping, uint32_t value) {
            return mapping.address < value;
        });
    const auto describe = [&](const Mapping& other) {
        char text[128];
        std::snprintf(text, sizeof(text),
                      "overlapping memory map: new 0x%08X+0x%X vs 0x%08X+0x%X",
                      address, size, other.address, other.size);
        return std::string(text);
    };
    if (next != mappings_.end() && end > next->address) {
        throw std::runtime_error(describe(*next));
    }
    if (next != mappings_.begin()) {
        const auto& previous = *(next - 1);
        const uint64_t previous_end =
            static_cast<uint64_t>(previous.address) + previous.size;
        if (previous_end > address) {
            throw std::runtime_error(describe(previous));
        }
    }

    mappings_.insert(next, Mapping{address, size, permissions});
    // nxm1/nxmem: policy map backs the whole mapping now (Horizon window); policy touch backs it on first use.
    if (arena_ != nullptr && g_commit_hooks.commit != nullptr && g_commit_hooks.policy == ArenaCommitPolicy::map) {
        commit_guest(arena_, address, size);
    } else if (arena_ != nullptr && hybrid_policy()) {
        // nxfaultheap: policy hybrid backs the mapping except its host-only parts (those follow policy touch).
        split_host_only(address, size, false, [&](uint64_t lo, uint64_t bytes) { commit_guest(arena_, lo, bytes); });
    }
    // nxfault: the marking needs the permissions below; done after the permission loop (fault_marked).
    const bool fault_mark = fault_on() && arena_ != nullptr;
    if (page_perm_ != nullptr) {
        const uint8_t bits = (permissions.readable ? 1u : 0u) |
                             (permissions.writable ? 2u : 0u) |
                             (permissions.executable ? 4u : 0u);
        for (uint64_t pg = address >> 12; pg <= (end - 1) >> 12; ++pg) {
            const bool full = (pg << 12) >= address &&
                              ((pg + 1) << 12) <= end;
            page_perm_[pg].store(full ? bits : uint8_t{0x80},
                                 std::memory_order_relaxed);
            if (!full && arena_active()) {
                cnt::add(cnt::k_attr_atomic);
                __atomic_fetch_and(&arena_[pg],
                                   static_cast<uint8_t>(~(kFastRead | kFastWrite | kFastExecute |
                                                          kSpanRead | kSpanWrite)),
                                   __ATOMIC_RELAXED);
                if (pg > 0) {  // nxspeed: the page before no longer spans into this one
                    cnt::add(cnt::k_attr_atomic);
                    __atomic_fetch_and(&arena_[pg - 1], static_cast<uint8_t>(~(kSpanRead | kSpanWrite)),
                                       __ATOMIC_RELAXED);
                }
            }
        }
        // nxguest NWIIU_GMEM_MERGE_PAGES=1: an edge page that adjacent mappings now cover completely with the same
        // permissions is a full page again (permission cache + fast bits), instead of every access to it taking
        // the slow path and the mapping search (guest heaps mapped in pieces).
        if (merge_pages_) {
            for (const uint64_t pg : {uint64_t{address >> 12}, uint64_t{(end - 1) >> 12}}) {
                const uint8_t covered = page_covered_bits(static_cast<uint32_t>(pg));
                if (covered == 0x80) continue;
                page_perm_[pg].store(covered, std::memory_order_relaxed);
                if (arena_active() && (arena_[pg] & kTouched) != 0) touch_page(static_cast<uint32_t>(pg));
            }
        }
    }
    if (fault_mark) visit_bytes(address, size, 0, fault::FaultMapped{});
    for (std::size_t copied = 0; copied < initial.size();) {
        const uint32_t current = address + static_cast<uint32_t>(copied);
        const auto count = std::min<std::size_t>(
            initial.size() - copied, kPageSize - (current & (kPageSize - 1)));
        std::copy_n(initial.data() + copied, count, page(current));
        copied += count;
    }
}

// nxfault: after map() in fault mode (called before the initial copy would be too early for the fast bits, so map()
// calls it right after its permission loop). Backed pages of the new mapping get kTouched (+ fast bits):
//   no commit hook (Mac/Linux arena, all backed)  -> every page of the mapping;
//   policy map (committed whole by map())          -> the committed granules;
//   policy touch                                   -> pages already backed (an earlier commit of their granule).
template <>
bool GuestMemory::visit_bytes<fault::FaultMapped>(uint32_t address, uint64_t size, uint32_t,
                                                  fault::FaultMapped&&) const {
    if (!fault_on() || arena_ == nullptr || size == 0) return false;
    auto* self = const_cast<GuestMemory*>(this);
    if (g_commit_hooks.commit == nullptr) {
        const uint64_t last = (uint64_t{address} + size - 1) >> 12;
        for (uint64_t pg = address >> 12; pg <= last; ++pg) self->touch_page(static_cast<uint32_t>(pg));
        return true;
    }
    if (g_commit_hooks.policy == ArenaCommitPolicy::map) {
        return visit_bytes(address, size, 0, fault::FaultCommitted{});
    }
    const auto touched_only = [&](uint64_t lo, uint64_t bytes) {
        const uint64_t last = (lo + bytes - 1) >> 12;
        for (uint64_t pg = lo >> 12; pg <= last; ++pg) {
            if ((__atomic_load_n(&arena_[pg], __ATOMIC_ACQUIRE) & kTouched) != 0)
                self->touch_page(static_cast<uint32_t>(pg));
        }
    };
    if (g_commit_hooks.policy == ArenaCommitPolicy::hybrid) {
        // nxfaultheap: committed parts as policy map, host-only parts as policy touch.
        split_host_only(address, size, false, [&](uint64_t lo, uint64_t bytes) {
            visit_bytes(static_cast<uint32_t>(lo), bytes, 0, fault::FaultCommitted{});
        });
        split_host_only(address, size, true, touched_only);
        return true;
    }
    touched_only(address, size);
    return true;
}

// nxfault: [address, address + size) was just backed by the commit hook, which backs whole granules
// (ArenaCommitHooks::granule, aligned on the arena base = attribute table start). In fault mode every page of
// those granules becomes touched: generated code may now write any of them directly, and a checked reader of an
// untouched page would read zeros (page() == nullptr) instead of the written bytes.
template <>
bool GuestMemory::visit_bytes<fault::FaultCommitted>(uint32_t address, uint64_t size, uint32_t,
                                                     fault::FaultCommitted&&) const {
    if (!fault_on() || arena_ == nullptr || size == 0) return false;
    auto* self = const_cast<GuestMemory*>(this);
    uint64_t granule = g_commit_hooks.granule;
    if (granule == 0 || (granule & (kPageSize - 1)) != 0) {
        static std::atomic<bool> said{false};
        if (!said.exchange(true))
            std::fprintf(stderr, "nxfault: commit hook without a granule size: assuming 2 MiB\n");
        granule = uint64_t{2} << 20;
    }
    const uint64_t lo = (kAttrBytes + uint64_t{address}) / granule * granule;
    const uint64_t hi = (kAttrBytes + uint64_t{address} + size + granule - 1) / granule * granule;
    const uint64_t first = lo < kAttrBytes ? 0 : lo - kAttrBytes;
    const uint64_t end = std::min<uint64_t>(hi - kAttrBytes, uint64_t{1} << 32);
    faultcensus::g_mark_passes.fetch_add((hi - lo) / granule, std::memory_order_relaxed);
    const bool outer = t_fault_marking;
    t_fault_marking = true;
    for (uint64_t pg = first >> 12; pg < (end + kPageSize - 1) >> 12; ++pg) {
        cnt::add(cnt::k_mark_pages);  // nxcnt
        // Mapped pages again too: map() may have set their permissions after an earlier marking (fast bits).
        if ((__atomic_load_n(&arena_[pg], __ATOMIC_ACQUIRE) & kTouched) == 0 ||
            page_perm_[pg].load(std::memory_order_relaxed) != 0)
            self->touch_page(static_cast<uint32_t>(pg));
    }
    t_fault_marking = outer;
    return true;
}

// nxfault slow read (fault_access.cpp fault_readN): the page of a mapped, readable guest address that nobody
// backed yet is backed now (its whole granule, marked touched), so the next access from generated code is direct
// instead of another abort. Without this a read of never-written memory would fault every time.
template <>
bool GuestMemory::visit_bytes<fault::FaultTouch>(uint32_t address, uint64_t size, uint32_t,
                                                 fault::FaultTouch&&) const {
    if (!fault_on() || arena_ == nullptr || size == 0 || uint64_t{address} + size > (uint64_t{1} << 32)) return false;
    bool any = false;
    const uint64_t last = (uint64_t{address} + size - 1) >> 12;
    for (uint64_t pg = address >> 12; pg <= last; ++pg) {
        if ((__atomic_load_n(&arena_[pg], __ATOMIC_ACQUIRE) & kTouched) != 0) continue;
        const uint8_t perm = page_perm_[pg].load(std::memory_order_relaxed);
        if (perm == 0) continue;  // not mapped at all: the checked accessor faults
        const_cast<GuestMemory*>(this)->touch_page(static_cast<uint32_t>(pg));
        any = true;
    }
    return any;
}

// nxfault: switch this memory to fault-mode coherence (fault_table.h activate). False = no arena (the paged store
// cannot serve unchecked accesses at all).
template <>
bool GuestMemory::visit_bytes<fault::FaultActivate>(uint32_t, uint64_t, uint32_t, fault::FaultActivate&&) const {
    if (arena_ == nullptr || external() || flat_base_ != nullptr) return false;
    fault::g_fault_mode.store(true, std::memory_order_relaxed);
    std::vector<Mapping> mappings;
    {
        const std::lock_guard map_lock(map_mutex_);
        mappings = mappings_;
    }
    if (g_commit_hooks.commit == nullptr || g_commit_hooks.policy == ArenaCommitPolicy::map) {
        for (const Mapping& m : mappings) visit_bytes(m.address, m.size, 0, fault::FaultMapped{});
        return true;
    }
    uint64_t pg_lo = 0, pg_hi = uint64_t{1} << 20;
    if (g_commit_hooks.policy == ArenaCommitPolicy::hybrid) {
        // nxfaultheap: the committed parts of every mapping as policy map; then the host-only ranges as policy
        // touch below (granules already backed by an earlier first use are marked whole).
        for (const Mapping& m : mappings) visit_bytes(m.address, m.size, 0, fault::FaultMapped{});
        GuestRange r[kMaxHostOnlyRanges];
        const size_t n = std::min(host_only_ranges(r, kMaxHostOnlyRanges), kMaxHostOnlyRanges);
        if (n == 0) return true;
        pg_lo = r[0].address >> 12;
        pg_hi = (uint64_t{r[n - 1].address} + r[n - 1].size + kPageSize - 1) >> 12;
    }
    // Policy touch: every granule holding a touched page is backed; mark the rest of it.
    uint64_t granule = g_commit_hooks.granule != 0 ? g_commit_hooks.granule : uint64_t{2} << 20;
    for (uint64_t pg = pg_lo; pg < pg_hi; ++pg) {
        if ((__atomic_load_n(&arena_[pg], __ATOMIC_ACQUIRE) & kTouched) == 0) continue;
        visit_bytes(static_cast<uint32_t>(pg << 12), kPageSize, 0, fault::FaultCommitted{});
        const uint64_t next = ((kAttrBytes + (pg << 12)) / granule + 1) * granule;  // first page of the next granule
        if (next <= kAttrBytes) continue;
        pg = std::max<uint64_t>(pg, ((next - kAttrBytes) >> 12) - 1);
    }
    return true;
}

uint64_t GuestMemory::mapped_bytes() const {
    const std::lock_guard map_lock(map_mutex_);
    uint64_t total{};
    for (const auto& mapping : mappings_) {
        total += mapping.size;
    }
    return total;
}

uint64_t GuestMemory::resident_bytes() const {
    return resident_pages_.load(std::memory_order_relaxed) * kPageSize;
}

void GuestMemory::check(uint32_t address, uint32_t width, uint32_t pc,
                        MemoryAccess access, bool check_permissions) const {
    if (external()) {
        return;
    }
    if (g_watch_fn != nullptr) watch_hit(arena_, address, width, pc, access);  // sogpu
    if (check_permissions && page_perm_ != nullptr) {
        const uint8_t perm =
            page_perm_[address >> 12].load(std::memory_order_relaxed);
        const uint8_t need = access == MemoryAccess::read    ? 1u
                             : access == MemoryAccess::write ? 2u
                                                             : 4u;
        if ((perm & 0x80u) == 0 && (perm & need) != 0 &&
            ((static_cast<uint64_t>(address) + width - 1) >> 12) ==
                (address >> 12)) {
            return;
        }
    }
    const std::lock_guard map_lock(map_mutex_);
    check_mapping(address, width, pc, access, check_permissions);
}

namespace {
struct MapCache {
    const GuestMemory* memory{};
    size_t index{};
};
MapCache& map_cache_tls() {
    static thread_local MapCache c;
    return c;
}
[[gnu::noinline]] MapCache& map_cache_claim(int s) {
    MapCache* c = &map_cache_tls();
    fasttls::set(s, c);
    return *c;
}
[[gnu::always_inline]] inline MapCache& map_cache() {
    const int s = g_map_cache_slot.load(std::memory_order_relaxed);
    if (s >= 0) {
        if (void* p = fasttls::get(s)) return *static_cast<MapCache*>(p);
        return map_cache_claim(s);
    }
    return map_cache_tls();
}
}  // namespace

bool enable_fast_map_cache() {
    if (g_map_cache_slot.load(std::memory_order_relaxed) >= 0) return true;
    const int s = fasttls::alloc();
    if (s < 0) return false;
    g_map_cache_slot.store(s, std::memory_order_relaxed);
    return true;
}

void GuestMemory::check_mapping(uint32_t address, uint32_t width, uint32_t pc,
                                MemoryAccess access,
                                bool check_permissions) const {
    const uint64_t end = static_cast<uint64_t>(address) + width;
    // nxswhd49 NWIIU_NX_FAST_TLS2: the per-thread mapping cache through a libnx user TLS slot (no TLS call)
    MapCache& mc = map_cache();
    const GuestMemory*& cached_memory = mc.memory;
    size_t& cached_index = mc.index;
    if (cached_memory == this && cached_index < mappings_.size()) {
        const auto& cached = mappings_[cached_index];
        const uint64_t cached_end =
            static_cast<uint64_t>(cached.address) + cached.size;
        if (address >= cached.address && end <= cached_end) {
            if (check_permissions && !permits(cached.permissions, access)) {
                throw GuestFault("guest memory permission fault", address,
                                 width, pc, access);
            }
            return;
        }
    }

    auto next = std::lower_bound(
        mappings_.begin(), mappings_.end(), address,
        [](const Mapping& mapping, uint32_t value) {
            return mapping.address < value;
        });
    if (next == mappings_.end() || next->address != address) {
        if (next == mappings_.begin()) {
            throw GuestFault("unmapped guest memory access", address, width, pc,
                             access);
        }
        --next;
    }

    const uint64_t mapping_end =
        static_cast<uint64_t>(next->address) + next->size;
    if (address < next->address || end > mapping_end) {
        throw GuestFault("out-of-bounds guest memory access", address, width,
                         pc, access);
    }
    cached_memory = this;
    cached_index = static_cast<size_t>(next - mappings_.begin());
    if (check_permissions && !permits(next->permissions, access)) {
        throw GuestFault("guest memory permission fault", address, width, pc,
                         access);
    }
}

void GuestMemory::validate_slow(uint32_t address, uint32_t width, uint32_t pc,
                                MemoryAccess access) const {
    if (fault_on()) faultcensus::g_validate_slow.fetch_add(1, std::memory_order_relaxed);
    check(address, width, pc, access);
    // nxmem: the caller dereferences the arena next; back the bytes first (policy touch).
    if (arena_ != nullptr && access != MemoryAccess::execute && commit_on_touch(address, width)) {
        if (!fault_on()) {
            commit_validated(arena_, address, width, pc);  // pmwin accounting
        } else if (narrow_to_untouched(arena_, kTouched, address, width)) {  // nxtouchfix
            if (commit_validated(arena_, address, width, pc))  // pmwin: check-only scopes back nothing
                visit_bytes(address, width, 0, fault::FaultCommitted{});  // nxfault
        }
    }
}

void GuestMemory::validate_range_slow(uint32_t address, uint32_t size,
                                      uint32_t pc, MemoryAccess access) const {
    cnt::add(cnt::k_vrange_slow);  // nxcnt
    if (fault_on()) faultcensus::g_validate_slow.fetch_add(1, std::memory_order_relaxed);
    if (external()) {
        return;
    }
    if (size == 0) {
        return;
    }
    if (g_watch_fn != nullptr && uint64_t{address} + size <= (uint64_t{1} << 32))
        watch_hit(arena_, address, size, pc, access);  // sogpu

    const uint64_t end = static_cast<uint64_t>(address) + size;
    if (end > uint64_t{1} << std::numeric_limits<uint32_t>::digits) {
        throw GuestFault("out-of-bounds guest memory access", address, size, pc,
                         access);
    }

    auto mapping = std::upper_bound(
        mappings_.begin(), mappings_.end(), address,
        [](uint32_t value, const Mapping& candidate) {
            return value < candidate.address;
        });
    if (mapping == mappings_.begin()) {
        throw GuestFault("unmapped guest memory access", address, size, pc,
                         access);
    }
    --mapping;

    uint64_t current = address;
    while (current < end) {
        const uint64_t mapping_end =
            static_cast<uint64_t>(mapping->address) + mapping->size;
        if (current < mapping->address || current >= mapping_end) {
            throw GuestFault("out-of-bounds guest memory access", address,
                             size, pc, access);
        }
        if (!permits(mapping->permissions, access)) {
            throw GuestFault("guest memory permission fault", address, size,
                             pc, access);
        }

        current = std::min(end, mapping_end);
        if (current == end) {
            // nxmem: the range is valid and the caller dereferences the arena next (policy touch: back it).
            if (arena_ != nullptr && access != MemoryAccess::execute && commit_on_touch(address, size)) {
                if (!fault_on()) {
                    commit_validated(arena_, address, size, pc);  // pmwin accounting
                } else if (narrow_to_untouched(arena_, kTouched, address, size)) {  // nxtouchfix
                    if (commit_validated(arena_, address, size, pc))  // pmwin: check-only scopes back nothing
                        visit_bytes(address, size, 0, fault::FaultCommitted{});  // nxfault
                }
            }
            return;
        }
        ++mapping;
        if (mapping == mappings_.end() || mapping->address != current) {
            throw GuestFault("out-of-bounds guest memory access", address,
                             size, pc, access);
        }
    }
}

const uint8_t* GuestMemory::page(uint32_t address) const {
    if (arena_ != nullptr) {
        if ((arena_[address >> 12] & kTouched) == 0) {
            return nullptr;
        }
        return arena_ + kAttrBytes + address;
    }
    const uint8_t* base =
        page_table_[address >> 12].load(std::memory_order_acquire);
    if (base == nullptr) {
        return nullptr;
    }
    return base + (address & (kPageSize - 1));
}

void set_guest_watch_quiet(bool quiet) { t_watch_quiet = quiet; }

void set_guest_access_watch(GuestAccessWatchFn fn, void* ctx) {
    g_watch_ctx = ctx;
    g_watch_fn = fn;
}

template <>
bool GuestMemory::visit_bytes<WatchPages>(uint32_t address, uint64_t size, uint32_t, WatchPages&&) const {
    if (arena_ == nullptr || flat_base_ != nullptr || external() || size == 0 ||
        uint64_t{address} + size > (uint64_t{1} << 32)) {
        return false;
    }
    // nxfault: generated code of a fault build never tests a page, so a watch would silently miss its accesses.
    if (fault_on()) {
        static std::atomic<bool> said{false};
        if (!said.exchange(true))
            std::fprintf(stderr, "nxfault: page watches refused (fault-codegen image: unchecked accesses)\n");
        return false;
    }
    const uint64_t last = (uint64_t{address} + size - 1) >> 12;
    for (uint64_t pg = address >> 12; pg <= last; ++pg) {
        cnt::add(cnt::k_attr_atomic);
        __atomic_fetch_or(&arena_[pg], kWatchPage, __ATOMIC_RELAXED);
        cnt::add(cnt::k_attr_atomic);
        __atomic_fetch_and(&arena_[pg], static_cast<uint8_t>(~(kFastRead | kFastWrite | kSpanRead | kSpanWrite)),
                           __ATOMIC_RELEASE);
        // nxbest: a span bit on the page before says "this page is fast too": drop it as well.
        if (pg > 0)
            cnt::add(cnt::k_attr_atomic);
            __atomic_fetch_and(&arena_[pg - 1], static_cast<uint8_t>(~(kSpanRead | kSpanWrite)), __ATOMIC_RELEASE);
    }
    return true;
}

template <>
bool GuestMemory::visit_bytes<PageWatched>(uint32_t address, uint64_t, uint32_t, PageWatched&&) const {
    return arena_ != nullptr && (__atomic_load_n(&arena_[address >> 12], __ATOMIC_RELAXED) & kWatchPage) != 0;
}

void GuestMemory::read_touch(uint32_t address) const {
    if (!read_touch_ || arena_ == nullptr) return;
    const uint32_t page_index = address >> 12;
    if ((arena_[page_index] & kTouched) != 0) return;
    const uint8_t perm = page_perm_[page_index].load(std::memory_order_relaxed);
    if ((perm & 0x80u) != 0 || (perm & 1u) == 0) return;
    const_cast<GuestMemory*>(this)->touch_page(page_index);
}

uint8_t GuestMemory::page_covered_bits(uint32_t page_index) const {
    const uint64_t start = uint64_t{page_index} << 12, stop = start + kPageSize;
    auto it = std::upper_bound(mappings_.begin(), mappings_.end(), start,
                               [](uint64_t value, const Mapping& m) { return value < m.address; });
    if (it == mappings_.begin()) return 0x80;
    --it;
    uint64_t cursor = start;
    int bits = -1;
    for (; it != mappings_.end() && cursor < stop; ++it) {
        if (it->address > cursor || uint64_t{it->address} + it->size <= cursor) return 0x80;
        const int b = (it->permissions.readable ? 1 : 0) | (it->permissions.writable ? 2 : 0) |
                      (it->permissions.executable ? 4 : 0);
        if (bits >= 0 && b != bits) return 0x80;
        bits = b;
        cursor = uint64_t{it->address} + it->size;
    }
    return cursor >= stop && bits >= 0 ? static_cast<uint8_t>(bits) : uint8_t{0x80};
}

int GuestMemory::miss_class(uint32_t address, uint32_t width, bool write) const {
    const uint8_t attr = fast_attr_[address >> 12];
    if ((address & (kPageSize - 1)) + width > kPageSize) return 4;
    if (arena_ != nullptr && (attr & kTouched) == 0) return 1;
    if ((attr & (write ? kFastWrite : kFastRead)) == 0) return 2;
    // 3 (fast page, no span bit) only before the in-page fallback of fast_span_ok; kept for old logs.
    return 0;
}

void GuestMemory::touch_page(uint32_t page_index) {
    if (fault_on()) faultcensus::g_touch_pages.fetch_add(1, std::memory_order_relaxed);
    // nxmem: a touched page is dereferenced through the arena from now on (fast bits, page()): back it first.
    if (!t_fault_marking && (__atomic_load_n(&arena_[page_index], __ATOMIC_ACQUIRE) & kTouched) == 0 &&
        commit_on_touch(uint64_t{page_index} << 12, kPageSize)) {
        commit_guest(arena_, uint64_t{page_index} << 12, kPageSize);
        g_touch_commits.fetch_add(1, std::memory_order_relaxed);
        if (fault_on()) visit_bytes(page_index << 12, kPageSize, 0, fault::FaultCommitted{});  // nxfault
    }
    uint8_t bits = kTouched;
    if (fast_bits_ && (arena_[page_index] & kWatchPage) == 0) {
        const uint8_t perm = page_perm_[page_index].load(std::memory_order_relaxed);
        if ((perm & 0x80u) == 0) {
            bits |= ((perm & 1u) ? kFastRead : 0) | ((perm & 2u) ? kFastWrite : 0) |
                    ((perm & 4u) ? kFastExecute : 0);
        }
    }
    // nxresolves2: a page that already holds every bit (the steady state of render-thread writes: stream-out
    // landing, readbacks) needs no store. The read-modify-write on a byte other threads read plainly in
    // validate / fast paths was a TSan report (renderer_fake_gpu_test tsan_resolve SO case) and an atomic per
    // write; span bits never change here (the later-touched page of a pair sets both).
    if ((__atomic_load_n(&arena_[page_index], __ATOMIC_ACQUIRE) & bits) == bits) return;
    cnt::add(cnt::k_attr_atomic);
    const uint8_t old = __atomic_fetch_or(&arena_[page_index], bits,
                                          __ATOMIC_RELEASE);
    if ((old & kTouched) == 0) {
        resident_pages_.fetch_add(1, std::memory_order_relaxed);
    }
    // nxspeed: span bits (memory.h fast_ok): page p gets kSpanRead/kSpanWrite once p and p+1 are both fast.
    if ((bits & (kFastRead | kFastWrite)) != 0) {
        const auto span_of = [](uint8_t lo, uint8_t hi) {
            return static_cast<uint8_t>(((lo & hi & kFastRead) ? kSpanRead : 0) |
                                        ((lo & hi & kFastWrite) ? kSpanWrite : 0));
        };
        const uint8_t self = static_cast<uint8_t>(old | bits);
        if (page_index + 1u < (1u << 20)) {
            const uint8_t next = __atomic_load_n(&arena_[page_index + 1], __ATOMIC_ACQUIRE);
            if (const uint8_t sp = span_of(self, next)) cnt::add(cnt::k_attr_atomic), __atomic_fetch_or(&arena_[page_index], sp, __ATOMIC_RELEASE);
        }
        if (page_index > 0) {
            const uint8_t prev = __atomic_load_n(&arena_[page_index - 1], __ATOMIC_ACQUIRE);
            if (const uint8_t sp = span_of(prev, self)) cnt::add(cnt::k_attr_atomic), __atomic_fetch_or(&arena_[page_index - 1], sp, __ATOMIC_RELEASE);
        }
    }
}

void GuestMemory::mark_written(uint32_t address, uint32_t size) {
    // nxgen: checked_span writers (FS direct reads, lzma, scan copies) call this after their write
    wgen::note_write(address, size, wgen::kSrcMemWrite);
    mark_pages_written(address, size);
}

// nxgen2: the bulk writers (write_bytes, move_bytes, write_bytes_bulk, fill) already bump once through
// GenNoteWrite after the bytes land; calling mark_written there bumped a second time (before the copy).
void GuestMemory::mark_pages_written(uint32_t address, uint32_t size) {
    if (arena_ == nullptr || size == 0) {
        return;
    }
    const uint64_t last = (uint64_t{address} + size - 1) >> 12;
    for (uint64_t pg = address >> 12; pg <= last; ++pg) {
        touch_page(static_cast<uint32_t>(pg));
    }
}

uint8_t* GuestMemory::page(uint32_t address) {
    if (arena_ != nullptr) {
        if ((arena_[address >> 12] & kTouched) == 0) {
            touch_page(address >> 12);
        }
        return arena_ + kAttrBytes + address;
    }
    auto& slot = page_table_[address >> 12];
    uint8_t* base = slot.load(std::memory_order_acquire);
    if (base == nullptr) {
        auto* fresh = new (std::align_val_t{64}) uint8_t[kPageSize]();
        if (slot.compare_exchange_strong(base, fresh,
                                         std::memory_order_acq_rel,
                                         std::memory_order_acquire)) {
            base = fresh;
            resident_pages_.fetch_add(1, std::memory_order_relaxed);
        } else {
            ::operator delete[](fresh, std::align_val_t{64});
        }
    }
    return base + (address & (kPageSize - 1));
}

GuestMemory::~GuestMemory() {
    if (arena_ != nullptr) {
        ::munmap(arena_, kArenaBytes);
        arena_ = nullptr;
        return;
    }
    if (page_table_ == nullptr) {
        return;
    }
    for (uint64_t index = 0; index < (uint64_t{1} << 20); ++index) {
        if (uint8_t* base = page_table_[index].load(std::memory_order_relaxed)) {
            ::operator delete[](base, std::align_val_t{64});
        }
    }
}

GuestMemory::GuestMemory(GuestMemory&& other) noexcept
    : fast_attr_(other.fast_attr_), arena_(other.arena_), mode_(other.mode_),
      fast_bits_(other.fast_bits_), sparse_bits_(other.sparse_bits_), read_touch_(other.read_touch_), merge_pages_(other.merge_pages_),
      callbacks_(other.callbacks_),
      flat_base_(other.flat_base_),
      mappings_(std::move(other.mappings_)),
      page_table_(std::move(other.page_table_)),
      page_perm_(std::move(other.page_perm_)),
      resident_pages_(other.resident_pages_.load()) {
    trace_on_ = other.trace_on_;
    other.resident_pages_ = 0;
    other.arena_ = nullptr;
    other.fast_attr_ = const_cast<uint8_t*>(zero_attr_table());
    other.fast_bits_ = false;
}

GuestMemory& GuestMemory::operator=(GuestMemory&& other) noexcept {
    if (this != &other) {
        this->~GuestMemory();
        ::new (static_cast<void*>(this)) GuestMemory(std::move(other));
    }
    return *this;
}

bool GuestMemory::compare_exchange32(uint32_t address, uint32_t expected,
                                     uint32_t desired, uint32_t pc) {
    cnt::add(cnt::k_cas32);  // nxcnt: every guest stwcx.
    const auto failed = [](bool ok) {
        if (!ok) cnt::add(cnt::k_cas32_fail);
        return ok;
    };
    if (external()) {
        if (callbacks_.read32(callbacks_.context, address) != expected) {
            return failed(false);
        }
        callbacks_.write32(callbacks_.context, address, desired);
        return true;
    }
    uint8_t* bytes;
    if (flat_base_ != nullptr) {
        bytes = mutable_flat() + address;
    } else {
        check(address, 4, pc, MemoryAccess::write);
        bytes = page(address);
    }
    // Aligned by the caller (stwcx. faults on misalignment), so the word
    // never straddles a page and the host atomic is naturally aligned.
    auto* word = reinterpret_cast<uint32_t*>(bytes);
    uint32_t want = NWII_BSWAP32(expected);
    return failed(__atomic_compare_exchange_n(word, &want, NWII_BSWAP32(desired),
                                              false, __ATOMIC_SEQ_CST,
                                              __ATOMIC_SEQ_CST));
}

void GuestMemory::trace_sync_write(uint32_t address, uint32_t width,
                                   uint64_t value, uint32_t pc) {
    static const bool enabled =
        NWII_CACHED_GETENV("NWIIU_CS_SYNC_TRACE") != nullptr;
    if (!enabled) {
        return;
    }
    static uint32_t count = 0;
    const bool watched =
        (address >= 0x4DEA63E8u && address < 0x4DEA6490u) ||
        (address >= 0x1054CA80u && address < 0x1054CA90u) ||
        (address >= 0x2C5A234Cu && address < 0x2C5A2360u) ||
        (address >= 0x2C5A23C0u && address < 0x2C5A23D0u);
    if (watched && count++ < 512) {
        std::fprintf(stderr,
                     "CS_SYNC_WRITE pc=%08X address=%08X width=%u "
                     "value=%016llX\n",
                     pc, address, width,
                     static_cast<unsigned long long>(value));
    }
}

// hotcold NWII_HOT_LAYOUT: miss side of the one-test inline accessors.
uint8_t GuestMemory::read8_cold(uint32_t address, uint32_t pc) const {
    if (flat_base_ != nullptr) {
        return flat_base_[address];
    }
    return read8_slow(address, pc);
}
void GuestMemory::write8_cold(uint32_t address, uint8_t value, uint32_t pc) {
    if (flat_base_ != nullptr) {
        mutable_flat()[address] = value;
        return;
    }
    write8_slow(address, value, pc);
}
uint16_t GuestMemory::read16_cold(uint32_t address, uint32_t pc) const {
    if (flat_base_ != nullptr) {
        uint16_t raw;
        std::memcpy(&raw, flat_base_ + address, sizeof raw);
        return NWII_BSWAP16(raw);
    }
    return read16_slow(address, pc);
}
void GuestMemory::write16_cold(uint32_t address, uint16_t value, uint32_t pc) {
    if (flat_base_ != nullptr) {
        const uint16_t raw = NWII_BSWAP16(value);
        std::memcpy(mutable_flat() + address, &raw, sizeof raw);
        return;
    }
    write16_slow(address, value, pc);
}
uint32_t GuestMemory::read32_cold(uint32_t address, uint32_t pc) const {
    if (flat_base_ != nullptr) {
        uint32_t raw;
        std::memcpy(&raw, flat_base_ + address, sizeof raw);
        return NWII_BSWAP32(raw);
    }
    return read32_slow(address, pc);
}
void GuestMemory::write32_cold(uint32_t address, uint32_t value, uint32_t pc) {
    if (flat_base_ != nullptr) {
        const uint32_t raw = NWII_BSWAP32(value);
        std::memcpy(mutable_flat() + address, &raw, sizeof raw);
        return;
    }
    write32_slow(address, value, pc);
}
uint64_t GuestMemory::read64_cold(uint32_t address, uint32_t pc) const {
    if (flat_base_ != nullptr) {
        uint64_t raw;
        std::memcpy(&raw, flat_base_ + address, sizeof raw);
        return NWII_BSWAP64(raw);
    }
    return read64_slow(address, pc);
}
void GuestMemory::write64_cold(uint32_t address, uint64_t value, uint32_t pc) {
    if (flat_base_ != nullptr) {
        const uint64_t raw = NWII_BSWAP64(value);
        std::memcpy(mutable_flat() + address, &raw, sizeof raw);
        return;
    }
    write64_slow(address, value, pc);
}

uint8_t GuestMemory::read8_slow(uint32_t address, uint32_t pc) const {
    gmemcensus::count_read(1);
    if (sparse_bits_ && arena_ == nullptr && g_watch_fn == nullptr && !external() && page_perm_ != nullptr) {
        uint8_t* base = nullptr;
        if (legacy_fast<1>(page_perm_.get(), page_table_.get(), address, 1u, base))
            return base == nullptr ? 0 : base[address & (kPageSize - 1)];
    }
    if (external()) {
        return callbacks_.read8(callbacks_.context, address);
    }
    check(address, 1, pc, MemoryAccess::read);
    read_touch(address);
    const auto* bytes = page(address);
    return bytes == nullptr ? 0 : bytes[0];
}

uint16_t GuestMemory::read16_slow(uint32_t address, uint32_t pc) const {
    gmemcensus::count_read(2);
    if (sparse_bits_ && arena_ == nullptr && g_watch_fn == nullptr && !external() && page_perm_ != nullptr) {
        uint8_t* base = nullptr;
        if (legacy_fast<2>(page_perm_.get(), page_table_.get(), address, 1u, base)) {
            if (base == nullptr) return 0;
            uint16_t raw;
            std::memcpy(&raw, base + (address & (kPageSize - 1)), sizeof raw);
            return NWII_BSWAP16(raw);
        }
    }
    if (external()) {
        return callbacks_.read16(callbacks_.context, address);
    }
    check(address, 2, pc, MemoryAccess::read);
    read_touch(address);
    if ((address & (kPageSize - 1)) + 2 <= kPageSize) {
        // nxover: one load + byte reverse (same value as the old byte-by-byte assembly)
        const auto* bytes = page(address);
        if (bytes == nullptr) return 0;
        uint16_t raw;
        std::memcpy(&raw, bytes, sizeof raw);
        return NWII_BSWAP16(raw);
    }

    uint16_t value{};
    for (uint32_t index = 0; index < 2; ++index) {
        const auto* byte = page(address + index);
        value = static_cast<uint16_t>(value << 8 |
                                      (byte == nullptr ? 0 : byte[0]));
    }
    return value;
}

uint32_t GuestMemory::read32_slow(uint32_t address, uint32_t pc) const {
    gmemcensus::count_read(4);
    if (sparse_bits_ && arena_ == nullptr && g_watch_fn == nullptr && !external() && page_perm_ != nullptr) {
        uint8_t* base = nullptr;
        if (legacy_fast<4>(page_perm_.get(), page_table_.get(), address, 1u, base)) {
            if (base == nullptr) return 0;
            uint32_t raw;
            std::memcpy(&raw, base + (address & (kPageSize - 1)), sizeof raw);
            return NWII_BSWAP32(raw);
        }
    }
    if (external()) {
        return callbacks_.read32(callbacks_.context, address);
    }
    check(address, 4, pc, MemoryAccess::read);
    read_touch(address);
    if ((address & (kPageSize - 1)) + 4 <= kPageSize) {
        // nxover: one load + byte reverse (same value as the old byte-by-byte assembly)
        const auto* bytes = page(address);
        if (bytes == nullptr) return 0;
        uint32_t raw;
        std::memcpy(&raw, bytes, sizeof raw);
        return NWII_BSWAP32(raw);
    }

    uint32_t value{};
    for (uint32_t index = 0; index < 4; ++index) {
        const auto* byte = page(address + index);
        value = value << 8 | (byte == nullptr ? 0 : byte[0]);
    }
    return value;
}

uint64_t GuestMemory::read64_slow(uint32_t address, uint32_t pc) const {
    gmemcensus::count_read(8);
    if (sparse_bits_ && arena_ == nullptr && g_watch_fn == nullptr && !external() && page_perm_ != nullptr) {
        uint8_t* base = nullptr;
        if (legacy_fast<8>(page_perm_.get(), page_table_.get(), address, 1u, base)) {
            if (base == nullptr) return 0;
            uint64_t raw;
            std::memcpy(&raw, base + (address & (kPageSize - 1)), sizeof raw);
            return NWII_BSWAP64(raw);
        }
    }
    if (external()) {
        return callbacks_.read64(callbacks_.context, address);
    }
    check(address, 8, pc, MemoryAccess::read);
    read_touch(address);
    if ((address & (kPageSize - 1)) + 8 <= kPageSize) {
        // nxover: one load + byte reverse (same value as the old byte-by-byte assembly)
        const auto* bytes = page(address);
        if (bytes == nullptr) return 0;
        uint64_t raw;
        std::memcpy(&raw, bytes, sizeof raw);
        return NWII_BSWAP64(raw);
    }

    uint64_t value{};
    for (uint32_t index = 0; index < 8; ++index) {
        const auto* byte = page(address + index);
        value = value << 8 | (byte == nullptr ? 0 : byte[0]);
    }
    return value;
}

void GuestMemory::write8_slow(uint32_t address, uint8_t value, uint32_t pc) {
    gmemcensus::count_write(1);
    if (!trace_on_ && sparse_bits_ && arena_ == nullptr && g_watch_fn == nullptr && !external() && page_perm_ != nullptr) {
        uint8_t* base = nullptr;
        if (legacy_fast<1>(page_perm_.get(), page_table_.get(), address, 2u, base) && base != nullptr) {
            base[address & (kPageSize - 1)] = value;
            return;
        }
    }
    if (trace_on_) [[unlikely]] trace_sync_write(address, 1, value, pc);
    if (external()) {
        callbacks_.write8(callbacks_.context, address, value);
        return;
    }
    check(address, 1, pc, MemoryAccess::write);
    // nxover: every write-trace hook below needs one of the trace_env_set() variables (trace_on_); one
    // member test keeps their cached-static guards off the slow path of every guest store (a Switch NRO: all).
    if (trace_on_) [[unlikely]] {
        if (mem_trace_enabled()) {
            trace_color_table_write(address, 1, pc);
            trace_common_bfres_write(address, 1, value, pc);
        }
        if (NWII_CACHED_GETENV("NWIIU_FS_TRACE") != nullptr &&
            address >= 0x372CC000u && address < 0x372CC080u) {
            static uint32_t object_write_trace_count = 0;
            if (object_write_trace_count++ < 256) {
                std::fprintf(stderr,
                             "RESOURCE_OBJECT_WRITE8 pc=%08X address=%08X "
                             "value=%02X\n",
                             pc, address, value);
            }
        }
        if ((address == 0x39DE6FE0u || address == 0x39DE7000u) &&
            NWII_CACHED_GETENV("NWIIU_POOL_TRACE") != nullptr) {
            std::fprintf(stderr, "POOLBYTE pc=%08X address=%08X value=%02X\n",
                         pc, address, value);
        }
    }
    page(address)[0] = value;
}

void GuestMemory::write16_slow(uint32_t address, uint16_t value, uint32_t pc) {
    gmemcensus::count_write(2);
    if (!trace_on_ && sparse_bits_ && arena_ == nullptr && g_watch_fn == nullptr && !external() && page_perm_ != nullptr) {
        uint8_t* base = nullptr;
        if (legacy_fast<2>(page_perm_.get(), page_table_.get(), address, 2u, base) && base != nullptr) {
            const uint16_t raw = NWII_BSWAP16(value);
            std::memcpy(base + (address & (kPageSize - 1)), &raw, sizeof raw);
            return;
        }
    }
    if (trace_on_) [[unlikely]] trace_sync_write(address, 2, value, pc);
    if (external()) {
        callbacks_.write16(callbacks_.context, address, value);
        return;
    }
    check(address, 2, pc, MemoryAccess::write);
    // nxover: every write-trace hook below needs one of the trace_env_set() variables (trace_on_); one
    // member test keeps their cached-static guards off the slow path of every guest store (a Switch NRO: all).
    if (trace_on_) [[unlikely]] {
        if (mem_trace_enabled()) {
            trace_color_table_write(address, 2, pc);
            trace_common_bfres_write(address, 2, value, pc);
        }
        if (NWII_CACHED_GETENV("NWIIU_POOL_TRACE") != nullptr &&
            ((address <= 0x39DE6FE0u && 0x39DE6FE0u - address < 2) ||
             (address <= 0x39DE7000u && 0x39DE7000u - address < 2))) {
            std::fprintf(stderr, "POOL16 pc=%08X address=%08X value=%04X\n",
                         pc, address, value);
        }
    }
    if ((address & (kPageSize - 1)) + 2 <= kPageSize) {
        const uint16_t raw = NWII_BSWAP16(value);  // nxover: one store (same bytes as the byte-by-byte stores)
        std::memcpy(page(address), &raw, sizeof raw);
        return;
    }

    for (uint32_t index = 0; index < 2; ++index) {
        page(address + index)[0] =
            static_cast<uint8_t>(value >> (8 - index * 8));
    }
}

void GuestMemory::write32_slow(uint32_t address, uint32_t value, uint32_t pc) {
    gmemcensus::count_write(4);
    if (!trace_on_ && sparse_bits_ && arena_ == nullptr && g_watch_fn == nullptr && !external() && page_perm_ != nullptr) {
        uint8_t* base = nullptr;
        if (legacy_fast<4>(page_perm_.get(), page_table_.get(), address, 2u, base) && base != nullptr) {
            const uint32_t raw = NWII_BSWAP32(value);
            std::memcpy(base + (address & (kPageSize - 1)), &raw, sizeof raw);
            return;
        }
    }
    if (trace_on_) [[unlikely]] trace_sync_write(address, 4, value, pc);
    if (external()) {
        callbacks_.write32(callbacks_.context, address, value);
        return;
    }
    check(address, 4, pc, MemoryAccess::write);
    // nxover: every write-trace hook below needs one of the trace_env_set() variables (trace_on_); one
    // member test keeps their cached-static guards off the slow path of every guest store (a Switch NRO: all).
    if (trace_on_) [[unlikely]] {
        if (mem_trace_enabled()) {
            trace_color_table_write(address, 4, pc);
            trace_common_bfres_write(address, 4, value, pc);
        }
        if (NWII_CACHED_GETENV("NWIIU_COLOR_TABLE_TRACE") != nullptr &&
            address >= 0x4DEACB80u && address < 0x4DEACBDCu) {
            std::fprintf(stderr,
                         "COLOR_OBJECT_WRITE32 pc=%08X address=%08X value=%08X\n",
                         pc, address, value);
        }
        if (NWII_CACHED_GETENV("NWIIU_POOL_TRACE") != nullptr &&
            (address == 0x39DE6FE0u || address == 0x39DE7000u) &&
            value > 0x100000u) {
            std::fprintf(stderr, "POOL32 pc=%08X address=%08X value=%08X\n",
                         pc, address, value);
        }
        if (NWII_CACHED_GETENV("NWIIU_MATRIX_TRACE") != nullptr &&
            overlaps_matrix_trace(address, 4)) {
            std::fprintf(stderr, "MATRIX32 pc=%08X address=%08X value=%08X\n",
                         pc, address, value);
        }
    }
    if ((address & (kPageSize - 1)) + 4 <= kPageSize) {
        const uint32_t raw = NWII_BSWAP32(value);  // nxover: one store (same bytes as the byte-by-byte stores)
        std::memcpy(page(address), &raw, sizeof raw);
        return;
    }

    for (uint32_t index = 0; index < 4; ++index) {
        page(address + index)[0] =
            static_cast<uint8_t>(value >> (24 - index * 8));
    }
}

void GuestMemory::write64_slow(uint32_t address, uint64_t value, uint32_t pc) {
    gmemcensus::count_write(8);
    if (!trace_on_ && sparse_bits_ && arena_ == nullptr && g_watch_fn == nullptr && !external() && page_perm_ != nullptr) {
        uint8_t* base = nullptr;
        if (legacy_fast<8>(page_perm_.get(), page_table_.get(), address, 2u, base) && base != nullptr) {
            const uint64_t raw = NWII_BSWAP64(value);
            std::memcpy(base + (address & (kPageSize - 1)), &raw, sizeof raw);
            return;
        }
    }
    if (trace_on_) [[unlikely]] trace_sync_write(address, 8, value, pc);
    if (external()) {
        callbacks_.write64(callbacks_.context, address, value);
        return;
    }
    check(address, 8, pc, MemoryAccess::write);
    // nxover: every write-trace hook below needs one of the trace_env_set() variables (trace_on_); one
    // member test keeps their cached-static guards off the slow path of every guest store (a Switch NRO: all).
    if (trace_on_) [[unlikely]] {
        if (mem_trace_enabled()) {
            trace_color_table_write(address, 8, pc);
            trace_common_bfres_write(address, 8, value, pc);
        }
        if (NWII_CACHED_GETENV("NWIIU_POOL_TRACE") != nullptr &&
            ((address <= 0x39DE6FE0u && 0x39DE6FE0u - address < 8) ||
             (address <= 0x39DE7000u && 0x39DE7000u - address < 8))) {
            std::fprintf(stderr, "POOL64 pc=%08X address=%08X value=%016llX\n",
                         pc, address, static_cast<unsigned long long>(value));
        }
        if (NWII_CACHED_GETENV("NWIIU_MATRIX_TRACE") != nullptr &&
            overlaps_matrix_trace(address, 8)) {
            std::fprintf(stderr, "MATRIX64 pc=%08X address=%08X value=%016llX\n",
                         pc, address, static_cast<unsigned long long>(value));
        }
    }
    if ((address & (kPageSize - 1)) + 8 <= kPageSize) {
        const uint64_t raw = NWII_BSWAP64(value);  // nxover: one store (same bytes as the byte-by-byte stores)
        std::memcpy(page(address), &raw, sizeof raw);
        return;
    }

    for (uint32_t index = 0; index < 8; ++index) {
        page(address + index)[0] =
            static_cast<uint8_t>(value >> (56 - index * 8));
    }
}

void GuestMemory::read_bytes(uint32_t address, std::span<uint8_t> output,
                             uint32_t pc) const {
    if (flat_base_ != nullptr) {
        std::memcpy(output.data(), flat_base_ + address, output.size());
        return;
    }
    if (external()) {
        callbacks_.read_bytes(callbacks_.context, address, output.data(),
                              static_cast<uint32_t>(output.size()));
        return;
    }
    validate_range(address, static_cast<uint32_t>(output.size()), pc,
                   MemoryAccess::read);
    if (arena_ != nullptr) {
        if (!output.empty()) {
            std::memcpy(output.data(), arena_ + kAttrBytes + address,
                        output.size());
        }
        return;
    }
    for (std::size_t copied = 0; copied < output.size();) {
        const uint32_t current = address + static_cast<uint32_t>(copied);
        const auto count = std::min<std::size_t>(
            output.size() - copied, kPageSize - (current & (kPageSize - 1)));
        const auto* source = page(current);
        if (source == nullptr) {
            std::fill_n(output.data() + copied, count, uint8_t{});
        } else {
            std::memcpy(output.data() + copied, source, count);
        }
        copied += count;
    }
}

void GuestMemory::write_bytes(uint32_t address,
                              std::span<const uint8_t> input, uint32_t pc) {
    const GenNoteWrite gen_note{address, input.size()};
    if (flat_base_ != nullptr) {
        std::memcpy(mutable_flat() + address, input.data(), input.size());
        return;
    }
    if (external()) {
        callbacks_.write_bytes(callbacks_.context, address, input.data(),
                               static_cast<uint32_t>(input.size()));
        return;
    }
    validate_range(address, static_cast<uint32_t>(input.size()), pc,
                   MemoryAccess::write);
    trace_color_table_write(address, input.size(), pc);
    if (NWII_CACHED_GETENV("NWIIU_POOL_TRACE") != nullptr &&
        ((address <= 0x39DE6FE0u &&
          0x39DE6FE0u - address < input.size()) ||
         (address <= 0x39DE7000u &&
          0x39DE7000u - address < input.size()))) {
        std::fprintf(stderr, "POOLBYTES pc=%08X address=%08X size=%zu\n",
                     pc, address, input.size());
    }
    if (NWII_CACHED_GETENV("NWIIU_MATRIX_TRACE") != nullptr &&
        overlaps_matrix_trace(address, input.size())) {
        std::fprintf(stderr, "MATRIXBYTES pc=%08X address=%08X size=%zu\n",
                     pc, address, input.size());
    }
    if (arena_ != nullptr) {
        if (!input.empty()) {
            mark_pages_written(address, static_cast<uint32_t>(input.size()));
            std::memcpy(arena_ + kAttrBytes + address, input.data(),
                        input.size());
        }
        return;
    }
    for (std::size_t copied = 0; copied < input.size();) {
        const uint32_t current = address + static_cast<uint32_t>(copied);
        const auto count = std::min<std::size_t>(
            input.size() - copied, kPageSize - (current & (kPageSize - 1)));
        std::memcpy(page(current), input.data() + copied, count);
        copied += count;
    }
}

bool GuestMemory::move_bytes(uint32_t destination, uint32_t source,
                             uint32_t count, uint32_t pc) {
    if (!bulk_write_allowed()) {
        return false;
    }
    validate_range(source, count, pc, MemoryAccess::read);
    validate_range(destination, count, pc, MemoryAccess::write);
    const GenNoteWrite gen_note{destination, count};
    if (count != 0) {
        mark_pages_written(destination, count);
        std::memmove(arena_ + kAttrBytes + destination,
                     arena_ + kAttrBytes + source, count);
    }
    return true;
}

bool GuestMemory::write_bytes_bulk(uint32_t address,
                                   std::span<const uint8_t> input, uint32_t pc) {
    // nxslow: the paged store (no arena: a Switch NRO, which gets no memory window) copies page by page, the same
    // bytes the byte loop writes; before this every FSReadFile byte went through the checked write8 slow path there.
    // (the paged-store condition lives here, not in memory.h: every recompiled shard includes that header)
    const bool paged_ok = !arena_active() && !flat_base_ && !external() && !trace_on_;
    if (!(bulk_write_allowed() || paged_ok) ||
        uint64_t{address} + input.size() > (uint64_t{1} << 32)) {
        return false;
    }
    if (input.empty()) {
        return true;
    }
    try {
        validate_range(address, static_cast<uint32_t>(input.size()), pc,
                       MemoryAccess::write);
    } catch (const GuestFault&) {
        return false;  // the byte loop reproduces the partial write + fault
    }
    const GenNoteWrite gen_note{address, input.size()};
    if (arena_ == nullptr) {
        for (std::size_t copied = 0; copied < input.size();) {
            const uint32_t current = address + static_cast<uint32_t>(copied);
            const auto count = std::min<std::size_t>(
                input.size() - copied, kPageSize - (current & (kPageSize - 1)));
            std::memcpy(page(current), input.data() + copied, count);
            copied += count;
        }
        return true;
    }
    mark_pages_written(address, static_cast<uint32_t>(input.size()));
    std::memcpy(arena_ + kAttrBytes + address, input.data(), input.size());
    return true;
}

void GuestMemory::fill(uint32_t address, uint32_t size,
                       std::span<const uint8_t> pattern, uint32_t pc) {
    const GenNoteWrite gen_note{address, size};
    if (external()) {
        if (size != 0 && pattern.empty()) {
            throw std::invalid_argument("guest memory fill pattern is empty");
        }
        for (uint32_t index = 0; index < size; ++index) {
            callbacks_.write8(callbacks_.context, address + index,
                              pattern[index % pattern.size()]);
        }
        return;
    }
    if (size == 0) {
        return;
    }
    if (pattern.empty()) {
        throw std::invalid_argument("guest memory fill pattern is empty");
    }
    validate_range(address, size, pc, MemoryAccess::write);
    trace_color_table_write(address, size, pc);
    if (NWII_CACHED_GETENV("NWIIU_POOL_TRACE") != nullptr &&
        ((address <= 0x39DE6FE0u && 0x39DE6FE0u - address < size) ||
         (address <= 0x39DE7000u && 0x39DE7000u - address < size))) {
        std::fprintf(stderr, "POOLFILL pc=%08X address=%08X size=%u\n",
                     pc, address, size);
    }
    if (NWII_CACHED_GETENV("NWIIU_MATRIX_TRACE") != nullptr &&
        overlaps_matrix_trace(address, size)) {
        std::fprintf(stderr, "MATRIXFILL pc=%08X address=%08X size=%u\n",
                     pc, address, size);
    }
    if (arena_ != nullptr) {
        mark_pages_written(address, size);
        uint8_t* destination = arena_ + kAttrBytes + address;
        fill_pattern(destination, size, pattern);
        return;
    }
    for (uint32_t written = 0; written < size;) {
        const uint32_t current = address + written;
        const uint32_t page_count =
            std::min(size - written, kPageSize - (current & (kPageSize - 1)));
        auto* destination = page(current);
        fill_pattern(destination, page_count, pattern, written % pattern.size());
        written += page_count;
    }
}

uint32_t GuestMemory::fetch32(uint32_t address) const {
    if (address % 4 != 0) {
        throw GuestFault("unaligned instruction fetch", address, 4, address,
                         MemoryAccess::execute);
    }
    if (fast_attr_[address >> 12] & kFastExecute) {
        uint32_t raw;
        std::memcpy(&raw, fast_attr_ + kAttrBytes + address, sizeof raw);
        return NWII_BSWAP32(raw);
    }
    if (external()) {
        return callbacks_.read32(callbacks_.context, address);
    }
    check(address, 4, address, MemoryAccess::execute);
    const auto* bytes = page(address);
    if (bytes == nullptr) {
        return 0;
    }
    return static_cast<uint32_t>(bytes[0]) << 24 |
           static_cast<uint32_t>(bytes[1]) << 16 |
           static_cast<uint32_t>(bytes[2]) << 8 | bytes[3];
}

void GuestMemory::patch16(uint32_t address, uint16_t value) {
    if (external()) {
        callbacks_.write16(callbacks_.context, address, value);
        return;
    }
    check(address, 2, 0, MemoryAccess::write, false);
    if ((address & (kPageSize - 1)) + 2 <= kPageSize) {
        auto* bytes = page(address);
        bytes[0] = static_cast<uint8_t>(value >> 8);
        bytes[1] = static_cast<uint8_t>(value);
        return;
    }

    for (uint32_t index = 0; index < 2; ++index) {
        page(address + index)[0] =
            static_cast<uint8_t>(value >> (8 - index * 8));
    }
}

void GuestMemory::patch32(uint32_t address, uint32_t value) {
    if (external()) {
        callbacks_.write32(callbacks_.context, address, value);
        return;
    }
    check(address, 4, 0, MemoryAccess::write, false);
    if ((address & (kPageSize - 1)) + 4 <= kPageSize) {
        auto* bytes = page(address);
        bytes[0] = static_cast<uint8_t>(value >> 24);
        bytes[1] = static_cast<uint8_t>(value >> 16);
        bytes[2] = static_cast<uint8_t>(value >> 8);
        bytes[3] = static_cast<uint8_t>(value);
        return;
    }

    for (uint32_t index = 0; index < 4; ++index) {
        page(address + index)[0] =
            static_cast<uint8_t>(value >> (24 - index * 8));
    }
}
}

// nxtsantri: the TSan suppressions of the whole tree (every binary that links GuestMemory gets them; TSan builds
// only). Each one is a race that is part of the emulated PPC program, not of the host runtime:
//   ppc::   guest instruction semantics (lwz/stw/lwarx/stwcx./lfs/...). Guest RAM is plain host bytes shared by the
//           emulated cores by design: guest code polls flags with plain loads/stores and pairs lwarx (a plain load)
//           with stwcx. (a host CAS), as on the console. A race with one side in a guest instruction is the guest
//           program's own memory model.
//   taskwait::check  the TaskWait hook's advisory idle test reads the guest queue words without the guest's lock
//           (the row is built on it; a missed push is covered by the wake after the guest unlock, task_wait_test).
// Not suppressed: HLE handlers (abi::read_u32/write_u32 on guest structures, e.g. the MP task queue), page tables,
// scheduler and every other host state; exit_fast_stress_nolock_tsan_test is the control that an HLE race on guest
// RAM still reports.
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define NWII_MEMORY_TSAN 1
#endif
#endif
#if defined(NWII_MEMORY_TSAN) || defined(__SANITIZE_THREAD__)
extern "C" __attribute__((visibility("default"), used)) const char* __tsan_default_suppressions() {
    return "race:nwii::runtime::ppc::\n"
           "race:nwii::runtime::taskwait::check\n";
}
#endif
