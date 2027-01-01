#pragma once

// Player-number label for an extra player (yoshi3p-p3label 2026-12-31). A game made for two players draws its
// "P1"/"P2" markers as 3D models (one BFRES shape per number, picked by a per-player material); there is no shape
// for a third player. This builds one at run time from the game's own "2" shape and gives it only to the extra
// player's model instances: nothing of the game is shipped, and the game's shared resource is never changed
// (player 2 keeps its "P2").
//
// Title-neutral: every address and offset comes from the spec. The defaults describe NW4F-era BFRES v3 models
// (FSHP/FVTX/mesh, self-relative offsets) drawn through per-instance material objects that keep a pointer to
// their shape object, and per-pass display lists recorded by the game.
//
//   NWIIU_PLAYER_LABEL=0           off (default on with a spec and NWIIU_SHADOW_PLAYERS)
//   NWIIU_PLAYER_LABEL_SPEC=...    the title's layout (set by its env profile), "k=v,..." hex unless noted:
//     ctrl=4D8          body + ctrl -> the body's label owner
//     label=68          owner + label -> the label's model wrapper
//     w_sub=48 w_sub_model=164 w_model=4C   model = [w + w_sub] ? [[w + w_sub] + w_sub_model] : [w + w_model]
//     tag=12C           the extra panel's cursor (extra_panel.h p_cursor) + tag = its tag's model wrapper (inline)
//     mats=B0 count=B4 stride=348 shape=D4  the model's material array, its count, the material size, and the
//                       material's pointer to its shape object (whose first word is the FSHP)
//     source=1          the material that shows the number to change (here the "2P" one)
//     cut=-60           the "3" construction line in 1/1000 model units (decimal, signed)
//     region=62000000 region_size=20000     private guest memory for the built shapes (mapped by the caller)
//     rebuild=02BF6F9C  guest fn(model, key): the game re-records a model's display lists for one render pass
//     layer=DC layer_key=24   the pass key the model was recorded with: key = [[model + layer] + layer_key]
//     expect= expect_at=  optional version check: guest word at rebuild + expect_at
//
// The "3": the digit is the shape's connected part with the largest x. Its triangles are clipped to the part
// above the cut line, and that upper part is drawn twice: as is, and mirrored about the cut line (normals
// mirrored, winding reversed); the result is scaled back to the digit's own height. A "2" becomes a "3"; the
// "P" (every other part) is kept as it is. Pure geometry on the decoded vertices; see make_three().

#include "runtime/memory.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace nwii::runtime::plabel {

// ---- vertices -------------------------------------------------------------------------------------------------

// GX2 attribute formats the builder understands (anything else: the label is left alone).
constexpr uint32_t kFmtFloat3 = 0x811;      // 32_32_32 float
constexpr uint32_t kFmtSnorm1010102 = 0x20B;  // 10_10_10_2 snorm (x in the low bits)
constexpr uint32_t kFmtUnorm1616 = 0x007;   // 16_16 unorm

struct Vertex {
    float p[3]{};
    float n[3]{};
    float uv[2]{};
};

inline float snorm10(uint32_t v) {
    v &= 0x3FFu;
    const int s = (v & 0x200u) ? static_cast<int>(v) - 1024 : static_cast<int>(v);
    return std::max(-1.0f, static_cast<float>(s) / 511.0f);
}
inline uint32_t to_snorm10(float f) {
    const long q = std::lround(std::clamp(f, -1.0f, 1.0f) * 511.0f);
    return static_cast<uint32_t>(q) & 0x3FFu;
}
inline void decode_normal(uint32_t w, float n[3]) {
    n[0] = snorm10(w);
    n[1] = snorm10(w >> 10);
    n[2] = snorm10(w >> 20);
}
inline uint32_t encode_normal(const float n[3]) {
    float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (!(l > 1e-6f)) l = 1.0f;
    return to_snorm10(n[0] / l) | (to_snorm10(n[1] / l) << 10) | (to_snorm10(n[2] / l) << 20);
}

struct Mesh {
    std::vector<Vertex> v;
    std::vector<uint32_t> idx;  // triangle list
};

