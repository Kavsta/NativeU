// SPDX-License-Identifier: MPL-2.0
// macyoshi-gs4: GS rows derived offline from model + shader files (gs_rows.h).
#include "runtime/gs_rows.h"

#include "runtime/gfac.h"
#include "runtime/gx2_draw_prep.h"
#include "runtime/gx2_gs_emu.h"
#include "runtime/pm4_shader.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>

namespace nwii::runtime::gsrows {
namespace {

constexpr uint32_t kAttribInteger = 0x100, kAttribSigned = 0x200, kAttribScaled = 0x800;
constexpr size_t kMaxErrors = 8;

struct FormatInfo {
    uint32_t bits, data_format, endian, comps;
};
// GX2AttribFormatType (low 5 bits) -> fetch bytes, SQ_DATA_FORMAT, default SQ_ENDIAN, components.
// Same tables as the GX2InitFetchShaderEx HLE (gx2_runtime.cpp, Decaf gx2_fetchshader.cpp / gx2_format.cpp).
std::optional<FormatInfo> format_info(uint32_t format) {
    if ((format & ~(0x1Fu | kAttribInteger | kAttribSigned | kAttribScaled)) != 0) return std::nullopt;
    switch (format & 0x1Fu) {
    case 0x00: return FormatInfo{8, 1, 0, 1};      // 8
    case 0x01: return FormatInfo{8, 2, 0, 2};      // 4_4
    case 0x02: return FormatInfo{16, 5, 1, 1};     // 16
    case 0x03: return FormatInfo{16, 6, 1, 1};     // 16 float
    case 0x04: return FormatInfo{16, 7, 0, 2};     // 8_8
    case 0x05: return FormatInfo{32, 13, 2, 1};    // 32
    case 0x06: return FormatInfo{32, 14, 2, 1};    // 32 float
    case 0x07: return FormatInfo{32, 15, 1, 2};    // 16_16
    case 0x08: return FormatInfo{32, 16, 1, 2};    // 16_16 float
    case 0x09: return FormatInfo{32, 22, 2, 3};    // 10_11_11 float
    case 0x0A: return FormatInfo{32, 26, 0, 4};    // 8_8_8_8
    case 0x0B: return FormatInfo{32, 25, 2, 4};    // 10_10_10_2 (FMT_2_10_10_10)
    case 0x0C: return FormatInfo{64, 29, 2, 2};    // 32_32
    case 0x0D: return FormatInfo{64, 30, 2, 2};    // 32_32 float
    case 0x0E: return FormatInfo{64, 31, 1, 4};    // 16_16_16_16
    case 0x0F: return FormatInfo{64, 32, 1, 4};    // 16_16_16_16 float
    case 0x10: return FormatInfo{96, 47, 2, 3};    // 32_32_32
    case 0x11: return FormatInfo{96, 48, 2, 3};    // 32_32_32 float
    case 0x12: return FormatInfo{128, 34, 2, 4};   // 32_32_32_32
    case 0x13: return FormatInfo{128, 35, 2, 4};   // 32_32_32_32 float
    default: return std::nullopt;
    }
}

uint32_t field(uint32_t word, uint32_t value, uint32_t shift, uint32_t width) {
    return word | ((value & ((1u << width) - 1u)) << shift);
}
void put_le(std::vector<uint8_t>& b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) b[at + i] = static_cast<uint8_t>(v >> (8 * i));
}

// ---- big-endian NW4F reads (bounds checked; a bad read throws and ends the walk)
struct Reader {
    std::span<const uint8_t> b;
    void need(size_t at, size_t n) const {
        if (at > b.size() || n > b.size() - at) throw std::out_of_range("read outside the resource");
    }
    uint8_t u8(size_t at) const {
        need(at, 1);
        return b[at];
    }
    uint16_t u16(size_t at) const {
        need(at, 2);
        return static_cast<uint16_t>(b[at] << 8 | b[at + 1]);
    }
    uint32_t u32(size_t at) const {
        need(at, 4);
        return static_cast<uint32_t>(b[at]) << 24 | static_cast<uint32_t>(b[at + 1]) << 16 |
               static_cast<uint32_t>(b[at + 2]) << 8 | b[at + 3];
    }
    // self-relative offset field; 0 = null
    size_t rel(size_t at) const {
        const auto v = static_cast<int32_t>(u32(at));
        if (v == 0) return 0;
        const int64_t t = static_cast<int64_t>(at) + v;
        if (t <= 0 || static_cast<uint64_t>(t) >= b.size()) throw std::out_of_range("offset outside the resource");
        return static_cast<size_t>(t);
    }
    std::string str(size_t at) const {
        if (at == 0) return {};
        size_t e = at;
        while (e < b.size() && b[e] != 0) ++e;
        if (e >= b.size()) throw std::out_of_range("unterminated string");
        return std::string(reinterpret_cast<const char*>(b.data()) + at, e - at);
    }
    bool magic(size_t at, const char* m) const { return at + 4 <= b.size() && std::memcmp(b.data() + at, m, 4) == 0; }
    // NW4F index group: u32 size, s32 count, root + count entries of {u32 ref, u16 l, u16 r, name, data}
    std::vector<std::pair<std::string, size_t>> group(size_t at) const {
        std::vector<std::pair<std::string, size_t>> out;
        if (at == 0) return out;
        const auto count = static_cast<int32_t>(u32(at + 4));
        if (count < 0 || count > 4096) throw std::out_of_range("index group count");
        for (int32_t i = 1; i <= count; ++i) {
            const size_t e = at + 8 + 16 * static_cast<size_t>(i);
            out.emplace_back(str(rel(e + 8)), rel(e + 12));
        }
        return out;
    }
};

}  // namespace

