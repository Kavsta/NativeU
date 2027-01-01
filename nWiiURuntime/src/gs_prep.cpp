// SPDX-License-Identifier: MPL-2.0
// macyoshi-gs2: GS emulation shaders prepared behind the start card (gs_prep.h).
#include "runtime/gs_prep.h"

#include "runtime/shader_scan.h"
#include "runtime/wua_vfs.h"
#include "runtime/zcache.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>

namespace nwii::runtime::gsprep {
namespace {

uint32_t be32(std::span<const uint8_t> b, size_t at) {
    return static_cast<uint32_t>(b[at]) << 24 | static_cast<uint32_t>(b[at + 1]) << 16 |
           static_cast<uint32_t>(b[at + 2]) << 8 | b[at + 3];
}

// Two FNV-1a lanes with different seeds and a length prefix per field (as the shader cache's key hasher).
struct Hasher {
    uint64_t a = 14695981039346656037ull;
    uint64_t b = 0x84222325CBF29CE4ull;
    void raw(const void* data, size_t n) {
        const auto* p = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < n; ++i) {
            a = (a ^ p[i]) * 1099511628211ull;
            b = (b ^ p[i]) * 0x100000001B3ull;
            b ^= b >> 29;
        }
    }
    void u32(uint32_t v) { raw(&v, 4); }
    void field(const void* data, size_t n) {
        u32(static_cast<uint32_t>(n));
        raw(data, n);
    }
    shcache::ShaderKey key() const { return shcache::ShaderKey{a, b}; }
};

bool parse_key(std::string_view s, shcache::ShaderKey& k) {
    if (s.size() != 32) return false;
    for (const char ch : s)
        if (!std::isxdigit(static_cast<unsigned char>(ch))) return false;
    const std::string t(s);
    k.hi = std::strtoull(t.substr(0, 16).c_str(), nullptr, 16);
    k.lo = std::strtoull(t.substr(16).c_str(), nullptr, 16);
    return true;
}

bool parse_u32(std::string_view s, uint32_t& v) {
    if (s.empty() || s.size() > 10) return false;
    uint64_t x = 0;
    for (const char ch : s) {
        if (ch < '0' || ch > '9') return false;
        x = x * 10 + static_cast<uint64_t>(ch - '0');
    }
    if (x > 0xFFFFFFFFull) return false;
    v = static_cast<uint32_t>(x);
    return true;
}

std::vector<std::string_view> split(std::string_view s, char sep) {
    std::vector<std::string_view> out;
    size_t at = 0;
    for (;;) {
        const size_t n = s.find(sep, at);
        out.push_back(s.substr(at, n == std::string_view::npos ? std::string_view::npos : n - at));
        if (n == std::string_view::npos) break;
        at = n + 1;
    }
    return out;
}

bool read_file(const std::filesystem::path& p, std::vector<uint8_t>& out) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto size = in.tellg();
    if (size < 0) return false;
    out.resize(static_cast<size_t>(size));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(out.data()), size);
    return static_cast<bool>(in);
}

constexpr uint32_t kKernelMagic = 0x4B47574Eu;  // "NWGK"
constexpr uint32_t kKernelVersion = 1;
constexpr size_t kProgramTail = 0x2000;  // as nw4f::kProgramTail
constexpr size_t kMaxErrors = 8;

}  // namespace

// ------------------------------------------------------------------ build

std::optional<gsemu::Passthrough> passthrough(const gsemu::Object& obj, std::span<const uint8_t> copy_bytes,
                                              std::string* why) {
    auto params = gsemu::parse_copy(copy_bytes, why);
    if (!params) return std::nullopt;
    return gsemu::make_passthrough(*params, obj, why);
}