inline Vertex lerp(const Vertex& a, const Vertex& b, float t) {
    Vertex r;
    for (int k = 0; k < 3; ++k) {
        r.p[k] = a.p[k] + (b.p[k] - a.p[k]) * t;
        r.n[k] = a.n[k] + (b.n[k] - a.n[k]) * t;
    }
    for (int k = 0; k < 2; ++k) r.uv[k] = a.uv[k] + (b.uv[k] - a.uv[k]) * t;
    const float l = std::sqrt(r.n[0] * r.n[0] + r.n[1] * r.n[1] + r.n[2] * r.n[2]);
    if (l > 1e-6f)
        for (float& c : r.n) c /= l;
    return r;
}

// Connected parts: triangles sharing an index or a position are one part. Returns a part id per vertex.
inline std::vector<uint32_t> parts(const Mesh& m) {
    std::vector<uint32_t> up(m.v.size());
    std::iota(up.begin(), up.end(), 0u);
    auto find = [&](uint32_t x) {
        while (up[x] != x) x = up[x] = up[up[x]];
        return x;
    };
    auto join = [&](uint32_t a, uint32_t b) { up[find(a)] = find(b); };
    for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
        join(m.idx[t + 1], m.idx[t]);
        join(m.idx[t + 2], m.idx[t]);
    }
    std::map<std::tuple<float, float, float>, uint32_t> at;
    for (uint32_t i = 0; i < m.v.size(); ++i) {
        const auto key = std::make_tuple(m.v[i].p[0], m.v[i].p[1], m.v[i].p[2]);
        const auto [it, fresh] = at.emplace(key, i);
        if (!fresh) join(i, it->second);
    }
    std::vector<uint32_t> id(m.v.size());
    for (uint32_t i = 0; i < m.v.size(); ++i) id[i] = find(i);
    return id;
}

// The "2" -> "3" builder described at the top. Empty result = the mesh does not fit (no digit above and below
// the cut line, bad indices).
inline Mesh make_three(const Mesh& in, float cut) {
    Mesh out;
    if (in.v.empty() || in.idx.size() < 3 || in.idx.size() % 3 != 0) return out;
    for (uint32_t i : in.idx)
        if (i >= in.v.size()) return out;
    const std::vector<uint32_t> id = parts(in);
    uint32_t right = 0;
    for (uint32_t i = 1; i < in.v.size(); ++i)
        if (in.v[i].p[0] > in.v[right].p[0]) right = i;
    const uint32_t digit = id[right];
    float ymin = INFINITY, ymax = -INFINITY;
    for (size_t t = 0; t < in.idx.size(); t += 3) {
        if (id[in.idx[t]] != digit) continue;
        for (int k = 0; k < 3; ++k) {
            ymin = std::min(ymin, in.v[in.idx[t + k]].p[1]);
            ymax = std::max(ymax, in.v[in.idx[t + k]].p[1]);
        }
    }
    if (!(ymax > cut && ymin < cut)) return out;
    // Upper part y in [cut, ymax]; mirrored: [2cut - ymax, cut]. Together [2cut - ymax, ymax] -> [ymin, ymax].
    const float lo = 2.0f * cut - ymax;
    const float scale = (ymax - ymin) / (ymax - lo);
    auto fit = [&](float y) { return ymin + (y - lo) * scale; };

    out.v = in.v;  // the "P" keeps its vertices and indices; the old digit's vertices stay unused
    for (size_t t = 0; t < in.idx.size(); t += 3) {
        if (id[in.idx[t]] != digit) {
            out.idx.insert(out.idx.end(), in.idx.begin() + static_cast<long>(t), in.idx.begin() + static_cast<long>(t) + 3);
            continue;
        }
        // Clip the triangle to y >= cut (Sutherland-Hodgman against one line).
        std::vector<Vertex> poly;
        for (int k = 0; k < 3; ++k) {
            const Vertex& a = in.v[in.idx[t + k]];
            const Vertex& b = in.v[in.idx[t + (k + 1) % 3]];
            const float da = a.p[1] - cut, db = b.p[1] - cut;
            if (da >= 0) poly.push_back(a);
            if ((da >= 0) != (db >= 0)) poly.push_back(lerp(a, b, da / (da - db)));
        }
        if (poly.size() < 3) continue;
        for (int half = 0; half < 2; ++half) {
            const uint32_t first = static_cast<uint32_t>(out.v.size());
            for (Vertex v : poly) {
                if (half) {
                    v.p[1] = 2.0f * cut - v.p[1];
                    v.n[1] = -v.n[1];
                }
                v.p[1] = fit(v.p[1]);
                out.v.push_back(v);
            }
            for (uint32_t k = 1; k + 1 < poly.size(); ++k) {
                if (!half) out.idx.insert(out.idx.end(), {first, first + k, first + k + 1});
                else out.idx.insert(out.idx.end(), {first, first + k + 1, first + k});  // mirrored: winding flips
            }
        }
    }
    return out;
}

