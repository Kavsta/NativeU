// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yexpshbench) YEXP_SHADER_CAPTURE (shcap.h, dk_shcap.h): real draws' complete inputs for the listed pixel shaders, for
// the exactness bench (tools/swhdbase/shbench). On a capture frame a draw of a listed pixel shader is recorded while its
// key (pixel shader, state key) has fewer than N records: buffers and descriptors are read at the draw (the stream
// ring and the arenas are CPU-visible; descriptors come from a CPU shadow of every write, so a slot rewritten later
// in the frame does not matter), images after the frame's submit (queue idle, raw memory copied by the GPU into a
// readback block), then the frame's blobs and records go to <run dir>/shcap.yshcap. Development builds only.
#if YEXP_DEV_TOOLS
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../../yexp/yexp_home.h"  // run_file
#include "dk.h"
#include "dk_shaders.h"
#include "dk_shcap.h"
#include "dk_surfaces.h"
#include "runtime.h"
#include "shcap.h"

namespace gfxdk {

bool g_shcapOn = false, g_shcapFrame = false;

namespace {

struct MemRange { DkGpuAddr gpu; const uint8_t* cpu; uint64_t size; };

// an image a record samples, read after the frame
struct PendingImage {
    shcap::ImgHead head;
    DkGpuAddr pitch = 0;  // the image's bytes through the memory block's plain mapping
    uint64_t hash = 0;    // kImage blob, after the copy
    bool ok = false;
};

struct PendingRecord {
    shcap::Record rec;
    uint64_t shape = 0;  // (yshgather2) its shape key (taken in the shape quota)
    std::vector<int> images;  // per tex ref: index into G.images, -1 = none (null image)
};

struct State {
    bool ready = false;
    shcap::Config cfg;
    shcap::Quota quota;
    shcap::ShapeQuota shape;  // (yshgather2) YEXP_SHADER_CAPTURE_SKIP / _SHAPE_N
    shcap::Quiet quiet;       // (yshgather2) goal counter shcap_quiet
    uint64_t skippedKnown = 0;
    shcap::Stats stats;
    std::vector<uint8_t> imageDesc, samplerDesc;  // CPU shadows of the descriptor sets
    std::unordered_map<uint64_t, std::pair<const uint8_t*, uint32_t>> code;  // (hash << 1 | vertex) -> DKSH bytes
    std::vector<MemRange> memory;
    // per draw: the final surface of each texture slot (prepare_stage), and whether it was noted
    const Surface* tex[2][kMaxSamplers] = {};
    uint32_t texNoted[2] = {};
    // the capture frame's pending output
    shcap::ChunkBuilder chunk;
    std::unordered_set<uint64_t> written;  // blobs in the file (or in this frame's chunk)
    std::vector<PendingImage> images;
    std::unordered_map<DkGpuAddr, int> imageAt;  // pitch address -> index in images (this frame)
    std::vector<PendingRecord> records;
    uint64_t frame = 0;
    FILE* file = nullptr;
    std::string path;
    bool failed = false;
    uint64_t imageBytesFrame = 0;
} G;

constexpr uint64_t kImageBytesPerFrame = 96ull << 20;  // raw image bytes one capture frame may copy

void setup() {
    if (G.ready) return;
    G.ready = true;
    G.cfg = shcap::from_env();
    if (!G.cfg.error.empty()) LOG("[yexp] shcap: %s: capture off", G.cfg.error.c_str());
    g_shcapOn = G.cfg.on;
    if (!g_shcapOn) return;
    G.quota = shcap::Quota(G.cfg.n);
    // (yshgather2) the corpus index: a word given but not usable turns the capture off (no silent full capture)
    {
        const char* skip = getenv("YEXP_SHADER_CAPTURE_SKIP");
        const char* sn = getenv("YEXP_SHADER_CAPTURE_SHAPE_N");
        const uint32_t n = uint32_t(shcap::parse_num(sn, 2, 1, 64));
        if (sn && *sn && shcap::parse_num(sn, 0, 1, 64) == 0) {
            LOG("[yexp] shcap: bad YEXP_SHADER_CAPTURE_SHAPE_N=%s (1..64): capture off", sn);
            g_shcapOn = G.cfg.on = false;
            return;
        }
        if (skip && *skip) {
            std::string text, err;
            FILE* f = fopen(skip, "rb");
            if (f) {
                char buf[16384];
                for (size_t k; (k = fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, k);
                fclose(f);
            }
            if (!f || !G.shape.load(text.data(), text.size(), n, err)) {
                LOG("[yexp] shcap: YEXP_SHADER_CAPTURE_SKIP=%s: %s: capture off", skip, f ? err.c_str() : "cannot read");
                g_shcapOn = G.cfg.on = false;
                return;
            }
            LOG("[yexp] shcap: corpus index %s: %zu shape keys known, %u records per shape key", skip, G.shape.known(), n);
        } else if (sn && *sn) {
            G.shape.enable(n);
            LOG("[yexp] shcap: %u records per shape key (no corpus index)", n);
        }
    }
    G.imageDesc.assign(size_t(kImageDescriptors) * 32, 0);
    G.samplerDesc.assign(size_t(kSamplerDescriptors) * 32, 0);
    LOG("[yexp] shcap: YEXP_SHADER_CAPTURE=%s, %u records per key, frames %llu-%llu every %u, max %llu MiB "
        "(game data: keep it on your own machines)",
        getenv("YEXP_SHADER_CAPTURE"), G.cfg.n, (unsigned long long)G.cfg.first, (unsigned long long)G.cfg.last,
        G.cfg.every, (unsigned long long)(G.cfg.max_bytes >> 20));
}

const uint8_t* cpu_of(DkGpuAddr gpu, uint64_t size) {
    for (const MemRange& m : G.memory)
        if (gpu >= m.gpu && gpu - m.gpu <= m.size && size <= m.size - (gpu - m.gpu)) return m.cpu + (gpu - m.gpu);
    return nullptr;
}

uint64_t add_blob(uint32_t kind, const void* data, size_t len) {
    const uint64_t h = shcap::blob_hash(kind, data, len);
    if (G.written.insert(h).second) {
        G.chunk.blob(kind, h, data, len);
        G.stats.blobs++;
        G.stats.blob_bytes += len;
    }
    return h;
}

bool open_file() {
    if (G.file) return true;
    if (G.failed) return false;
    G.path = yexp::run_file("shcap.yshcap");
    G.file = fopen(G.path.c_str(), "wb");
    if (!G.file) {
        LOG("[yexp] shcap: cannot write %s: capture off", G.path.c_str());
        G.failed = true;
        g_shcapOn = g_shcapFrame = false;
        return false;
    }
    const shcap::FileHead h = shcap::file_head();
    fwrite(&h, sizeof h, 1, G.file);
    G.stats.file_bytes += sizeof h;
    std::string note = "words: YEXP_SHADER_CAPTURE=";
    note += getenv("YEXP_SHADER_CAPTURE");
    for (const char* w : {"YEXP_SHADER_CAPTURE_N", "YEXP_SHADER_CAPTURE_FRAMES", "YEXP_SHADER_CAPTURE_EVERY",
                          "WWHD_DK_DEPTH_COMPRESSION", "WWHD_DK_RT_COMPRESSION"})
        if (const char* v = getenv(w)) note += std::string(" ") + w + "=" + v;
    G.chunk.note(note);
    LOG("[yexp] shcap: writing %s", G.path.c_str());
    return true;
}

void flush_chunk() {
    if (G.chunk.empty() || !open_file()) {
        G.chunk.clear();
        return;
    }
    const shcap::ChunkHead ch = shcap::chunk_head(G.chunk.bytes());
    fwrite(&ch, sizeof ch, 1, G.file);
    fwrite(G.chunk.bytes().data(), 1, G.chunk.size(), G.file);
    fflush(G.file);
    G.stats.file_bytes += sizeof ch + G.chunk.size();
    G.chunk.clear();
    if (G.stats.file_bytes >= G.cfg.max_bytes && !G.stats.full) {
        G.stats.full = true;
        LOG("[yexp] shcap: %llu MiB written: capture stopped (YEXP_SHADER_CAPTURE_MAX_MB)",
            (unsigned long long)(G.stats.file_bytes >> 20));
    }
}

// the image of a sampled surface, noted for the frame's copy; -1: none
int note_image(const Surface* s, uint32_t& flags) {
    if (!s || !s->img.valid) return -1;
    const SurfaceImage& img = s->img;
    const DkGpuAddr pitch = dkMemBlockGetGpuAddr(img.mem.block) + img.mem.offset;
    if (auto it = G.imageAt.find(pitch); it != G.imageAt.end()) return it->second;
    PendingImage p;
    p.head.type = img.type;
    p.head.flags = img.flags;
    p.head.format = img.format;
    p.head.dims[0] = img.pw;
    p.head.dims[1] = img.ph;
    p.head.dims[2] = img.dims2;
    p.head.mips = s->mips;
    p.head.tile_size = img.tileSize;
    p.head.layout_align = dkImageLayoutGetAlignment(&img.layout);
    p.head.layout_size = dkImageLayoutGetSize(&img.layout);
    p.head.iova = dkImageGetGpuAddr(&img.image);
    p.pitch = pitch;
    if (img.flags & DkImageFlags_HwCompression) flags |= shcap::kFlagCompressed;
    if (s->gpuWritten) flags |= shcap::kFlagRtTexture;
    G.images.push_back(p);
    G.imageAt[pitch] = int(G.images.size() - 1);
    G.imageBytesFrame += p.head.layout_size;
    return int(G.images.size() - 1);
}

DkImageFormat view_format(Surface* s, uint32_t slice, bool srgb) {
    DkImageView v;
    target_view(s, 0, slice, &v, srgb);
    return v.format != DkImageFormat_None ? v.format : s->img.format;
}

}  // namespace

bool shcap_requested() {
    setup();
    return g_shcapOn;
}

void shcap_frame_start(uint64_t frame) {
    setup();
    if (!G.records.empty() || !G.images.empty()) {  // a frame that ended without shcap_present (a held frame): its
        G.records.clear();                          // pending image addresses may be reused by now, so drop them
        G.images.clear();
        G.imageAt.clear();
        G.stats.dropped_frames++;
    }
    G.imageBytesFrame = 0;
    g_shcapFrame = g_shcapOn && !G.stats.full && shcap::capture_frame(G.cfg, frame);
    if (g_shcapFrame) {
        G.frame = frame;
        G.stats.capture_frames++;
    }
}

bool shcap_wants(uint64_t psHash) { return g_shcapFrame && shcap::wanted(G.cfg, psHash); }

void shcap_draw_begin() { G.texNoted[0] = G.texNoted[1] = 0; }

void shcap_note_texture(bool vertex, int slot, const Surface* s) {
    if (slot < 0 || slot >= kMaxSamplers) return;
    G.tex[vertex ? 0 : 1][slot] = s;
    G.texNoted[vertex ? 0 : 1] |= 1u << slot;
}

void shcap_note_descriptor(bool sampler, uint32_t id, const void* desc) {
    if (!g_shcapOn) return;
    std::vector<uint8_t>& v = sampler ? G.samplerDesc : G.imageDesc;
    if (size_t(id) * 32 + 32 <= v.size()) memcpy(v.data() + size_t(id) * 32, desc, 32);
}

void shcap_code_loaded(const char* name, const void* dksh, uint32_t size) {
    setup();
    if (!g_shcapOn || !name) return;
    // "vertex shader <16 hex> ..." / "pixel shader <16 hex> ..." (shaders_dk.cpp)
    bool vertex;
    const char* p;
    if (!strncmp(name, "vertex shader ", 14)) vertex = true, p = name + 14;
    else if (!strncmp(name, "pixel shader ", 13)) vertex = false, p = name + 13;
    else return;
    uint64_t h = 0;
    for (int i = 0; i < 16; i++) {
        const int d = shcap::hex_digit(p[i]);
        if (d < 0) return;
        h = h << 4 | uint64_t(d);
    }
    G.code[h << 1 | uint64_t(vertex)] = {static_cast<const uint8_t*>(dksh), size};
}

void shcap_memory(DkGpuAddr gpu, const void* cpu, uint64_t size) {
    G.memory.push_back({gpu, static_cast<const uint8_t*>(cpu), size});
}

void shcap_draw(const ShcapDraw& d) {
    if (!g_shcapFrame || !d.ps || !d.vs) return;
    G.stats.draws_seen++;
    if (G.imageBytesFrame >= kImageBytesPerFrame) return;
    PendingRecord pr;
    shcap::RecHead& h = pr.rec.head;
    h.frame = G.frame;
    h.vs = d.vs->glslHash;
    h.ps = d.ps->glslHash;
    uint32_t flags = 0;
    // shaders as bound
    for (int st = 0; st < 2; st++) {
        const Shader* sh = st ? d.ps : d.vs;
        const auto it = G.code.find(sh->glslHash << 1 | uint64_t(sh->vertex));
        if (it == G.code.end()) return;  // not loaded through code_load by hash (a built-in shader)
        (st ? h.ps_code : h.vs_code) = add_blob(shcap::kDksh, it->second.first, it->second.second);
    }
    // fixed state
    int nTargets = 0, first = -1;
    for (int i = 0; i < 8; i++)
        if (d.colors[i]) {
            nTargets = i + 1;
            if (first < 0) first = i;
        }
    {
        shcap::StateHead sh;
        sh.num_blend = uint32_t(nTargets);
        sh.n_attribs = d.attribCount;
        sh.n_buffers = d.bufferCount;
        sh.sz_raster = sizeof(DkRasterizerState);
        sh.sz_color = sizeof(DkColorState);
        sh.sz_color_write = sizeof(DkColorWriteState);
        sh.sz_blend = sizeof(DkBlendState);
        sh.sz_ds = sizeof(DkDepthStencilState);
        sh.sz_attrib = sizeof(DkVtxAttribState);
        sh.sz_buffer = sizeof(DkVtxBufferState);
        std::vector<uint8_t> b(sizeof sh);
        memcpy(b.data(), &sh, sizeof sh);
        auto put = [&](const void* p, size_t n) {
            const auto* c = static_cast<const uint8_t*>(p);
            b.insert(b.end(), c, c + n);
        };
        put(d.raster, sizeof(DkRasterizerState));
        put(d.color, sizeof(DkColorState));
        put(d.colorWrite, sizeof(DkColorWriteState));
        put(d.blend, size_t(nTargets) * sizeof(DkBlendState));
        put(d.depthStencil, sizeof(DkDepthStencilState));
        put(d.attribs, size_t(d.attribCount) * sizeof(DkVtxAttribState));
        put(d.bufferStates, size_t(d.bufferCount) * sizeof(DkVtxBufferState));
        h.state = add_blob(shcap::kState, b.data(), b.size());
    }
    // targets
    h.ncolors = uint32_t(nTargets);
    for (int i = 0; i < nTargets; i++) {
        const int c = d.colors[i] ? i : first;
        Surface* s = d.colors[c];
        h.color_fmt[i] = view_format(s, d.slices[c], d.srgbViews[c]);
        h.color_w[i] = s->img.pw;
        h.color_h[i] = s->img.ph;
    }
    if (d.depth) {
        h.depth_fmt = d.depth->img.format;
        h.depth_w = d.depth->img.pw;
        h.depth_h = d.depth->img.ph;
    }
    // dynamic state and the draw
    memcpy(h.viewport, &d.viewport, sizeof h.viewport);
    h.flip_y = d.flipY;
    // (yshgather2) a shape the corpus already holds SHAPE_N records of costs nothing more
    pr.shape = shcap::shape_key(h.vs, h.ps, h.state, h.color_fmt, h.depth_fmt, d.prim, h.flip_y);
    if (!G.shape.want(pr.shape)) {
        G.skippedKnown++;
        return;
    }
    h.scissor[0] = d.scissor.x, h.scissor[1] = d.scissor.y, h.scissor[2] = d.scissor.width, h.scissor[3] = d.scissor.height;
    memcpy(h.blend_const, d.blendConst, sizeof h.blend_const);
    h.stencil[0] = d.stencil[0], h.stencil[1] = d.stencil[1];
    h.has_bias = d.hasBias;
    memcpy(h.bias, d.bias, sizeof h.bias);
    h.point_size = d.pointSize;
    h.prim = d.prim;
    h.indexed = d.indexed;
    h.idx_format = d.idxFormat;
    h.count = d.count;
    h.instances = d.instances;
    h.first = d.first;
    h.vertex_offset = d.vertexOffset;
    h.restart = d.restart;
    h.restart_index = d.restartIndex;
    if (d.indexed) {
        const uint32_t bytes = d.count * (d.idxFormat == DkIdxFormat_Uint32 ? 4u : d.idxFormat == DkIdxFormat_Uint16 ? 2u : 1u);
        const uint8_t* p = cpu_of(d.idxAddr, bytes);
        if (!p) flags |= shcap::kFlagIncomplete;
        else h.index_blob = add_blob(shcap::kIndex, p, bytes);
    }
    // uniform buffers (the ufBlock: the values packed for this draw, the GPU's copy may be pushed over later)
    uint64_t pixelUniforms = 0;
    for (int st = 0; st < 2; st++) {
        const Shader* sh = st ? d.ps : d.vs;
        if (sh->ufBlockSlot >= 0) h.uf_slots |= uint32_t(sh->ufBlockSlot + 1) << (8 * st);
        for (uint32_t m = d.uboMask[st]; m; m &= m - 1) {
            const uint32_t slot = __builtin_ctz(m);
            const DkBufExtents& e = d.ubo[st][slot];
            std::vector<uint8_t> bytes;
            const uint8_t* uf;
            uint32_t ufSize;
            if (int(slot) == sh->ufBlockSlot && uniform_cache_bytes(*sh, &uf, &ufSize)) {
                bytes.assign(e.size, 0);
                memcpy(bytes.data(), uf, std::min<uint32_t>(ufSize, e.size));
            } else if (const uint8_t* p = cpu_of(e.addr, e.size))
                bytes.assign(p, p + e.size);
            else {
                flags |= shcap::kFlagIncomplete;
                continue;
            }
            shcap::UboRef u;
            u.stage = uint8_t(st);
            u.slot = uint8_t(slot);
            u.size = e.size;
            u.blob = add_blob(shcap::kUbo, bytes.data(), bytes.size());
            if (st == 1) pixelUniforms = pixelUniforms * 0x100000001B3ull ^ u.blob;
            pr.rec.ubo.push_back(u);
        }
    }
    // the state key (state blob, targets, the pixel stage's uniform bytes) before any further blob or image: a draw
    // whose key is full costs nothing more
    {
        const uint64_t k[4] = {h.state, shcap::xxh64(h.color_fmt, sizeof h.color_fmt) ^ h.depth_fmt, pixelUniforms,
                               uint64_t(h.prim) << 32 | h.flip_y};
        h.state_key = shcap::xxh64(k, sizeof k, 1);
    }
    h.key = shcap::Quota::key(h.ps, h.state_key);
    if (!G.quota.want(h.key) || (flags & shcap::kFlagIncomplete)) {
        if (flags & shcap::kFlagIncomplete) G.stats.skipped_incomplete++;
        else G.stats.skipped_quota++;
        return;
    }
    // vertex buffers (the stream's copies are written by now: stream_copies_finish before reading)
    if (d.vtxMask) stream_copies_finish();
    for (uint32_t m = d.vtxMask; m; m &= m - 1) {
        const uint32_t slot = __builtin_ctz(m);
        const DkBufExtents& e = d.vtx[slot];
        const uint8_t* p = cpu_of(e.addr, e.size);
        if (!p) {
            flags |= shcap::kFlagIncomplete;
            continue;
        }
        shcap::VtxRef v;
        v.slot = slot;
        v.size = e.size;
        v.blob = add_blob(shcap::kVertex, p, e.size);
        pr.rec.vtx.push_back(v);
    }
    // textures: descriptors from the shadow, images noted for the copy
    for (int st = 0; st < 2; st++)
        for (uint32_t m = d.texMask[st]; m; m &= m - 1) {
            const uint32_t slot = __builtin_ctz(m);
            const DkResHandle hd = d.tex[st][slot];
            const uint32_t imageId = hd & ((1u << 20) - 1), samplerId = hd >> 20;
            if (size_t(imageId) * 32 >= G.imageDesc.size() || size_t(samplerId) * 32 >= G.samplerDesc.size()) {
                flags |= shcap::kFlagIncomplete;
                continue;
            }
            shcap::TexRef t;
            t.stage = uint8_t(st);
            t.slot = uint8_t(slot);
            t.tic = add_blob(shcap::kTic, G.imageDesc.data() + size_t(imageId) * 32, 32);
            t.tsc = add_blob(shcap::kTsc, G.samplerDesc.data() + size_t(samplerId) * 32, 32);
            const Surface* s = (G.texNoted[st] >> slot & 1) ? G.tex[st][slot] : nullptr;
            int img = note_image(s, flags);
            if (img >= 0) {
                // the descriptor must point into that image (else the note and the handle disagree)
                const uint64_t a = shcap::tic_address(G.imageDesc.data() + size_t(imageId) * 32);
                const shcap::ImgHead& ih = G.images[img].head;
                if (a < ih.iova || a >= ih.iova + ih.layout_size) {
                    flags |= shcap::kFlagIncomplete;
                    img = -1;
                }
            } else {
                t.null_image = 1;
                flags |= shcap::kFlagNullTexture;
            }
            pr.rec.tex.push_back(t);
            pr.images.push_back(img);
        }
    h.flags = flags;
    if ((flags & (shcap::kFlagIncomplete | shcap::kFlagCompressed)) || !G.quota.take(h.key)) {
        if (flags & (shcap::kFlagIncomplete | shcap::kFlagCompressed)) G.stats.skipped_incomplete++;
        else G.stats.skipped_quota++;
        return;  // (its blobs stay in the chunk: harmless, deduplicated)
    }
    if (!G.shape.take(pr.shape)) {  // (yshgather2) a record of this shape was taken earlier in this frame
        G.quota.give_back(h.key);
        G.skippedKnown++;
        return;
    }
    G.records.push_back(std::move(pr));
}

void shcap_present() {
    if (!g_shcapFrame) return;
    g_shcapFrame = false;
    uint64_t added = 0;  // (yshgather2) records this frame wrote
    if (!G.records.empty() && !G.images.empty()) {
        // the images' raw bytes: the GPU copies them (plain mapping, as stored) into a readback block after the frame
        uint64_t total = 0;
        for (const PendingImage& p : G.images) total += (p.head.layout_size + 255) & ~255ull;
        const uint32_t size = uint32_t((total + DK_MEMBLOCK_ALIGNMENT - 1) & ~uint64_t(DK_MEMBLOCK_ALIGNMENT - 1));
        LOG("[yexp] shcap: frame %llu: %zu records, %zu images (%.1f MiB) copied back", (unsigned long long)G.frame,
            G.records.size(), G.images.size(), double(total) / 1048576.0);
        log_flush();  // deko3d aborts when a creation fails
        DkMemBlockMaker m;
        dkMemBlockMakerDefaults(&m, R.device, size);
        m.flags = DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuUncached;
        DkMemBlock mem = dkMemBlockCreate(&m);
        dkMemBlockFlushCpuCache(mem, 0, size);
        dkMemBlockMakerDefaults(&m, R.device, 64 << 10);
        m.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
        DkMemBlock cmdMem = dkMemBlockCreate(&m);
        DkCmdBufMaker cm;
        dkCmdBufMakerDefaults(&cm, R.device);
        DkCmdBuf cmd = dkCmdBufCreate(&cm);
        dkCmdBufAddMemory(cmd, cmdMem, 0, 64 << 10);
        dkQueueWaitIdle(R.queue);  // the frame's draws wrote what they wrote
        dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
        std::vector<uint64_t> at;
        uint64_t o = 0;
        for (const PendingImage& p : G.images) {
            at.push_back(o);
            for (uint64_t done = 0; done < p.head.layout_size;) {
                const uint32_t n = uint32_t(std::min<uint64_t>(p.head.layout_size - done, 1u << 30));
                dkCmdBufCopyBuffer(cmd, p.pitch + done, dkMemBlockGetGpuAddr(mem) + o + done, n);
                done += n;
            }
            o += (p.head.layout_size + 255) & ~255ull;
        }
        dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_L2Cache);
        dkQueueSubmitCommands(R.queue, dkCmdBufFinishList(cmd));
        dkQueueWaitIdle(R.queue);
        const bool bad = dkQueueIsInErrorState(R.queue);
        dkMemBlockFlushCpuCache(mem, 0, size);
        const uint8_t* cpu = static_cast<const uint8_t*>(dkMemBlockGetCpuAddr(mem));
        std::vector<uint8_t> b;
        for (size_t i = 0; i < G.images.size() && !bad; i++) {
            PendingImage& p = G.images[i];
            b.resize(sizeof p.head + p.head.layout_size);
            memcpy(b.data(), &p.head, sizeof p.head);
            memcpy(b.data() + sizeof p.head, cpu + at[i], p.head.layout_size);
            p.hash = add_blob(shcap::kImage, b.data(), b.size());
            p.ok = true;
            G.stats.image_bytes += p.head.layout_size;
        }
        dkCmdBufDestroy(cmd);
        dkMemBlockDestroy(cmdMem);
        dkMemBlockDestroy(mem);
        if (bad) LOG("[yexp] shcap: the queue went into an error state during the image copies: frame dropped");
    }
    for (PendingRecord& pr : G.records) {
        bool ok = true;
        for (size_t i = 0; i < pr.rec.tex.size(); i++) {
            const int img = pr.images[i];
            if (img < 0) continue;
            if (!G.images[img].ok) ok = false;
            else pr.rec.tex[i].image = G.images[img].hash;
        }
        if (!ok) {
            G.quota.give_back(pr.rec.head.key);
            G.shape.give_back(pr.shape);
            G.stats.skipped_incomplete++;
            continue;
        }
        G.chunk.record(shcap::encode_record(pr.rec));
        G.stats.records++;
        added++;
    }
    flush_chunk();
    G.quiet.frame_done(added);
    LOG("%s known=%llu quiet=%llu", shcap::stats_line(G.stats, G.quota.keys()).c_str(), (unsigned long long)G.skippedKnown,
        (unsigned long long)G.quiet.frames);
    G.records.clear();
    G.images.clear();
    G.imageAt.clear();
    G.imageBytesFrame = 0;
}

// (yshgather2) goal counters (yexp_exit_switch.cpp goal_reached): shcap_quiet = capture frames in a row without a new
// record (absolute), shcap_records = records written (counted from the goal's point). false: capture off / other name
bool shcap_goal_value(const std::string& name, uint64_t& v, bool& relative) {
    if (!g_shcapOn && G.stats.records == 0) return false;
    // (a FULL file takes no more frames: it counts as quiet for good, so a goal on it still ends the run)
    if (name == "shcap_quiet") return relative = true, v = G.stats.full ? (~0ull >> 1) : G.quiet.frames, true;
    if (name == "shcap_records") return relative = false, v = G.quiet.total, true;
    return false;
}

}  // namespace gfxdk
#endif