// ------------------------------------------------------------------ fetch shaders

uint32_t format_components(uint32_t format) {
    const auto f = format_info(format);
    return f ? f->comps : 0;
}

uint32_t default_mask(uint32_t format) {
    switch (format_components(format)) {
    case 1: return 0x00040405u;  // X001
    case 2: return 0x00010405u;  // XY01
    case 3: return 0x00010205u;  // XYZ1
    case 4: return 0x00010203u;  // XYZW
    default: return 0;
    }
}

std::vector<uint8_t> fetch_program(std::span<const Stream> streams) {
    const uint32_t n = static_cast<uint32_t>(streams.size());
    const uint32_t cf_count = (n + 15u) / 16u + 1u;
    const uint32_t fetch_offset = (cf_count * 8u + 15u) & ~15u;
    std::vector<uint8_t> out(16u * n + fetch_offset, 0);
    for (uint32_t i = 0; i < n; ++i) {
        const Stream& s = streams[i];
        const auto f = format_info(s.format);
        if (!f) throw std::invalid_argument("bad GX2 attribute format " + std::to_string(s.format));
        if (s.buffer >= 16) throw std::invalid_argument("attribute buffer " + std::to_string(s.buffer));
        if (s.offset > 0xFFFFu) throw std::invalid_argument("attribute offset " + std::to_string(s.offset));
        uint32_t w0 = field(0, 1, 0, 5);                     // SEMANTIC fetch
        w0 = field(w0, 0xA0u + s.buffer, 8, 8);              // BUFFER_ID
        w0 = field(w0, f->bits / 8u - 1u, 26, 6);            // MEGA_FETCH_COUNT
        uint32_t w1 = field(0, s.location, 0, 7);
        w1 = field(w1, (s.mask >> 24) & 7u, 9, 3);
        w1 = field(w1, (s.mask >> 16) & 7u, 12, 3);
        w1 = field(w1, (s.mask >> 8) & 7u, 15, 3);
        w1 = field(w1, s.mask & 7u, 18, 3);
        w1 = field(w1, f->data_format, 22, 6);
        const uint32_t num = (s.format & kAttribScaled) != 0 ? 2u : (s.format & kAttribInteger) != 0 ? 1u : 0u;
        w1 = field(w1, num, 28, 2);
        w1 = field(w1, (s.format & kAttribSigned) != 0 ? 1u : 0u, 30, 1);
        uint32_t w2 = field(0, s.offset, 0, 16);
        w2 = field(w2, s.endian == 3u ? f->endian : (s.endian & 3u), 16, 2);
        w2 = field(w2, 1, 19, 1);  // MEGA_FETCH
        const size_t at = fetch_offset + 16u * i;
        put_le(out, at, w0);
        put_le(out, at + 4, w1);
        put_le(out, at + 8, w2);
    }
    uint32_t cf = 0;
    for (uint32_t i = 0; i + 1 < cf_count && n != 0; ++i) {
        const uint32_t fetches = n < (i + 1u) * 16u ? n % 16u : 16u;
        uint32_t w1 = field(0, (fetches - 1u) & 7u, 10, 3);
        w1 = field(w1, ((fetches - 1u) >> 3) & 1u, 19, 1);
        w1 = field(w1, 3, 23, 7);  // VTX_TC
        put_le(out, cf * 8u, (fetch_offset + 256u * i) / 8u);
        put_le(out, cf * 8u + 4, w1);
        ++cf;
    }
    put_le(out, cf * 8u, 0);
    put_le(out, cf * 8u + 4, 0x14u << 23 | 1u << 31);  // RETURN + BARRIER
    return out;
}

