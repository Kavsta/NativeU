// yoshi3p-p3label: the extra player's "P3" label (runtime/player_label.h) on synthetic geometry and a synthetic
// guest heap. The shapes are made up here (a block "P" and a block "2"); nothing of a game.
#include "runtime/player_label.h"
#include "test_support.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace {
namespace pl = nwii::runtime::plabel;
using nwii::runtime::GuestMemory;
using test::require;

constexpr const char* kSpec = "rebuild=02000100,expect=3884AA44,expect_at=8,region=62000000,region_size=8000";

// A quad (two triangles) per rectangle; the vertices of each quad are its own. Touching quads share a corner
// position (not an index), which is how a letter's quads are joined into one part.
void quad(pl::Mesh& m, float x0, float y0, float x1, float y1) {
    const uint32_t b = static_cast<uint32_t>(m.v.size());
    const float xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
    for (int i = 0; i < 4; ++i) {
        pl::Vertex v;
        v.p[0] = xs[i];
        v.p[1] = ys[i];
        v.p[2] = 0.1f;
        v.n[1] = 0.6f;  // a tilted normal: the mirrored copy must flip its y
        v.n[2] = 0.8f;
        v.uv[0] = (xs[i] + 1.0f) / 2.0f;
        v.uv[1] = (ys[i] + 1.0f) / 2.0f;
        m.v.push_back(v);
    }
    m.idx.insert(m.idx.end(), {b, b + 1, b + 2, b, b + 2, b + 3});
}

// "P": x -0.9..-0.1; "2": x 0.1..0.9, y -0.5..0.5 (top bar, right upper bar, middle bar, left lower bar, bottom bar).
// Consecutive bars of a letter share one corner.
pl::Mesh p2() {
    pl::Mesh m;
    quad(m, -0.9f, -0.5f, -0.7f, 0.5f);
    quad(m, -0.7f, 0.3f, -0.1f, 0.5f);
    quad(m, -0.3f, -0.1f, -0.1f, 0.3f);
    quad(m, -0.7f, -0.1f, -0.3f, 0.1f);
    quad(m, 0.1f, 0.3f, 0.9f, 0.5f);
    quad(m, 0.7f, 0.1f, 0.9f, 0.3f);
    quad(m, 0.1f, -0.1f, 0.9f, 0.1f);
    quad(m, 0.1f, -0.3f, 0.3f, -0.1f);
    quad(m, 0.1f, -0.5f, 0.9f, -0.3f);
    return m;
}

bool near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) <= e; }

void test_normals() {
    for (float x : {-1.0f, -0.5f, 0.0f, 0.25f, 1.0f}) {
        float n[3] = {x, 0.0f, 0.0f};
        float back[3];
        pl::decode_normal(pl::encode_normal(n), back);
        require(near(back[0], x == 0.0f ? 0.0f : (x < 0 ? -1.0f : 1.0f), 2.0f / 511), "normal: x round trip");
    }
    float n[3] = {0.0f, -0.6f, 0.8f}, back[3];
    pl::decode_normal(pl::encode_normal(n), back);
    require(near(back[1], -0.6f, 2.0f / 511) && near(back[2], 0.8f, 2.0f / 511) && near(back[0], 0.0f, 1e-6f),
            "normal: y and z in their fields");
    require(pl::encode_normal(n) >> 30 == 0, "normal: the 2-bit w field stays 0");
    float neg[3] = {-1.0f, 0.0f, 0.0f};
    pl::decode_normal(pl::encode_normal(neg), back);
    require(near(back[0], -1.0f, 2.0f / 511) && back[1] == 0.0f && back[2] == 0.0f, "normal: negative x stays in its field");
    require(pl::snorm10(0x200) == -1.0f && pl::snorm10(0x1FF) == 1.0f && pl::snorm10(0x3FF) < 0.0f, "normal: snorm10 range");
}