// ---- spec -----------------------------------------------------------------------------------------------------

struct Spec {
    uint32_t ctrl = 0x4D8, label = 0x68, tag = 0x12C, w_sub = 0x48, w_sub_model = 0x164, w_model = 0x4C;
    uint32_t mats = 0xB0, count = 0xB4, stride = 0x348, shape = 0xD4, source = 1;
    int32_t cut = -60;
    uint32_t region = 0x62000000, region_size = 0x20000;
    uint32_t rebuild = 0, layer = 0xDC, layer_key = 0x24;
    uint32_t expect = 0, expect_at = 0;
    bool has_expect = false;
};

inline Spec parse_spec(std::string_view text) {
    Spec s;
    unsigned seen = 0;
    auto number = [](std::string_view key, std::string_view v, int base) -> long long {
        if (v.empty()) throw std::runtime_error("label spec: empty value for " + std::string(key));
        std::string tmp(v);
        char* end = nullptr;
        const long long n = std::strtoll(tmp.c_str(), &end, base);
        if (end == nullptr || *end != '\0' || n > 0xFFFFFFFFll || n < -0x7FFFFFFFll)
            throw std::runtime_error("label spec: bad value for " + std::string(key) + ": " + tmp);
        return n;
    };
    while (!text.empty()) {
        const size_t comma = text.find(',');
        std::string_view item = text.substr(0, comma);
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
        while (!item.empty() && item.front() == ' ') item.remove_prefix(1);
        while (!item.empty() && item.back() == ' ') item.remove_suffix(1);
        if (item.empty()) continue;
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos) throw std::runtime_error("label spec: no '=' in " + std::string(item));
        const std::string_view k = item.substr(0, eq), v = item.substr(eq + 1);
        struct Key { std::string_view name; uint32_t Spec::*field; unsigned bit; };
        static constexpr Key keys[] = {
            {"ctrl", &Spec::ctrl, 0},         {"label", &Spec::label, 0},     {"tag", &Spec::tag, 0},     {"w_sub", &Spec::w_sub, 0},
            {"w_sub_model", &Spec::w_sub_model, 0}, {"w_model", &Spec::w_model, 0}, {"mats", &Spec::mats, 0},
            {"count", &Spec::count, 0},       {"stride", &Spec::stride, 0},   {"shape", &Spec::shape, 0},
            {"source", &Spec::source, 0},     {"region", &Spec::region, 0},   {"region_size", &Spec::region_size, 0},
            {"rebuild", &Spec::rebuild, 1},   {"layer", &Spec::layer, 0},     {"layer_key", &Spec::layer_key, 0},
            {"expect", &Spec::expect, 0},     {"expect_at", &Spec::expect_at, 0},
        };
        bool known = false;
        for (const Key& key : keys) {
            if (key.name != k) continue;
            const long long n = number(k, v, 16);
            if (n < 0) throw std::runtime_error("label spec: bad value for " + std::string(k));
            s.*key.field = static_cast<uint32_t>(n);
            seen |= key.bit;
            if (k == "expect") s.has_expect = true;
            known = true;
        }
        if (k == "cut") {
            const long long n = number(k, v, 10);
            if (n < -10000 || n > 10000) throw std::runtime_error("label spec: cut must be -10000..10000");
            s.cut = static_cast<int32_t>(n);
            known = true;
        }
        if (!known) throw std::runtime_error("label spec: unknown key " + std::string(k));
    }
    if (seen != 1 || s.rebuild == 0) throw std::runtime_error("label spec: needs rebuild (a guest address)");
    if (s.region == 0 || (s.region & 0xFFF) != 0 || s.region_size < 0x4000 || s.region_size > 0x100000 ||
        (s.region_size & 0xFFF) != 0)
        throw std::runtime_error("label spec: region must be page aligned, region_size 0x4000..0x100000 in pages");
    if (s.stride < 4 || s.stride > 0x4000) throw std::runtime_error("label spec: stride out of range");
    if (s.source > 15) throw std::runtime_error("label spec: source must be 0..15");
    return s;
}

