// SPDX-License-Identifier: MPL-2.0
// (yoshi-imgheap-1231) WWHD_DK_IMAGE_CHUNKS_START=n ([dev], default off): the image heap has n chunks (of 64 MiB, dk.h
// kImageChunkSize) when memory_init returns, instead of one chunk at start and each further chunk when the heap is
// full. A new chunk costs 46-62 ms in the frame that needs it on the Switch (107 of 110 chunks in the 12-30/31 Yoshi
// HW logs: the 1-1 intro hitch, the map / hub / every level start): dkMemBlockCreate of an image block = nvmap create +
// alloc (the 64 MiB pinned and mapped for the GPU), libnx's armDCacheFlush of all 64 MiB + svcSetMemoryAttribute
// (uncached) of the range, and three GPU mappings (pitch, generic, compressed kind). At start it costs the same, once,
// before the first frame. Chunks are never given back, so n = the run's observed peak uses no more memory than the
// run without the word at its peak (Yoshi: 4 chunks = 256 MiB in every level run that played on, 12-30/31 logs).
// Caveat (review): the chunks are now held from start, also during the earlier peaks of other memory (first-start shader
// preparation, game loading), and the reserve is checked at start with a near-empty heap, so it can grant chunks it
// would refuse later: the start line logs "heap never used" for that check on HW.
// The heap's own limits still hold: WWHD_DK_IMAGE_CHUNKS_MAX and the WWHD_DK_HEAP_RESERVE_MB reserve (add_chunk says
// no; the loop stops there and the heap grows on demand as before).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace gfxdk::chunks_start {

constexpr uint32_t kMax = 8;  // 512 MiB: more is a typo, not a plan (the value is clamped and logged)

// the word's text -> the number of chunks wanted at start (0 = off: unset, empty, 0, 1, a sign or not a number; a value above
// kMax is kMax). 1 is off too: memory_init always makes the first chunk.
inline uint32_t parse(const char* e) {
    if (!e || *e < '0' || *e > '9') return 0;  // (strtoul would take "-1" or " 4")
    char* end = nullptr;
    const unsigned long v = strtoul(e, &end, 10);
    if (end == e || *end) return 0;
    if (v <= 1) return 0;
    return v > kMax ? kMax : uint32_t(v);
}

// make chunks with add() (add_chunk: false when there is no memory for one, or a limit says no) until the heap has
// `want` of them; `have` = chunks already there. -> how many were made (stops at the first no).
template <class Add>
uint32_t fill(uint32_t want, size_t have, Add&& add) {
    uint32_t made = 0;
    while (have + made < want) {
        if (!add()) break;
        made++;
    }
    return made;
}

}  // namespace gfxdk::chunks_start