// ------------------------------------------------------------------ NW4F models

std::vector<Shape> fres_shapes(std::span<const uint8_t> fres, std::string* why) {
    std::vector<Shape> out;
    const Reader r{fres};
    try {
        if (!r.magic(0, "FRES")) throw std::runtime_error("not an FRES");
        for (const auto& [model_name, mdl] : r.group(r.rel(0x20))) {
            if (!r.magic(mdl, "FMDL")) throw std::runtime_error("model without FMDL");
            struct Mat {
                std::string archive, shading_model;
                std::vector<std::pair<std::string, std::string>> assign;
            };
            std::vector<Mat> mats;
            for (const auto& [mat_name, mat] : r.group(r.rel(mdl + 0x18))) {
                (void)mat_name;
                if (!r.magic(mat, "FMAT")) throw std::runtime_error("material without FMAT");
                Mat m;
                if (const size_t sa = r.rel(mat + 0x24); sa != 0) {
                    m.archive = r.str(r.rel(sa));
                    m.shading_model = r.str(r.rel(sa + 4));
                    for (const auto& [shader_attr, value] : r.group(r.rel(sa + 0x10)))
                        m.assign.emplace_back(shader_attr, r.str(value));
                }
                mats.push_back(std::move(m));
            }
            for (const auto& [shape_name, shp] : r.group(r.rel(mdl + 0x14))) {
                if (!r.magic(shp, "FSHP")) throw std::runtime_error("shape without FSHP");
                Shape s;
                s.model = model_name;
                s.shape = shape_name;
                const uint16_t mi = r.u16(shp + 0x0E);
                if (mi < mats.size()) {
                    s.archive = mats[mi].archive;
                    s.shading_model = mats[mi].shading_model;
                    s.assign = mats[mi].assign;
                }
                const size_t vtx = r.rel(shp + 0x20);
                if (!r.magic(vtx, "FVTX")) throw std::runtime_error("shape without FVTX");
                const uint8_t na = r.u8(vtx + 4);
                const size_t arr = r.rel(vtx + 0x10);
                for (uint8_t i = 0; i < na; ++i) {
                    const size_t a = arr + 12u * i;
                    s.attribs.push_back(VertexAttrib{r.str(r.rel(a)), r.u8(a + 4), r.u16(a + 6), r.u32(a + 8)});
                }
                if (const size_t meshes = r.rel(shp + 0x24); meshes != 0) s.primitive = r.u32(meshes);
                out.push_back(std::move(s));
            }
        }
    } catch (const std::exception& e) {
        if (why != nullptr) *why = e.what();
    }
    return out;
}

std::vector<std::vector<uint8_t>> fres_members(std::span<const uint8_t> file) {
    std::vector<std::vector<uint8_t>> out;
    if (file.size() >= 4 && std::memcmp(file.data(), "FRES", 4) == 0) {
        out.emplace_back(file.begin(), file.end());
        return out;
    }
    if (!gfac::is_gfac(file)) return out;
    const auto parsed = gfac::parse(file);
    if (!parsed.archive) return out;
    for (const auto& m : parsed.archive->members) {
        const auto bytes = gfac::member_bytes(*parsed.archive, m);
        if (bytes.size() >= 4 && std::memcmp(bytes.data(), "FRES", 4) == 0) out.emplace_back(bytes.begin(), bytes.end());
    }
    return out;
}