Built build(const gsemu::Object& obj, std::span<const uint8_t> gs_bytes, std::span<const uint8_t> copy_bytes,
            std::span<const uint8_t> es_vs, std::span<const uint32_t> es_regs,
            std::span<const LatteVertexInput> es_inputs, uint32_t prim_verts, bool with_spirv) {
    Built b;
    std::string why;
    try {
        const auto info = gsemu::info_of(obj, &why);
        if (!info) throw std::runtime_error(why);
        b.info = *info;
        if (gsemu::index_slots(info->out_prim, info->max_verts) == 0)
            throw std::runtime_error("GS output primitive " + std::to_string(info->out_prim));
        auto params = gsemu::parse_copy(copy_bytes, &why);
        if (!params) throw std::runtime_error(why);
        b.params = std::move(*params);
        const auto pos = gsemu::position_offset(b.params);
        if (!pos || (*pos & 3u) != 0) throw std::runtime_error("copy shader without a position");
        for (const auto& p : b.params)
            if ((p.offset & 3u) != 0 || p.offset / 4u + 4u > info->vert_dwords)
                throw std::runtime_error("copy shader reads past the GS vertex");
        const LatteGsShape shape{prim_verts, info->out_prim, info->vert_dwords, info->max_verts, *pos / 4u};
        b.kernel = translate_gs_expand(es_vs, es_regs, es_inputs, gs_bytes, shape, with_spirv);
        auto pass = gsemu::make_passthrough(b.params, obj, &why);
        if (!pass) throw std::runtime_error(why);
        b.pass = std::move(*pass);
    } catch (const std::exception& e) {
        b.error = e.what();
        if (b.error.empty()) b.error = "GS program refused";
    }
    return b;
}

// ------------------------------------------------------------------ keys

shcache::ShaderKey program_id(std::span<const uint8_t> gs_bytes, std::span<const uint8_t> copy_bytes,
                              const gsemu::Object& obj, std::span<const uint8_t> es_vs,
                              std::span<const uint32_t> es_regs, std::span<const LatteVertexInput> es_inputs,
                              uint32_t prim_verts) {
    Hasher h;
    h.field("GSID1", 5);
    h.field(gs_bytes.data(), gs_bytes.size());
    h.field(copy_bytes.data(), copy_bytes.size());
    h.field(obj.regs.data(), obj.regs.size() * 4);
    h.u32(obj.ring_itemsize);
    h.field(es_vs.data(), es_vs.size());
    h.field(es_regs.data(), es_regs.size() * 4);
    h.u32(static_cast<uint32_t>(es_inputs.size()));
    for (const auto& in : es_inputs) {
        const uint32_t w[11] = {in.semantic, in.buffer, in.offset, in.data_format, in.num_format,
                                in.is_signed ? 1u : 0u, in.dst_sel[0], in.dst_sel[1], in.dst_sel[2], in.dst_sel[3],
                                in.endian};
        h.raw(w, sizeof w);
    }
    h.u32(prim_verts);
    return h.key();
}

shcache::ShaderKey kernel_key(const shcache::ShaderKey& id, std::string_view stamp) {
    // Gate salt: the VS stage key of a fixed dummy program carries every output-changing
    // translator gate (NWIIU_MUL_NONIEEE, fetch4, trig turns, ...) and the stamp, as the
    // scan marker does; the stamp alone has no gates, so a toggle would reuse stale SPIR-V.
    static const std::vector<uint8_t> dummy{0x4E, 0x57, 0x47, 0x53};
    const auto salt = shcache::vs_stage_key(dummy, {}, {}, stamp);
    Hasher h;
    h.field("GSK2", 4);
    h.raw(&id.lo, 8);
    h.raw(&id.hi, 8);
    h.field(stamp.data(), stamp.size());
    h.raw(&salt.lo, 8);
    h.raw(&salt.hi, 8);
    return h.key();
}

uint64_t pipeline_key(const shcache::ShaderKey& id) { return (id.lo ^ (id.hi * 0x9E3779B97F4A7C15ull)) ^ 0x6753454D55000000ull; }

// ------------------------------------------------------------------ rows