// NWIIU_PLAYER_LABEL: unset = on (with a spec), "0" = off.
inline bool enabled_in(const char* env) { return env == nullptr || *env == '\0' || std::strtol(env, nullptr, 10) > 0; }

// ---- BFRES v3 shape access ------------------------------------------------------------------------------------

// Self-relative offsets: the word at `at` holds target - at (0 = none).
inline uint32_t rel(const GuestMemory& m, uint32_t at) {
    const uint32_t o = m.read32(at, 0);
    return o == 0 ? 0 : at + o;
}
inline void set_rel(GuestMemory& m, uint32_t at, uint32_t target) { m.write32(at, target == 0 ? 0 : target - at, 0); }

// FSHP (0x38): +4 name, +0x17 LOD count (u8), +0x20 FVTX, +0x24 LOD meshes, +0x28 skin list, +0x2C key shapes,
// +0x30 bounds, +0x34 more bounds. FVTX (0x20): +4 attribute count (u8) and buffer count (u8), +8 vertex count,
// +0x10 attributes (0xC each: name, buffer u8, offset u16 at +6? see attr()), +0x14 attribute dict, +0x18 buffers.
// Buffer (0x18): data pointer, size, handle, stride u16, buffering u16, context, data (relative).
// LOD mesh (0x1C): primitive, index format, point count, submesh count u16, submeshes, index buffer, first vertex.
constexpr uint32_t kFshpSize = 0x38, kFvtxSize = 0x20, kBufferSize = 0x18, kMeshSize = 0x1C, kSubmeshSize = 8;
constexpr uint32_t kFshpRels[] = {0x04, 0x20, 0x24, 0x28, 0x2C, 0x30, 0x34};
constexpr uint32_t kFvtxRels[] = {0x10, 0x14, 0x18};
constexpr uint32_t kPrimTriangles = 4, kIndexU16 = 4;

struct Attr {
    uint32_t buffer = 0, offset = 0, format = 0;
};

struct Source {
    uint32_t fshp = 0, fvtx = 0, mesh = 0, vbuf = 0, ibuf = 0;
    uint32_t vcount = 0, stride = 0, icount = 0;
    Attr pos, nrm, uv;
};