void test_parts() {
    const pl::Mesh m = p2();
    const std::vector<uint32_t> id = pl::parts(m);
    std::set<uint32_t> p_ids, d_ids;
    for (uint32_t i = 0; i < 16; ++i) p_ids.insert(id[i]);
    for (uint32_t i = 16; i < m.v.size(); ++i) d_ids.insert(id[i]);
    require(p_ids.size() == 1 && d_ids.size() == 1 && *p_ids.begin() != *d_ids.begin(), "parts: P and digit");
}

void test_make_three() {
    const pl::Mesh in = p2();
    const float cut = -0.05f;
    const pl::Mesh out = pl::make_three(in, cut);
    require(!out.v.empty() && out.idx.size() % 3 == 0, "three: built");
    // the P's 4 quads come first and are unchanged
    for (size_t i = 0; i < 24; ++i) require(out.idx[i] == in.idx[i], "three: P indices kept");
    for (size_t i = 0; i < in.v.size(); ++i) require(std::memcmp(&out.v[i], &in.v[i], sizeof(pl::Vertex)) == 0, "three: old vertices kept");
    float ymin = 1e9f, ymax = -1e9f;
    std::set<uint32_t> used;
    for (size_t t = 24; t < out.idx.size(); ++t) used.insert(out.idx[t]);
    for (uint32_t i : used) {
        require(i >= in.v.size(), "three: digit uses new vertices only");
        ymin = std::min(ymin, out.v[i].p[1]);
        ymax = std::max(ymax, out.v[i].p[1]);
        require(out.v[i].p[0] >= 0.1f - 1e-6f && out.v[i].p[0] <= 0.9f + 1e-6f, "three: x kept");
    }
    require(near(ymin, -0.5f) && near(ymax, 0.5f), "three: the digit keeps its height");
    // symmetric about the middle: every vertex has a mirror partner with the opposite normal y
    for (uint32_t i : used) {
        bool found = false;
        for (uint32_t j : used)
            if (near(out.v[j].p[0], out.v[i].p[0]) && near(out.v[j].p[1], -out.v[i].p[1]) && near(out.v[j].n[1], -out.v[i].n[1]))
                found = true;
        require(found, "three: mirrored about the middle");
    }
    // the bottom bar of the "2" (left lower bar, x 0.1..0.3 below the middle) is gone: nothing left of x 0.3 between
    // -0.30 and -0.12 (the mirrored upper part has the right bar there instead)
    for (size_t t = 24; t < out.idx.size(); t += 3) {
        float cx = 0, cy = 0;
        for (int k = 0; k < 3; ++k) cx += out.v[out.idx[t + k]].p[0] / 3, cy += out.v[out.idx[t + k]].p[1] / 3;
        require(!(cx < 0.3f && cy < -0.13f && cy > -0.3f), "three: the 2's lower left bar is gone");
    }
    // a "3": a triangle at the right side in the lower half (the mirrored upper right bar)
    bool right_low = false;
    for (size_t t = 24; t < out.idx.size(); t += 3) {
        float cx = 0, cy = 0;
        for (int k = 0; k < 3; ++k) cx += out.v[out.idx[t + k]].p[0] / 3, cy += out.v[out.idx[t + k]].p[1] / 3;
        if (cx > 0.7f && cy < -0.13f && cy > -0.3f) right_low = true;
    }
    require(right_low, "three: right bar in the lower half");
    // winding: the upper copy keeps the source's facing (+z cross product), the mirrored copy too
    for (size_t t = 24; t < out.idx.size(); t += 3) {
        const pl::Vertex& a = out.v[out.idx[t]];
        const pl::Vertex& b = out.v[out.idx[t + 1]];
        const pl::Vertex& c = out.v[out.idx[t + 2]];
        const float cz = (b.p[0] - a.p[0]) * (c.p[1] - a.p[1]) - (b.p[1] - a.p[1]) * (c.p[0] - a.p[0]);
        require(cz >= -1e-7f, "three: front facing kept");
    }
    // clipping makes new vertices on the cut line with interpolated uv
    bool on_cut = false;
    for (uint32_t i : used)
        if (near(out.v[i].p[1], 0.0f) && near(out.v[i].uv[1], (cut + 1.0f) / 2.0f)) on_cut = true;
    require(on_cut, "three: clipped edge with interpolated uv at the middle");
}

