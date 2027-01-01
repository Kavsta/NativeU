// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yexpshbench) Shader input capture for the exactness bench: the format and the pure logic, free of deko3d and libnx
// so host tests (tools/swhdbase/test_shcap.cpp) and the bench NRO (tools/swhdbase/shbench) share it.
//
// Word (development builds only, YEXP_DEV_TOOLS; default off; zero cost when off: one bool test per draw):
//   YEXP_SHADER_CAPTURE=<h>[,<h>...]   pixel shaders to capture, by the GLSL hash of their source (16 hex digits, or a
//                                      shorter prefix of them); "all" = every pixel shader (large files)
//   YEXP_SHADER_CAPTURE_N=4            records per key (pixel shader, state key), 1..64
//   YEXP_SHADER_CAPTURE_FRAMES=a-b     frames (begin_commands numbers) in which captures may happen (default: all;
//                                      "a-" = from a on). Any route, warp or save state: the window picks the scene
//   YEXP_SHADER_CAPTURE_EVERY=30       a capture frame every this many frames inside the window (1..100000)
//   YEXP_SHADER_CAPTURE_MAX_MB=512     stop once the file holds this many MiB
//   YEXP_SHADER_CAPTURE_SKIP=<file>    (yshgather2) the corpus index: text lines "<16 hex shape key> [records]" ('#'
//                                      comments) of what earlier captures hold; a draw is captured only while its shape
//                                      key (shape_key: vs, ps, state blob, target formats, prim; NOT the uniforms) has
//                                      fewer than SHAPE_N records in the index plus this run. An unreadable or bad
//                                      file turns the capture off (never a silent full capture)
//   YEXP_SHADER_CAPTURE_SHAPE_N=2      (yshgather2) records per shape key across the corpus, 1..64 (default 2; only
//                                      with _SKIP or when given)
//
// A record is one real draw at the deko3d level: the DKSH bytes of both stages as executed, every bound state struct,
// the uniform buffer bytes per (stage, slot), the vertex and index bytes, each texture as its raw image memory with
// its layout and the raw image + sampler descriptors (the replay patches the descriptor's address), the target
// formats and sizes, viewport, scissor and the dynamic state. Captures are game data: they stay on your own machines.
//
// File (little endian): FileHead {magic "YSHCAP01", u32 version, u32 flags}, then chunks
//   ChunkHead {u32 tag 'CHNK', u32 method (0 raw), u32 raw_len, u32 stored_len, u64 xxh64(raw)} + bytes.
// A chunk payload is items {u32 type, u32 len, bytes[len], padding to 4}:
//   blob   {u64 hash, u32 kind, u32 0, bytes}  hash = xxh64(bytes, seed = kind); each blob written once per file
//   record (RecHead + UboRef[n_ubo] + VtxRef[n_vtx] + TexRef[n_tex])
//   note   text (the run's words, build, level tags)
// A torn last chunk (power off, card pulled) ends the file; the chunks before it are read.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace shcap {