// Reads a shape the builder can rebuild: one LOD, one submesh at index 0, a u16 triangle list, one vertex buffer
// holding a float3 position, a 10_10_10_2 normal and a 16_16 unorm uv (in attribute order). false otherwise.
inline bool read_source(const GuestMemory& m, uint32_t fshp, Source& s) {
    if (m.read32(fshp, 0) != 0x46534850u) return false;  // "FSHP"
    s.fshp = fshp;
    if (m.read8(fshp + 0x17, 0) != 1) return false;
    s.fvtx = rel(m, fshp + 0x20);
    s.mesh = rel(m, fshp + 0x24);
    if (s.fvtx == 0 || s.mesh == 0 || m.read32(s.fvtx, 0) != 0x46565458u) return false;  // "FVTX"
    const uint32_t nattr = m.read8(s.fvtx + 4, 0), nbuf = m.read8(s.fvtx + 5, 0);
    if (nattr != 3 || nbuf != 1) return false;
    s.vcount = m.read32(s.fvtx + 8, 0);
    const uint32_t attrs = rel(m, s.fvtx + 0x10);
    s.vbuf = rel(m, s.fvtx + 0x18);
    if (attrs == 0 || s.vbuf == 0) return false;
    Attr a[3];
    for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t at = attrs + i * 0xC;
        const uint32_t w = m.read32(at + 4, 0);
        a[i] = {w >> 24, w & 0xFFFFu, m.read32(at + 8, 0)};
        if (a[i].buffer != 0) return false;
    }
    s.pos = a[0];
    s.nrm = a[1];
    s.uv = a[2];
    if (s.pos.format != kFmtFloat3 || s.nrm.format != kFmtSnorm1010102 || s.uv.format != kFmtUnorm1616) return false;
    s.stride = m.read16(s.vbuf + 0xC, 0);
    const uint32_t vsize = m.read32(s.vbuf + 4, 0);
    if (s.stride < 20 || s.stride > 0x100 || s.vcount == 0 || s.vcount > 0x10000 ||
        static_cast<uint64_t>(s.vcount) * s.stride > vsize)
        return false;
    if (s.pos.offset + 12 > s.stride || s.nrm.offset + 4 > s.stride || s.uv.offset + 4 > s.stride) return false;
    if (m.read32(s.mesh, 0) != kPrimTriangles || m.read32(s.mesh + 4, 0) != kIndexU16) return false;
    s.icount = m.read32(s.mesh + 8, 0);
    if (m.read16(s.mesh + 0xC, 0) != 1 || m.read32(s.mesh + 0x18, 0) != 0) return false;
    const uint32_t sub = rel(m, s.mesh + 0x10);
    s.ibuf = rel(m, s.mesh + 0x14);
    if (sub == 0 || s.ibuf == 0 || m.read32(sub, 0) != 0 || m.read32(sub + 4, 0) != s.icount) return false;
    if (s.icount < 3 || s.icount % 3 != 0 || s.icount > 0x30000 || m.read32(s.ibuf + 4, 0) < s.icount * 2) return false;
    return true;
}

inline Mesh decode(const GuestMemory& m, const Source& s) {
    Mesh out;
    const uint32_t data = m.read32(s.vbuf, 0);
    out.v.resize(s.vcount);
    for (uint32_t i = 0; i < s.vcount; ++i) {
        const uint32_t at = data + i * s.stride;
        Vertex& v = out.v[i];
        for (uint32_t k = 0; k < 3; ++k) v.p[k] = std::bit_cast<float>(m.read32(at + s.pos.offset + 4 * k, 0));
        decode_normal(m.read32(at + s.nrm.offset, 0), v.n);
        v.uv[0] = m.read16(at + s.uv.offset, 0) / 65535.0f;
        v.uv[1] = m.read16(at + s.uv.offset + 2, 0) / 65535.0f;
    }
    const uint32_t ip = m.read32(s.ibuf, 0);
    out.idx.resize(s.icount);
    for (uint32_t i = 0; i < s.icount; ++i) out.idx[i] = m.read16(ip + 2 * i, 0);
    return out;
}

inline uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }

// Bytes a built shape needs at `at` (headers, then 0x100-aligned index and vertex data).
inline uint32_t clone_size(const Source& s, const Mesh& mesh) {
    const uint32_t heads = kFshpSize + kMeshSize + kSubmeshSize + kBufferSize + kFvtxSize + kBufferSize;
    return align_up(heads, 0x100) + align_up(static_cast<uint32_t>(mesh.idx.size()) * 2, 0x100) +
           static_cast<uint32_t>(mesh.v.size()) * s.stride;
}