void test_make_three_refuses() {
    pl::Mesh in = p2();
    require(pl::make_three(in, 0.6f).v.empty(), "three: cut above the digit");
    require(pl::make_three(in, -0.6f).v.empty(), "three: cut below the digit");
    require(pl::make_three(pl::Mesh{}, 0.0f).v.empty(), "three: empty");
    pl::Mesh bad = in;
    bad.idx.back() = static_cast<uint32_t>(bad.v.size());
    require(pl::make_three(bad, 0.0f).v.empty(), "three: index out of range");
    bad = in;
    bad.idx.pop_back();
    require(pl::make_three(bad, 0.0f).v.empty(), "three: not a triangle list");
}

void test_parse() {
    const pl::Spec s = pl::parse_spec(kSpec);
    require(s.rebuild == 0x02000100 && s.has_expect && s.expect == 0x3884AA44 && s.expect_at == 8, "parse: values");
    require(s.ctrl == 0x4D8 && s.label == 0x68 && s.tag == 0x12C && s.mats == 0xB0 && s.count == 0xB4 &&
                s.stride == 0x348 && s.shape == 0xD4 && s.source == 1 && s.cut == -60 && s.layer == 0xDC &&
                s.layer_key == 0x24,
            "parse: defaults");
    require(pl::parse_spec("rebuild=1,cut=-120,source=0,region_size=4000").cut == -120, "parse: cut decimal");
    auto bad = [](const char* text) {
        try {
            pl::parse_spec(text);
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    require(bad(""), "parse: rebuild required");
    require(bad("rebuild=0"), "parse: rebuild 0");
    require(bad("rebuild=1,nope=2"), "parse: unknown key");
    require(bad("rebuild=1,ctrl"), "parse: no =");
    require(bad("rebuild=1,ctrl="), "parse: empty value");
    require(bad("rebuild=1,ctrl=xyz"), "parse: bad hex");
    require(bad("rebuild=1,region=62000100"), "parse: region page aligned");
    require(bad("rebuild=1,region=0"), "parse: region 0");
    require(bad("rebuild=1,region_size=3000"), "parse: region too small");
    require(bad("rebuild=1,region_size=101000"), "parse: region too large");
    require(!bad("rebuild=1,region_size=100000"), "parse: region 1 MiB ok");
    require(bad("rebuild=1,region_size=4800"), "parse: region whole pages");
    require(bad("rebuild=1,source=10"), "parse: source range");
    require(!bad("rebuild=1,source=F"), "parse: source 15 ok");
    require(bad("rebuild=1,stride=2"), "parse: stride range");
    require(bad("rebuild=1,cut=10001"), "parse: cut range");
    require(!bad("rebuild=1,cut=-10000"), "parse: cut -10000 ok");
    require(bad("rebuild=1,ctrl=-4"), "parse: negative");
    require(!bad(" rebuild=1 , , ctrl=4D8 "), "parse: spaces and empty items");
}

void test_enabled() {
    require(pl::enabled_in(nullptr) && pl::enabled_in("") && pl::enabled_in("1"), "enabled: default on");
    require(!pl::enabled_in("0"), "enabled: 0 off");
}

// ---- synthetic BFRES-like heap ----
// 0x30000000: FSHP "2P" (with mesh, submesh, index buffer, FVTX, attributes, vertex buffer, name, bounds);
// 0x30010000: index data, 0x30020000: vertex data (stride 0x20: float3 @0, normal @0xC, uv @0x10, 12 spare bytes).
// 0x20000000: model objects; 0x02000100: the rebuild function (version word at +8).
constexpr uint32_t kFshp = 0x30000000, kMesh = 0x30000100, kSub = 0x30000140, kIbuf = 0x30000160, kFvtx = 0x30000200,
                   kAttrs = 0x30000240, kVbuf = 0x30000280, kName = 0x300002C0, kBounds = 0x300002E0,
                   kIdata = 0x30010000, kVdata = 0x30020000;

struct Rig {
    GuestMemory mem;
    pl::Mesh mesh = p2();
    Rig() {
        mem.map(0x02000000, 0x1000, {true, true, true});
        mem.map(0x20000000, 0x40000, {true, true, false});
        mem.map(0x30000000, 0x40000, {true, true, false});
        mem.map(0x62000000, 0x8000, {true, true, false});
        mem.write32(0x02000108, 0x3884AA44, 0);
        auto rel = [&](uint32_t at, uint32_t to) { mem.write32(at, to - at, 0); };
        mem.write32(kFshp, 0x46534850, 0);
        rel(kFshp + 4, kName);
        mem.write32(kFshp + 8, 2, 0);
        mem.write32(kFshp + 0xC, 0x00010001, 0);  // section 1, material 1
        mem.write32(kFshp + 0x14, 0x00000001, 0);  // 1 LOD
        mem.write32(kFshp + 0x1C, 0x3F333333, 0);
        rel(kFshp + 0x20, kFvtx);
        rel(kFshp + 0x24, kMesh);
        rel(kFshp + 0x30, kBounds);
        const uint32_t nv = static_cast<uint32_t>(mesh.v.size()), ni = static_cast<uint32_t>(mesh.idx.size());
        mem.write32(kMesh, 4, 0);
        mem.write32(kMesh + 4, 4, 0);
        mem.write32(kMesh + 8, ni, 0);
        mem.write32(kMesh + 0xC, 0x00010000, 0);
        rel(kMesh + 0x10, kSub);
        rel(kMesh + 0x14, kIbuf);
        mem.write32(kSub + 4, ni, 0);
        mem.write32(kIbuf, kIdata, 0);
        mem.write32(kIbuf + 4, ni * 2, 0);
        mem.write32(kIbuf + 0xC, 0x00000001, 0);
        rel(kIbuf + 0x14, kIdata);
        mem.write32(kFvtx, 0x46565458, 0);
        mem.write32(kFvtx + 4, 0x03010001, 0);
        mem.write32(kFvtx + 8, nv, 0);
        rel(kFvtx + 0x10, kAttrs);
        rel(kFvtx + 0x14, kAttrs + 0x30);
        rel(kFvtx + 0x18, kVbuf);
        const uint32_t fmt[3] = {0x811, 0x20B, 0x7}, off[3] = {0, 0xC, 0x10};
        for (uint32_t i = 0; i < 3; ++i) {
            rel(kAttrs + i * 0xC, kName);
            mem.write32(kAttrs + i * 0xC + 4, off[i], 0);
            mem.write32(kAttrs + i * 0xC + 8, fmt[i], 0);
        }
        mem.write32(kVbuf, kVdata, 0);
        mem.write32(kVbuf + 4, nv * 0x20, 0);
        mem.write32(kVbuf + 0xC, 0x00200001, 0);
        rel(kVbuf + 0x14, kVdata);
        for (uint32_t i = 0; i < ni; ++i) mem.write16(kIdata + 2 * i, static_cast<uint16_t>(mesh.idx[i]), 0);
        for (uint32_t i = 0; i < nv; ++i) {
            const uint32_t at = kVdata + i * 0x20;
            for (uint32_t k = 0; k < 3; ++k) mem.write32(at + 4 * k, std::bit_cast<uint32_t>(mesh.v[i].p[k]), 0);
            mem.write32(at + 0xC, pl::encode_normal(mesh.v[i].n), 0);
            mem.write16(at + 0x10, static_cast<uint16_t>(std::lround(mesh.v[i].uv[0] * 65535)), 0);
            mem.write16(at + 0x12, static_cast<uint16_t>(std::lround(mesh.v[i].uv[1] * 65535)), 0);
            mem.write32(at + 0x14, 0xA5A5A5A5, 0);
        }
    }
    // A model at `model` with 3 materials (stride 0x348) at model+0x1000, shape objects at model+0x2000 (all on
    // the source shape) and a layer whose pass key is `key`.
    void model(uint32_t model, uint32_t key) {
        mem.write32(model + 0xB0, model + 0x1000, 0);
        mem.write32(model + 0xB4, 3, 0);
        for (uint32_t i = 0; i < 3; ++i) {
            mem.write32(model + 0x1000 + i * 0x348 + 0xD4, model + 0x2000 + i * 0x34, 0);
            mem.write32(model + 0x2000 + i * 0x34, kFshp, 0);
        }
        mem.write32(model + 0xDC, model + 0x3000, 0);
        mem.write32(model + 0x3024, key, 0);
    }
    uint32_t shape_of(uint32_t model, uint32_t mat) const { return mem.read32(model + 0x2000 + mat * 0x34, 0); }
};

void test_read_decode() {
    Rig r;
    pl::Source s;
    require(pl::read_source(r.mem, kFshp, s), "source: readable");
    require(s.fvtx == kFvtx && s.mesh == kMesh && s.vbuf == kVbuf && s.ibuf == kIbuf && s.stride == 0x20 &&
                s.vcount == r.mesh.v.size() && s.icount == r.mesh.idx.size(),
            "source: fields");
    require(s.nrm.offset == 0xC && s.uv.offset == 0x10, "source: attribute offsets");
    const pl::Mesh d = pl::decode(r.mem, s);
    require(d.idx == r.mesh.idx, "decode: indices");
    for (size_t i = 0; i < d.v.size(); ++i) {
        for (int k = 0; k < 3; ++k) require(d.v[i].p[k] == r.mesh.v[i].p[k], "decode: positions exact");
        require(near(d.v[i].n[1], 0.6f, 2.0f / 511) && near(d.v[i].n[2], 0.8f, 2.0f / 511), "decode: normal");
        require(near(d.v[i].uv[0], r.mesh.v[i].uv[0], 1e-4f) && near(d.v[i].uv[1], r.mesh.v[i].uv[1], 1e-4f), "decode: uv");
    }
    // refusals
    auto refuse = [&](uint32_t at, uint32_t value, const char* what) {
        Rig q;
        q.mem.write32(at, value, 0);
        pl::Source t;
        require(!pl::read_source(q.mem, kFshp, t), what);
    };
    refuse(kFshp, 0x46534851, "source: not FSHP");
    refuse(kFshp + 0x14, 0x00000002, "source: 2 LODs");
    refuse(kFvtx, 0, "source: not FVTX");
    refuse(kFvtx + 4, 0x04010001, "source: 4 attributes");
    refuse(kFvtx + 4, 0x03020001, "source: 2 buffers");
    refuse(kAttrs + 8, 0x80E, "source: position format");
    refuse(kAttrs + 0xC + 8, 0x80E, "source: normal format");
    refuse(kAttrs + 0x18 + 8, 0x80E, "source: uv format");
    refuse(kAttrs + 0xC + 4, 0x0100000C, "source: second buffer");
    refuse(kMesh, 5, "source: not triangles");
    refuse(kMesh + 4, 9, "source: 32-bit indices");
    refuse(kMesh + 0xC, 0x00020000, "source: 2 submeshes");
    refuse(kMesh + 0x18, 3, "source: first vertex");
    refuse(kSub, 6, "source: submesh offset");
    refuse(kSub + 4, 6, "source: submesh count");
    refuse(kVbuf + 4, 0x20, "source: vertex buffer too small");
    refuse(kIbuf + 4, 2, "source: index buffer too small");
    refuse(kVbuf + 0xC, 0x00100001, "source: stride too small for the attributes");
    refuse(kAttrs + 0x18 + 4, 0x1E, "source: uv outside the stride");
    {
        Rig q;  // a 16-byte stride with overlapping attributes that would fit: still too small
        q.mem.write32(kVbuf + 0xC, 0x00100001, 0);
        q.mem.write32(kAttrs + 0xC + 4, 0x4, 0);
        q.mem.write32(kAttrs + 0x18 + 4, 0x8, 0);
        pl::Source t;
        require(!pl::read_source(q.mem, kFshp, t), "source: stride below 20");
    }
    refuse(kFshp + 0x20, 0, "source: no FVTX");
}

void test_clone() {
    Rig r;
    pl::Source s;
    require(pl::read_source(r.mem, kFshp, s), "clone: source");
    const pl::Mesh three = pl::make_three(pl::decode(r.mem, s), -0.05f);
    const uint32_t at = 0x62000000;
    require(pl::clone_size(s, three) <= 0x8000, "clone: fits the rig region");
    const uint32_t f = pl::write_clone(r.mem, s, three, at);
    require(f == at, "clone: FSHP at the start");
    pl::Source c;
    require(pl::read_source(r.mem, f, c), "clone: readable as a shape");
    require(c.fvtx != kFvtx && c.mesh != kMesh && c.vbuf != kVbuf && c.ibuf != kIbuf, "clone: own structs");
    require(c.fvtx >= at && c.fvtx < at + 0x8000 && c.mesh >= at && c.ibuf >= at && c.vbuf >= at, "clone: in the region");
    require(c.vcount == three.v.size() && c.icount == three.idx.size(), "clone: counts");
    require(pl::rel(r.mem, f + 4) == kName && pl::rel(r.mem, f + 0x30) == kBounds && r.mem.read32(f + 0x28, 0) == 0,
            "clone: name and bounds point at the source, empty stays empty");
    require(pl::rel(r.mem, c.fvtx + 0x10) == kAttrs && pl::rel(r.mem, c.fvtx + 0x14) == kAttrs + 0x30, "clone: attributes shared");
    for (uint32_t o = 8; o < 0x20; o += 4) require(r.mem.read32(f + o, 0) == r.mem.read32(kFshp + o, 0), "clone: FSHP words copied");
    const uint32_t vdata = r.mem.read32(c.vbuf, 0), idata = r.mem.read32(c.ibuf, 0);
    require((vdata & 0xFF) == 0 && (idata & 0xFF) == 0, "clone: data 0x100 aligned");
    require(pl::rel(r.mem, c.vbuf + 0x14) == vdata && pl::rel(r.mem, c.ibuf + 0x14) == idata, "clone: relative data offsets");
    require(r.mem.read32(c.vbuf + 4, 0) == c.vcount * 0x20 && r.mem.read32(c.ibuf + 4, 0) == c.icount * 2, "clone: buffer sizes");
    require(r.mem.read32(c.vbuf + 0xC, 0) == 0x00200001, "clone: stride/buffering copied");
    require(idata + c.icount * 2 <= vdata, "clone: index and vertex data apart");
    require(vdata + c.vcount * 0x20 <= at + pl::clone_size(s, three), "clone: inside clone_size");
    const pl::Mesh back = pl::decode(r.mem, c);
    require(back.idx == three.idx, "clone: indices");
    for (size_t i = 0; i < back.v.size(); ++i) {
        for (int k = 0; k < 3; ++k) require(back.v[i].p[k] == three.v[i].p[k], "clone: positions");
        require(near(back.v[i].n[1], three.v[i].n[1], 2.0f / 511), "clone: normals");
        require(near(back.v[i].uv[1], three.v[i].uv[1], 1.0f / 65535 + 1e-6f), "clone: uv");
        require(r.mem.read32(vdata + i * 0x20 + 0x14, 0) == 0xA5A5A5A5, "clone: spare vertex bytes copied");
    }
    // the source is untouched
    pl::Source again;
    require(pl::read_source(r.mem, kFshp, again) && again.vcount == r.mesh.v.size() && pl::decode(r.mem, again).idx == r.mesh.idx,
            "clone: source unchanged");
}

void test_label() {
    Rig r;
    const uint32_t body_model = 0x20000000, tag_model = 0x20010000, other = 0x20020000;
    r.model(body_model, 0x24000000);
    r.model(tag_model, 0x24000000);
    r.model(other, 0x24000000);
    pl::Label label(pl::parse_spec(kSpec));
    require(label.check_version(r.mem), "label: version");
    // frame 1: the body's model gets the built shape in material 1 and a rebuild call
    pl::Label::Frame f = label.on_frame(r.mem, {body_model, tag_model});
    require(f.call_fn == 0x02000100 && f.call_a0 == body_model && f.call_a1 == 0x24000000, "label: rebuild call");
    const uint32_t built = r.shape_of(body_model, 1);
    require(built >= 0x62000000 && built < 0x62008000 && f.shape == built, "label: material 1 on the built shape");
    require(r.shape_of(body_model, 0) == kFshp && r.shape_of(body_model, 2) == kFshp, "label: other materials kept");
    require(r.shape_of(other, 1) == kFshp, "label: other models kept");
    // frame 2: the tag model, same built shape, no second build
    f = label.on_frame(r.mem, {body_model, tag_model});
    require(f.call_a0 == tag_model && r.shape_of(tag_model, 1) == built && label.built_count() == 1, "label: tag shares the shape");
    // frame 3: nothing to do
    f = label.on_frame(r.mem, {body_model, tag_model});
    require(f.call_fn == 0 && label.rebuilds() == 2 && label.swaps() == 2, "label: once per model");
    // the game puts the shape object back (a model re-made at the same address): swapped and rebuilt again
    r.mem.write32(body_model + 0x2000 + 0x34, kFshp, 0);
    f = label.on_frame(r.mem, {body_model, 0});
    require(f.call_a0 == body_model && r.shape_of(body_model, 1) == built && label.built_count() == 1, "label: re-swap");
    // a new model whose shape object is new but the shape already built (another instance on the built one)
    r.mem.write32(body_model + 0x1000 + 0x348 + 0xD4, body_model + 0x2100, 0);
    r.mem.write32(body_model + 0x2100, built, 0);
    f = label.on_frame(r.mem, {body_model});
    require(f.call_a0 == body_model && label.swaps() == 3, "label: new shape object on the built shape: rebuild only");
    // forget: the same model asks for one rebuild again
    label.forget_models();
    f = label.on_frame(r.mem, {body_model});
    require(f.call_a0 == body_model, "label: forget_models");
}

void test_label_waits() {
    Rig r;
    const uint32_t m = 0x20000000;
    r.model(m, 0);  // no pass key yet: the game has not recorded it
    pl::Label label(pl::parse_spec(kSpec));
    pl::Label::Frame f = label.on_frame(r.mem, {m});
    require(f.call_fn == 0 && r.shape_of(m, 1) != kFshp, "wait: swapped, no call before the game records");
    r.mem.write32(m + 0x3024, 0x24000000, 0);
    f = label.on_frame(r.mem, {m});
    require(f.call_a0 == m, "wait: rebuild once the key is there");
    // no layer at all
    Rig q;
    q.model(m, 0x24000000);
    q.mem.write32(m + 0xDC, 0, 0);
    pl::Label l2(pl::parse_spec(kSpec));
    require(l2.on_frame(q.mem, {m}).call_fn == 0, "wait: no layer");
    // material count too small for source 1, null array, null shape object
    Rig z;
    z.model(m, 0x24000000);
    z.mem.write32(m + 0xB4, 1, 0);
    pl::Label l3(pl::parse_spec(kSpec));
    require(l3.on_frame(z.mem, {m}).call_fn == 0 && z.shape_of(m, 1) == kFshp, "wait: one material");
    z.mem.write32(m + 0xB4, 17, 0);
    require(l3.on_frame(z.mem, {m}).call_fn == 0 && z.shape_of(m, 1) == kFshp, "wait: implausible count");
    z.mem.write32(m + 0xB4, 3, 0);
    z.mem.write32(m + 0xB0, 0, 0);
    require(l3.on_frame(z.mem, {m}).call_fn == 0, "wait: no materials");
    z.mem.write32(m + 0xB0, m + 0x1000, 0);
    z.mem.write32(m + 0x1000 + 0x348 + 0xD4, 0, 0);
    require(l3.on_frame(z.mem, {m}).call_fn == 0, "wait: no shape object");
    z.mem.write32(m + 0x1000 + 0x348 + 0xD4, m + 0x2034, 0);
    z.mem.write32(m + 0x2034, 0, 0);
    require(l3.on_frame(z.mem, {m}).call_fn == 0, "wait: no shape");
    // an unreadable model address: a fault is counted, nothing written
    pl::Label l4(pl::parse_spec(kSpec));
    require(l4.on_frame(z.mem, {0x70000000}).call_fn == 0 && l4.faults() == 1, "wait: fault");
}

void test_label_refuses() {
    // a shape the builder cannot rebuild: left alone (and not tried again)
    Rig r;
    const uint32_t m = 0x20000000;
    r.model(m, 0x24000000);
    r.mem.write32(kMesh, 5, 0);
    pl::Label label(pl::parse_spec(kSpec));
    require(label.on_frame(r.mem, {m}).call_fn == 0 && r.shape_of(m, 1) == kFshp && label.built_count() == 0, "refuse: shape");
    require(label.on_frame(r.mem, {m}).call_fn == 0, "refuse: again");
    r.mem.write32(kMesh, 4, 0);
    require(label.on_frame(r.mem, {m}).call_fn == 0 && label.built_count() == 0, "refuse: a refused shape is not tried again");
    // the smallest region still holds the rig's clone
    Rig q;
    q.model(m, 0x24000000);
    pl::Label small(pl::parse_spec("rebuild=02000100,region=62000000,region_size=4000,cut=-50"));
    require(small.on_frame(q.mem, {m}).call_fn != 0, "refuse: fits");
    // the version check
    Rig v;
    v.mem.write32(0x02000108, 0, 0);
    require(!label.check_version(v.mem), "refuse: version mismatch");
    require(pl::Label(pl::parse_spec("rebuild=02000100")).check_version(v.mem), "refuse: no expect = no check");
    require(!pl::Label(pl::parse_spec("rebuild=7F000000,expect=1")).check_version(v.mem), "refuse: unreadable version word");
}

void test_model_paths() {
    Rig r;
    pl::Label label(pl::parse_spec(kSpec));
    // body -> +4D8 owner -> +68 wrapper; wrapper+48 null -> [wrapper+4C]
    const uint32_t body = 0x20030000, owner = 0x20031000, wrapper = 0x20032000, sub = 0x20033000;
    r.mem.write32(body + 0x4D8, owner, 0);
    r.mem.write32(owner + 0x68, wrapper, 0);
    r.mem.write32(wrapper + 0x4C, 0x20000000, 0);
    require(label.label_model(r.mem, body) == 0x20000000, "paths: direct model");
    r.mem.write32(wrapper + 0x48, sub, 0);
    r.mem.write32(sub + 0x164, 0x20010000, 0);
    require(label.label_model(r.mem, body) == 0x20010000, "paths: sub model");
    require(label.label_model(r.mem, 0) == 0, "paths: no body");
    r.mem.write32(body + 0x4D8, 0, 0);
    require(label.label_model(r.mem, body) == 0, "paths: no owner");
    // cursor + 12C is the wrapper itself (inline)
    const uint32_t cursor = 0x20034000;
    r.mem.write32(cursor + 0x12C + 0x4C, 0x20020000, 0);
    require(label.tag_model(r.mem, cursor) == 0x20020000 && label.tag_model(r.mem, 0) == 0, "paths: cursor tag");
    require(label.model_of(r.mem, 0) == 0, "paths: no wrapper");
}

}  // namespace

int main() {
    test_normals();
    test_parts();
    test_make_three();
    test_make_three_refuses();
    test_parse();
    test_enabled();
    test_read_decode();
    test_clone();
    test_label();
    test_label_waits();
    test_label_refuses();
    test_model_paths();
    std::puts("player_label_test: ok");
    return 0;
}
