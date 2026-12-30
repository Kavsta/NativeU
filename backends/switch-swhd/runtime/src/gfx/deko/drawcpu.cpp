// SPDX-License-Identifier: MPL-2.0
// (swhd-base drawcpu) MPL-2.0. The glue of drawcpu.h: the words, the two arenas (GPU memory blocks for
// index lists and vertex streams kept across frames, persist_cache.h), the content hash and the 5 s lines.
// Render thread only.
#include "dk_shcap.h"  // (yexpshbench)
#include "drawcpu.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#define XXH_INLINE_ALL
#include "../../../third_party/xxhash/xxhash.h"
#include "runtime.h"

namespace gfxdk {

namespace {
int word_mode(const char* name) {
    const char* e = getenv(name);
    if (!e || !*e || e[0] == '0') return 0;
    return e[0] == '2' ? 2 : 1;
}
uint32_t word_mib(const char* name, uint32_t fallback) {
    const char* e = getenv(name);
    const long v = e && *e ? strtol(e, nullptr, 10) : long(fallback);
    return uint32_t(std::clamp<long>(v, 1, 256));
}

// a frame the GPU is done with: older than the frame slots (frame_begin waited for their fences), or its fence passed
bool retired(uint64_t f) { return f + kFrames <= R.frame + 1 || (f <= R.frame && frame_done(f)); }

struct Arena {
    const char* what;
    DkMemBlock block = nullptr;
    uint8_t* cpu = nullptr;
    DkGpuAddr gpu = 0;
    bool failed = false;
    persist::Cache cache;
    uint64_t verified = 0, mismatches = 0;
    uint64_t hashNs = 0, hashes = 0;
    // made at the first use: CPU-uncached and GPU-cached as the stream ring (written by the CPU before the submit
    // whose draws read it, never while a frame in flight reads that range: persist_cache.h)
    bool ready(uint32_t mib) {
        if (block) return true;
        if (failed) return false;
        const uint32_t size = mib << 20;
        LOG("[dk] creating a memory block: %s, %u KiB (flags 0x%X)", what, size >> 10,
            unsigned(DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached));
        log_flush();  // (deko3d aborts on a failed creation: the line above names it)
        DkMemBlockMaker m;
        dkMemBlockMakerDefaults(&m, R.device, size);
        m.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
        block = dkMemBlockCreate(&m);
        if (!block) {
            failed = true;
            return false;
        }
        cpu = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(block));
        gpu = dkMemBlockGetGpuAddr(block);
        shcap_memory(gpu, cpu, size);  // (yexpshbench)
        cache.reset(size, 256);
        LOG("[dk] memory block: %s at GPU address 0x%llX", what, (unsigned long long)gpu);
        return true;
    }
};
Arena g_idx{"(drawcpu) index lists kept across frames (YEXP_IDX_PERSIST)"};
Arena g_vtx{"(drawcpu) vertex streams kept across frames (YEXP_VTX_PERSIST)"};

uint64_t timed_hash(Arena& a, const void* data, size_t bytes) {
    if (!R.timedDraw) return XXH3_64bits(data, bytes);
    const uint64_t t0 = now_ns();
    const uint64_t h = XXH3_64bits(data, bytes);
    a.hashNs += (now_ns() - t0) * kDrawTimeSample;
    a.hashes += kDrawTimeSample;
    return h;
}
}  // namespace

DrawProf g_dprof;

int idx_persist_mode() {
    static const int m = word_mode("YEXP_IDX_PERSIST");
    return m;
}
int vtx_persist_mode() {
    static const int m = word_mode("YEXP_VTX_PERSIST");
    return m;
}
bool drawprof_on() {
    static const bool on = word_mode("YEXP_DRAWPROF") != 0;
    return on;
}

uint64_t persist_hash(const void* data, size_t bytes) { return XXH3_64bits(data, bytes); }

bool idx_persist_skipped(uint64_t key) {
    static const uint32_t mib = word_mib("YEXP_IDX_PERSIST_MB", 4);
    if (!g_idx.ready(mib)) return true;
    return g_idx.cache.skipped(key, R.frame + 1);
}

bool idx_persist_find(uint64_t key, const persist::Ident& id, uint64_t hash, PersistIndex& out) {
    persist::Hit h;
    if (!g_idx.block || !g_idx.cache.find(key, id, hash, R.frame + 1, h)) return false;
    out.slice = {g_idx.gpu + h.offset, h.size};
    out.cpu = g_idx.cpu + h.offset;
    out.count = h.out[0];
    out.format = h.out[1];
    out.minIndex = h.out[2];
    out.maxIndex = h.out[3];
    return true;
}

StreamSlice idx_persist_store(uint64_t key, const persist::Ident& id, uint64_t hash, const void* data, uint32_t bytes,
                              const uint32_t out[4]) {
    if (!g_idx.block) return {};
    const uint32_t at = g_idx.cache.insert(key, id, hash, bytes, out, R.frame + 1, retired);
    if (at == persist::kNone) return {};
    memcpy(g_idx.cpu + at, data, bytes);
    return {g_idx.gpu + at, bytes};
}

void idx_persist_forget(uint64_t key) { g_idx.cache.forget(key); }

