// SPDX-License-Identifier: MPL-2.0
// (swhd-base) MPL-2.0. Host unit tests of runtime/src/yexp/yexp_gs.h (YEXP_GS), synthetic data only.
#include "yexp_gs.h"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <vector>

// (yexp_gs.cpp's globals are not linked here)
std::atomic<uint64_t> g_yexp_gs_draws{0}, g_yexp_gs_drawn{0}, g_yexp_gs_not_ready{0};

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

using namespace yexp_gs;

// a big-endian guest memory of words (the HLE's ld32 reads values)
struct Mem {
    std::map<uint32_t, uint32_t> w;
    void st(uint32_t a, uint32_t v) { w[a] = v; }
    uint32_t operator()(uint32_t a) const {
        auto it = w.find(a);
        return it == w.end() ? 0 : it->second;
    }
};

static uint32_t value_of(const RegWrite* w, size_t n, uint32_t reg, int* count = nullptr) {
    uint32_t v = 0xDEADBEEF;
    int c = 0;
    for (size_t i = 0; i < n; i++)
        if (w[i].reg == reg) {
            v = w[i].value;
            c++;
        }
    if (count) *count = c;
    return v;
}

// a GX2GeometryShader at gs with direct program pointers and n out ids
static void make_gs(Mem& m, uint32_t gs, uint32_t ids, bool streamout) {
    for (uint32_t i = 0; i < 19; i++) m.st(gs + 4 * i, 0x1000 + i);  // regs[i]
    m.st(gs + 4 * 2, 0x00000003);   // VGT_GS_MODE
    m.st(gs + 4 * 7, ids);          // the out id count
    m.st(gs + kGsShaderSize, 0x240);
    m.st(gs + kGsShaderPtr, 0x10203400);
    m.st(gs + kGsCopySize, 0x180);
    m.st(gs + kGsCopyPtr, 0x20304500);
    m.st(gs + kGsRingItemsize, 0x12340);  // (bit 16 set: masked to 15 bits)
    m.st(gs + kGsUseStreamout, streamout ? 1 : 0);
    for (uint32_t i = 0; i < 4; i++) m.st(gs + kGsStreamoutStride + 4 * i, 16 * (i + 1));
}

static void test_words() {
    CHECK(parse_mode(nullptr) == 0);
    CHECK(parse_mode("") == 0);
    CHECK(parse_mode("0") == 0);
    CHECK(parse_mode("1") == 1);
    CHECK(parse_mode("2") == 0);
    CHECK(parse_mode("11") == 0);
    CHECK(parse_mode("x") == 0);
}

static void test_gate() {
    CHECK(!gs_mode(0));
    CHECK(gs_mode(1) && gs_mode(2) && gs_mode(3));
    CHECK(!gs_mode(4));  // (other fields of VGT_GS_MODE only)
    CHECK(!gs_mode(0xFFFFFFFCu));
    // without the word a GS draw is skipped (as before); with it, run; a non-GS draw never
    CHECK(skip_draw(3, false));
    CHECK(skip_draw(1, false));
    CHECK(!skip_draw(3, true));
    CHECK(!skip_draw(0, false));
    CHECK(!skip_draw(0, true));
    CHECK(!skip_draw(0x100, false));
}

