// macyoshi-gs4 (gs_rows.h): GS rows derived offline from model + shader files. Synthetic data only: hand-made
// FRES / GFAC / bfsha bytes around the gs_test_programs.h microcode (no game bytes).
#include "runtime/gs_prep.h"
#include "runtime/gs_rows.h"
#include "runtime/gx2_gs_emu.h"
#include "runtime/latte_shader.h"
#include "runtime/pm4_shader.h"
#include "gs_test_programs.h"
#include "test_support.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <tuple>
#include <string>
#include <vector>

namespace {
using namespace nwii::runtime;
namespace gr = nwii::runtime::gsrows;
namespace gp = nwii::runtime::gsprep;

// ---------------------------------------------------------------- byte builders
void be32(std::vector<uint8_t>& b, size_t at, uint32_t v) {
    if (b.size() < at + 4) b.resize(at + 4, 0);
    for (int i = 0; i < 4; ++i) b[at + i] = static_cast<uint8_t>(v >> (24 - 8 * i));
}
void be16(std::vector<uint8_t>& b, size_t at, uint16_t v) {
    if (b.size() < at + 2) b.resize(at + 2, 0);
    b[at] = static_cast<uint8_t>(v >> 8);
    b[at + 1] = static_cast<uint8_t>(v);
}
void le32(std::vector<uint8_t>& b, size_t at, uint32_t v) {
    if (b.size() < at + 4) b.resize(at + 4, 0);
    for (int i = 0; i < 4; ++i) b[at + i] = static_cast<uint8_t>(v >> (8 * i));
}
void rel(std::vector<uint8_t>& b, size_t field, size_t target) {
    be32(b, field, static_cast<uint32_t>(static_cast<int64_t>(target) - static_cast<int64_t>(field)));
}
// a length-prefixed string at the end of b; returns the char offset
size_t str(std::vector<uint8_t>& b, const std::string& s) {
    size_t at = (b.size() + 3) & ~size_t{3};
    b.resize(at + 4 + s.size() + 1, 0);
    be32(b, at, static_cast<uint32_t>(s.size()));
    std::memcpy(b.data() + at + 4, s.data(), s.size());
    return at + 4;
}
size_t alloc(std::vector<uint8_t>& b, size_t n) {
    size_t at = (b.size() + 3) & ~size_t{3};
    b.resize(at + n, 0);
    return at;
}
// an index group of (name, data offset) entries; returns its offset
size_t group(std::vector<uint8_t>& b, const std::vector<std::pair<std::string, size_t>>& entries) {
    const size_t at = alloc(b, 8 + 16 * (entries.size() + 1));
    be32(b, at, static_cast<uint32_t>(8 + 16 * (entries.size() + 1)));
    be32(b, at + 4, static_cast<uint32_t>(entries.size()));
    be32(b, at + 8, 0xFFFFFFFFu);
    for (size_t i = 0; i < entries.size(); ++i) {
        const size_t e = at + 8 + 16 * (i + 1);
        const size_t name = str(b, entries[i].first);
        rel(b, e + 8, name);
        rel(b, e + 12, entries[i].second);
    }
    return at;
}

struct Attr {
    std::string name;
    uint8_t buffer;
    uint16_t offset;
    uint32_t format;
};
// One FRES: model "M" with one material (archive, shading model, assign) and one shape on it.
std::vector<uint8_t> make_fres(const std::string& archive, const std::string& shading_model,
                               const std::vector<std::pair<std::string, std::string>>& assign,
                               const std::vector<Attr>& attrs, uint32_t prim) {
    std::vector<uint8_t> b(0x80, 0);
    std::memcpy(b.data(), "FRES", 4);
    // FVTX
    const size_t vtx = alloc(b, 0x20);
    std::memcpy(b.data() + vtx, "FVTX", 4);
    b[vtx + 4] = static_cast<uint8_t>(attrs.size());
    const size_t arr = alloc(b, 12 * attrs.size());
    for (size_t i = 0; i < attrs.size(); ++i) {
        const size_t a = arr + 12 * i;
        rel(b, a, str(b, attrs[i].name));
        b[a + 4] = attrs[i].buffer;
        be16(b, a + 6, attrs[i].offset);
        be32(b, a + 8, attrs[i].format);
    }
    rel(b, vtx + 0x10, arr);
    // mesh
    const size_t mesh = alloc(b, 0x1C);
    be32(b, mesh, prim);
    // FSHP
    const size_t shp = alloc(b, 0x40);
    std::memcpy(b.data() + shp, "FSHP", 4);
    be16(b, shp + 0x0E, 0);
    rel(b, shp + 0x20, vtx);
    rel(b, shp + 0x24, mesh);
    // FMAT + shader assign
    const size_t sa = alloc(b, 0x1C);
    rel(b, sa, str(b, archive));
    rel(b, sa + 4, str(b, shading_model));
    std::vector<std::pair<std::string, size_t>> as;
    for (const auto& [shader_attr, vertex_attr] : assign) as.emplace_back(shader_attr, str(b, vertex_attr));
    rel(b, sa + 0x10, group(b, as));
    const size_t mat = alloc(b, 0x50);
    std::memcpy(b.data() + mat, "FMAT", 4);
    rel(b, mat + 0x24, sa);
    // FMDL
    const size_t mdl = alloc(b, 0x30);
    std::memcpy(b.data() + mdl, "FMDL", 4);
    rel(b, mdl + 0x14, group(b, {{"shape0", shp}}));
    rel(b, mdl + 0x18, group(b, {{"mat0", mat}}));
    rel(b, 0x20, group(b, {{"M", mdl}}));
    return b;
}

// A stored (uncompressed) GFAC archive with the given members.
std::vector<uint8_t> make_gfac(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& members) {
    std::vector<uint8_t> b(0x2C, 0);
    std::memcpy(b.data(), "GFAC", 4);
    le32(b, 4, 0x0301);
    le32(b, 8, 0);
    const size_t table = 0x2C;
    le32(b, 0xC, table);
    b.resize(table + 4 + 16 * members.size(), 0);
    le32(b, table, static_cast<uint32_t>(members.size()));
    std::vector<size_t> names;
    for (const auto& m : members) {
        names.push_back(b.size());
        b.insert(b.end(), m.first.begin(), m.first.end());
        b.push_back(0);
    }
    const size_t data_off = (b.size() + 0xFF) & ~size_t{0xFF};
    b.resize(data_off, 0);
    le32(b, 0x14, static_cast<uint32_t>(data_off));
    size_t at = data_off;
    for (size_t i = 0; i < members.size(); ++i) {
        const size_t e = table + 4 + 16 * i;
        le32(b, e + 4, static_cast<uint32_t>(names[i]) | (i + 1 == members.size() ? 0x80000000u : 0u));
        le32(b, e + 8, static_cast<uint32_t>(members[i].second.size()));
        le32(b, e + 12, static_cast<uint32_t>(at));
        b.insert(b.end(), members[i].second.begin(), members[i].second.end());
        at += members[i].second.size();
    }
    le32(b, 0x18, static_cast<uint32_t>(at - data_off));
    return b;
}

// An FSHA header whose shading-model dictionary (+0x2C) names models at the given offsets, each with an attribute
// table (+0x40) of {name -> location}. `ordinal = false` breaks the first model's table (index != entry ordinal).
void shading_dict(std::vector<uint8_t>& b, const std::vector<std::tuple<std::string, size_t,
                  std::vector<std::pair<std::string, int>>>>& models, bool ordinal = true) {
    if (b.size() < 0x40) b.resize(0x40, 0);
    std::memcpy(b.data(), "FSHA", 4);
    std::vector<std::pair<std::string, size_t>> dict;
    bool first = true;
    for (const auto& [name, at, table] : models) {
        if (b.size() < at + 0x50) b.resize(at + 0x50, 0);
        std::vector<std::pair<std::string, size_t>> e;
        for (size_t i = 0; i < table.size(); ++i) {
            const size_t d = alloc(b, 4);
            b[d] = static_cast<uint8_t>(ordinal || !first ? i : i + 1);
            b[d + 1] = 0x0A;
            b[d + 2] = 1;
            b[d + 3] = static_cast<uint8_t>(static_cast<int8_t>(table[i].second));
            e.emplace_back(table[i].first, d);
        }
        rel(b, at + 0x40, group(b, e));
        dict.emplace_back(name, at);
        first = false;
    }
    rel(b, 0x2C, group(b, dict));
}

// ---------------------------------------------------------------- the GS fixture (as gs_prep_test)
void put_bytes(std::vector<uint8_t>& b, size_t at, const std::vector<uint8_t>& src) {
    if (b.size() < at + src.size()) b.resize(at + src.size(), 0);
    std::memcpy(b.data() + at, src.data(), src.size());
}
size_t put_list(std::vector<uint8_t>& b, size_t at, const std::vector<std::pair<uint32_t, std::vector<uint32_t>>>& runs) {
    for (const auto& [reg, values] : runs) {
        be32(b, at, 0xC0000000u | static_cast<uint32_t>(values.size()) << 16 | 0x69u << 8);
        be32(b, at + 4, reg);
        for (size_t i = 0; i < values.size(); ++i) be32(b, at + 8 + 4 * i, values[i]);
        at += 8 + 4 * values.size();
    }
    return at;
}
void put_record(std::vector<uint8_t>& b, size_t p, uint8_t tag, uint32_t word1, uint32_t size, size_t program,
                size_t dl) {
    if (b.size() < p + 0x18) b.resize(p + 0x18, 0);
    b[p] = tag;
    b[p + 1] = 2;
    be32(b, p + 4, word1);
    be32(b, p + 8, size);
    rel(b, p + 0x10, program);
    rel(b, p + 0x14, dl);
}
std::vector<uint8_t> pad8(std::vector<uint8_t> v) {
    v.resize((v.size() + 7) & ~size_t{7}, 0);
    return v;
}
// One NW4F GS group whose ES consumes semantic `sem` (-> R1).
std::vector<uint8_t> make_bfsha(uint32_t sem = 0, std::vector<uint8_t> gs = pad8(gstest::gs_program())) {
    const auto es = pad8(gstest::es_program());
    const auto copy = pad8(gstest::copy_program());
    std::vector<uint8_t> b(0x400, 0);
    std::memcpy(b.data(), "FSHA", 4);
    const size_t es_prog = 0x1000, gs_prog = 0x1400, copy_prog = 0x1800;
    put_bytes(b, es_prog, es);
    put_bytes(b, gs_prog, gs);
    put_bytes(b, copy_prog, copy);
    b.resize(0x2400, 0);
    put_list(b, 0x600, {{0x220, {static_cast<uint32_t>(es_prog >> 8), static_cast<uint32_t>(es.size() >> 3)}},
                        {0x224, {0x11}},
                        {0xE0, {sem}}});
    put_list(b, 0x700, {{0x21B, {static_cast<uint32_t>(gs_prog >> 8), static_cast<uint32_t>(gs.size() >> 3)}},
                        {0x21F, {0x21}},
                        {0x216, {static_cast<uint32_t>(copy_prog >> 8), static_cast<uint32_t>(copy.size() >> 3)}},
                        {0x21A, {0x22}},
                        {0x29B, {2}},
                        {0x290, {3}},
                        {0x207, {0x44}},
                        {0x232, {8}},
                        {0x22B, {64}}});
    put_record(b, 0x100, 2, 0, static_cast<uint32_t>(es.size()), es_prog, 0x600);
    put_record(b, 0x118, 4, 0, static_cast<uint32_t>(gs.size()), gs_prog, 0x700);
    put_record(b, 0x130, 3, 0x58, static_cast<uint32_t>(copy.size()), copy_prog, 0x700);
    return b;
}

LatteVertexInput only(const std::vector<gr::Stream>& s) {
    const auto in = latte_vertex_inputs(gr::fetch_program(s), {});
    test::require(in.size() == s.size(), "one input per stream");
    return in.at(0);
}

// ---------------------------------------------------------------- tests
void formats() {
    test::require(gr::format_components(0x813) == 4 && gr::format_components(0x811) == 3 &&
                      gr::format_components(0x80D) == 2 && gr::format_components(0x806) == 1 &&
                      gr::format_components(0x004) == 2 && gr::format_components(0x20B) == 4 &&
                      gr::format_components(0x009) == 3 && gr::format_components(0x001) == 2,
                  "component counts");
    test::require(gr::format_components(0x14) == 0 && gr::format_components(0x1000 | 0x13) == 0, "bad formats");
    test::require(gr::default_mask(0x806) == 0x00040405u && gr::default_mask(0x80D) == 0x00010405u &&
                      gr::default_mask(0x811) == 0x00010205u && gr::default_mask(0x813) == 0x00010203u &&
                      gr::default_mask(0x14) == 0,
                  "GX2 default selections X001 / XY01 / XYZ1 / XYZW");
}

void fetch_round_trip() {
    auto in = only({{15, 1, 48, 0x813, 0x00010203, 3}});
    test::require(in.semantic == 15 && in.buffer == 1 && in.offset == 48 && in.data_format == 35 &&
                      in.num_format == 2 && !in.is_signed && in.endian == 2 &&
                      in.dst_sel == std::array<uint32_t, 4>{0, 1, 2, 3},
                  "float4: semantic, buffer, offset, FMT_32_32_32_32_FLOAT, scaled, 8in32");
    in = only({{1, 0, 12, 0x20B, 0x00010203, 3}});
    test::require(in.data_format == 25 && in.num_format == 0 && in.is_signed && in.endian == 2, "10_10_10_2 snorm");
    in = only({{5, 0, 64, 0x80D, 0x00010405, 3}});
    test::require(in.data_format == 30 && in.dst_sel == std::array<uint32_t, 4>{0, 1, 4, 5}, "float2 XY01");
    in = only({{3, 0, 4, 0x107, 0x00010405, 0}});
    test::require(in.data_format == 15 && in.num_format == 1 && in.endian == 0, "int 16_16, endian override");
    in = only({{3, 0, 4, 0x007, 0x00010405, 3}});
    test::require(in.endian == 1 && in.num_format == 0, "16_16 default endian 8in16, norm");
    const auto words = gr::fetch_program(std::vector<gr::Stream>{{0, 0, 0, 0x813, 0x00010203, 3}});
    test::require(words.size() == 32, "1 stream: 2 CF words + 1 fetch = 32 bytes");
    bool threw = false;
    try {
        (void)gr::fetch_program(std::vector<gr::Stream>{{0, 0, 0, 0x14, 0, 3}});
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    test::require(threw, "bad format refused");
    threw = false;
    try {
        (void)gr::fetch_program(std::vector<gr::Stream>{{0, 16, 0, 0x813, 0, 3}});
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    test::require(threw, "buffer 16 refused");
    // order is kept (the row id hashes it)
    const auto two = latte_vertex_inputs(
        gr::fetch_program(std::vector<gr::Stream>{{4, 0, 32, 0x813, 0x00010203, 3}, {0, 0, 0, 0x813, 0x00010203, 3}}),
        {});
    test::require(two.size() == 2 && two[0].semantic == 4 && two[1].semantic == 0, "stream order kept");
}

const std::vector<Attr> kYarnAttrs{{"_p0", 0, 0, 0x811}, {"_n0", 0, 32, 0x20B}, {"_c0", 0, 16, 0x80F},
                                   {"_c1", 0, 24, 0x80F}, {"_u0", 0, 36, 0x004}};
const std::vector<std::pair<std::string, std::string>> kYarnAssign{
    {"_p0", "_p0"}, {"_n0", "_n0"}, {"_c0", "_c0"}, {"_c1", "_c1"}, {"_u0", "_u0"}};
const std::map<std::string, int32_t> kLocs{{"_p0", 0}, {"_n0", 1}, {"_c0", 4}, {"_u0", 5}, {"_c1", 15}};

void models() {
    const auto f = make_fres("Arch", "GsModel", kYarnAssign, kYarnAttrs, 4);
    std::string why;
    const auto s = gr::fres_shapes(f, &why);
    test::require(why.empty() && s.size() == 1, "one shape");
    test::require(s[0].model == "M" && s[0].shape == "shape0" && s[0].archive == "Arch" &&
                      s[0].shading_model == "GsModel" && s[0].primitive == 4 && s[0].assign == kYarnAssign,
                  "shape: model, material assign, primitive");
    test::require(s[0].attribs.size() == 5 && s[0].attribs[1].name == "_n0" && s[0].attribs[1].offset == 32 &&
                      s[0].attribs[1].format == 0x20B && s[0].attribs[4].offset == 36 && s[0].attribs[4].buffer == 0,
                  "FVTX attributes in file order");
    auto bad = f;
    bad.resize(0x90);
    why.clear();
    test::require(gr::fres_shapes(bad, &why).empty() && !why.empty(), "truncated FRES: no shape, reason");
    why.clear();
    test::require(gr::fres_shapes(std::vector<uint8_t>(64, 0), &why).empty() && !why.empty(), "not an FRES");
    // GFAC members
    const auto arc = make_gfac({{"a.bson", std::vector<uint8_t>(8, 1)}, {"m.bfres", f}});
    const auto m = gr::fres_members(arc);
    test::require(m.size() == 1 && m[0] == f, "FRES member of a GFAC archive");
    test::require(gr::fres_members(f).size() == 1, "a bare FRES");
    test::require(gr::fres_members(std::vector<uint8_t>(64, 0)).empty(), "neither");
}

void models_and_groups() {
    std::vector<uint8_t> b;
    shading_dict(b, {{"Late", 0x300, {{"_p0", 0}, {"_c1", 15}, {"_neg", -1}}}, {"Early", 0x100, {{"_p0", 0}, {"_n0", 1}}}});
    std::string why;
    auto m = gr::shading_models(b, &why);
    test::require(why.empty() && m.size() == 2, "two shading models");
    test::require(m[0].name == "Early" && m[0].offset == 0x100 && m[1].name == "Late" && m[1].offset == 0x300,
                  "sorted by data offset");
    test::require(m[0].locations == std::map<std::string, int32_t>{{"_p0", 0}, {"_n0", 1}} &&
                      m[1].locations == std::map<std::string, int32_t>{{"_p0", 0}, {"_c1", 15}},
                  "per-model attribute tables (a negative location skipped)");
    // groups belong to the model whose data starts at or below their record
    std::vector<gp::Group> groups(4);
    groups[0].record = 0x80;    // before every model: no owner
    groups[1].record = 0x100;
    groups[2].record = 0x2FC;
    groups[3].record = 0x5000;
    gr::assign_groups(m, groups);
    test::require(m[0].groups == std::vector<size_t>{1, 2} && m[1].groups == std::vector<size_t>{3},
                  "groups assigned by record offset");
    gr::assign_groups(m, {});
    test::require(m[0].groups.empty() && m[1].groups.empty(), "reassignment clears");
    // a broken table: that model has no locations, the other still reads
    std::vector<uint8_t> bad;
    shading_dict(bad, {{"A", 0x100, {{"_p0", 0}}}, {"B", 0x200, {{"_p0", 0}}}}, false);
    why.clear();
    m = gr::shading_models(bad, &why);
    test::require(m.size() == 2 && m[0].locations.empty() && m[1].locations.size() == 1 && !why.empty(),
                  "a broken attribute table spares the other models");
    why.clear();
    test::require(gr::shading_models(std::vector<uint8_t>(64, 0), &why).empty() && !why.empty(), "not an FSHA");
}

void layouts() {
    gr::Shape s;
    s.assign = kYarnAssign;
    for (const auto& a : kYarnAttrs) s.attribs.push_back({a.name, a.buffer, a.offset, a.format});
    auto locs = kLocs;
    const auto bound = gr::bind(s, locs);
    test::require(bound.size() == 5 && bound[0].location == 0 && bound[1].location == 1 && bound[2].location == 4 &&
                      bound[3].location == 15 && bound[4].location == 5,
                  "bound in FVTX order with shader locations");
    const auto d = gr::direct_layout(bound);
    test::require(d.size() == 5 && d[1].offset == 32 && d[1].format == 0x20B && d[1].mask == 0x00010203 &&
                      d[4].format == 0x004 && d[4].mask == 0x00010405 && d[0].mask == 0x00010205 && d[3].endian == 3,
                  "direct: the FVTX buffer / offset / format, default selection + endian");
    const auto c = gr::converted_layout(bound);
    const uint32_t offs[5] = {0, 16, 32, 48, 64};
    bool ok = c.size() == 5;
    for (size_t i = 0; ok && i < 5; ++i)
        ok = c[i].offset == offs[i] && c[i].buffer == 0 && c[i].location == bound[i].location &&
             c[i].format == (i == 4 ? 0x80Du : 0x813u) && c[i].mask == (i == 4 ? 0x00010405u : 0x00010203u);
    test::require(ok, "converted: float4 per attribute, float2 for 2 components, packed in FVTX order");
    // unassigned / unknown names skipped, one stream per location
    s.assign = {{"_p0", "_p0"}, {"_zz", "_n0"}, {"_c0", "_c0"}, {"_c1", "_c0"}};
    const auto b2 = gr::bind(s, locs);
    test::require(b2.size() == 2 && b2[0].location == 0 && b2[1].location == 4, "unknown + duplicate binds skipped");
    s.assign = {{"_p0", "_p0"}, {"_x", "_c0"}};
    locs["_x"] = 0;  // same location as _p0
    test::require(gr::bind(s, locs).size() == 1, "one stream per location");
}

void ring_vertices() {
    test::require(gr::gs_ring_vertices(gstest::gs_program()) == 3, "R0.x, R0.y, R0.w: triangles");
    // the fixture's three ring fetches sit at the program's VTX clause; rewrite their source lanes / GPRs
    const auto base = gstest::gs_program();
    size_t vtx = 0;
    for (size_t at = 0; at + 16 <= base.size(); at += 16)
        if ((base[at + 1] == 0x9F) && (base[at] & 0x1F) == 0) {
            vtx = at;
            break;
        }
    test::require(vtx != 0, "fixture: ring fetch found");
    auto lanes = [&](uint32_t c1, uint32_t c2, uint32_t gpr2 = 0) {
        auto p = base;
        gstest::put(p, vtx + 16, 0x9Fu << 8 | c1 << 24);
        gstest::put(p, vtx + 32, 0x9Fu << 8 | gpr2 << 16 | c2 << 24);
        return gr::gs_ring_vertices(p);
    };
    test::require(lanes(0, 0) == 1, "R0.x only: points");
    test::require(lanes(1, 0) == 2, "R0.x + R0.y: lines");
    test::require(lanes(0, 3) == 3, "R0.w: triangles");
    test::require(lanes(1, 0, 4) == 0, "a ring offset in another GPR: unknown");
    {  // no R0.x read at all (only y and w): unknown
        auto p = base;
        gstest::put(p, vtx, 0x9Fu << 8 | 1u << 24);
        gstest::put(p, vtx + 16, 0x9Fu << 8 | 1u << 24);
        gstest::put(p, vtx + 32, 0x9Fu << 8 | 3u << 24);
        test::require(gr::gs_ring_vertices(p) == 0, "no vertex-0 lane: unknown");
    }
    {  // a non-ring VFETCH (another resource) does not count
        auto p = base;
        gstest::put(p, vtx + 32, 0x80u << 8 | 3u << 24);
        test::require(gr::gs_ring_vertices(p) == 2, "only ring fetches count");
    }
    test::require(gr::gs_ring_vertices(std::vector<uint8_t>(base.begin(), base.begin() + 16)) == 0,
                  "truncated program: unknown");
    test::require(gr::gs_ring_vertices(std::vector<uint8_t>(16, 0xFF)) == 0, "garbage: unknown");
}

void derive_one() {
    const auto file = make_bfsha(0);
    const auto groups = gp::find_groups(file);
    test::require(groups.size() == 1, "fixture: one GS group");
    const auto& g = groups[0];
    test::require(gr::es_semantics(g) == std::vector<uint32_t>{0}, "ES semantics from the ES registers");
    const std::vector<gr::Stream> layout{{4, 0, 0, 0x813, 0x00010203, 3}, {0, 1, 16, 0x813, 0x00010203, 3}};
    const auto d = gr::derive(g, layout, 3);
    test::require(d.error.empty(), "derived");
    const auto regs = pm4::vs_regs(g.es);
    const auto inputs = latte_vertex_inputs(gr::fetch_program(layout), regs);
    test::require(inputs.size() == 1 && inputs[0].semantic == 0 && inputs[0].buffer == 1 && inputs[0].offset == 16,
                  "fixture: the ES semantic filter keeps semantic 0 only");
    test::require(d.row.es_inputs == inputs && d.row.prim_verts == 3 &&
                      d.row.id == gp::program_id(g.gs_program, g.copy_program, g.gs, g.es_program, regs, inputs, 3),
                  "row = the runtime's id for the fetch program GX2InitFetchShaderEx builds");
    test::require(!(gr::derive(g, layout, 1).row.id == d.row.id), "prim size in the id");
    test::require(gr::derive(g, std::vector<gr::Stream>{{4, 0, 0, 0x813, 0x00010203, 3}}, 3).error.rfind("no ES input", 0) == 0,
                  "a layout the ES takes nothing from: no row");
    test::require(!gr::derive(g, layout, 0).error.empty() && !gr::derive(g, layout, 4).error.empty(), "bad prim");
    test::require(!gr::derive(g, std::vector<gr::Stream>{{0, 0, 0, 0x14, 0, 3}}, 3).error.empty(), "bad format");
    // the derived row is one the start-card prepare matches
    gp::Input in;
    in.groups = groups;
    in.rows = {d.row};
    in.write_index = false;
    in.with_kernels = false;
    const auto rep = gp::prepare(in);
    test::require(rep.rows_matched == 1, "prepare matches the derived row");
    // a GS the kernel translator refuses: no row with the build check, a row without it
    auto bad = groups[0];
    bad.gs.regs[1] = 0;  // VGT_GS_OUT_PRIM_TYPE points: not emulated
    const auto refused = gr::derive(bad, layout, 3, true);
    const auto unchecked = gr::derive(bad, layout, 3, false);
    test::require(!refused.error.empty() && unchecked.error.empty(), "build check refuses what gs_draw refuses");
}

gr::Archive archive(const std::string& name, uint32_t sem, const std::vector<uint8_t>& gs = pad8(gstest::gs_program())) {
    gr::Archive a;
    a.name = name;
    a.groups = gp::find_groups(make_bfsha(sem, gs));
    gr::ShadingModel gsm;
    gsm.name = "GsModel";
    gsm.offset = 0x100;
    gsm.locations = kLocs;
    gr::ShadingModel plain;
    plain.name = "Plain";
    plain.offset = 0x10;  // data before the GS records: owns none
    plain.locations = kLocs;
    a.models = {plain, gsm};
    gr::assign_groups(a.models, a.groups);
    return a;
}

void derive_all() {
    const auto a = archive("Arch", 0);
    test::require(a.groups.size() == 1 && a.models[1].groups.size() == 1 && a.models[0].groups.empty(),
                  "fixture: the GS model owns the group");
    const auto other = archive("Other", 15);
    std::vector<gr::Shape> shapes;
    for (const auto& f : {make_fres("Arch", "GsModel", kYarnAssign, kYarnAttrs, 1),
                          make_fres("Arch", "GsModel", kYarnAssign, kYarnAttrs, 1),         // duplicate shape
                          make_fres("Arch", "Plain", kYarnAssign, kYarnAttrs, 4),           // model without GS
                          make_fres("Arch", "Missing", kYarnAssign, kYarnAttrs, 4),         // not in the archive
                          make_fres("Nope", "GsModel", kYarnAssign, kYarnAttrs, 4),         // unknown archive
                          make_fres("Other", "GsModel", {{"_p0", "_p0"}}, kYarnAttrs, 4)})  // ES takes 15 only
        for (auto& s : gr::fres_shapes(f)) shapes.push_back(std::move(s));
    gr::Report rep;
    std::vector<std::string> log;
    const auto rows = gr::derive_rows({a, other}, shapes, {}, rep, true, &log);
    test::require(log.size() == 4 && log[0].rfind("ROW ", 0) == 0 && log[1].rfind("ROW ", 0) == 0,
                  "log: one line per tried pair");
    test::require(log[1].find(" converted prim=3(gs) shape=M/shape0") != std::string::npos &&
                      log[0].find("Arch GsModel gs@118 direct") != std::string::npos &&
                      log[2].rfind("SKIP \"no ES input", 0) == 0,
                  "log fields");
    test::require(rep.shapes == 6 && rep.gs_shapes == 3 && rep.no_model == 1, "GS-model filter from the archive");
    test::require(rows.size() == 2 && rep.rows == 2, "direct + converted rows, duplicates folded");
    test::require(rep.empty == 2 && rep.refused == 0 && rep.prim_from_gs == 2 && rep.prim_from_model == 0 &&
                      rep.prim_from_mesh == 0,
                  "layouts the ES takes nothing from counted; prim from the GS program");
    for (const auto& r : rows) test::require(r.prim_verts == 3, "GS reads 3 ring vertices");
    bool conv = false, direct = false;
    for (const auto& r : rows) {
        conv = conv || (r.es_inputs.size() == 1 && r.es_inputs[0].data_format == 35 && r.es_inputs[0].offset == 0);
        direct = direct || (r.es_inputs.size() == 1 && r.es_inputs[0].data_format == 48);
    }
    test::require(conv && direct, "both layouts");
    gr::Report pre;
    test::require(gr::derive_rows({a, other}, shapes, {"Plain"}, pre).empty() && pre.gs_shapes == 0,
                  "a model prefix narrows");
    gr::Report pre2;
    test::require(gr::derive_rows({a, other}, shapes, {"Gs"}, pre2).size() == 2 && pre2.gs_shapes == 3,
                  "a matching prefix keeps the GS model");
    // the same archive name twice (base + update): both are derived
    auto a2 = archive("Arch", 0, pad8(gstest::gs_program(2)));
    gr::Report twice;
    test::require(gr::derive_rows({a, a2}, shapes, {}, twice).size() == 4 && twice.no_model == 1,
                  "every archive of the material's name");
    std::vector<gp::Row> back;
    test::require(gp::parse_rows(gp::serialize_rows(rows), back).empty() && back == rows, "nwgs text round trip");
    // ring lanes unknown: the model's other groups decide, else the mesh primitive
    auto gs = gstest::gs_program();
    for (size_t at = 0; at + 16 <= gs.size(); at += 16)
        if (gs[at + 1] == 0x9F && (gs[at] & 0x1F) == 0) gs[at + 2] = 4;  // ring offsets via R4
    auto p = archive("Arch", 0, pad8(gs));
    test::require(gr::gs_ring_vertices(p.groups.at(0).gs_program) == 0, "fixture: unknown ring lanes");
    gr::Report mesh;
    const auto mrows = gr::derive_rows({p}, shapes, {}, mesh, false);
    test::require(mesh.prim_from_mesh == 2 && !mrows.empty() && mrows[0].prim_verts == 1, "mesh points -> 1");
    // a second group of the same model with known lanes (3) decides for the unknown one
    auto q = p;
    const auto known = archive("Arch", 0);
    q.groups.push_back(known.groups.at(0));
    q.groups.back().record = 0x200;
    gr::assign_groups(q.models, q.groups);
    gr::Report vote;
    const auto vrows = gr::derive_rows({q}, shapes, {}, vote, false);
    test::require(vote.prim_from_model == 2 && vote.prim_from_gs == 2 && vote.prim_from_mesh == 0, "model vote");
    for (const auto& r : vrows) test::require(r.prim_verts == 3, "voted prim 3");
    // a 1-vs-1 tie between known lanes (3 and 1): the smaller wins
    auto t = q;
    auto pts = gstest::gs_program();
    size_t vtx = 0;
    for (size_t at = 0; at + 16 <= pts.size(); at += 16)
        if (pts[at + 1] == 0x9F && (pts[at] & 0x1F) == 0 && vtx == 0) vtx = at;
    gstest::put(pts, vtx + 16, 0x9Fu << 8);
    gstest::put(pts, vtx + 32, 0x9Fu << 8);  // all lanes x: points
    t.groups.push_back(gp::find_groups(make_bfsha(0, pad8(pts))).at(0));
    t.groups.back().record = 0x300;
    test::require(gr::gs_ring_vertices(t.groups.back().gs_program) == 1, "fixture: a points GS");
    gr::assign_groups(t.models, t.groups);
    gr::Report tie;
    std::vector<std::string> tlog;
    (void)gr::derive_rows({t}, shapes, {}, tie, false, &tlog);
    bool unknown_got_1 = false;
    for (const auto& l : tlog) unknown_got_1 = unknown_got_1 || l.find("gs@118 direct prim=1(model)") != std::string::npos;
    test::require(tie.prim_from_model == 2 && unknown_got_1, "tie: the smaller input primitive");
}

}  // namespace

int main() {
    formats();
    fetch_round_trip();
    models();
    models_and_groups();
    layouts();
    ring_vertices();
    derive_one();
    derive_all();
    std::puts("gs_rows_test passed");
    return 0;
}
