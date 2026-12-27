#include "runtime/nxpak.h"
#include "runtime/feat_registry.h"
#include "runtime/dksh_info.h"

#define ZSTD_STATIC_LINKING_ONLY  // ZSTD_createDDict_byReference
#include <zstd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <unistd.h>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <future>
#include <map>
#include <set>
#include <thread>

namespace nwii::runtime::nxpak {
namespace fs = std::filesystem;
namespace {

constexpr uint64_t P1 = 11400714785074694791ull, P2 = 14029467366897019727ull, P3 = 1609587929392839161ull,
                   P4 = 9650029242287828579ull, P5 = 2870177450012600261ull;
inline uint64_t rotl(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
inline uint64_t rd64(const uint8_t* p) { uint64_t v; std::memcpy(&v, p, 8); return v; }
inline uint32_t rd32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
inline uint64_t round1(uint64_t acc, uint64_t in) { return rotl(acc + in * P2, 31) * P1; }
inline uint64_t merge(uint64_t h, uint64_t v) { return (h ^ round1(0, v)) * P1 + P4; }

void put16(uint8_t* p, uint16_t v) { std::memcpy(p, &v, 2); }
void put32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
void put64(uint8_t* p, uint64_t v) { std::memcpy(p, &v, 8); }
uint16_t get16(const uint8_t* p) { uint16_t v; std::memcpy(&v, p, 2); return v; }
uint64_t align_up(uint64_t v, uint64_t a) { return a <= 1 ? v : (v + a - 1) / a * a; }

}  // namespace

uint64_t xxh64(const void* data, size_t len, uint64_t seed) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    const uint8_t* const end = p + len;
    uint64_t h;
    if (len >= 32) {
        uint64_t v1 = seed + P1 + P2, v2 = seed + P2, v3 = seed, v4 = seed - P1;
        const uint8_t* const lim = end - 32;
        do {
            v1 = round1(v1, rd64(p)); v2 = round1(v2, rd64(p + 8));
            v3 = round1(v3, rd64(p + 16)); v4 = round1(v4, rd64(p + 24));
            p += 32;
        } while (p <= lim);
        h = rotl(v1, 1) + rotl(v2, 7) + rotl(v3, 12) + rotl(v4, 18);
        h = merge(h, v1); h = merge(h, v2); h = merge(h, v3); h = merge(h, v4);
    } else {
        h = seed + P5;
    }
    h += len;
    while (p + 8 <= end) { h ^= round1(0, rd64(p)); h = rotl(h, 27) * P1 + P4; p += 8; }
    if (p + 4 <= end) { h ^= uint64_t(rd32(p)) * P1; h = rotl(h, 23) * P2 + P3; p += 4; }
    while (p < end) { h ^= uint64_t(*p) * P5; h = rotl(h, 11) * P1; ++p; }
    h ^= h >> 33; h *= P2; h ^= h >> 29; h *= P3; h ^= h >> 32;
    return h;
}

// ------------------------------------------------------------------ reader

// relsize: pack dictionaries, loaded on first use and kept for the reader's life.
struct Reader::Dicts {
    struct One {
        bool tried = false;
        std::vector<uint8_t> bytes;
        ZSTD_DDict* ddict = nullptr;
    };
    std::mutex mu;
    std::map<uint8_t, One> by_id;
    ~Dicts() {
        for (auto& [id, d] : by_id) ZSTD_freeDDict(d.ddict);
    }
};

void* Reader::dict_for(uint8_t id) const {
    std::lock_guard lock(dicts_->mu);
    auto& d = dicts_->by_id[id];
    if (d.tried) return d.ddict;
    d.tried = true;
    const Entry* e = find(std::string(kDictPrefix) + std::to_string(unsigned(id)));
    if (!e || e->method == kZstdDict || e->raw_len == 0) return nullptr;
    d.bytes.resize(e->raw_len);
    bool ok;
    if (e->method == kRaw) {
        ok = read_at(e->off, d.bytes.data(), e->raw_len);
    } else {
        std::vector<uint8_t> tmp(e->stored_len);
        ok = read_at(e->off, tmp.data(), tmp.size());
        if (ok) {
            const size_t n = ZSTD_decompress(d.bytes.data(), e->raw_len, tmp.data(), tmp.size());
            ok = !ZSTD_isError(n) && n == e->raw_len;
        }
    }
    if (ok) ok = xxh64(d.bytes.data(), d.bytes.size()) == e->hash;  // a damaged dictionary would corrupt every entry
    if (!ok) {
        d.bytes.clear();
        d.bytes.shrink_to_fit();
        std::fprintf(stderr, "nxpak: dictionary %u missing or damaged (its entries fail)\n", unsigned(id));
        return nullptr;
    }
    d.ddict = ZSTD_createDDict_byReference(d.bytes.data(), d.bytes.size());
    std::lock_guard slock(mu_);
    ++stats_.dicts_loaded;
    stats_.dict_bytes += d.bytes.size();
    return d.ddict;
}

std::unique_ptr<Reader> Reader::open(const fs::path& file) {
    FILE* f = std::fopen(file.string().c_str(), "rb");
    if (!f) return nullptr;
    std::unique_ptr<Reader> r(new Reader);
    r->f_ = f;
    r->root_ = file.parent_path();
    uint8_t hdr[kHeaderBytes];
    if (std::fread(hdr, 1, sizeof hdr, f) != sizeof hdr || std::memcmp(hdr, kMagic, 8) != 0) return nullptr;
    const uint32_t version = rd32(hdr + 8), count = rd32(hdr + 12);
    const uint64_t index_off = rd64(hdr + 16), blobs_off = rd64(hdr + 24);
    r->file_size_ = rd64(hdr + 32);
    const uint32_t str_bytes = rd32(hdr + 40);
    r->version_ = version;
    r->dicts_ = std::make_shared<Dicts>();
    if ((version != kVersion && version != kVersionDict) || index_off != kHeaderBytes ||
        index_off + uint64_t(count) * kIndexEntryBytes + str_bytes > blobs_off || blobs_off > r->file_size_)
        return nullptr;
    fseeko(f, 0, SEEK_END);
    if (uint64_t(ftello(f)) != r->file_size_) return nullptr;  // truncated copy
    std::vector<uint8_t> idx(size_t(count) * kIndexEntryBytes);
    r->strtab_.resize(str_bytes);
    if (!r->read_at(index_off, idx.data(), idx.size()) ||
        !r->read_at(index_off + idx.size(), r->strtab_.data(), str_bytes))
        return nullptr;
    if (fd_read_requested(std::getenv("NWIIU_NX_PAK_FDREAD"))) r->fd_ = fileno(f);
    r->entries_.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* p = idx.data() + size_t(i) * kIndexEntryBytes;
        Entry& e = r->entries_[i];
        e.key_off = rd32(p); e.key_len = get16(p + 4); e.method = p[6]; e.dict = p[7];
        e.off = rd64(p + 8); e.stored_len = rd32(p + 16); e.raw_len = rd32(p + 20); e.hash = rd64(p + 24);
        if (uint64_t(e.key_off) + e.key_len > str_bytes || e.off < blobs_off || e.off + e.stored_len > r->file_size_ ||
            e.method > (version == kVersionDict ? kZstdDict : kZstd) || (e.method == kZstdDict && e.dict == 0))
            return nullptr;
        if (i > 0 && !(r->key_of(i - 1) < r->key_of(i))) return nullptr;  // not sorted
    }
    return r;
}