static void test_writes() {
    Mem m;
    RegWrite w[kMaxWrites];
    CHECK(geometry_shader_writes(0, m, w) == 0);

    const uint32_t gs = 0x30000000;
    make_gs(m, gs, 3, false);
    size_t n = geometry_shader_writes(gs, m, w);
    CHECK(n == 6 + 1 + 3 + 1 + 3 + 2);  // GS program 2, resources, prim, mode, vert item, stream-out en; copy 3; cntl; ids; config, ring
    CHECK(value_of(w, n, kSqPgmStartGs) == 0x10203400u >> 8);
    CHECK(value_of(w, n, kSqPgmStartGs + 1) == 0x240u >> 3);
    CHECK(value_of(w, n, kSqPgmResourcesGs) == 0x1000);
    CHECK(value_of(w, n, kVgtGsOutPrimType) == 0x1001);
    CHECK(value_of(w, n, kVgtGsMode) == 3);
    CHECK(value_of(w, n, kSqGsVertItemsize) == 0x1005);
    CHECK(value_of(w, n, kVgtStrmoutBufferEn) == 0x1012);
    CHECK(value_of(w, n, kSqPgmStartVs) == 0x20304500u >> 8);
    CHECK(value_of(w, n, kSqPgmStartVs + 1) == 0x180u >> 3);
    CHECK(value_of(w, n, kSqPgmResourcesVs) == 0x1004);
    CHECK(value_of(w, n, kPaClVsOutCntl) == 0x1003);
    CHECK(value_of(w, n, kSpiVsOutConfig) == 0x1006);
    CHECK(value_of(w, n, kSqGsvsRingItemsize) == (0x12340u & 0x7FFF));
    for (uint32_t i = 0; i < 3; i++) CHECK(value_of(w, n, kSpiVsOutId0 + i) == 0x1008 + i);
    CHECK(value_of(w, n, kSpiVsOutId0 + 3) == 0xDEADBEEF);  // only the shader's own ids
    CHECK(value_of(w, n, kVgtStrmoutVtxStride0) == 0xDEADBEEF);  // no stream-out: strides left
    CHECK(value_of(w, n, kSqPgmStartEs) == 0xDEADBEEF);  // the ES registers are GX2SetVertexShader's
    // GX2's order: the GS program first, the ring item size last, the copy shader after the GS's own
    CHECK(w[0].reg == kSqPgmStartGs && w[n - 1].reg == kSqGsvsRingItemsize);
    size_t gsAt = n, copyAt = n;
    for (size_t i = 0; i < n; i++) {
        if (w[i].reg == kVgtGsMode) gsAt = i;
        if (w[i].reg == kSqPgmStartVs) copyAt = i;
    }
    CHECK(gsAt < copyAt);

    // stream-out: 4 strides in words (bytes >> 2), registers 4 apart
    make_gs(m, gs, 0, true);
    n = geometry_shader_writes(gs, m, w);
    for (uint32_t i = 0; i < 4; i++) CHECK(value_of(w, n, kVgtStrmoutVtxStride0 + 4 * i) == 4 * (i + 1));
    CHECK(value_of(w, n, kSpiVsOutId0) == 0xDEADBEEF);

    // out ids clamp at 10
    make_gs(m, gs, 50, false);
    n = geometry_shader_writes(gs, m, w);
    int c = 0;
    for (uint32_t i = 0; i < 10; i++) CHECK(value_of(w, n, kSpiVsOutId0 + i) == 0x1008 + i);
    value_of(w, n, kSpiVsOutId0 + 10, &c);
    CHECK(c == 0);
    CHECK(n <= kMaxWrites);
    // streamout + 10 ids: everything still fits
    make_gs(m, gs, 10, true);
    n = geometry_shader_writes(gs, m, w);
    CHECK(n == 6 + 1 + 4 + 3 + 1 + 10 + 2);
    CHECK(n <= kMaxWrites);

    // a mode word without the mode bits: SCENARIO_G
    make_gs(m, gs, 0, false);
    m.st(gs + 4 * 2, 0x100);
    n = geometry_shader_writes(gs, m, w);
    CHECK(value_of(w, n, kVgtGsMode) == 0x103);
    m.st(gs + 4 * 2, 0x2);
    n = geometry_shader_writes(gs, m, w);
    CHECK(value_of(w, n, kVgtGsMode) == 0x2);

    // the R API: no pointers, the GX2RBuffer (elementSize x elementCount at +C)
    Mem r;
    make_gs(r, gs, 0, false);
    r.st(gs + kGsShaderPtr, 0);
    r.st(gs + kGsCopyPtr, 0);
    r.st(gs + kGsRBuffer + 4, 4);
    r.st(gs + kGsRBuffer + 8, 0x40);
    r.st(gs + kGsRBuffer + 0xC, 0x40506700);
    r.st(gs + kGsRBufferCopy + 4, 8);
    r.st(gs + kGsRBufferCopy + 8, 0x10);
    r.st(gs + kGsRBufferCopy + 0xC, 0x50607800);
    n = geometry_shader_writes(gs, r, w);
    CHECK(value_of(w, n, kSqPgmStartGs) == 0x40506700u >> 8);
    CHECK(value_of(w, n, kSqPgmStartGs + 1) == (4u * 0x40) >> 3);
    CHECK(value_of(w, n, kSqPgmStartVs) == 0x50607800u >> 8);
    CHECK(value_of(w, n, kSqPgmStartVs + 1) == (8u * 0x10) >> 3);
}

