#pragma once
// nxsmallcpy (2026-12-24) NWIIU_NX_SMALLCPY=1 (default off): guest memcpy / memmove / OSBlockMove / memset of at
// most 64 bytes done in place by the executor's lean import path (lean loop and --direct-imports), without the
// handler. best20 level census: OSBlockMove ~1500/f, ~99 % <= 64 B (byte-by-byte write8 loop plus handler overhead).
//
// Taken only when EVERY byte of the source (copies) and destination is on a page whose fast read / write bit is set
// (GuestMemory::region_span): an owned arena in fast mode, page touched (and so committed), readable / writable,
// fully covered, not traced, not watched (memory_watch.h clears the bits). Anything else - paged or flat or
// callback memory, unmapped, read-only, untouched, watched - goes to the unchanged handler, which behaves (and
// faults) as before. Copies additionally need the executor's MEM_UNGATED verdict (mem_ungated.h: no recorded
// display-list page in either range), so without NWIIU_NX_MEM_UNGATED=1 only memset takes this path.
// The write is memmove semantics (what the three copy handlers do for every overlap) on raw guest bytes, followed
// by the same nxgen bump the bulk writers make (DL_MEMO / shader spans / texture validation read generations).
// The byte-loop OSBlockMove (NWIIU_MEMCPY_FAST off) did not bump: the extra bump only invalidates more.
// Kept out of memory.h / executor.h (header closure of the generated shards).
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/write_gen.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace nwii::runtime::smallcpy {

inline constexpr uint32_t kMaxBytes = 64;
enum : uint8_t { kNone = 0, kMemcpy, kMemmove, kBlockMove, kMemset };
inline uint8_t classify(std::string_view module, std::string_view symbol) {
    if (module != "coreinit") return kNone;
    if (symbol == "memcpy") return kMemcpy;
    if (symbol == "memmove") return kMemmove;
    if (symbol == "OSBlockMove") return kBlockMove;
    return symbol == "memset" ? kMemset : kNone;
}

// -1 = follow NWIIU_NX_SMALLCPY, 0 = off, 1 = on (tests).
inline std::atomic<int>& override_storage() {
    static std::atomic<int> v{-1};
    return v;
}
inline void set_override(int mode) { override_storage().store(mode, std::memory_order_relaxed); }
inline bool env_on() {
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_NX_SMALLCPY");
        return v != nullptr && v[0] != '\0' && !(v[0] == '0' && v[1] == '\0');
    }();
    return on;
}
inline bool enabled() {
    const int forced = override_storage().load(std::memory_order_relaxed);
    if (forced >= 0) return forced != 0;
    return env_on();
}

// Calls run in place by this host thread (tests).
inline uint64_t& calls() {
    static thread_local uint64_t n = 0;
    return n;
}

// Host pointer to [address, address + count), count in [1, 4096], when every page of it has the fast bit for the
// access; else nullptr. The arena is contiguous, so the pointer of the first page covers the second.
template <bool Write>
inline uint8_t* plain(GuestMemory& memory, uint32_t address, uint32_t count) {
    if (uint64_t{address} + count > (uint64_t{1} << 32)) return nullptr;
    const uint32_t room = 4096u - (address & 4095u);
    const uint32_t first = count < room ? count : room;
    auto* head = memory.region_span<!Write, Write>(address, first);
    if (head == nullptr) return nullptr;
    if (first != count && memory.region_span<!Write, Write>(address + first, count - first) == nullptr)
        return nullptr;
    return const_cast<uint8_t*>(head);
}

// r3 = destination, r4 = source (memset: the value), r5 = count. True = done (r3 already is the return value);
// false = nothing was touched, call the handler.
inline bool try_run(uint8_t kind, CPUContext& cpu, GuestMemory& memory) {
    const uint32_t destination = cpu.gpr[3], count = cpu.gpr[5];
    if (count > kMaxBytes) return false;
    if (count != 0) {
        uint8_t* out = plain<true>(memory, destination, count);
        if (out == nullptr) return false;
        if (kind == kMemset) {
            std::memset(out, static_cast<uint8_t>(cpu.gpr[4]), count);
        } else {
            const uint8_t* in = plain<false>(memory, cpu.gpr[4], count);
            if (in == nullptr) return false;
            std::memmove(out, in, count);
        }
        wgen::note_write(destination, count, wgen::kSrcMemWrite);
    }
    ++calls();
    return true;
}

}  // namespace nwii::runtime::smallcpy