std::string serialize_rows(std::vector<Row> rows) {
    const auto tie = [](const Row& r) {
        std::vector<uint32_t> v{r.prim_verts, static_cast<uint32_t>(r.es_inputs.size())};
        for (const auto& i : r.es_inputs) {
            for (const uint32_t w : {i.semantic, i.buffer, i.offset, i.data_format, i.num_format,
                                     i.is_signed ? 1u : 0u, i.dst_sel[0], i.dst_sel[1], i.dst_sel[2], i.dst_sel[3],
                                     i.endian})
                v.push_back(w);
        }
        return std::make_tuple(r.id.hi, r.id.lo, v);
    };
    std::sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) { return tie(a) < tie(b); });
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    std::string out = "# nwgs 1 (macyoshi-gs2 GS rows: program id, input primitive size, ES input layout; numbers only)\n";
    for (const auto& r : rows) {
        out += "G " + r.id.hex() + " " + std::to_string(r.prim_verts) + " " + std::to_string(r.es_inputs.size());
        for (const auto& i : r.es_inputs) {
            char buf[160];
            std::snprintf(buf, sizeof buf, " %u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u", i.semantic, i.buffer, i.offset,
                          i.data_format, i.num_format, i.is_signed ? 1u : 0u, i.dst_sel[0], i.dst_sel[1],
                          i.dst_sel[2], i.dst_sel[3], i.endian);
            out += buf;
        }
        out += "\n";
    }
    return out;
}

std::string parse_rows(std::string_view text, std::vector<Row>& out) {
    // A bad line is skipped (the good rows are kept); the first problem is returned.
    std::vector<Row> got;
    std::string first_bad;
    size_t line_no = 0;
    for (const auto line_raw : split(text, '\n')) {
        ++line_no;
        std::string_view line = line_raw;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty() || line.front() == '#') continue;
        const auto bad = [&](const char* why) {
            if (first_bad.empty()) first_bad = "line " + std::to_string(line_no) + ": " + why;
            return false;
        };
        const auto row = [&]() -> bool {
            const auto f = split(line, ' ');
            if (f.size() < 4 || f[0] != "G") return bad("not a G row");
            Row r;
            uint32_t n = 0;
            if (!parse_key(f[1], r.id)) return bad("bad id");
            if (!parse_u32(f[2], r.prim_verts) || r.prim_verts == 0 || r.prim_verts > 3) return bad("bad prim_verts");
            if (!parse_u32(f[3], n) || n > 32) return bad("bad input count");
            if (f.size() != 4 + size_t{n}) return bad("input count does not match");
            for (uint32_t k = 0; k < n; ++k) {
                const auto v = split(f[4 + k], ',');
                if (v.size() != 11) return bad("an input needs 11 numbers");
                uint32_t w[11];
                for (size_t j = 0; j < 11; ++j)
                    if (!parse_u32(v[j], w[j])) return bad("bad input number");
                if (w[5] > 1) return bad("bad signed flag");
                LatteVertexInput in{};
                in.semantic = w[0];
                in.buffer = w[1];
                in.offset = w[2];
                in.data_format = w[3];
                in.num_format = w[4];
                in.is_signed = w[5] != 0;
                in.dst_sel = {w[6], w[7], w[8], w[9]};
                in.endian = w[10];
                r.es_inputs.push_back(in);
            }
            got.push_back(std::move(r));
            return true;
        };
        (void)row();
    }
    out.insert(out.end(), got.begin(), got.end());
    return first_bad;
}

std::string read_rows(const std::filesystem::path& file, std::vector<Row>& out) {
    std::error_code ec;
    if (file.empty() || !std::filesystem::exists(file, ec)) return {};
    std::vector<uint8_t> bytes;
    if (!read_file(file, bytes)) return "cannot read " + file.string();
    const auto why = parse_rows(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), out);
    return why.empty() ? why : file.filename().string() + " " + why;
}

bool write_rows(const std::filesystem::path& file, const std::vector<Row>& rows) {
    const std::string text = serialize_rows(rows);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    return zcache::write_atomic(file, std::vector<uint8_t>(text.begin(), text.end()));
}

std::filesystem::path rows_path(const std::filesystem::path& list) {
    if (list.empty() || list == "0") return {};
    auto p = list;
    p.replace_extension(".nwgs");
    return p;
}

std::filesystem::path journal_path(const std::filesystem::path& cache_dir) { return cache_dir / "gs" / "rows.nwgs"; }

