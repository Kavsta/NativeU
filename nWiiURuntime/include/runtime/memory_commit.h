#pragma once

// nxmem (2026-12-22): commit hook for a guest arena on hosts without overcommit (Horizon).
//
// GuestMemory's arena is one reserved range: a 1 MiB attribute table followed by the 4 GiB guest space
// (memory.cpp init_store). On the Mac the range is MAP_NORESERVE and every untouched page reads as zero. On
// Horizon a reserved range has no backing until the platform maps some (svcMapPhysicalMemory with a system
// resource, or heap memory aliased in with svcMapProcessCodeMemory for an NRO), so memory.cpp asks the
// platform to back a range before it can be dereferenced:
//
//  * policy map   : every GuestMemory::map() backs its whole range (the nxm1 behaviour; simple, but a 1 GiB
//                   MEM2 heap costs 1 GiB even if the title touches a fraction of it);
//  * policy touch : nothing at map(); a range is backed the first time memory.cpp hands out a pointer into it:
//                   touch_page() (first write to a page, before its fast bits are set) and validate_slow /
//                   validate_range_slow (bulk copies, spans, visits over pages nobody wrote yet). Every other
//                   arena pointer requires a touched page (fast bits, kTouched), so it is backed by then.
//
// The hook gets host addresses inside the arena and must make [address, address + bytes) readable and
// writable (zero-filled on first backing), rounding to its own granule. It is called from several host
// threads and must be thread safe. Returning false makes the access throw std::runtime_error (out of memory).
// The attribute table (the first 1 MiB of the range) must already be backed when the hook is installed.
//
//  * policy hybrid: (nxfaultheap) policy map for every mapping except the declared host-only ranges below,
//                   which follow policy touch. For fault codegen (fault_table.h) on a host that cannot take a
//                   data abort (Ryujinx): guest-visible memory stays backed at map() as with map, but address
//                   space that only host code dereferences (the GX2 display-list replay scratch, 256 MiB) is backed
//                   as it is used.
//
// With no hook installed (every Mac/Linux build) memory.cpp behaves exactly as before.
#include <cstddef>
#include <cstdint>

namespace nwii::runtime {

enum class ArenaCommitPolicy : uint8_t { map, touch, hybrid };

struct ArenaCommitHooks {
    bool (*commit)(void* address, uint64_t bytes) = nullptr;
    // Optional: called by init_store right after an arena range is reserved (tests use it to protect the range).
    void (*created)(void* base, uint64_t bytes) = nullptr;
    ArenaCommitPolicy policy = ArenaCommitPolicy::map;
    // nxfault: bytes the hook backs at once, granules aligned on the arena base (attribute table start) + k * granule.
    // Only read in fault mode (runtime/fault_table.h): every page of a backed granule is then marked touched.
    // 0 = unknown (fault mode assumes 2 MiB and says so).
    uint64_t granule = 0;
    // pmwin (2026-12-23): validation-only callers (heap creation over a whole arena, cache-range hints) run inside an
    // ArenaCheckOnly scope; with this on (NWIIU_NX_WINDOW_CHECK_ONLY, default 1 with the window) their validate does
    // the bounds/permission check but backs nothing. Off = the nxmem behaviour (validate backs the whole range).
    bool check_only_scopes = true;
    // pmwin: one stderr line per validate that backs (or, in a check-only scope, skips) at least this many bytes
    // (0 = never). The first 32 only. Names the guest pc, so the next title's big validator is found in one run.
    uint64_t log_big_bytes = 0;
};

// pmwin: the paged store backs nothing on a validate (a never-written page reads as zero, a write allocates its
// page), so a title that creates an expanded heap over its 1 GiB MEM2 arena costs a few header pages there. Under
// commit policy touch the same validate backed the whole GiB at once (Color Splash: +1054 MiB in one guest run ->
// std::bad_alloc in the 2304 MiB heap at 130 s). A caller that only checks a range, and then touches it only through
// write8..64 / write_bytes / fill / checked_span (which back what they touch themselves), wraps the check in this
// scope. Thread-local and nestable. The caller must not dereference arena pointers into the range inside the scope.
class ArenaCheckOnly {
public:
    ArenaCheckOnly();
    ~ArenaCheckOnly();
    ArenaCheckOnly(const ArenaCheckOnly&) = delete;
    ArenaCheckOnly& operator=(const ArenaCheckOnly&) = delete;

private:
    bool previous_;
};

// pmwin: commit accounting for the nxm4 line and tests (bytes as asked by memory.cpp, before granule rounding).
struct ArenaCommitStats {
    uint64_t validate_commits = 0;        // validate / validate_range calls that backed bytes
    uint64_t validate_bytes = 0;          // bytes they asked to back
    uint64_t touch_commits = 0;           // touch_page commits (first write of a page)
    uint64_t check_only_skips = 0;        // validates inside ArenaCheckOnly that backed nothing
    uint64_t check_only_skipped_bytes = 0;
    uint64_t largest_validate = 0;        // largest single validate commit (bytes)
};
ArenaCommitStats arena_commit_stats();
void reset_arena_commit_stats();

// Installs (or, with a default-constructed value, removes) the process-wide hook. Not synchronised with guest
// accesses: install before the first GuestMemory that should use it is constructed / mapped.
void set_arena_commit_hooks(const ArenaCommitHooks& hooks);
const ArenaCommitHooks& arena_commit_hooks();

// nxfaultheap: host-only guest ranges. Guest addresses that generated guest code never dereferences: only host
// code reads/writes them, through GuestMemory's checked accessors, spans and bulk copies (all of which back a page
// under policy touch before handing out an arena pointer). Under policy hybrid these ranges are backed on first use;
// under map / touch the declaration changes nothing. Process-wide, at most kMaxHostOnlyRanges; declare before the
// range is mapped (start-up, one thread). Overlapping or repeated declarations are merged / ignored.
// Returns false when the table is full or the range is empty / wraps (the range is then backed like any other).
inline constexpr size_t kMaxHostOnlyRanges = 8;
struct GuestRange {
    uint32_t address{};
    uint64_t size{};
};
bool declare_host_only_range(uint32_t address, uint64_t size);
// True when [address, address + size) overlaps a host-only range.
bool host_only_overlaps(uint32_t address, uint64_t size);
// Copies up to `max` declared ranges (sorted by address) into `out`; returns how many there are.
size_t host_only_ranges(GuestRange* out, size_t max);
// Tests only: forget every declaration.
void clear_host_only_ranges();

// Size of the reserved arena range (attribute table + 4 GiB), for platform code and tests.
inline constexpr uint64_t kArenaReserveBytes = (uint64_t{1} << 32) + (uint64_t{1} << 20);
inline constexpr uint64_t kArenaAttrBytes = uint64_t{1} << 20;

}  // namespace nwii::runtime