// Writes a copy of the source shape at `at` with `mesh` as its geometry; every self-relative offset that is not
// rebuilt points back at the source's own data (name, attributes, skin list, bounds). Vertex bytes outside the
// three attributes are copied from the source's first vertex. Returns the new FSHP.
inline uint32_t write_clone(GuestMemory& m, const Source& s, const Mesh& mesh, uint32_t at) {
    const uint32_t fshp = at, lod = fshp + kFshpSize, sub = lod + kMeshSize, ibuf = sub + kSubmeshSize,
                   fvtx = ibuf + kBufferSize, vbuf = fvtx + kFvtxSize;
    const uint32_t heads = kFshpSize + kMeshSize + kSubmeshSize + kBufferSize + kFvtxSize + kBufferSize;
    const uint32_t idata = at + align_up(heads, 0x100);
    const uint32_t vdata = idata + align_up(static_cast<uint32_t>(mesh.idx.size()) * 2, 0x100);
    const uint32_t nv = static_cast<uint32_t>(mesh.v.size()), ni = static_cast<uint32_t>(mesh.idx.size());
    auto copy = [&](uint32_t to, uint32_t from, uint32_t n) {
        for (uint32_t i = 0; i < n; i += 4) m.write32(to + i, m.read32(from + i, 0), 0);
    };
    auto relink = [&](uint32_t to, uint32_t from, const uint32_t* offs, size_t n) {
        for (size_t i = 0; i < n; ++i) set_rel(m, to + offs[i], rel(m, from + offs[i]));
    };
    copy(fshp, s.fshp, kFshpSize);
    relink(fshp, s.fshp, kFshpRels, std::size(kFshpRels));
    set_rel(m, fshp + 0x20, fvtx);
    set_rel(m, fshp + 0x24, lod);
    copy(lod, s.mesh, kMeshSize);
    m.write32(lod + 8, ni, 0);
    set_rel(m, lod + 0x10, sub);
    set_rel(m, lod + 0x14, ibuf);
    m.write32(sub, 0, 0);
    m.write32(sub + 4, ni, 0);
    copy(ibuf, s.ibuf, kBufferSize);
    m.write32(ibuf, idata, 0);
    m.write32(ibuf + 4, ni * 2, 0);
    set_rel(m, ibuf + 0x14, idata);
    copy(fvtx, s.fvtx, kFvtxSize);
    relink(fvtx, s.fvtx, kFvtxRels, std::size(kFvtxRels));
    m.write32(fvtx + 8, nv, 0);
    set_rel(m, fvtx + 0x18, vbuf);
    copy(vbuf, s.vbuf, kBufferSize);
    m.write32(vbuf, vdata, 0);
    m.write32(vbuf + 4, nv * s.stride, 0);
    set_rel(m, vbuf + 0x14, vdata);
    for (uint32_t i = 0; i < ni; ++i) m.write16(idata + 2 * i, static_cast<uint16_t>(mesh.idx[i]), 0);
    if (ni & 1) m.write16(idata + 2 * ni, 0, 0);
    const uint32_t src0 = m.read32(s.vbuf, 0);
    for (uint32_t i = 0; i < nv; ++i) {
        const uint32_t to = vdata + i * s.stride;
        copy(to, src0, s.stride & ~3u);
        const Vertex& v = mesh.v[i];
        for (uint32_t k = 0; k < 3; ++k) m.write32(to + s.pos.offset + 4 * k, std::bit_cast<uint32_t>(v.p[k]), 0);
        m.write32(to + s.nrm.offset, encode_normal(v.n), 0);
        for (uint32_t k = 0; k < 2; ++k)
            m.write16(to + s.uv.offset + 2 * k,
                      static_cast<uint16_t>(std::lround(std::clamp(v.uv[k], 0.0f, 1.0f) * 65535.0f)), 0);
    }
    return fshp;
}

// ---- per frame ------------------------------------------------------------------------------------------------

class Label {
public:
    explicit Label(Spec spec) : spec_(spec) {}
    const Spec& spec() const { return spec_; }

    bool check_version(const GuestMemory& m) const {
        if (!spec_.has_expect) return true;
        try {
            return m.read32(spec_.rebuild + spec_.expect_at, 0) == spec_.expect;
        } catch (const GuestFault&) {
            return false;
        }
    }

    // The model a label wrapper shows (0 = none yet).
    uint32_t model_of(const GuestMemory& m, uint32_t wrapper) const {
        if (wrapper == 0) return 0;
        const uint32_t sub = m.read32(wrapper + spec_.w_sub, 0);
        return sub != 0 ? m.read32(sub + spec_.w_sub_model, 0) : m.read32(wrapper + spec_.w_model, 0);
    }
    uint32_t label_model(const GuestMemory& m, uint32_t body) const {
        if (body == 0) return 0;
        const uint32_t owner = m.read32(body + spec_.ctrl, 0);
        return owner == 0 ? 0 : model_of(m, m.read32(owner + spec_.label, 0));
    }

