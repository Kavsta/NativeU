#include "runtime/unity_assets.h"

#include <algorithm>
#include <cstring>

namespace nwii::runtime::unity {

namespace {

constexpr size_t kHeader = 20;
constexpr uint32_t kMaxTypeNodes = 1u << 20;
constexpr int kMaxTypeDepth = 64;

uint32_t be32(std::span<const uint8_t> b, size_t at) {
    return (uint32_t{b[at]} << 24) | (uint32_t{b[at + 1]} << 16) | (uint32_t{b[at + 2]} << 8) | uint32_t{b[at + 3]};
}

// Bounds-checked reader over one buffer in the file's endianness.
struct Cursor {
    std::span<const uint8_t> b;
    size_t p = 0;
    bool big = true;
    bool ok = true;

    bool need(size_t n) {
        if (!ok || n > b.size() - p) ok = false;
        return ok;
    }
    uint32_t u32() {
        if (!need(4)) return 0;
        const uint32_t v = big ? be32(b, p)
                               : (uint32_t{b[p]} | (uint32_t{b[p + 1]} << 8) | (uint32_t{b[p + 2]} << 16) |
                                  (uint32_t{b[p + 3]} << 24));
        p += 4;
        return v;
    }
    uint16_t u16() {
        if (!need(2)) return 0;
        const uint16_t v = big ? static_cast<uint16_t>((b[p] << 8) | b[p + 1])
                               : static_cast<uint16_t>(b[p] | (b[p + 1] << 8));
        p += 2;
        return v;
    }
    void skip(size_t n) {
        if (need(n)) p += n;
    }
    std::string cstr(size_t max) {
        if (!ok) return {};
        const size_t lim = std::min(max, b.size() - p);
        const auto* z = static_cast<const uint8_t*>(std::memchr(b.data() + p, 0, lim));
        if (z == nullptr) {
            ok = false;
            return {};
        }
        std::string s(reinterpret_cast<const char*>(b.data() + p), static_cast<size_t>(z - (b.data() + p)));
        p += s.size() + 1;
        return s;
    }
    // u32 length + bytes, padded to 4 (relative to the buffer start)
    std::string_view aligned_string() {
        const uint32_t n = u32();
        if (!need(n)) return {};
        std::string_view s(reinterpret_cast<const char*>(b.data() + p), n);
        p += n;
        const size_t pad = (4 - (p & 3)) & 3;
        p = std::min(b.size(), p + pad);
        return s;
    }
};

// Format-9 type tree node: type, name (NUL strings), byte size, index, is-array, version, meta flags,
// child count, then the children.
bool skip_type_node(Cursor& c, int depth, uint32_t& budget) {
    if (depth > kMaxTypeDepth || budget == 0) return false;
    --budget;
    c.cstr(256);
    c.cstr(256);
    c.skip(5 * 4);
    const uint32_t children = c.u32();
    if (!c.ok || children > budget) return false;
    for (uint32_t i = 0; i < children; ++i) {
        if (!skip_type_node(c, depth + 1, budget)) return false;
    }
    return c.ok;
}

// "4.3.7f1" -> 4; 0 when the text does not start with a number.
int unity_major(const std::string& v) {
    int major = 0;
    size_t i = 0;
    for (; i < v.size() && i < 3 && v[i] >= '0' && v[i] <= '9'; ++i) major = major * 10 + (v[i] - '0');
    return i == 0 || i >= v.size() || v[i] != '.' ? 0 : major;
}

bool read_at(const Source& s, uint64_t offset, uint64_t size, std::vector<uint8_t>& out) {
    if (!s.read || offset > s.size || size > s.size - offset) return false;
    out.resize(static_cast<size_t>(size));
    return size == 0 || s.read(offset, out);
}

}  // namespace

std::optional<Header> sniff(std::span<const uint8_t> b, uint64_t file_size) {
    if (b.size() < kHeader || file_size < kHeader || file_size > UINT32_MAX) return std::nullopt;
    Header h;
    h.metadata_size = be32(b, 0);
    h.file_size = be32(b, 4);
    h.format = be32(b, 8);
    h.data_offset = be32(b, 12);
    if (b[16] > 1 || b[17] != 0 || b[18] != 0 || b[19] != 0) return std::nullopt;
    h.big_endian = b[16] == 1;
    if (h.format < 5 || h.format > 21 || h.file_size != file_size) return std::nullopt;
    if (h.metadata_size == 0 || h.metadata_size > file_size - kHeader) return std::nullopt;
    if (h.data_offset > file_size) return std::nullopt;
    return h;
}

std::optional<std::vector<uint8_t>> decode_nibbles(std::string_view text) {
    std::vector<uint8_t> out;
    out.reserve(text.size() / 2);
    int hi = -1;
    for (const char ch : text) {
        if (ch == '\n' || ch == '\r') continue;
        if (ch < 'a' || ch > 'p') return std::nullopt;
        const int v = ch - 'a';
        if (hi < 0) {
            hi = v;
        } else {
            out.push_back(static_cast<uint8_t>((hi << 4) | v));
            hi = -1;
        }
    }
    if (hi >= 0) return std::nullopt;
    return out;
}

bool parse_blob(std::span<const uint8_t> b, std::vector<gfd::Shader>& out) {
    if (b.size() < 12 || be32(b, 0) != kBlobMagic) return false;
    const uint64_t vlen = be32(b, 4), plen = be32(b, 8);
    if (vlen < (gfd::kVsPtrWord + 1) * 4 || plen < (gfd::kPsPtrWord + 1) * 4) return false;
    if (vlen + plen > b.size() - 12) return false;
    const size_t vs_at = 12, ps_at = 12 + static_cast<size_t>(vlen);
    const uint32_t vsize = be32(b, vs_at + gfd::kVsSizeWord * 4);
    const uint32_t psize = be32(b, ps_at + gfd::kPsSizeWord * 4);
    for (const uint32_t s : {vsize, psize}) {
        if (s == 0 || s > kMaxProgram || (s & 7) != 0) return false;
    }
    if (12 + vlen + plen + vsize + psize != b.size()) return false;
    // register counts the runtime indexes by: num_spi_vs_out_id <= 10, num_sq_vtx_semantic <= 32,
    // num_spi_ps_input_cntl <= 32
    if (be32(b, vs_at + 3 * 4) > 10 || be32(b, vs_at + 16 * 4) > 32 || be32(b, ps_at + 4 * 4) > 32) return false;
    const size_t vprog = ps_at + static_cast<size_t>(plen), pprog = vprog + vsize;
    for (const bool pixel : {false, true}) {
        gfd::Shader s;
        s.pixel = pixel;
        s.size_word = pixel ? gfd::kPsSizeWord : gfd::kVsSizeWord;
        s.ptr_word = pixel ? gfd::kPsPtrWord : gfd::kVsPtrWord;
        const size_t at = pixel ? ps_at : vs_at;
        s.words.resize(s.ptr_word + 1);
        for (uint32_t w = 0; w < s.words.size(); ++w) s.words[w] = be32(b, at + w * 4);
        s.words[s.ptr_word] = 0;
        const size_t p = pixel ? pprog : vprog;
        s.program.assign(b.begin() + static_cast<std::ptrdiff_t>(p),
                         b.begin() + static_cast<std::ptrdiff_t>(p + (pixel ? psize : vsize)));
        out.push_back(std::move(s));
    }
    return true;
}

void scan_script(std::string_view script, std::vector<gfd::Shader>& out, Stats& stats) {
    static constexpr std::string_view kTag = "\"!!CAFE";
    size_t at = 0;
    while ((at = script.find(kTag, at)) != std::string_view::npos) {
        at += kTag.size();
        ++stats.programs;
        const size_t end = script.find('"', at);
        if (end == std::string_view::npos) {
            ++stats.bad_programs;
            return;
        }
        const auto body = script.substr(at, end - at);
        at = end + 1;
        const auto bytes = decode_nibbles(body);
        if (!bytes) {
            ++stats.bad_programs;
            continue;
        }
        if (bytes->empty()) {
            ++stats.empty_programs;
            continue;
        }
        const size_t before = out.size();
        if (!parse_blob(*bytes, out)) {
            ++stats.bad_programs;
            continue;
        }
        // stage index = pipeline number within this file
        for (size_t i = before; i < out.size(); ++i) out[i].index = static_cast<uint32_t>(stats.blobs);
        ++stats.blobs;
    }
}

ScanResult scan(const Source& src) {
    ScanResult r;
    std::vector<uint8_t> head;
    if (!read_at(src, 0, kHeader, head)) return r;
    const auto h = sniff(head, src.size);
    if (!h) return r;
    r.serialized = true;
    r.format = h->format;
    if (h->format != kSupportedFormat) {
        r.error = "unsupported Unity serialized format " + std::to_string(h->format) + " (supported: " +
                  std::to_string(kSupportedFormat) + ", Unity 4.x)";
        return r;
    }
    if (h->metadata_size > kMaxMetadata) {
        r.error = "metadata too large";
        return r;
    }
    std::vector<uint8_t> meta;
    if (!read_at(src, kHeader, h->metadata_size, meta)) {
        r.error = "cannot read metadata";
        return r;
    }
    Cursor c{meta, 0, h->big_endian};
    r.unity_version = c.cstr(64);
    if (!c.ok) {
        r.error = "damaged metadata (version string)";
        return r;
    }
    if (unity_major(r.unity_version) != 4) {
        r.error = "unsupported Unity version '" + r.unity_version + "' for format 9 (supported: 4.x)";
        return r;
    }
    c.u32();  // target platform
    const uint32_t types = c.u32();
    uint32_t budget = kMaxTypeNodes;
    for (uint32_t i = 0; c.ok && i < types; ++i) {
        c.u32();  // class id
        if (!skip_type_node(c, 0, budget)) c.ok = false;
    }
    const bool big_ids = c.u32() != 0;
    const uint32_t count = c.u32();
    const size_t entry = big_ids ? 24 : 20;
    if (!c.ok || count > (meta.size() - c.p) / entry) {
        r.error = "damaged metadata (object table)";
        return r;
    }
    r.stats.objects = count;
    struct Obj {
        uint32_t offset, size;
    };
    std::vector<Obj> shaders;
    for (uint32_t i = 0; i < count; ++i) {
        c.skip(big_ids ? 8 : 4);  // path id
        const uint32_t off = c.u32(), size = c.u32();
        c.u32();  // type id
        const uint16_t cls = c.u16();
        c.u16();  // destroyed
        if (cls == kShaderClassId) shaders.push_back({off, size});
    }
    if (!c.ok) {
        r.error = "damaged metadata (object table)";
        return r;
    }
    // Each byte range is read once: repeated or overlapping entries (never written by Unity) are damage, so a
    // hostile table cannot make the reader decode one object millions of times. Total bytes stay <= the file.
    std::sort(shaders.begin(), shaders.end(), [](const Obj& a, const Obj& b) { return a.offset < b.offset; });
    std::vector<uint8_t> obj;
    uint64_t next_free = 0;
    for (const auto& o : shaders) {
        ++r.stats.shaders;
        const uint64_t at = uint64_t{h->data_offset} + o.offset;
        const bool overlaps = uint64_t{o.offset} < next_free;
        if (!overlaps) next_free = uint64_t{o.offset} + o.size;
        if (overlaps || o.size < 8 || o.size > kMaxShaderObject || r.shaders.size() >= kMaxStages ||
            !read_at(src, at, o.size, obj)) {
            ++r.stats.bad_objects;
            continue;
        }
        Cursor oc{obj, 0, h->big_endian};
        oc.aligned_string();  // m_Name
        const auto script = oc.aligned_string();
        if (!oc.ok) {
            ++r.stats.bad_objects;
            continue;
        }
        scan_script(script, r.shaders, r.stats);  // stage index = pipeline number within the file
    }
    return r;
}

}  // namespace nwii::runtime::unity