Reader::~Reader() {
    if (f_) std::fclose(f_);
}

std::string Reader::key_of(size_t i) const { return strtab_.substr(entries_[i].key_off, entries_[i].key_len); }

const Entry* Reader::find(std::string_view key) const {
    size_t lo = 0, hi = entries_.size();
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        const Entry& e = entries_[mid];
        const std::string_view k(strtab_.data() + e.key_off, e.key_len);
        const int c = k.compare(key);
        if (c == 0) return &e;
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    return nullptr;
}

bool fd_read_requested(const char* v) { return v != nullptr && v[0] == '1'; }

bool Reader::read_at(uint64_t off, void* dst, size_t len) const {
    const auto t_wait = std::chrono::steady_clock::now();
    std::lock_guard lock(mu_);
    const auto t0 = std::chrono::steady_clock::now();
    bool ok = true;
    if (len != 0) {
        if (fd_ >= 0) {
            if (lseek(fd_, off_t(off), SEEK_SET) != off_t(off)) {
                ok = false;
            } else {
                auto* p = static_cast<uint8_t*>(dst);
                size_t left = len;
                while (left != 0) {
                    const ssize_t n = ::read(fd_, p, left);
                    if (n <= 0) { ok = false; break; }
                    p += n;
                    left -= size_t(n);
                }
            }
        } else {
            ok = fseeko(f_, off_t(off), SEEK_SET) == 0 && std::fread(dst, 1, len, f_) == len;
        }
    }
    const auto t1 = std::chrono::steady_clock::now();
    const auto us = [](auto a, auto b) {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(b - a).count());
    };
    ++stats_.reads;
    stats_.read_us += us(t0, t1);
    stats_.read_max_us = std::max(stats_.read_max_us, us(t0, t1));
    stats_.wait_us += us(t_wait, t0);
    return ok;
}