    uint32_t tag_model(const GuestMemory& m, uint32_t cursor) const {
        return cursor == 0 ? 0 : model_of(m, cursor + spec_.tag);
    }

    struct Frame {
        uint32_t call_fn = 0, call_a0 = 0, call_a1 = 0;  // guest call to make now (0 = none)
        const char* what = "";
        uint32_t model = 0, shape = 0;
    };

    // `models`: the model instances that show the extra player's number this frame (the extra body's marker, the
    // extra panel's cursor tag; 0 = none). Each gets the built "3" shape once and one re-record of its display
    // lists; at most one guest call per frame.
    Frame on_frame(GuestMemory& m, const std::vector<uint32_t>& models) {
        Frame f;
        try {
            for (uint32_t model : models) {
                if (model == 0) continue;
                const uint32_t count = m.read32(model + spec_.count, 0);
                const uint32_t mats = m.read32(model + spec_.mats, 0);
                if (mats == 0 || spec_.source >= count || count > 16) continue;
                const uint32_t mat = mats + spec_.source * spec_.stride;
                const uint32_t obj = m.read32(mat + spec_.shape, 0);
                if (obj == 0) continue;
                const uint32_t cur = m.read32(obj, 0);
                if (cur == 0) continue;
                const uint32_t built = shape_for(m, cur);
                if (built == 0) continue;
                if (cur == built) {
                    if (rebuilt_.count(model) && rebuilt_[model] == obj) continue;
                } else {
                    m.write32(obj, built, 0);
                    swaps_++;
                }
                const uint32_t layer = m.read32(model + spec_.layer, 0);
                const uint32_t key = layer == 0 ? 0 : m.read32(layer + spec_.layer_key, 0);
                if (key == 0) continue;  // not recorded yet: the game records it with the built shape
                rebuilt_[model] = obj;
                f = {spec_.rebuild, model, key, "rebuild", model, built};
                rebuilds_++;
                return f;
            }
        } catch (const GuestFault&) {
            faults_++;
        }
        return f;
    }

    uint64_t swaps() const { return swaps_; }
    uint64_t rebuilds() const { return rebuilds_; }
    uint64_t faults() const { return faults_; }
    uint32_t built_count() const { return static_cast<uint32_t>(built_.size()); }
    // A level ends: model instances go away (their addresses get reused); built shapes stay valid.
    void forget_models() { rebuilt_.clear(); }

private:
    // The built shape for a source FSHP (built once; 0 = cannot). A shape that is already a built one maps to
    // itself.
    uint32_t shape_for(GuestMemory& m, uint32_t fshp) {
        for (const auto& [src, out] : built_)
            if (out == fshp) return out;
        if (const auto it = built_.find(fshp); it != built_.end()) return it->second;
        if (failed_.count(fshp)) return 0;
        Source s;
        Mesh three;
        if (read_source(m, fshp, s)) three = make_three(decode(m, s), static_cast<float>(spec_.cut) / 1000.0f);
        const uint32_t need = three.v.empty() ? 0 : clone_size(s, three);
        if (three.v.empty() || three.v.size() > 0xFFFF || next_ + need > spec_.region_size) {
            failed_[fshp] = true;
            return 0;
        }
        const uint32_t out = write_clone(m, s, three, spec_.region + next_);
        next_ = align_up(next_ + need, 0x100);
        built_[fshp] = out;
        return out;
    }

    Spec spec_;
    std::map<uint32_t, uint32_t> built_;    // source FSHP -> built FSHP
    std::map<uint32_t, bool> failed_;
    std::map<uint32_t, uint32_t> rebuilt_;  // model -> shape object re-recorded with the built shape
    uint32_t next_ = 0;
    uint64_t swaps_ = 0, rebuilds_ = 0, faults_ = 0;
};

}  // namespace nwii::runtime::plabel