static void test_records() {
    CHECK(record_stage(false, false, false) == kRecPixel);
    CHECK(record_stage(true, false, false) == kRecVertex);
    CHECK(record_stage(true, false, true) == kRecVertexEs);
    CHECK(record_stage(false, true, false) == kRecGeometry);
    CHECK(record_stage(true, true, true) == kRecGeometry);  // (geometry wins)
    CHECK(record_stage(false, false, true) == kRecPixel);   // (es only for vertex shaders)
    CHECK(record_is_vertex(kRecVertex) && record_is_vertex(kRecVertexEs));
    CHECK(!record_is_vertex(kRecPixel) && !record_is_vertex(kRecGeometry));
    CHECK(record_known(0) && record_known(3) && !record_known(4));

    // round trip: head, a body, the ES tail
    for (uint8_t stage : {kRecPixel, kRecVertex, kRecGeometry, kRecVertexEs}) {
        RecordHead h;
        h.stage = stage;
        h.key = 0x0123456789ABCDEFull ^ stage;
        h.base = 0xFEDCBA9876543210ull;
        h.units = 0x5;
        h.exports = stage == kRecVertex ? 0xF0u : 0;
        h.glslHash = 0x1111222233334444ull;
        std::vector<uint8_t> p;
        put_head(p, h);
        CHECK(p.size() == kRecordHeadSize);
        const uint8_t body[7] = {1, 2, 3, 4, 5, 6, 7};
        p.insert(p.end(), body, body + 7);
        put_tail(p, stage, 9);
        CHECK(p.size() == kRecordHeadSize + 7 + tail_size(stage));
        // the start-up scan's fixed offsets (shaders_dk.cpp shaders_init): key +1, base +9, units +17, exports +21
        uint64_t k;
        std::memcpy(&k, p.data() + 1, 8);
        CHECK(k == h.key);
        uint32_t u, e;
        std::memcpy(&u, p.data() + 17, 4);
        std::memcpy(&e, p.data() + 21, 4);
        CHECK(u == h.units && e == h.exports);
        RecordHead b;
        CHECK(read_head(p.data(), p.size(), &b));
        CHECK(b.stage == h.stage && b.key == h.key && b.base == h.base && b.units == h.units && b.exports == h.exports &&
              b.glslHash == h.glslHash);
        uint32_t ring = 77;
        CHECK(read_tail(p.data(), p.size(), stage, &ring));
        CHECK(ring == (stage == kRecVertexEs ? 9u : 0u));
        CHECK(record_accepts(b, stage, h.key));
        CHECK(!record_accepts(b, stage, h.key ^ 1));
        for (uint8_t other : {kRecPixel, kRecVertex, kRecGeometry, kRecVertexEs})
            if (other != stage) CHECK(!record_accepts(b, other, h.key));
        // a version-2 reader takes byte 0 != 0 as vertex: a GS / ES record reads as a vertex record there, whose
        // key it never asks for (GS draws never reach that renderer); a pixel record stays pixel
        CHECK((p[0] != 0) == (stage != kRecPixel));
    }
    RecordHead b;
    uint8_t shortRec[kRecordHeadSize - 1] = {};
    CHECK(!read_head(shortRec, sizeof shortRec, &b));
    uint32_t ring;
    CHECK(!read_tail(shortRec, sizeof shortRec, kRecVertexEs, &ring));
    CHECK(read_tail(shortRec, sizeof shortRec, kRecPixel, &ring) && ring == 0);
}

// (HW 291) an ES's export mask has its own entry: a VS of the same program keeps its own, and the ES's lookup finds
// what its translation stored (else every draw misses its variant and decompiles again; the variant never readies)
static void test_export_masks() {
    std::map<uint64_t, uint32_t> masks;  // shaders_dk.cpp exportMasks
    const uint64_t base = 0x0123456789ABCDEFull;
    CHECK(export_mask_base(base, false) == base);
    CHECK(export_mask_base(base, true) != base);
    CHECK(export_mask_base(base, true) == export_mask_base(base, true));
    CHECK(export_mask_base(base ^ 1, true) != export_mask_base(base, true));
    // translate stores under the stage's entry, the next lookup of the same stage finds it
    masks[export_mask_base(base, true)] = 0x1FF;    // the ES's ring exports
    masks[export_mask_base(base, false)] = 0x3;     // the plain VS's out ids
    CHECK(masks.at(export_mask_base(base, true)) == 0x1FF);
    CHECK(masks.at(export_mask_base(base, false)) == 0x3);
    CHECK(record_has_exports(kRecVertex) && record_has_exports(kRecVertexEs));
    CHECK(!record_has_exports(kRecPixel) && !record_has_exports(kRecGeometry));
}

static void test_stages() {
    CHECK(dk_stage_of_wgs1(kWgs1Pixel) == kDkFragment);
    CHECK(dk_stage_of_wgs1(kWgs1Vertex) == kDkVertex);
    CHECK(dk_stage_of_wgs1(kWgs1Geometry) == kDkGeometry);
    CHECK(seed_of_wgs1(kWgs1Pixel) == 0x2222 && seed_of_wgs1(kWgs1Vertex) == 0x1111 && seed_of_wgs1(kWgs1Geometry) == 0x3333);
    CHECK(failure_counts(kDkGeometry, kDkGeometry));
    CHECK(!failure_counts(kDkVertex, kDkGeometry));
    CHECK(kDkVertex == 0 && kDkGeometry == 3 && kDkFragment == 4);  // uam::Stage
}

int main() {
    test_words();
    test_gate();
    test_writes();
    test_records();
    test_stages();
    test_export_masks();
    if (g_fail) {
        std::printf("test_gs: %d FAILED\n", g_fail);
        return 1;
    }
    std::printf("test_gs: ALL OK\n");
    return 0;
}