bool Reader::read(const Entry& e, uint8_t* dst, size_t cap, bool check_hash) const {
    if (cap < e.raw_len) return false;
    bool ok;
    if (e.method == kRaw) {
        ok = read_at(e.off, dst, e.raw_len);
    } else if (e.method == kZstdDict) {
        // relsize: dictionary entry. The dictionary loads on the first such lookup (dict_for).
        auto* dd = static_cast<ZSTD_DDict*>(dict_for(e.dict));
        std::vector<uint8_t> tmp(e.stored_len);
        ok = dd != nullptr && read_at(e.off, tmp.data(), tmp.size());
        if (ok) {
            ZSTD_DCtx* dc = ZSTD_createDCtx();
            const size_t n = ZSTD_decompress_usingDDict(dc, dst, e.raw_len, tmp.data(), tmp.size(), dd);
            ZSTD_freeDCtx(dc);
            ok = !ZSTD_isError(n) && n == e.raw_len;
            std::lock_guard lock(mu_);
            ++stats_.dict_decodes;
        }
    } else {
        std::vector<uint8_t> tmp(e.stored_len);
        ok = read_at(e.off, tmp.data(), tmp.size());
        if (ok) {
            const size_t n = ZSTD_decompress(dst, e.raw_len, tmp.data(), tmp.size());
            ok = !ZSTD_isError(n) && n == e.raw_len;
        }
    }
    if (ok && check_hash) ok = xxh64(dst, e.raw_len) == e.hash;
    if (ok) {
        std::lock_guard lock(mu_);
        ++stats_.hits;
        stats_.bytes += e.raw_len;
        feat::use(feat::pak_hits);  // featlog evidence
    }
    return ok;
}

bool Reader::read(const Entry& e, std::vector<uint8_t>& out, bool check_hash) const {
    out.resize(e.raw_len);
    if (read(e, out.data(), out.size(), check_hash)) return true;
    out.clear();
    return false;
}

bool Reader::read_range(const Entry& e, uint64_t off, size_t len, uint8_t* dst) const {
    if (off + len > e.raw_len) return false;
    if (e.method == kRaw) return read_at(e.off + off, dst, len);
    std::vector<uint8_t> all;
    if (!read(e, all)) return false;
    std::memcpy(dst, all.data() + off, len);
    return true;
}

bool Reader::read_stored(const Entry& e, std::vector<uint8_t>& out) const {
    if (e.off + e.stored_len > file_size_) return false;
    out.resize(e.stored_len);
    if (read_at(e.off, out.data(), out.size())) return true;
    out.clear();
    return false;
}

std::string Reader::key_for(const fs::path& p) const {
    const std::string r = root_.lexically_normal().generic_string(), s = p.lexically_normal().generic_string();
    std::string pre = r;
    if (!pre.empty() && pre.back() != '/') pre += '/';
    if (s.size() <= pre.size() || s.compare(0, pre.size(), pre) != 0) return {};
    return s.substr(pre.size());
}

Reader::Stats Reader::stats() const {
    std::lock_guard lock(mu_);
    return stats_;
}
void Reader::note_miss() const {
    std::lock_guard lock(mu_);
    ++stats_.misses;
}

// ------------------------------------------------------------------ process-wide pack

namespace {
std::mutex g_mu;
std::unique_ptr<Reader> g_pack;
bool g_decided = false;
std::string g_note;
bool check_hash_env() {
    static const bool v = [] { const char* e = std::getenv("NWIIU_NX_PAK_VERIFY"); return e && e[0] == '1'; }();
    return v;
}
}  // namespace

const Reader* init_for(const fs::path& dir) {
    std::lock_guard lock(g_mu);
    if (g_decided) return g_pack.get();
    g_decided = true;
    fs::path d = dir;
    while (!d.empty() && d.filename().empty()) d = d.parent_path();  // trailing slash
    fs::path file = d.parent_path() / "shaders.nxpak";
    if (const char* v = std::getenv("NWIIU_NX_PAK"); v && v[0]) {
        if (std::strcmp(v, "0") == 0) return nullptr;
        if (std::strcmp(v, "1") != 0) file = v;
    }
    g_pack = open_checked(file, d.parent_path() / "shaders.nxpak", std::getenv("NWIIU_NX_HW_ALPHA"), &g_note);
    if (!g_note.empty()) std::fprintf(stderr, "%s\n", g_note.c_str());
    if (!g_note.empty()) feat::ignore("NWIIU_NX_PAK", "alpha_hw pack refused: NWIIU_NX_HW_ALPHA off");  // featlog
    if (g_pack) feat::use(feat::pak_open);  // featlog
    if (g_pack)
        std::fprintf(stderr, "nxpak: %s: %zu entries, %llu bytes\n", file.string().c_str(), g_pack->count(),
                     static_cast<unsigned long long>(g_pack->file_size()));
    return g_pack.get();
}