// ------------------------------------------------------------------ shading models

std::vector<ShadingModel> shading_models(std::span<const uint8_t> bfsha, std::string* why) {
    std::vector<ShadingModel> out;
    const Reader r{bfsha};
    try {
        if (!r.magic(0, "FSHA")) throw std::runtime_error("not an FSHA");
        for (const auto& [name, at] : r.group(r.rel(0x2C))) {
            ShadingModel m;
            m.name = name;
            m.offset = static_cast<uint32_t>(at);
            try {  // a damaged table leaves this model without locations (no rows), the others still read
                const auto table = r.group(r.rel(at + 0x40));
                for (size_t i = 0; i < table.size(); ++i) {
                    const size_t d = table[i].second;
                    if (d == 0 || r.u8(d) != i) throw std::runtime_error("attribute table of " + name);
                    const auto loc = static_cast<int8_t>(r.u8(d + 3));
                    if (loc >= 0 && loc <= 31) m.locations[table[i].first] = loc;
                }
            } catch (const std::exception& e) {
                m.locations.clear();
                if (why != nullptr && why->empty()) *why = e.what();
            }
            out.push_back(std::move(m));
        }
    } catch (const std::exception& e) {
        if (why != nullptr) *why = e.what();
    }
    std::sort(out.begin(), out.end(), [](const ShadingModel& x, const ShadingModel& y) { return x.offset < y.offset; });
    return out;
}

void assign_groups(std::vector<ShadingModel>& models, const std::vector<gsprep::Group>& groups) {
    for (auto& m : models) m.groups.clear();
    for (size_t i = 0; i < groups.size(); ++i) {
        ShadingModel* owner = nullptr;
        for (auto& m : models)
            if (m.offset <= groups[i].record && (owner == nullptr || m.offset >= owner->offset)) owner = &m;
        if (owner != nullptr) owner->groups.push_back(i);
    }
}

// ------------------------------------------------------------------ layouts

std::vector<Bound> bind(const Shape& shape, const std::map<std::string, int32_t>& locations) {
    std::vector<Bound> out;
    std::set<uint32_t> used;
    for (const auto& a : shape.attribs) {
        for (const auto& [shader_attr, vertex_attr] : shape.assign) {
            if (vertex_attr != a.name) continue;
            const auto it = locations.find(shader_attr);
            if (it == locations.end() || it->second < 0) continue;
            const auto loc = static_cast<uint32_t>(it->second);
            if (!used.insert(loc).second) continue;  // one stream per location
            out.push_back(Bound{a, loc});
            break;
        }
    }
    return out;
}

std::vector<Stream> direct_layout(std::span<const Bound> bound) {
    std::vector<Stream> out;
    for (const auto& b : bound)
        out.push_back(Stream{b.location, b.attrib.buffer, b.attrib.offset, b.attrib.format,
                             default_mask(b.attrib.format), 3});
    return out;
}

std::vector<Stream> converted_layout(std::span<const Bound> bound) {
    std::vector<Stream> out;
    uint32_t offset = 0;
    for (const auto& b : bound) {
        const bool two = format_components(b.attrib.format) == 2;
        const uint32_t fmt = two ? 0x80Du : 0x813u;  // FLOAT_32_32 / FLOAT_32_32_32_32
        out.push_back(Stream{b.location, 0, offset, fmt, default_mask(fmt), 3});
        offset += two ? 8u : 16u;
    }
    return out;
}

// ------------------------------------------------------------------ GS ring lanes