bool journal_row(const std::filesystem::path& cache_dir, const Row& row) {
    static std::mutex m;
    std::lock_guard lock(m);
    std::vector<Row> rows;
    const auto file = journal_path(cache_dir);
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
        std::vector<uint8_t> probe;
        if (!read_file(file, probe)) return false;  // unreadable now: never overwrite the other rows
    }
    (void)read_rows(file, rows);  // damaged lines are dropped, good rows kept
    if (std::find(rows.begin(), rows.end(), row) != rows.end()) return true;
    rows.push_back(row);
    return write_rows(file, rows);
}

std::vector<Row> launch_rows(const std::filesystem::path& list, const std::filesystem::path& cache_dir) {
    std::vector<Row> rows;
    if (const auto why = read_rows(rows_path(list), rows); !why.empty())
        std::fprintf(stderr, "GS-PREP rows: %s\n", why.c_str());
    std::vector<Row> journal;
    if (!cache_dir.empty()) {
        if (const auto why = read_rows(journal_path(cache_dir), journal); !why.empty())
            std::fprintf(stderr, "GS-PREP journal: %s\n", why.c_str());
    }
    for (auto& r : journal)
        if (std::find(rows.begin(), rows.end(), r) == rows.end()) rows.push_back(std::move(r));
    return rows;
}

// ------------------------------------------------------------------ kernel files

std::filesystem::path kernel_path(const std::filesystem::path& cache_dir, const shcache::ShaderKey& key) {
    return cache_dir / "gs" / (key.hex() + ".nwgk");
}

bool store_kernel(const std::filesystem::path& cache_dir, const shcache::ShaderKey& key,
                  std::span<const uint32_t> spirv) {
    if (spirv.empty()) return false;
    std::vector<uint8_t> out(20 + spirv.size() * 4);
    const uint32_t n = static_cast<uint32_t>(spirv.size());
    const uint64_t sum = shcache::fnv64(spirv.data(), spirv.size() * 4);
    std::memcpy(out.data(), &kKernelMagic, 4);
    std::memcpy(out.data() + 4, &kKernelVersion, 4);
    std::memcpy(out.data() + 8, &n, 4);
    std::memcpy(out.data() + 12, &sum, 8);
    std::memcpy(out.data() + 20, spirv.data(), spirv.size() * 4);
    const auto file = kernel_path(cache_dir, key);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    return zcache::write_atomic(file, out);
}

std::optional<std::vector<uint32_t>> load_kernel(const std::filesystem::path& cache_dir,
                                                 const shcache::ShaderKey& key) {
    std::vector<uint8_t> bytes;
    if (!read_file(kernel_path(cache_dir, key), bytes) || bytes.size() < 20) return std::nullopt;
    uint32_t magic = 0, version = 0, n = 0;
    uint64_t sum = 0;
    std::memcpy(&magic, bytes.data(), 4);
    std::memcpy(&version, bytes.data() + 4, 4);
    std::memcpy(&n, bytes.data() + 8, 4);
    std::memcpy(&sum, bytes.data() + 12, 8);
    if (magic != kKernelMagic || version != kKernelVersion || n == 0 || bytes.size() != 20 + size_t{n} * 4)
        return std::nullopt;
    std::vector<uint32_t> words(n);
    std::memcpy(words.data(), bytes.data() + 20, size_t{n} * 4);
    if (shcache::fnv64(words.data(), words.size() * 4) != sum || words.front() != 0x07230203u) return std::nullopt;
    return words;
}

// ------------------------------------------------------------------ NW4F GS groups

std::vector<uint8_t> program_bytes(std::span<const uint8_t> record_and_tail, uint32_t reg_size, bool extend) {
    const size_t size = std::min<size_t>(reg_size, pm4::kMaxProgramBytes);
    if (size == 0 || size > record_and_tail.size()) return {};
    std::vector<uint8_t> code(record_and_tail.begin(), record_and_tail.begin() + static_cast<std::ptrdiff_t>(size));
    if (extend) {
        const size_t extent = std::min<size_t>(latte_program_extent(code), pm4::kMaxProgramBytes);
        if (extent > size && extent <= record_and_tail.size())
            code.assign(record_and_tail.begin(), record_and_tail.begin() + static_cast<std::ptrdiff_t>(extent));
    }
    return code;
}