bool hw_alpha_word_on(const char* v) {
    return v != nullptr && (std::strcmp(v, "1") == 0 || std::strcmp(v, "verify") == 0);
}

std::unique_ptr<Reader> open_checked(const fs::path& file, const fs::path& fallback, const char* hw_alpha_word,
                                     std::string* note) {
    auto r = Reader::open(file);
    if (!r && fallback.lexically_normal() != file.lexically_normal()) {
        // prof11: an override (NWIIU_NX_PAK) that does not open must not leave the run without shaders: with no pack
        // every draw misses and runs the CPU fallback (~2 s a frame on the Switch, looks like a hang).
        r = Reader::open(fallback);
        if (r && r->find(kAlphaHwKey) && !hw_alpha_word_on(hw_alpha_word)) r.reset();
        if (note)
            *note = "nxpak: " + file.string() + " missing or unreadable" +
                    (r ? ": default pack " + fallback.string() + " instead" : ", no usable default pack (loose files)");
        return r;
    }
    if (!r || !r->find(kAlphaHwKey) || hw_alpha_word_on(hw_alpha_word)) return r;
    // nxhwalpha: this pack's fragment shaders have no alpha test of their own; without the word cut-outs would vanish
    std::string why = "nxpak: " + file.string() + " holds meta/alpha_hw (shaders without alpha test) but "
                      "NWIIU_NX_HW_ALPHA is off: pack refused";
    r.reset();
    if (fallback.lexically_normal() != file.lexically_normal()) {
        r = Reader::open(fallback);
        if (r && r->find(kAlphaHwKey)) r.reset();
        why += r ? ", default pack " + fallback.string() + " instead" : ", no usable default pack (loose files)";
    } else {
        why += " (it is the default pack: loose files)";
    }
    if (note) *note = why;
    return r;
}

std::string init_note() {
    std::lock_guard lock(g_mu);
    return g_note;
}

std::string pack_alpha_hw(const Reader& r) {
    const Entry* e = r.find(kAlphaHwKey);
    std::vector<uint8_t> bytes;
    if (!e || e->raw_len == 0 || !r.read(*e, bytes)) return {};
    return std::string(bytes.begin(), bytes.end());
}

const Reader* global() {
    std::lock_guard lock(g_mu);
    return g_pack.get();
}

void set_global_for_test(std::unique_ptr<Reader> r) {
    std::lock_guard lock(g_mu);
    g_pack = std::move(r);
    g_decided = true;
}

bool has_path(const fs::path& p) {
    const Reader* r = global();
    if (!r) return false;
    const std::string k = r->key_for(p);
    return !k.empty() && r->find(k) != nullptr;
}

bool read_path(const fs::path& p, std::vector<uint8_t>& out) {
    const Reader* r = global();
    if (!r) return false;
    const std::string k = r->key_for(p);
    if (k.empty()) return false;
    const Entry* e = r->find(k);
    if (!e) { r->note_miss(); return false; }
    return r->read(*e, out, check_hash_env());
}

// ------------------------------------------------------------------ writer

namespace {
struct Item {
    std::string key;
    fs::path path;
    std::vector<uint8_t> data{};  // used when path is empty
    const Reader* src = nullptr;  // sopack: entry `src_index` of a layer pack, copied verbatim
    size_t src_index = 0;
};
struct Blob {
    std::vector<uint8_t> bytes;
    uint8_t method = 0;
    uint8_t dict = 0;
    uint32_t raw_len = 0;
    uint64_t hash = 0;
    bool ok = false;
};
bool slurp(const fs::path& p, std::vector<uint8_t>& out) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto n = in.tellg();
    out.resize(size_t(n));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(out.data()), n);
    return bool(in);
}
}  // namespace

PackResult pack_dirs(const fs::path& base, const std::vector<std::string>& dirs, const fs::path& out,
                     const PackOptions& opt) {
    return pack_layers({}, base, dirs, out, opt);
}

