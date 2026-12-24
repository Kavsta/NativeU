#include "runtime/nxpak.h"

#include <zstd.h>

#include <algorithm>
#include <chrono>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <future>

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
    if (version != kVersion || index_off != kHeaderBytes ||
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
        e.key_off = rd32(p); e.key_len = get16(p + 4); e.method = p[6];
        e.off = rd64(p + 8); e.stored_len = rd32(p + 16); e.raw_len = rd32(p + 20); e.hash = rd64(p + 24);
        if (uint64_t(e.key_off) + e.key_len > str_bytes || e.off < blobs_off || e.off + e.stored_len > r->file_size_ ||
            e.method > kZstd)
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
    g_pack = Reader::open(file);
    if (g_pack)
        std::fprintf(stderr, "nxpak: %s: %zu entries, %llu bytes\n", file.string().c_str(), g_pack->count(),
                     static_cast<unsigned long long>(g_pack->file_size()));
    return g_pack.get();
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
};
struct Blob {
    std::vector<uint8_t> bytes;
    uint8_t method = 0;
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
    PackResult res;
    std::vector<Item> items;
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
            items.push_back({std::move(key), it->path()});
        }
    }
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
    const size_t batch = 64;
    for (size_t b = 0; b < items.size(); b += batch) {
        const size_t e = std::min(items.size(), b + batch);
        std::vector<std::future<Blob>> fut;
        for (size_t i = b; i < e; ++i) {
            fut.push_back(std::async(std::launch::async, [&, i]() {
                Blob bl;
                std::vector<uint8_t> raw;
                if (!slurp(items[i].path, raw) || raw.size() > 0xffffffffull) return bl;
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
                if (bl.method == kRaw) bl.bytes = std::move(raw);
                bl.ok = true;
                return bl;
            }));
        }
        for (size_t i = b; i < e; ++i) {
            Blob bl = fut[i - b].get();
            if (!bl.ok) { res.error = "cannot read " + items[i].path.string(); return res; }
            const uint64_t at = bl.method == kRaw ? align_up(pos, opt.align) : pos;
            if (at > pos) {
                std::vector<char> pad(size_t(at - pos), 0);
                o.write(pad.data(), std::streamsize(pad.size()));
                res.pad_bytes += at - pos;
                pos = at;
            }
            o.write(reinterpret_cast<const char*>(bl.bytes.data()), std::streamsize(bl.bytes.size()));
            uint8_t* p = index.data() + i * kIndexEntryBytes;
            put32(p, uint32_t(key_off)); put16(p + 4, uint16_t(items[i].key.size())); p[6] = bl.method; p[7] = 0;
            put64(p + 8, pos); put32(p + 16, uint32_t(bl.bytes.size())); put32(p + 20, bl.raw_len); put64(p + 24, bl.hash);
            key_off += items[i].key.size();
            pos += bl.bytes.size();
            res.raw_bytes += bl.raw_len;
            res.zstd_entries += bl.method == kZstd;
        }
    }
    uint8_t hdr[kHeaderBytes] = {};
    std::memcpy(hdr, kMagic, 8);
    put32(hdr + 8, kVersion); put32(hdr + 12, uint32_t(items.size()));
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