// how far back find_groups looks for a GS variant's shared ES (Yoshi: up to ~0x2E0 bytes over 3 variants)
constexpr size_t kEsWalk = 0x1000;

std::vector<Group> find_groups(std::span<const uint8_t> file, size_t* skipped) {
    std::vector<Group> out;
    size_t skip = 0;
    const size_t n = file.size();
    struct Rec {
        uint8_t tag{}, flag{};
        uint32_t word1{}, size{};
        size_t program{}, dl{};
    };
    const auto s32 = [&](size_t at) { return static_cast<int32_t>(be32(file, at)); };
    const auto record_at = [&](size_t p) -> std::optional<Rec> {
        if (p + 0x18 > n) return std::nullopt;
        Rec r;
        r.tag = file[p];
        r.flag = file[p + 1];
        if (r.tag == 0 || r.tag > 15 || r.flag > 2 || file[p + 2] != 0 || file[p + 3] != 0) return std::nullopt;
        r.word1 = be32(file, p + 4);
        r.size = be32(file, p + 8);
        if (r.size == 0 || r.size % 8 != 0 || r.size > pm4::kMaxProgramBytes) return std::nullopt;
        const int64_t prog = static_cast<int64_t>(p) + 0x10 + s32(p + 0x10);
        const int64_t dl = static_cast<int64_t>(p) + 0x14 + s32(p + 0x14);
        if (prog < 0 || dl < 0 || static_cast<uint64_t>(prog) + r.size > n || static_cast<uint64_t>(dl) + 4 > n)
            return std::nullopt;
        if ((file[static_cast<size_t>(dl)] >> 6) != 3) return std::nullopt;
        r.program = static_cast<size_t>(prog);
        r.dl = static_cast<size_t>(dl);
        return r;
    };
    if (n < 0x40) return out;
    std::set<size_t> dl_starts;
    for (size_t p = 0x10; p + 0x18 <= n; p += 4)
        if (const auto r = record_at(p)) dl_starts.insert(r->dl);
    const auto dl_words = [&](size_t dl) {
        const auto next = dl_starts.upper_bound(dl);
        const size_t limit = next == dl_starts.end() ? n : *next;
        size_t q = dl;
        while (q + 4 <= n && q < limit && (file[q] >> 6) == 3) {
            const size_t packet = 4 + (static_cast<size_t>((be32(file, q) >> 16) & 0x3FFF) + 1) * 4;
            if (q + packet > n) break;
            q += packet;
        }
        return pm4::words_from_be_bytes(file.subspan(dl, q - dl));
    };
    const auto with_tail = [&](const Rec& r) {
        return file.subspan(r.program, std::min(size_t{r.size} + kProgramTail, n - r.program));
    };
    for (size_t p = 0x28; p + 0x30 <= n; p += 4) {
        const auto gs = record_at(p);
        if (!gs || gs->tag != 4 || gs->flag != 2 || gs->word1 != 0) continue;
        const auto copy = record_at(p + 0x18);
        // The ES: the nearest flag-2 ES record before the GS. A shader with several GS variants keeps one ES and
        // then (GS, copy, PS, attribute table) per variant, so the walk crosses the earlier variants' records.
        std::optional<Rec> es;
        for (size_t q = p - 0x18, steps = 0; q >= 0x10 && steps < kEsWalk / 4; q -= 4, ++steps) {
            const auto r = record_at(q);
            if (!r) continue;
            if (r->flag != 2) break;      // left the GS shader's records
            if (r->tag == 2) {
                es = r;
                break;
            }
        }
        if (!copy || copy->tag != 3 || copy->flag != 2 || copy->dl != gs->dl || !es) {
            ++skip;
            continue;
        }
        Group g;
        g.record = static_cast<uint32_t>(p);
        const auto gs_list = pm4::decode_list(dl_words(gs->dl));
        const auto gs_obj = pm4::synth_geometry(gs_list);
        const auto es_obj = pm4::synth_es(pm4::decode_list(dl_words(es->dl)));
        if (!gs_obj || !es_obj) {
            ++skip;
            continue;
        }
        const auto& w = gs_obj->words;
        for (uint32_t i = 0; i < gsemu::kGsRegCount; ++i) g.gs.regs[i] = w[i];
        g.gs.program_size = w[gsemu::kGsShaderSize / 4];
        g.gs.copy_size = w[gsemu::kGsCopySize / 4];
        g.gs.ring_itemsize = w[gsemu::kGsRingItemsize / 4] & 0x7FFFu;
        g.gs.streamout = w[gsemu::kGsUseStreamout / 4] != 0;
        g.gs_program = program_bytes(with_tail(*gs), g.gs.program_size, true);
        g.copy_program = program_bytes(with_tail(*copy), g.gs.copy_size, false);
        g.es = *es_obj;
        g.es_program = program_bytes(with_tail(*es), es_obj->program_size(), true);
        if (g.gs_program.empty() || g.copy_program.empty() || g.es_program.empty()) {
            ++skip;
            continue;
        }
        g.gs.program_size = static_cast<uint32_t>(g.gs_program.size());
        g.es.words[g.es.size_word] = static_cast<uint32_t>(g.es_program.size());
        if (const auto ps = record_at(p + 0x30); ps && ps->tag == 5 && ps->flag == 2) {
            if (auto obj = pm4::synth_pixel(pm4::decode_list(dl_words(ps->dl)))) {
                g.ps_program = program_bytes(with_tail(*ps), obj->program_size(), true);
                if (!g.ps_program.empty()) {
                    obj->words[obj->size_word] = static_cast<uint32_t>(g.ps_program.size());
                    g.ps = std::move(*obj);
                }
            }
        }
        out.push_back(std::move(g));
    }
    if (skipped != nullptr) *skipped += skip;
    return out;
}