uint32_t gs_ring_vertices(std::span<const uint8_t> p) {
    const auto le = [&](size_t at) -> std::optional<uint32_t> {
        if (at + 4 > p.size()) return std::nullopt;
        return static_cast<uint32_t>(p[at]) | static_cast<uint32_t>(p[at + 1]) << 8 |
               static_cast<uint32_t>(p[at + 2]) << 16 | static_cast<uint32_t>(p[at + 3]) << 24;
    };
    uint32_t mask = 0;
    bool other = false, ended = false;
    for (size_t cf = 0; cf < 1024 && !ended; ++cf) {
        const auto w0 = le(cf * 8), w1 = le(cf * 8 + 4);
        if (!w0 || !w1) return 0;
        if (((*w1 >> 26) & 0xFu) >= 8u) continue;  // ALU clause (CF_ALU*: no end-of-program bit)
        const uint32_t inst = (*w1 >> 23) & 0x7Fu;
        ended = ((*w1 >> 21) & 1u) != 0;
        if (inst != 1 && inst != 2 && inst != 3) continue;  // TEX / VTX / VTX_TC clauses hold the fetches
        const uint32_t count = ((*w1 >> 10) & 7u) + (((*w1 >> 19) & 1u) << 3) + 1u;
        for (uint32_t i = 0; i < count; ++i) {
            const auto f = le(size_t{*w0} * 8 + size_t{i} * 16);
            if (!f) return 0;
            if ((*f & 0x1Fu) != 0 || ((*f >> 8) & 0xFFu) != 0x9Fu) continue;  // not a ring VFETCH
            if (((*f >> 16) & 0x7Fu) == 0) mask |= 1u << ((*f >> 24) & 3u);
            else other = true;
        }
    }
    if (!ended || other || (mask & 1u) == 0) return 0;
    if ((mask & 8u) != 0) return 3;
    if ((mask & 2u) != 0) return 2;
    return 1;
}

// ------------------------------------------------------------------ rows

std::vector<uint32_t> es_semantics(const gsprep::Group& g) {
    const auto regs = pm4::vs_regs(g.es);
    std::vector<uint32_t> out;
    if (regs.size() <= 17) return out;
    const size_t count = std::min<size_t>({regs[16], 32, regs.size() - 17});
    for (size_t i = 0; i < count; ++i) out.push_back(regs[17 + i] & 0xFFu);
    return out;
}

Derived derive(const gsprep::Group& g, std::span<const Stream> layout, uint32_t prim_verts, bool check_build) {
    Derived d;
    try {
        if (prim_verts == 0 || prim_verts > 3) throw std::runtime_error("no input primitive");
        const auto fs = fetch_program(layout);
        const auto regs = pm4::vs_regs(g.es);
        auto inputs = latte_vertex_inputs(fs, regs);
        if (inputs.empty()) throw std::runtime_error("no ES input in the layout");
        for (const auto& in : inputs)
            if (!drawprep::supported_format(in.data_format))
                throw std::runtime_error("unsupported vertex format " + std::to_string(in.data_format));
        if (check_build) {
            const auto b = gsprep::build(g.gs, g.gs_program, g.copy_program, g.es_program, regs, inputs, prim_verts,
                                         false);
            if (!b.error.empty()) throw std::runtime_error(b.error);
        }
        d.row.id = gsprep::program_id(g.gs_program, g.copy_program, g.gs, g.es_program, regs, inputs, prim_verts);
        d.row.prim_verts = prim_verts;
        d.row.es_inputs = std::move(inputs);
    } catch (const std::exception& e) {
        d.error = e.what();
        if (d.error.empty()) d.error = "refused";
    }
    return d;
}

std::string Report::line() const {
    std::ostringstream s;
    s << "GS-ROWS files=" << files << " fres=" << fres << " shapes=" << shapes << " gs_shapes=" << gs_shapes
      << " no_model=" << no_model << " layouts=" << layouts << " pairs=" << pairs << " empty=" << empty
      << " refused=" << refused << " rows=" << rows << " prim_from_gs=" << prim_from_gs
      << " prim_from_model=" << prim_from_model << " prim_from_mesh=" << prim_from_mesh;
    if (!errors.empty()) s << " first_error=\"" << errors.front() << "\"";
    return s.str();
}