PackResult pack_layers(const std::vector<Layer>& layers, const fs::path& base, const std::vector<std::string>& dirs,
                       const fs::path& out, const PackOptions& opt) {
    PackResult res;
    std::vector<Item> items;
    bool rsw_fold = false;
    // sopack: layer packs (verbatim entries) and their meta records
    std::vector<std::unique_ptr<Reader>> readers;
    std::map<std::string, std::pair<const Reader*, size_t>> layered;
    uint32_t layer_scratch = 0;
    bool layer_dksh = false;
    std::map<std::string, std::string> layer_meta;  // pred_table / pred_variants / alpha_hw texts, layer order
    for (const auto& l : layers) {
        auto r = Reader::open(l.pack);
        if (!r) { res.error = "not a pack: " + l.pack.string(); return res; }
        for (size_t i = 0; i < r->count(); ++i) {
            std::string key = r->key_of(i);
            if (key == kScratchKey) {
                layer_dksh = true;
                layer_scratch = std::max(layer_scratch, pack_scratch(*r));
                continue;
            }
            if (key == kRswFoldKey) { rsw_fold = true; continue; }
            if (key.compare(0, std::strlen(kDictPrefix), kDictPrefix) == 0) continue;  // relsize: the layer's own dictionaries
            if (key == kPredTableKey || key == kPredVariantsKey || key == kAlphaHwKey) {
                std::string text = pack_text(*r, key.c_str());
                if (!text.empty() && text.back() != '\n') text += '\n';
                layer_meta[key] += text;
                continue;
            }
            bool dropped = false;
            for (const auto& d : l.drops) dropped = dropped || key.compare(0, d.size(), d) == 0;
            if (dropped) continue;
            for (const auto& [from, to] : l.renames) {
                if (key.compare(0, from.size(), from) == 0) {
                    key = to + key.substr(from.size());
                    break;
                }
            }
            layered[key] = {r.get(), i};
        }
        readers.push_back(std::move(r));
    }
    for (const auto& d : dirs) {
        std::error_code ec;
        if (!fs::is_directory(base / d, ec)) { res.error = "missing dir " + (base / d).string(); return res; }
        for (fs::recursive_directory_iterator it(base / d, fs::directory_options::follow_directory_symlink, ec), end;
             !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const std::string name = it->path().filename().string();
            if (name.empty() || name[0] == '.') continue;  // ._ files, .DS_Store
            // lexically_relative, not fs::relative: fs::relative resolves symlinks, so a staging dir of symlinks
            // (stage/dksh_fc -> m2/dksh_nx2, the REPACK layout) gave keys "../../m2/dksh_nx2/x" that no lookup matches.
            std::string key = it->path().lexically_relative(base).generic_string();
            if (key.empty() || key[0] == '/' || key.compare(0, 3, "../") == 0) {
                res.error = "key outside the pack folder: " + key;
                return res;
            }
            if (name == kRswFoldMarker) { rsw_fold = true; continue; }
            if (key.compare(0, std::strlen(kDictPrefix), kDictPrefix) == 0) {
                res.error = std::string("reserved key prefix ") + kDictPrefix;
                return res;
            }
            items.push_back({std::move(key), it->path(), {}});
        }
    }
    for (const auto& it : items) layered.erase(it.key);  // dir files replace layer entries
    for (const auto& [key, src] : layered) {
        Item it{key, {}, {}};
        it.src = src.first;
        it.src_index = src.second;
        items.push_back(std::move(it));
    }
    if (rsw_fold) items.push_back({kRswFoldKey, {}, std::vector<uint8_t>{'1'}});
    // nxshpack: record the largest per-warp scratch request, so the console can size its queue at boot without
    // opening every DKSH.
    uint32_t scratch = layer_scratch;
    bool any_dksh = layer_dksh;
    for (const auto& it : items) {
        std::vector<uint8_t> bytes;
        if (it.key == kScratchKey) { res.error = std::string("reserved key ") + kScratchKey; return res; }
        if (it.key == kRswFoldKey && !it.path.empty()) { res.error = std::string("reserved key ") + kRswFoldKey; return res; }
        if (it.src != nullptr) continue;  // covered by the layer's own meta/dksh_scratch
        if (it.path.extension() != ".dksh" || !slurp(it.path, bytes)) continue;
        const auto info = dksh::parse(bytes.data(), bytes.size());
        if (!info.ok) continue;
        any_dksh = true;
        scratch = std::max(scratch, info.scratch);
    }
    if (any_dksh) {
        const std::string text = std::to_string(scratch);
        items.push_back({kScratchKey, {}, std::vector<uint8_t>(text.begin(), text.end())});
    }
    // nxpredgate: the pred_table.tsv / pred_variants.tsv of every packed dir -> one meta entry each (sorted lines,
    // each once)
    for (const auto& [file, key] : {std::pair<const char*, const char*>{kPredTableFile, kPredTableKey},
                                    std::pair<const char*, const char*>{kPredVariantsFile, kPredVariantsKey}}) {
        std::set<std::string> lines;
        bool any_table = false;
        if (const auto lm = layer_meta.find(key); lm != layer_meta.end()) {
            any_table = true;
            size_t at = 0;
            while (at < lm->second.size()) {
                size_t nl = lm->second.find('\n', at);
                if (nl == std::string::npos) nl = lm->second.size();
                if (nl > at) lines.insert(lm->second.substr(at, nl - at));
                at = nl + 1;
            }
        }
        std::vector<Item> kept;
        kept.reserve(items.size());
        for (auto& it : items) {
            if (it.key == key) { res.error = std::string("reserved key ") + key; return res; }
            if (it.path.empty() || it.path.filename() != file) {
                kept.push_back(std::move(it));
                continue;
            }
            any_table = true;
            std::vector<uint8_t> bytes;
            if (!slurp(it.path, bytes)) { res.error = "cannot read " + it.path.string(); return res; }
            const std::string text(bytes.begin(), bytes.end());
            size_t at = 0;
            while (at < text.size()) {
                size_t nl = text.find('\n', at);
                if (nl == std::string::npos) nl = text.size();
                if (nl > at) lines.insert(text.substr(at, nl - at));
                at = nl + 1;
            }
        }
        items = std::move(kept);
        if (any_table) {
            std::string text;
            for (const auto& l : lines) text += l + "\n";
            items.push_back({key, {}, std::vector<uint8_t>(text.begin(), text.end())});
        }
    }
    // nxhwalpha: every alpha_hw.tsv (nx_dksh_build --alpha-hw) -> one meta/alpha_hw; the file itself is not packed
    {
        std::string merged = layer_meta.count(kAlphaHwKey) ? layer_meta[kAlphaHwKey] : std::string();
        bool any_alpha = !merged.empty();
        std::vector<Item> kept;
        kept.reserve(items.size());
        for (auto& it : items) {
            if (it.key == kAlphaHwKey) { res.error = std::string("reserved key ") + kAlphaHwKey; return res; }
            if (it.path.empty() || it.path.filename() != kAlphaHwFile) {
                kept.push_back(std::move(it));
                continue;
            }
            std::vector<uint8_t> bytes;
            if (!slurp(it.path, bytes)) { res.error = "cannot read " + it.path.string(); return res; }
            any_alpha = true;
            merged.append(bytes.begin(), bytes.end());
            if (!merged.empty() && merged.back() != '\n') merged += '\n';
        }
        items = std::move(kept);
        if (any_alpha) items.push_back({kAlphaHwKey, {}, std::vector<uint8_t>(merged.begin(), merged.end())});
    }
    // relsize: pack dictionaries -> meta/zdict/<id> (stored like any entry) + one shared CDict each
    if (opt.dicts.size() > 255) { res.error = "more than 255 dictionaries"; return res; }
    struct CDicts {
        std::vector<ZSTD_CDict*> v;
        ~CDicts() { for (auto* c : v) ZSTD_freeCDict(c); }
    } cdicts;
    for (size_t d = 0; d < opt.dicts.size(); ++d) {
        if (opt.dicts[d].bytes.empty()) { res.error = "empty dictionary"; return res; }
        cdicts.v.push_back(ZSTD_createCDict(opt.dicts[d].bytes.data(), opt.dicts[d].bytes.size(), opt.level));
        if (!cdicts.v.back()) { res.error = "cannot build dictionary"; return res; }
        items.push_back({std::string(kDictPrefix) + std::to_string(d + 1), {}, opt.dicts[d].bytes});
        res.dict_bytes += opt.dicts[d].bytes.size();
    }
    const auto dict_of = [&](const std::string& key) -> size_t {  // 0 = none, else id
        if (key.compare(0, 5, "meta/") == 0) return 0;
        for (size_t d = 0; d < opt.dicts.size(); ++d) {
            const auto& sp = opt.dicts[d];
            if (key.size() >= sp.prefix.size() + sp.suffix.size() && key.compare(0, sp.prefix.size(), sp.prefix) == 0 &&
                key.compare(key.size() - sp.suffix.size(), sp.suffix.size(), sp.suffix) == 0)
                return d + 1;
        }
        return 0;
    };
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.key < b.key; });
    for (size_t i = 1; i < items.size(); ++i)
        if (items[i].key == items[i - 1].key) { res.error = "duplicate key " + items[i].key; return res; }
    std::string strtab;
    for (const auto& it : items) {
        if (it.key.size() > 0xffff) { res.error = "key too long"; return res; }
        strtab += it.key;
    }
    const uint64_t blobs_off = align_up(kHeaderBytes + items.size() * kIndexEntryBytes + strtab.size(), opt.align);
    std::ofstream o(out, std::ios::binary | std::ios::trunc);
    if (!o) { res.error = "cannot write " + out.string(); return res; }
    {
        std::vector<char> zero(size_t(blobs_off), 0);
        o.write(zero.data(), std::streamsize(zero.size()));
    }
    std::vector<uint8_t> index(items.size() * kIndexEntryBytes);
    uint64_t pos = blobs_off, key_off = 0;
    std::map<std::array<uint64_t, 4>, uint64_t> written;  // relsize: blob signature -> offset
    bool any_dict = false;
    // relsize: with dictionaries every task holds a level-19 context next to a large dictionary: one task per core
    // (64 at once peaked at 6.7 GB on a 570 MB pack)
    const size_t batch = opt.dicts.empty() ? 64 : std::max<size_t>(2, std::min<size_t>(64, std::thread::hardware_concurrency()));
    for (size_t b = 0; b < items.size(); b += batch) {
        const size_t e = std::min(items.size(), b + batch);
        std::vector<std::future<Blob>> fut;
        for (size_t i = b; i < e; ++i) {
            fut.push_back(std::async(std::launch::async, [&, i]() {
                Blob bl;
                const size_t did = dict_of(items[i].key);
                std::vector<uint8_t> raw;
                size_t plain_len = SIZE_MAX;  // stored size of the entry's plain form when it is already known
                if (items[i].src != nullptr) {  // sopack: layer entry, verbatim
                    const Entry& e = items[i].src->entry(items[i].src_index);
                    // relsize: a layer's dictionary entry cannot be copied (its dictionary stays behind), and with
                    // recode_layers an entry that matches one of our dictionaries is tried with it
                    const bool recode = e.method == kZstdDict || (opt.recode_layers && did != 0 && e.raw_len != 0);
                    if (!recode || e.method != kZstdDict) {
                        if (!items[i].src->read_stored(e, bl.bytes)) return bl;
                        bl.method = e.method;
                        bl.raw_len = e.raw_len;
                        bl.hash = e.hash;
                        bl.ok = true;
                        if (!recode) return bl;
                        plain_len = bl.bytes.size();
                    }
                    if (!items[i].src->read(e, raw, true)) { bl.ok = false; return bl; }
                } else if (items[i].path.empty()) {
                    raw = items[i].data;
                } else if (!slurp(items[i].path, raw) || raw.size() > 0xffffffffull) {
                    return bl;
                }
                if (plain_len == SIZE_MAX) {
                    bl.raw_len = uint32_t(raw.size());
                    bl.hash = xxh64(raw.data(), raw.size());
                    bl.method = kRaw;
                    if (opt.zstd && !raw.empty()) {
                        std::vector<uint8_t> z(ZSTD_compressBound(raw.size()));
                        const size_t n = ZSTD_compress(z.data(), z.size(), raw.data(), raw.size(), opt.level);
                        if (!ZSTD_isError(n) && n * 100 <= raw.size() * (100 - opt.min_gain_pct)) {
                            z.resize(n);
                            bl.bytes = std::move(z);
                            bl.method = kZstd;
                        }
                    }
                    if (bl.method == kRaw) bl.bytes = raw;
                    plain_len = bl.bytes.size();
                }
                if (did != 0 && opt.zstd && !raw.empty()) {
                    std::vector<uint8_t> z(ZSTD_compressBound(raw.size()));
                    ZSTD_CCtx* cc = ZSTD_createCCtx();
                    const size_t n = ZSTD_compress_usingCDict(cc, z.data(), z.size(), raw.data(), raw.size(), cdicts.v[did - 1]);
                    ZSTD_freeCCtx(cc);
                    if (!ZSTD_isError(n) && n * 100 <= plain_len * (100 - opt.dict_gain_pct)) {
                        z.resize(n);
                        bl.bytes = std::move(z);
                        bl.method = kZstdDict;
                        bl.dict = uint8_t(did);
                    }
                }
                bl.ok = true;
                return bl;
            }));
        }
        for (size_t i = b; i < e; ++i) {
            Blob bl = fut[i - b].get();
            if (!bl.ok) { res.error = "cannot read " + (items[i].path.empty() ? items[i].key : items[i].path.string()); return res; }
            // relsize: an identical stored blob (same method, dictionary, raw hash/length and stored bytes) is written once
            uint64_t blob_off = 0;
            bool shared = false;
            const std::array<uint64_t, 4> sig{bl.hash, (uint64_t(bl.raw_len) << 32) | bl.bytes.size(),
                                              xxh64(bl.bytes.data(), bl.bytes.size()), (uint64_t(bl.method) << 8) | bl.dict};
            if (opt.dedupe && !bl.bytes.empty()) {
                if (const auto seen = written.find(sig); seen != written.end()) {
                    blob_off = seen->second;
                    shared = true;
                    ++res.dedup_entries;
                    res.dedup_bytes += bl.bytes.size();
                }
            }
            if (!shared) {
                const uint64_t at = bl.method == kRaw ? align_up(pos, opt.align) : pos;
                if (at > pos) {
                    std::vector<char> pad(size_t(at - pos), 0);
                    o.write(pad.data(), std::streamsize(pad.size()));
                    res.pad_bytes += at - pos;
                    pos = at;
                }
                o.write(reinterpret_cast<const char*>(bl.bytes.data()), std::streamsize(bl.bytes.size()));
                blob_off = pos;
                pos += bl.bytes.size();
                if (opt.dedupe && !bl.bytes.empty()) written.emplace(sig, blob_off);
            }
            uint8_t* p = index.data() + i * kIndexEntryBytes;
            put32(p, uint32_t(key_off)); put16(p + 4, uint16_t(items[i].key.size())); p[6] = bl.method; p[7] = bl.dict;
            put64(p + 8, blob_off); put32(p + 16, uint32_t(bl.bytes.size())); put32(p + 20, bl.raw_len); put64(p + 24, bl.hash);
            key_off += items[i].key.size();
            res.raw_bytes += bl.raw_len;
            res.zstd_entries += bl.method == kZstd;
            res.dict_entries += bl.method == kZstdDict;
            any_dict = any_dict || bl.method == kZstdDict;
        }
    }
    uint8_t hdr[kHeaderBytes] = {};
    std::memcpy(hdr, kMagic, 8);
    put32(hdr + 8, any_dict ? kVersionDict : kVersion); put32(hdr + 12, uint32_t(items.size()));
    put64(hdr + 16, kHeaderBytes); put64(hdr + 24, blobs_off); put64(hdr + 32, pos);
    put32(hdr + 40, uint32_t(strtab.size())); put32(hdr + 44, opt.align);
    o.seekp(0);
    o.write(reinterpret_cast<const char*>(hdr), sizeof hdr);
    o.write(reinterpret_cast<const char*>(index.data()), std::streamsize(index.size()));
    o.write(strtab.data(), std::streamsize(strtab.size()));
    o.flush();
    if (!o) { res.error = "write failed"; return res; }
    res.files = items.size();
    res.file_bytes = pos;
    res.ok = true;
    return res;
}