void idx_persist_verified(uint64_t key, bool same) {
    g_idx.verified++;
    if (!same) g_idx.cache.forget(key);
    if (!same && g_idx.mismatches++ < 8) LOG("[yexp] persist: VERIFY MISMATCH index list (frame %llu)", (unsigned long long)R.frame + 1);
}

uint64_t idx_persist_hash(const void* data, size_t bytes) { return timed_hash(g_idx, data, bytes); }

StreamSlice vtx_persist(uint32_t addr, uint32_t size) {
    static const uint32_t mib = word_mib("YEXP_VTX_PERSIST_MB", 16);
    if (!size || !g_vtx.ready(mib) || size > g_vtx.cache.capacity()) return {};
    const uint64_t frame = R.frame + 1;
    const uint64_t key = uint64_t(addr) | uint64_t(size) << 32;
    if (g_vtx.cache.skipped(key, frame)) return {};
    const void* src = mem::ptr(addr);
    const uint64_t hash = timed_hash(g_vtx, src, size);
    persist::Ident id;
    id.w[0] = addr;
    id.w[1] = size;
    persist::Hit h;
    if (g_vtx.cache.find(key, id, hash, frame, h)) {
        if (vtx_persist_mode() == 2) {
            const bool same = h.size == size && !memcmp(g_vtx.cpu + h.offset, src, size);
            g_vtx.verified++;
            if (!same) {
                g_vtx.cache.forget(key);
                if (g_vtx.mismatches++ < 8)
                    LOG("[yexp] persist: VERIFY MISMATCH vertex stream %08X +%u (frame %llu)", addr, size,
                        (unsigned long long)frame);
                return {};  // (drawn from the stream)
            }
        }
        R.perf.reusedBytes += size;
        return {g_vtx.gpu + h.offset, size};
    }
    const uint32_t at = g_vtx.cache.insert(key, id, hash, size, nullptr, frame, retired);
    if (at == persist::kNone) return {};
    memcpy(g_vtx.cpu + at, src, size);
    // the guest bytes changed while they were hashed and copied (another core writing them): the copy may not be the
    // hashed content, so it is drawn this once (as the stream's copy would be) and not found again
    if (XXH3_64bits(src, size) != hash) g_vtx.cache.forget(key);
    R.perf.streamBytes += size;  // (copied, as the stream's)
    return {g_vtx.gpu + at, size};
}

void log_drawcpu_stats(uint64_t executed, uint64_t frames) {
    const DrawProf p = g_dprof;
    g_dprof = {};
    auto us = [&](uint64_t ns) { return executed ? double(ns) / 1e3 / double(executed) : 0.0; };
    auto perFrame = [&](uint64_t n) { return frames ? double(n) / double(frames) : 0.0; };
    if (drawprof_on())
        LOG("[yexp] drawprof draws_f=%.1f tex_units_f=%.1f tex_hit_pct=%.1f tex_hit_us=%.2f tex_upchk_us=%.2f "
            "tex_miss_us=%.2f tex_post_us=%.2f vtx_streams_f=%.1f vtx_layout_us=%.2f vtx_copy_us=%.2f vtx_bind_us=%.2f "
            "vtx_copied_kib_f=%.1f vtx_reused_kib_f=%.1f idx_convert_kib_f=%.1f idx_persist_hits_f=%.1f "
            "ubo_copied_kib_f=%.1f",
            perFrame(executed), perFrame(p.texUnits), p.texUnits ? 100.0 * double(p.texHits) / double(p.texUnits) : 0.0,
            us(p.texHitNs), us(p.texUploadCheckNs), us(p.texMissNs), us(p.texPostNs), perFrame(p.vtxStreams),
            us(p.vtxLayoutNs), us(p.vtxCopyNs), us(p.vtxBindNs), perFrame(p.vtxCopiedBytes) / 1024.0,
            perFrame(p.vtxReusedBytes) / 1024.0, perFrame(p.idxConvertBytes) / 1024.0,
            perFrame(p.idxPersistHits), perFrame(p.uboCopiedBytes) / 1024.0);
    for (Arena* a : {&g_idx, &g_vtx}) {
        if (!a->block) continue;
        const persist::Stats s = a->cache.stats;
        a->cache.stats = {};
        LOG("[yexp] persist %s hits_f=%.1f miss_new_f=%.1f miss_changed_f=%.1f skipped_f=%.1f blocked_f=%.2f "
            "toobig_f=%.2f evicted_f=%.1f forgotten_f=%.2f hit_kib_f=%.1f insert_kib_f=%.1f records=%zu hash_us_each=%.2f "
            "verified=%llu mismatches=%llu",
            a == &g_idx ? "idx" : "vtx", perFrame(s.hits), perFrame(s.missNew), perFrame(s.missChanged),
            perFrame(s.skipped), perFrame(s.insertBlocked), perFrame(s.insertTooBig), perFrame(s.evicted), perFrame(s.forgotten),
            perFrame(s.hitBytes) / 1024.0, perFrame(s.insertBytes) / 1024.0, a->cache.records(),
            a->hashes ? double(a->hashNs) / 1e3 / double(a->hashes) : 0.0, (unsigned long long)a->verified,
            (unsigned long long)a->mismatches);
        a->hashNs = a->hashes = 0;
    }
}

}  // namespace gfxdk