std::vector<gsprep::Row> derive_rows(const std::vector<Archive>& archives, const std::vector<Shape>& shapes,
                                     const std::vector<std::string>& model_prefixes, Report& rep, bool check_build,
                                     std::vector<std::string>* log) {
    std::vector<gsprep::Row> rows;
    std::set<std::pair<const gsprep::Group*, std::vector<uint32_t>>> done;  // (group, prim + layout) tried
    std::map<const gsprep::Group*, uint32_t> ring_verts;
    const auto ring_of = [&](const gsprep::Group& g) {
        auto it = ring_verts.find(&g);
        if (it == ring_verts.end()) it = ring_verts.emplace(&g, gs_ring_vertices(g.gs_program)).first;
        return it->second;
    };
    rep.shapes += shapes.size();
    const auto wanted = [&](const std::string& m) {
        if (model_prefixes.empty()) return true;
        return std::any_of(model_prefixes.begin(), model_prefixes.end(),
                           [&](const std::string& p) { return m.rfind(p, 0) == 0; });
    };
    for (const auto& s : shapes) {
        if (s.shading_model.empty() || !wanted(s.shading_model)) continue;
        bool named = false, known = false, counted = false;
        for (auto ar = archives.begin(); ar != archives.end(); ++ar) {  // every archive of that name (base, update)
        if (ar->name != s.archive) continue;
        named = true;
        const auto mo = std::find_if(ar->models.begin(), ar->models.end(),
                                     [&](const ShadingModel& m) { return m.name == s.shading_model; });
        if (mo == ar->models.end()) continue;
        known = true;
        if (mo->groups.empty()) continue;
        if (!counted) ++rep.gs_shapes;
        counted = true;
        const auto bound = bind(s, mo->locations);
        if (bound.empty()) continue;
        std::vector<std::vector<Stream>> layouts{direct_layout(bound), converted_layout(bound)};
        if (layouts[0] == layouts[1]) layouts.pop_back();
        rep.layouts += layouts.size();
        // the model's usual input primitive (most of its groups' known ring lanes; ties -> the smaller)
        std::map<uint32_t, size_t> votes;
        for (const size_t gi : mo->groups)
            if (const uint32_t v = ring_of(ar->groups[gi]); v != 0) ++votes[v];
        uint32_t model_prim = 0;
        size_t best = 0;
        for (const auto& [v, n] : votes)
            if (n > best) {
                best = n;
                model_prim = v;
            }
        for (const size_t gi : mo->groups) {
            const auto& g = ar->groups[gi];
            uint32_t prim = ring_of(g);
            size_t* counter = &rep.prim_from_gs;
            const char* source = "gs";
            if (prim == 0 && model_prim != 0) {
                prim = model_prim;
                counter = &rep.prim_from_model;
                source = "model";
            }
            if (prim == 0) {
                prim = gsemu::prim_vertices(s.primitive);
                counter = &rep.prim_from_mesh;
                source = "mesh";
            }
            if (prim == 0) continue;
            for (size_t li = 0; li < layouts.size(); ++li) {
                const auto& l = layouts[li];
                const auto note = [&](const std::string& head) {
                    if (log == nullptr) return;
                    char rec[16];
                    std::snprintf(rec, sizeof rec, "%x", g.record);
                    log->push_back(head + " " + ar->name + " " + s.shading_model + " gs@" + rec + " " +
                                   (li == 0 ? "direct" : "converted") + " prim=" + std::to_string(prim) + "(" +
                                   source + ") shape=" + s.model + "/" + s.shape);
                };
                std::vector<uint32_t> key{prim};
                for (const auto& st : l)
                    for (const uint32_t w : {st.location, st.buffer, st.offset, st.format, st.mask, st.endian})
                        key.push_back(w);
                if (!done.emplace(&g, key).second) continue;
                ++rep.pairs;
                auto d = derive(g, l, prim, check_build);
                note(d.error.empty() ? "ROW " + d.row.id.hex() : "SKIP \"" + d.error + "\"");
                if (!d.error.empty()) {
                    if (d.error.rfind("no ES input", 0) == 0) {
                        ++rep.empty;
                    } else {
                        ++rep.refused;
                        if (rep.errors.size() < kMaxErrors)
                            rep.errors.push_back(ar->name + " gs@" + std::to_string(g.record) + " " + s.shading_model +
                                                 ": " + d.error);
                    }
                    continue;
                }
                ++*counter;
                rows.push_back(std::move(d.row));
            }
        }
        }
        if (named && !known) ++rep.no_model;  // a material naming a model its archive does not have
    }
    std::vector<gsprep::Row> parsed;  // serialize_rows order + dedupe
    (void)gsprep::parse_rows(gsprep::serialize_rows(rows), parsed);
    rep.rows = parsed.size();
    return parsed;
}

}  // namespace nwii::runtime::gsrows