// ------------------------------------------------------------------ prepare

std::string Report::line() const {
    std::ostringstream s;
    s << "GS-PREP files=" << files << " groups=" << groups << " groups_skipped=" << groups_skipped
      << " pass_stages=" << pass_stages << " pass_cached=" << pass_cached << " pass_failed=" << pass_failed
      << " index=" << index_entries << " ps_added=" << ps_added << " rows=" << rows
      << " rows_matched=" << rows_matched << " kernels_built=" << kernels_built
      << " kernels_cached=" << kernels_cached << " kernels_failed=" << kernels_failed;
    if (!errors.empty()) s << " first_error=\"" << errors.front() << "\"";
    return s.str();
}

Report prepare(const Input& in) {
    Report rep;
    rep.groups = in.groups.size();
    rep.rows = in.rows.size();
    const auto note = [&](std::string e) {
        if (rep.errors.size() < kMaxErrors) rep.errors.push_back(std::move(e));
    };
    char where[48];
    // 1. pass-through VS stages (+ index V lines) and the groups' PS programs
    std::map<shcache::ShaderKey, shcache::ShaderKey> index_add;  // vs_id -> stage key
    std::set<shcache::ShaderKey> done_stages;
    for (const auto& g : in.groups) {
        std::snprintf(where, sizeof where, "gs@%x", g.record);
        std::string why;
        const auto pass = passthrough(g.gs, g.copy_program, &why);
        if (!pass) {
            ++rep.pass_failed;
            note(std::string(where) + ": " + why);
        } else {
            try {
                const auto inputs = in.stages.inputs(pass->fs, pass->vs_regs);
                const auto sig = shcache::vertex_signature(inputs);
                const auto key = shcache::vs_stage_key(pass->vs, pass->vs_regs, sig, in.stamp);
                if (done_stages.insert(key).second) {
                    LatteStage st;
                    if (in.disk != nullptr && in.disk->load_stage(key, st) == shcache::ShaderDiskCache::Load::hit) {
                        ++rep.pass_cached;
                    } else {
                        st = in.stages.vertex(pass->vs, pass->vs_regs, inputs);
                        if (in.disk != nullptr) in.disk->store_stage(key, st);
                        ++rep.pass_stages;
                    }
                }
                index_add[shcache::vs_stage_id(pass->vs, pass->vs_regs, sig)] = key;
            } catch (const std::exception& e) {
                ++rep.pass_failed;
                note(std::string(where) + ": pass-through " + e.what());
            }
        }
        if (in.catalog != nullptr && g.ps) {
            const auto regs = pm4::ps_regs(*g.ps);
            plist::PsVariant v{g.ps_program, std::vector<uint32_t>(regs.begin(), regs.end())};
            auto& vec = in.catalog->by_id[shcache::ps_stage_id(g.ps_program)];
            bool dup = false;
            for (const auto& have : vec) dup = dup || (have.program == v.program && have.regs == v.regs);
            if (!dup) {
                vec.push_back(std::move(v));
                ++rep.ps_added;
            }
        }
    }
    if (in.write_index && in.disk != nullptr && !index_add.empty()) {
        plist::StageIndex idx;
        const auto path = plist::StageIndex::path(in.disk->dir());
        idx.load(path, in.stamp);  // keep the scan's entries
        for (const auto& [id, key] : index_add) idx.set_vs(id, key);
        idx.save(path, in.stamp);
    }
    rep.index_entries = index_add.size();
    // 2. the kernels the rows name
    for (const auto& row : in.rows) {
        const Group* hit = nullptr;
        for (const auto& g : in.groups) {
            const auto regs = pm4::vs_regs(g.es);
            if (program_id(g.gs_program, g.copy_program, g.gs, g.es_program, regs, row.es_inputs, row.prim_verts) ==
                row.id) {
                hit = &g;
                break;
            }
        }
        if (hit == nullptr) continue;
        ++rep.rows_matched;
        const auto kk = kernel_key(row.id, in.stamp);
        if (in.disk != nullptr && load_kernel(in.disk->dir(), kk)) {
            ++rep.kernels_cached;
            continue;
        }
        if (!in.with_kernels) continue;
        const auto b = build(hit->gs, hit->gs_program, hit->copy_program, hit->es_program, pm4::vs_regs(hit->es),
                             row.es_inputs, row.prim_verts, true);
        if (!b.error.empty() || b.kernel.spirv.empty()) {
            ++rep.kernels_failed;
            note("row " + row.id.hex() + ": " + (b.error.empty() ? "no SPIR-V" : b.error));
            continue;
        }
        if (in.disk != nullptr && !store_kernel(in.disk->dir(), kk, b.kernel.spirv)) {
            ++rep.kernels_failed;
            note("row " + row.id.hex() + ": kernel write failed");
            continue;
        }
        ++rep.kernels_built;
    }
    return rep;
}

