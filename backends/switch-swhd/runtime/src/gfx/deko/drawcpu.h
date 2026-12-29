// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base drawcpu) licence TBD by USER.
//
// The render thread's per-draw CPU cost (HW 2026-12-28, Yoshi 1-1: ~32 us of render CPU per draw, 280-550 draws a
// frame). Words, all off unless set (env.txt):
//   YEXP_DRAWPROF=1       '[yexp] drawprof' every 5 s: the texture, vertex and index stages in parts (us per draw,
//                         sampled draws as the [dk] lines), bytes copied vs reused, per frame
//   YEXP_IDX_PERSIST=1|2  index lists kept across frames in their own GPU memory (persist_cache.h): a list whose guest
//                         bytes hash the same is bound without converting or copying; 2 = verify (each hit converted
//                         again and compared byte for byte; mismatches counted and drawn from the fresh list)
//   YEXP_VTX_PERSIST=1|2  the same for vertex streams; 2 = each hit compared with the guest bytes
//   YEXP_IDX_PERSIST_MB / YEXP_VTX_PERSIST_MB  the arenas (default 4 / 16 MiB; GPU memory, CPU-uncached)
// '[yexp] persist' every 5 s while either is on.
#pragma once
#include <cstddef>
#include <cstdint>

#include "dk.h"
#include "persist_cache.h"

namespace gfxdk {

int idx_persist_mode();  // 0, 1, 2 (verify)
int vtx_persist_mode();
bool drawprof_on();

// 64-bit content hash of guest bytes (XXH3)
uint64_t persist_hash(const void* data, size_t bytes);

// ---- index lists (draw.cpp index_list)
struct PersistIndex {
    StreamSlice slice;
    const void* cpu = nullptr;  // the copy's bytes (verify mode reads them; CPU-uncached: slow)
    uint32_t count = 0, format = 0, minIndex = 0, maxIndex = 0;
};
bool idx_persist_skipped(uint64_t key);
bool idx_persist_find(uint64_t key, const persist::Ident& id, uint64_t hash, PersistIndex& out);
// a new copy (out = count, format, min, max); empty slice: no room (the caller streams it)
StreamSlice idx_persist_store(uint64_t key, const persist::Ident& id, uint64_t hash, const void* data, uint32_t bytes,
                              const uint32_t out[4]);
void idx_persist_verified(uint64_t key, bool same);  // (verify mode) a hit compared; a mismatch forgets the copy
void idx_persist_forget(uint64_t key);  // its guest bytes changed while the copy was made
uint64_t idx_persist_hash(const void* data, size_t bytes);  // persist_hash, timed into the arena's figures

// ---- vertex streams (memory.cpp stream_guest_vertices): the copy, or an empty slice (the caller streams it)
StreamSlice vtx_persist(uint32_t addr, uint32_t size);

// ---- YEXP_DRAWPROF: sampled times (x kDrawTimeSample, as R.perf) and counts, draw.cpp
struct DrawProf {
    uint64_t texUnits = 0, texHits = 0;
    uint64_t texHitNs = 0, texUploadCheckNs = 0, texMissNs = 0, texPostNs = 0;
    uint64_t vtxStreams = 0, vtxLayoutNs = 0, vtxCopyNs = 0, vtxBindNs = 0, vtxCopiedBytes = 0, vtxReusedBytes = 0;
    uint64_t idxConvertBytes = 0, idxPersistHits = 0;
    uint64_t uboCopiedBytes = 0;
};
extern DrawProf g_dprof;
// the 5 s lines ('[yexp] drawprof', '[yexp] persist'), from draw.cpp log_resource_stats
void log_drawcpu_stats(uint64_t executed, uint64_t frames);

}  // namespace gfxdk