std::string pack_text(const Reader& r, const char* key) {
    const Entry* e = r.find(key);
    std::vector<uint8_t> bytes;
    if (!e || e->raw_len == 0 || !r.read(*e, bytes)) return {};
    return std::string(bytes.begin(), bytes.end());
}

uint32_t pack_scratch(const Reader& r) {
    const Entry* e = r.find(kScratchKey);
    std::vector<uint8_t> text;
    if (!e || e->raw_len == 0 || e->raw_len > 16 || !r.read(*e, text)) return 0;
    text.push_back(0);
    return uint32_t(std::strtoul(reinterpret_cast<const char*>(text.data()), nullptr, 10));
}

bool pack_rsw_fold(const Reader& r) { return r.find(kRswFoldKey) != nullptr; }

int64_t verify_pack(const fs::path& file, std::string* first_error) {
    auto r = Reader::open(file);
    if (!r) return -1;
    int64_t bad = 0;
    std::vector<uint8_t> buf;
    for (size_t i = 0; i < r->count(); ++i) {
        if (!r->read(r->entry(i), buf, true)) {
            if (bad++ == 0 && first_error) *first_error = r->key_of(i);
        }
    }
    return bad;
}

int64_t unpack_to(const fs::path& file, const fs::path& dest) {
    auto r = Reader::open(file);
    if (!r) return -1;
    int64_t n = 0;
    std::vector<uint8_t> buf;
    for (size_t i = 0; i < r->count(); ++i) {
        if (!r->read(r->entry(i), buf, true)) continue;
        const fs::path p = dest / r->key_of(i);
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        std::ofstream o(p, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(buf.data()), std::streamsize(buf.size()));
        if (o) ++n;
    }
    return n;
}

}  // namespace nwii::runtime::nxpak