std::vector<Group> collect_groups(const scan::Options& opt, Report& rep) {
    std::vector<std::filesystem::path> files;
    const auto want = [](const std::filesystem::path& p) { return p.filename().string().ends_with(".bfsha"); };
    for (const auto& root : opt.profile.roots) {
        if (opt.archive) {
            std::vector<std::filesystem::path> todo{root}, found;
            while (!todo.empty()) {
                const auto dir = todo.back();
                todo.pop_back();
                const auto entries = opt.archive->list(dir.generic_string());
                if (!entries) continue;
                for (const auto& e : *entries) {
                    const auto rel = dir.empty() ? std::filesystem::path(e.name) : dir / e.name;
                    if (e.is_dir) todo.push_back(rel);
                    else if (want(rel)) files.push_back(rel);
                }
            }
            continue;
        }
        std::error_code ec;
        const auto dir = opt.title_root / root;
        if (!std::filesystem::is_directory(dir, ec)) continue;
        for (std::filesystem::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_regular_file(ec) && want(it->path())) files.push_back(it->path());
        }
    }
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    std::vector<Group> groups;
    for (const auto& f : files) {
        std::vector<uint8_t> bytes;
        if (opt.archive) {
            auto b = opt.archive->read_all(f.generic_string());
            if (!b) continue;
            bytes = std::move(*b);
        } else if (!read_file(f, bytes)) {
            continue;
        }
        ++rep.files;
        auto g = find_groups(bytes, &rep.groups_skipped);
        for (auto& x : g) groups.push_back(std::move(x));
    }
    rep.groups = groups.size();
    return groups;
}

}  // namespace nwii::runtime::gsprep
