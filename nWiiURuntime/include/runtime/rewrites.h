#pragma once
// nxrw (2026-12-23): the rewrite library. Native C++ replacements of hot guest
// library functions, matched by instruction pattern (not by address), so one
// rewrite serves every title and version that links the same library code.
// Portable C++ only (no platform API): the same code runs on macOS and Switch.
//
// Profile row ([hle_hooks], per game):   "ADDR" = "Rewrite(name=<rewrite>)"
// ADDR is the hook address (the function entry, or the loop head for the loop
// rewrites, see kInfo). The row installs only when
//   * NWIIU_REWRITES names the rewrite (comma list, "all" = every one; the same
//     word as the TaskWait rows), and
//   * the guest words around ADDR are the rewrite's pattern (else the log says
//     "REWRITE <name> NOT installed": another version / another library build).
// NWIIU_REWRITES_VERIFY=1: every native call is replayed by the interpreter on
// a copy (same start state, same instruction count) and the registers, the pc
// and the written guest memory are compared; the interpreter's result is kept,
// so a mismatch can never change the game. Mismatches are logged + counted.
//
// Every rewrite charges the exact guest instruction count of the code it
// replaces and never crosses the slice end (loop rewrites: only the whole
// iterations that fit, then the guest runs the rest and the interpreter stops
// it exactly at the endpoint; whole-function rewrites: decline when the worst
// case does not fit), so every slice ends at the same instruction as without
// the rewrite and thread interleaving is unchanged.
// A rewrite writes nothing until every guest read/write it needs is proven
// valid; anything it cannot prove declines and the guest code runs.
//
//   crc16_ccitt        loop head of a bitwise CRC-16 (poly 0x1021, MSB first,
//                      8 shifts then `xor` of the next byte) over a byte range;
//                      table-driven natively. ~4 % of the boot/title guest
//                      instructions in Yoshi (3 calls over ~360 KB).
//   g3d_aabb_points    loop head of NW4F g3d AABB-from-points (min/max via fsel
//                      kept in 6 stack floats). Same code in Color Splash.
//   g3d_sphere_frustum NW4F g3d sphere vs view-volume planes (-1 out, 0 cross,
//                      1 in). Hottest per-frame g3d leaf in Yoshi levels.
//   g3d_plane_points   NW4F g3d plane from 3 points (cross, frsqrte-normalise,
//                      d = -n.p0; degenerate keeps the normal). Same code in
//                      Color Splash; 152 k calls in the Yoshi title load.
//   g3d_resdic_find    NW4F g3d ResDicPatricia::Find(name, len): the Patricia
//                      trie walk over a big-endian resource dictionary (bit
//                      test helper included) + the length/byte compare of the
//                      final entry's name. Returns the entry node or 0.
//   g3d_resdic_find_index / g3d_resdic_find_data
//                      its two C-string wrappers (strlen loop, Find, then the
//                      entry index (-1 when missing) / the entry's data
//                      pointer (0)). Every Find call in Yoshi comes through
//                      them: 13-17 % of the Switch load stalls (hw21) sat in
//                      this family. One native run covers wrapper + Find; the
//                      instruction count is that of the exact guest path.
//                      Guest pages are read through per-call host page views
//                      (GuestMemory::visit_bytes), not one slow accessor call
//                      per load as in the generated code.

#include "runtime/cpu_context.h"
#include "runtime/memory.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nwii::runtime::rewrites {

enum class Id : uint8_t {
    crc16_ccitt,
    g3d_aabb_points,
    g3d_sphere_frustum,
    g3d_plane_points,
    g3d_resdic_find,
    g3d_resdic_find_index,
    g3d_resdic_find_data,
    count
};
constexpr size_t kCount = static_cast<size_t>(Id::count);

struct Info {
    Id id;
    const char* name;
    uint32_t hook_offset;  // hook address - function start
    uint32_t words;        // pattern length (from the function start)
};
const Info& info(Id id);
bool find(std::string_view name, Id& out);

struct Params {
    Id id = Id::crc16_ccitt;
    uint32_t function = 0;  // function start (hook - hook_offset)
    // g3d_plane_points: the three rodata constants (eps, 0.5, 1.5) as the
    // lis/lfs pairs of this build address them: register value + displacement.
    std::array<uint32_t, 3> const_hi{};
    std::array<int32_t, 3> const_lo{};
    // g3d_resdic_*: the Find function the wrappers call (their `bl` target,
    // checked against the Find pattern) and Find's bit-test helper.
    uint32_t find = 0;
    uint32_t helper = 0;
};

// "Rewrite(name=...)" -> Id. Throws std::runtime_error on a bad spec.
Id parse(std::string_view spec);
bool is_rewrite_hook(std::string_view name);

// Pattern check of the guest words for a row at `hook`; fills `out`.
bool match(Id id, const GuestMemory& memory, uint32_t hook, Params& out);
// Same check on a big-endian text image loaded at `base`.
bool match_words(Id id, const uint8_t* text, size_t size, uint32_t base, uint32_t function,
                 Params* out);

// Every rewrite found in a text image: ready [hle_hooks] rows.
struct Hit {
    uint32_t hook;
    Id id;
    std::string row;  // "\"ADDR\" = \"Rewrite(name=...)\""
};
std::vector<Hit> scan(const uint8_t* text, size_t size, uint32_t base);

// One native run at cpu.pc == hook. `limit` = instructions left in the slice
// (>= 1). ok=false: declined, nothing was changed. ok=true: cpu (registers,
// pc, instruction_count) and guest memory hold the guest's state after
// `count` instructions; bypass=true asks the caller to let the guest code run
// the next iteration (a read the native loop proved would fault).
struct Run {
    bool ok = false;
    bool partial = false;
    bool bypass = false;
    uint64_t count = 0;
};
Run run(const Params& p, CPUContext& cpu, GuestMemory& memory, uint64_t limit);

// Guest ranges a native run may write (verify mode snapshots them).
std::vector<std::pair<uint32_t, uint32_t>> write_ranges(const Params& p, const CPUContext& cpu);

// NWIIU_REWRITES (comma list, "all"); read uncached (registration only).
bool enabled(std::string_view name);
bool verify_mode();  // NWIIU_REWRITES_VERIFY=1
// NWIIU_REWRITES_CENSUS=1 (diagnostic): per rewrite, the callers (LR) and, for
// the g3d_resdic_* rewrites, the number of distinct (dictionary, name) keys,
// printed with the summary lines ("REWRITE-CENSUS ..."). Read once.
bool census_mode();

struct Stats {
    uint64_t calls = 0, native = 0, partial = 0, declined = 0, guest_instructions = 0,
             verified = 0, mismatches = 0;
};
Stats stats(Id id);
void reset_stats();
namespace detail {
void count(Id id, const Run& r);
void count_declined(Id id);
void count_verify(Id id, bool match);
void census(Id id, uint32_t lr, uint64_t key);  // key 0 = no key
std::string census_line(Id id);                 // "" when nothing recorded
} // namespace detail

// Test hook: the bitwise reference of crc16_ccitt's per-byte step.
uint32_t crc16_step8_reference(uint32_t crc);
} // namespace nwii::runtime::rewrites