// ------------------------------------------------------------------ xxh64 (reference algorithm)
namespace detail {
constexpr uint64_t P1 = 11400714785074694791ull, P2 = 14029467366897019727ull, P3 = 1609587929392839161ull,
                   P4 = 9650029242287828579ull, P5 = 2870177450012600261ull;
inline uint64_t rotl(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
inline uint64_t rd64(const uint8_t* p) { uint64_t v; std::memcpy(&v, p, 8); return v; }
inline uint32_t rd32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
inline uint64_t round(uint64_t acc, uint64_t in) { acc += in * P2; acc = rotl(acc, 31); return acc * P1; }
inline uint64_t merge(uint64_t acc, uint64_t v) { acc ^= round(0, v); return acc * P1 + P4; }
}  // namespace detail

inline uint64_t xxh64(const void* data, size_t len, uint64_t seed = 0) {
    using namespace detail;
    const uint8_t* p = static_cast<const uint8_t*>(data);
    const uint8_t* end = p + len;
    uint64_t h;
    if (len >= 32) {
        uint64_t v1 = seed + P1 + P2, v2 = seed + P2, v3 = seed, v4 = seed - P1;
        const uint8_t* limit = end - 32;
        do {
            v1 = round(v1, rd64(p)); v2 = round(v2, rd64(p + 8)); v3 = round(v3, rd64(p + 16)); v4 = round(v4, rd64(p + 24));
            p += 32;
        } while (p <= limit);
        h = rotl(v1, 1) + rotl(v2, 7) + rotl(v3, 12) + rotl(v4, 18);
        h = merge(h, v1); h = merge(h, v2); h = merge(h, v3); h = merge(h, v4);
    } else {
        h = seed + P5;
    }
    h += uint64_t(len);
    while (p + 8 <= end) { h ^= round(0, rd64(p)); h = rotl(h, 27) * P1 + P4; p += 8; }
    if (p + 4 <= end) { h ^= uint64_t(rd32(p)) * P1; h = rotl(h, 23) * P2 + P3; p += 4; }
    while (p < end) { h ^= uint64_t(*p) * P5; h = rotl(h, 11) * P1; ++p; }
    h ^= h >> 33; h *= P2; h ^= h >> 29; h *= P3; h ^= h >> 32;
    return h;
}

// ------------------------------------------------------------------ words
struct HashPrefix {
    uint64_t value{0};
    uint32_t digits{16};  // hex digits given (1..16): the hash's top digits must equal them
};
struct Config {
    bool on{false};
    bool all{false};
    std::vector<HashPrefix> hashes;
    uint32_t n{4};
    uint64_t first{0}, last{~0ull};  // frame window, inclusive
    uint32_t every{30};
    uint64_t max_bytes{512ull << 20};
    std::string error;  // a word that was given but not understood (the capture stays off when the list is bad)
};
inline bool parse_u64(const char* s, const char* e, uint64_t& out) {
    if (s == e) return false;
    uint64_t v = 0;
    for (const char* p = s; p < e; ++p) {
        if (*p < '0' || *p > '9') return false;
        if (v > (~0ull - 9) / 10) return false;
        v = v * 10 + uint64_t(*p - '0');
    }
    out = v;
    return true;
}
inline uint64_t parse_num(const char* v, uint64_t def, uint64_t lo, uint64_t hi) {
    if (v == nullptr || *v == '\0') return def;
    uint64_t x;
    if (!parse_u64(v, v + std::strlen(v), x) || x < lo || x > hi) return def;
    return x;
}
inline int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
// "a-b", "a-", "a" (one frame); false on anything else or b < a
inline bool parse_window(const char* v, uint64_t& first, uint64_t& last) {
    const char* dash = std::strchr(v, '-');
    const char* end = v + std::strlen(v);
    if (!dash) {
        if (!parse_u64(v, end, first)) return false;
        last = first;
        return true;
    }
    if (!parse_u64(v, dash, first)) return false;
    if (dash + 1 == end) {
        last = ~0ull;
        return true;
    }
    return parse_u64(dash + 1, end, last) && last >= first;
}
inline Config parse(const char* list, const char* n, const char* frames, const char* every, const char* max_mb) {
    Config c;
    if (list == nullptr || *list == '\0' || (list[0] == '0' && list[1] == '\0')) return c;
    if (!std::strcmp(list, "all")) c.all = true;
    else {
        const char* p = list;
        while (*p) {
            const char* q = p;
            while (*q && *q != ',') ++q;
            HashPrefix h;
            h.digits = uint32_t(q - p);
            if (h.digits == 0 || h.digits > 16) {
                c.error = "bad hash in YEXP_SHADER_CAPTURE";
                return c;
            }
            for (const char* r = p; r < q; ++r) {
                const int d = hex_digit(*r);
                if (d < 0) {
                    c.error = "bad hash in YEXP_SHADER_CAPTURE";
                    return c;
                }
                h.value = h.value << 4 | uint64_t(d);
            }
            c.hashes.push_back(h);
            if (*q == ',' && q[1] == '\0') {
                c.error = "bad hash in YEXP_SHADER_CAPTURE";
                return c;
            }
            p = *q ? q + 1 : q;
        }
        if (c.hashes.empty()) {
            c.error = "empty YEXP_SHADER_CAPTURE";
            return c;
        }
    }
    c.n = uint32_t(parse_num(n, 4, 1, 64));
    c.every = uint32_t(parse_num(every, 30, 1, 100000));
    c.max_bytes = parse_num(max_mb, 512, 1, 1u << 20) << 20;
    if (frames && *frames && !parse_window(frames, c.first, c.last)) {
        c.error = "bad YEXP_SHADER_CAPTURE_FRAMES (a-b, a- or a)";
        return c;
    }
    c.on = true;
    return c;
}
inline Config from_env() {
    return parse(std::getenv("YEXP_SHADER_CAPTURE"), std::getenv("YEXP_SHADER_CAPTURE_N"),
                 std::getenv("YEXP_SHADER_CAPTURE_FRAMES"), std::getenv("YEXP_SHADER_CAPTURE_EVERY"),
                 std::getenv("YEXP_SHADER_CAPTURE_MAX_MB"));
}
inline bool wanted(const Config& c, uint64_t hash) {
    if (!c.on) return false;
    if (c.all) return true;
    for (const HashPrefix& h : c.hashes)
        if ((hash >> (64 - 4 * h.digits)) == h.value) return true;
    return false;
}
// capture frames: inside the window, every `every`-th counted from its first frame
inline bool capture_frame(const Config& c, uint64_t frame) {
    return c.on && frame >= c.first && frame <= c.last && (frame - c.first) % c.every == 0;
}

// records per key (pixel shader hash, state key)
class Quota {
public:
    explicit Quota(uint32_t n = 4) : n_(n) {}
    static uint64_t key(uint64_t ps, uint64_t state) {
        const uint64_t b[2] = {ps, state};
        return xxh64(b, sizeof b, 0x797368636170ull);  // "yshcap"
    }
    bool want(uint64_t k) const {
        const auto it = count_.find(k);
        return it == count_.end() || it->second < n_;
    }
    bool take(uint64_t k) {
        uint32_t& c = count_[k];
        if (c >= n_) return false;
        ++c;
        return true;
    }
    void give_back(uint64_t k) {
        const auto it = count_.find(k);
        if (it != count_.end() && it->second > 0) --it->second;
    }
    size_t keys() const { return count_.size(); }

private:
    uint32_t n_;
    std::unordered_map<uint64_t, uint32_t> count_;
};

// (yshgather2) the corpus-wide quota by shape key (YEXP_SHADER_CAPTURE_SKIP / _SHAPE_N)
inline uint64_t shape_key(uint64_t vs, uint64_t ps, uint64_t state_blob, const uint32_t color_fmt[8], uint32_t depth_fmt,
                          uint32_t prim, uint32_t flip_y) {
    const uint64_t k[5] = {vs, ps, state_blob, xxh64(color_fmt, 8 * sizeof(uint32_t)) ^ depth_fmt,
                           uint64_t(prim) << 32 | flip_y};
    return xxh64(k, sizeof k, 2);
}
class ShapeQuota {
public:
    bool on() const { return on_; }
    uint32_t n() const { return n_; }
    size_t known() const { return known_; }
    // text "<16 hex> [count]" lines; false + err on the first bad line (the caller turns the capture off)
    bool load(const char* text, size_t len, uint32_t n, std::string& err) {
        on_ = true;
        n_ = n;
        size_t i = 0, line = 0;
        while (i < len) {
            size_t j = i;
            while (j < len && text[j] != '\n') ++j;
            ++line;
            std::string l(text + i, j - i);
            i = j + 1;
            if (const size_t h = l.find('#'); h != std::string::npos) l.resize(h);
            while (!l.empty() && (l.back() == ' ' || l.back() == '\t' || l.back() == '\r')) l.pop_back();
            size_t a = 0;
            while (a < l.size() && (l[a] == ' ' || l[a] == '\t')) ++a;
            if (a == l.size()) continue;
            uint64_t key = 0;
            size_t b = a;
            for (; b < l.size() && hex_digit(l[b]) >= 0; ++b) key = key << 4 | uint64_t(hex_digit(l[b]));
            uint64_t cnt = 1;
            bool ok = b - a == 16;
            if (ok && b < l.size()) {
                ok = l[b] == ' ' || l[b] == '\t';
                size_t c = b;
                while (c < l.size() && (l[c] == ' ' || l[c] == '\t')) ++c;
                ok = ok && parse_u64(l.data() + c, l.data() + l.size(), cnt) && cnt <= 1000000;
            }
            if (!ok) {
                err = "bad line " + std::to_string(line) + " in YEXP_SHADER_CAPTURE_SKIP";
                count_.clear();
                known_ = 0;
                return false;
            }
            uint32_t& c = count_[key];
            if (c == 0) ++known_;
            c = uint32_t(std::min<uint64_t>(uint64_t(c) + cnt, 1000000));
        }
        return true;
    }
    void enable(uint32_t n) { on_ = true, n_ = n; }
    bool want(uint64_t k) const {
        if (!on_) return true;
        const auto it = count_.find(k);
        return it == count_.end() || it->second < n_;
    }
    bool take(uint64_t k) {
        if (!on_) return true;
        uint32_t& c = count_[k];
        if (c >= n_) return false;
        ++c;
        return true;
    }
    void give_back(uint64_t k) {
        if (!on_) return;
        const auto it = count_.find(k);
        if (it != count_.end() && it->second > 0) --it->second;
    }

private:
    bool on_{false};
    uint32_t n_{2};
    size_t known_{0};
    std::unordered_map<uint64_t, uint32_t> count_;
};

// (yshgather2) the goal counter shcap_quiet: capture frames in a row (up to now) that added no record; a frame that adds
// one resets it. Read by YEXP_EXIT_WHEN (yexp_goal.h) to end a harvest once a level stops giving new keys.
struct Quiet {
    uint64_t frames{0};  // capture frames since the last one with a new record
    uint64_t total{0};   // records written by this run
    void frame_done(uint64_t added) {
        total += added;
        frames = added ? 0 : frames + 1;
    }
};

// ------------------------------------------------------------------ blobs and records
enum Kind : uint32_t { kState = 1, kUbo = 2, kVertex = 3, kIndex = 4, kImage = 5, kTic = 6, kTsc = 7, kDksh = 8 };
inline uint64_t blob_hash(uint32_t kind, const void* data, size_t len) { return xxh64(data, len, kind); }

// kImage = ImgHead + the image's raw memory bytes (the image heap's bytes as stored, block-linear): the replay writes
// them into an image made from the same layout fields and points the captured image descriptor at it.
struct ImgHead {
    uint32_t magic{0x31474D49};  // "IMG1"
    uint32_t type{0};            // DkImageType
    uint32_t flags{0};           // DkImageFlags of the layout maker
    uint32_t format{0};          // DkImageFormat
    uint32_t dims[3]{};
    uint32_t mips{1};
    uint32_t tile_size{0};       // DkTileSize (with DkImageFlags_CustomTileSize)
    uint32_t layout_align{0};
    uint64_t layout_size{0};     // dkImageLayoutGetSize: the replay refuses a layout of another size
    uint64_t iova{0};            // dkImageGetGpuAddr at capture: the descriptor's address minus this = its offset
};
static_assert(sizeof(ImgHead) == 56, "ImgHead layout");

// kState = StateHead + DkRasterizerState, DkColorState, DkColorWriteState, DkBlendState[num_blend],
// DkDepthStencilState, DkVtxAttribState[n_attribs], DkVtxBufferState[n_buffers] as bytes; sz_* guard the reader.
struct StateHead {
    uint32_t magic{0x31415453};  // "STA1"
    uint32_t num_blend{0}, n_attribs{0}, n_buffers{0};
    uint32_t sz_raster{0}, sz_color{0}, sz_color_write{0}, sz_blend{0}, sz_ds{0}, sz_attrib{0}, sz_buffer{0};
    uint32_t pad{0};
};
static_assert(sizeof(StateHead) == 48, "StateHead layout");

struct RecHead {
    uint32_t magic{0x31435259};  // "YRC1"
    uint32_t flags{0};           // kFlag*
    uint64_t frame{0};
    uint64_t key{0};             // Quota::key(ps, state_key)
    uint64_t state_key{0};       // xxh64 of the state blob, the targets and the pixel stage's uniform bytes
    uint64_t vs{0}, ps{0};       // GLSL hashes (the pack's keys)
    uint64_t vs_code{0}, ps_code{0};  // kDksh blobs: the DKSH bytes as bound
    uint64_t state{0};           // kState blob
    uint64_t index_blob{0};      // kIndex blob (indexed draws)
    // draw
    uint32_t prim{0};            // DkPrimitive
    uint32_t indexed{0};
    uint32_t idx_format{0};      // DkIdxFormat
    uint32_t count{0};
    uint32_t instances{1};
    uint32_t first{0};           // first vertex (non-indexed)
    int32_t vertex_offset{0};    // indexed
    uint32_t restart{0}, restart_index{0};
    // targets: colour slots 0..ncolors-1 (deko3d binds them without gaps; a gap repeats the first target with its
    // writes masked by the colour write state), then the depth target
    uint32_t ncolors{0};
    uint32_t color_fmt[8]{};     // DkImageFormat of each bound view
    uint32_t color_w[8]{}, color_h[8]{};
    uint32_t depth_fmt{0}, depth_w{0}, depth_h{0};
    // dynamic state
    float viewport[6]{};         // x y w h near far
    uint32_t flip_y{0};          // viewport swizzle: y negated
    uint32_t scissor[4]{};       // x y w h
    float blend_const[4]{};
    uint32_t stencil[2]{};       // front, back: {write mask << 16 | compare mask << 8 | ref}
    uint32_t has_bias{0};
    float bias[3]{};             // constant, clamp, slope
    float point_size{0};
    uint32_t n_ubo{0}, n_vtx{0}, n_tex{0};
    uint32_t uf_slots{0};        // the loose-uniform block's (ufBlock) deko3d UBO slot + 1: vertex in bits 0-7, pixel 8-15
    uint32_t pad{0};
};
static_assert(sizeof(RecHead) == 336, "RecHead layout");
enum : uint32_t {
    kFlagRtTexture = 1,    // a sampled image is GPU-written: its bytes are as at the end of the frame
    kFlagCompressed = 2,   // a sampled image has DkImageFlags_HwCompression: raw bytes cannot be replayed
    kFlagIncomplete = 4,   // something could not be read (buffer outside known memory, image copy failed)
    kFlagNullTexture = 8,  // a unit had no surface (the renderer's transparent black image)
};
struct UboRef { uint8_t stage{0}, slot{0}; uint16_t pad{0}; uint32_t size{0}; uint64_t blob{0}; };
struct VtxRef { uint32_t slot{0}, size{0}; uint64_t blob{0}; };
struct TexRef {
    uint8_t stage{0}, slot{0};
    uint8_t null_image{0}, pad{0};
    uint32_t pad2{0};
    uint64_t image{0};    // kImage blob (0 with null_image)
    uint64_t tic{0};      // kTic: the raw 32-byte image descriptor
    uint64_t tsc{0};      // kTsc: the raw 32-byte sampler descriptor
};
static_assert(sizeof(UboRef) == 16 && sizeof(VtxRef) == 16 && sizeof(TexRef) == 32, "ref layout");

struct Record {
    RecHead head;
    std::vector<UboRef> ubo;
    std::vector<VtxRef> vtx;
    std::vector<TexRef> tex;
};

inline std::vector<uint8_t> encode_record(const Record& r) {
    RecHead h = r.head;
    h.n_ubo = uint32_t(r.ubo.size());
    h.n_vtx = uint32_t(r.vtx.size());
    h.n_tex = uint32_t(r.tex.size());
    std::vector<uint8_t> out(sizeof h + r.ubo.size() * sizeof(UboRef) + r.vtx.size() * sizeof(VtxRef) +
                             r.tex.size() * sizeof(TexRef));
    uint8_t* p = out.data();
    std::memcpy(p, &h, sizeof h); p += sizeof h;
    if (!r.ubo.empty()) { std::memcpy(p, r.ubo.data(), r.ubo.size() * sizeof(UboRef)); p += r.ubo.size() * sizeof(UboRef); }
    if (!r.vtx.empty()) { std::memcpy(p, r.vtx.data(), r.vtx.size() * sizeof(VtxRef)); p += r.vtx.size() * sizeof(VtxRef); }
    if (!r.tex.empty()) std::memcpy(p, r.tex.data(), r.tex.size() * sizeof(TexRef));
    return out;
}
inline bool decode_record(const uint8_t* p, size_t len, Record& r) {
    if (len < sizeof(RecHead)) return false;
    std::memcpy(&r.head, p, sizeof r.head);
    const RecHead& h = r.head;
    if (h.magic != 0x31435259 || h.n_ubo > 64 || h.n_vtx > 32 || h.n_tex > 64 || h.ncolors > 8) return false;
    const size_t need = sizeof h + h.n_ubo * sizeof(UboRef) + h.n_vtx * sizeof(VtxRef) + h.n_tex * sizeof(TexRef);
    if (len != need) return false;
    p += sizeof h;
    r.ubo.resize(h.n_ubo); r.vtx.resize(h.n_vtx); r.tex.resize(h.n_tex);
    if (h.n_ubo) { std::memcpy(r.ubo.data(), p, h.n_ubo * sizeof(UboRef)); p += h.n_ubo * sizeof(UboRef); }
    if (h.n_vtx) { std::memcpy(r.vtx.data(), p, h.n_vtx * sizeof(VtxRef)); p += h.n_vtx * sizeof(VtxRef); }
    if (h.n_tex) std::memcpy(r.tex.data(), p, h.n_tex * sizeof(TexRef));
    return true;
}

// The Maxwell image descriptor's address (TIC words 1 and 2 bits 0..15) and its replacement.
inline uint64_t tic_address(const uint8_t* tic) {
    uint32_t w1, w2;
    std::memcpy(&w1, tic + 4, 4);
    std::memcpy(&w2, tic + 8, 4);
    return uint64_t(w1) | uint64_t(w2 & 0xFFFF) << 32;
}
inline void tic_set_address(uint8_t* tic, uint64_t addr) {
    uint32_t w2;
    std::memcpy(&w2, tic + 8, 4);
    const uint32_t lo = uint32_t(addr);
    w2 = (w2 & ~0xFFFFu) | uint32_t(addr >> 32 & 0xFFFF);
    std::memcpy(tic + 4, &lo, 4);
    std::memcpy(tic + 8, &w2, 4);
}

// ------------------------------------------------------------------ stream format
inline constexpr char kMagic[8] = {'Y', 'S', 'H', 'C', 'A', 'P', '0', '1'};
inline constexpr uint32_t kVersion = 1;
inline constexpr uint32_t kChunkTag = 0x4B4E4843;  // "CHNK"
enum Item : uint32_t { kItemBlob = 1, kItemRecord = 2, kItemNote = 3 };
struct FileHead { char magic[8]; uint32_t version; uint32_t flags; };
struct ChunkHead { uint32_t tag, method, raw_len, stored_len; uint64_t hash; };
static_assert(sizeof(FileHead) == 16 && sizeof(ChunkHead) == 24, "stream layout");

inline FileHead file_head() {
    FileHead h{};
    std::memcpy(h.magic, kMagic, 8);
    h.version = kVersion;
    return h;
}
inline ChunkHead chunk_head(const std::vector<uint8_t>& payload) {
    ChunkHead c{kChunkTag, 0, uint32_t(payload.size()), uint32_t(payload.size()), xxh64(payload.data(), payload.size())};
    return c;
}

class ChunkBuilder {
public:
    void add(uint32_t type, const void* a, size_t alen, const void* b = nullptr, size_t blen = 0) {
        const uint32_t len = uint32_t(alen + blen);
        const uint32_t hdr[2] = {type, len};
        put(hdr, 8);
        if (alen) put(a, alen);
        if (blen) put(b, blen);
        static const uint8_t zero[4] = {};
        if (len % 4) put(zero, 4 - len % 4);
    }
    void blob(uint32_t kind, uint64_t hash, const void* data, size_t len) {
        uint8_t h[16];
        const uint32_t z = 0;
        std::memcpy(h, &hash, 8);
        std::memcpy(h + 8, &kind, 4);
        std::memcpy(h + 12, &z, 4);
        add(kItemBlob, h, 16, data, len);
    }
    void record(const std::vector<uint8_t>& bytes) { add(kItemRecord, bytes.data(), bytes.size()); }
    void note(const std::string& text) { add(kItemNote, text.data(), text.size()); }
    size_t size() const { return buf_.size(); }
    bool empty() const { return buf_.empty(); }
    const std::vector<uint8_t>& bytes() const { return buf_; }
    void clear() { buf_.clear(); }

private:
    void put(const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        buf_.insert(buf_.end(), b, b + n);
    }
    std::vector<uint8_t> buf_;
};

struct ItemView {
    uint32_t type{0};
    const uint8_t* data{nullptr};
    uint32_t len{0};
    uint64_t blob_hash{0};
    uint32_t blob_kind{0};
};
template <class Fn>
inline bool for_each_item(const uint8_t* p, size_t len, Fn&& fn) {
    size_t o = 0;
    while (o + 8 <= len) {
        uint32_t type, n;
        std::memcpy(&type, p + o, 4);
        std::memcpy(&n, p + o + 4, 4);
        o += 8;
        if (n > len - o) return false;
        ItemView v;
        v.type = type;
        v.data = p + o;
        v.len = n;
        if (type == kItemBlob) {
            if (n < 16) return false;
            std::memcpy(&v.blob_hash, p + o, 8);
            std::memcpy(&v.blob_kind, p + o + 8, 4);
            v.data += 16;
            v.len -= 16;
        }
        fn(v);
        o += n + (n % 4 ? 4 - n % 4 : 0);
    }
    return o == len;
}

// A whole capture file in memory (the bench reads one file at a time; blobs are found by hash).
class Reader {
public:
    struct Blob { uint32_t kind; size_t off; uint32_t len; };
    std::vector<uint8_t> data;
    std::vector<Record> records;
    std::vector<std::string> notes;
    std::unordered_map<uint64_t, Blob> blobs;
    uint32_t chunks{0};
    bool torn{false};  // a damaged or cut chunk ended the walk

    // false: not a capture file (bad magic or version)
    bool load(std::vector<uint8_t>&& bytes) {
        data = std::move(bytes);
        if (data.size() < sizeof(FileHead)) return false;
        FileHead fh;
        std::memcpy(&fh, data.data(), sizeof fh);
        if (std::memcmp(fh.magic, kMagic, 8) || fh.version != kVersion) return false;
        size_t o = sizeof fh;
        while (o + sizeof(ChunkHead) <= data.size()) {
            ChunkHead ch;
            std::memcpy(&ch, data.data() + o, sizeof ch);
            if (ch.tag != kChunkTag || ch.method != 0 || ch.raw_len != ch.stored_len ||
                ch.stored_len > data.size() - o - sizeof ch) {
                torn = true;
                break;
            }
            const uint8_t* p = data.data() + o + sizeof ch;
            if (xxh64(p, ch.stored_len) != ch.hash) {
                torn = true;
                break;
            }
            const uint8_t* base = data.data();
            bool ok = for_each_item(p, ch.stored_len, [&](const ItemView& v) {
                if (v.type == kItemBlob) blobs.emplace(v.blob_hash, Blob{v.blob_kind, size_t(v.data - base), v.len});
                else if (v.type == kItemRecord) {
                    Record r;
                    if (decode_record(v.data, v.len, r)) records.push_back(std::move(r));
                } else if (v.type == kItemNote)
                    notes.emplace_back(reinterpret_cast<const char*>(v.data), v.len);
            });
            if (!ok) {
                torn = true;
                break;
            }
            chunks++;
            o += sizeof ch + ch.stored_len;
        }
        if (o != data.size()) torn = true;
        return true;
    }
    const uint8_t* blob(uint64_t hash, uint32_t kind, uint32_t* len) const {
        const auto it = blobs.find(hash);
        if (it == blobs.end() || it->second.kind != kind) return nullptr;
        if (len) *len = it->second.len;
        return data.data() + it->second.off;
    }
};

// ------------------------------------------------------------------ run stats ('[yexp] shcap:' line)
struct Stats {
    uint64_t capture_frames{0}, draws_seen{0}, records{0}, skipped_quota{0}, skipped_incomplete{0}, dropped_frames{0};
    uint64_t blobs{0}, blob_bytes{0}, image_bytes{0}, file_bytes{0};
    bool full{false};
};
inline std::string stats_line(const Stats& s, size_t keys) {
    char b[320];
    std::snprintf(b, sizeof b,
                  "[yexp] shcap: cap_frames=%llu draws=%llu keys=%zu records=%llu skip_quota=%llu skip_incomplete=%llu "
                  "dropped_frames=%llu blobs=%llu blob_mb=%.1f image_mb=%.1f file_mb=%.1f%s",
                  (unsigned long long)s.capture_frames, (unsigned long long)s.draws_seen, keys,
                  (unsigned long long)s.records, (unsigned long long)s.skipped_quota,
                  (unsigned long long)s.skipped_incomplete, (unsigned long long)s.dropped_frames, (unsigned long long)s.blobs, double(s.blob_bytes) / 1048576.0,
                  double(s.image_bytes) / 1048576.0, double(s.file_bytes) / 1048576.0, s.full ? " FULL" : "");
    return b;
}

}  // namespace shcap
