// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (pmcs-exp) ContentPack::open_wua (yexp_cpak.h): the content/ tree of a Wii U .wua served as a read-only pack.
// A .wua is a ZArchive (format by Exzap, https://github.com/Exzap/ZArchive, MIT-0; this reader is written fresh from
// the format description, no code taken). Everything big endian:
//   footer (last 144 bytes): six (u64 offset, u64 size) sections = compressed data, offset records, names, file tree,
//     meta directory, meta data; 32-byte hash; u64 total size (= file size); u32 version 0x61BF3A01; u32 magic 0x169F52D6
//   data: the uncompressed stream cut into 64 KiB blocks, each zstd-compressed (stored raw when that does not shrink it)
//   offset records (40 bytes): u64 offset of block 16k inside the data section, u16 (compressed size - 1) of blocks
//     16k..16k+15; a block whose compressed size is 64 KiB is raw
//   file tree (16 bytes per node, node 0 = root): u32 name offset | 0x80000000 for a file; file: u32 offset low,
//     u32 size low, u32 (size bits 32-47 << 16 | offset bits 32-47); directory: u32 first child, u32 child count, u32 0
//   names: u8 length (bit 7 set: 15-bit length, low 7 bits here, high 8 bits in the next byte), then the bytes
// The title folders at the root are "<title id>_v<version>" with code/ content/ meta/ inside; content/ of each is merged,
// the higher version winning (base + update in one archive).
#include "yexp_cpak.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <list>
#include <map>
#include <unistd.h>

#if defined(YEXP_HAVE_ZSTD)
#include <zstd.h>
#endif

namespace yexp {

#if !defined(YEXP_HAVE_ZSTD)
std::unique_ptr<ContentPack> ContentPack::open_wua(const std::string& wua_path, const Log& log) {
    if (log) log("archive " + wua_path + " refused: this build has no zstd (CMake YEXP_ZSTD_DIR)");
    return nullptr;
}
#else
namespace {

constexpr uint64_t kBlock = 64 * 1024;
constexpr size_t kFooter = 144, kRec = 40, kNode = 16, kCacheBlocks = 32;
constexpr uint32_t kMagic = 0x169F52D6u, kVersion = 0x61BF3A01u;

uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
uint32_t be32(const uint8_t* p) { return (uint32_t)be16(p) << 16 | be16(p + 2); }
uint64_t be64(const uint8_t* p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}

bool read_at(int fd, uint64_t off, void* dst, uint64_t n) {
    if (::lseek(fd, (off_t)off, SEEK_SET) != (off_t)off) return false;
    uint64_t done = 0;
    while (done < n) {
        const ssize_t k = ::read(fd, (char*)dst + done, (size_t)std::min<uint64_t>(n - done, 8u << 20));
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return false;
        done += (uint64_t)k;
    }
    return true;
}

// the archive's blocks: one descriptor, a small LRU cache of decoded blocks, one lock (bring-up reader: simple)
struct Wua {
    int fd = -1;
    uint64_t data_off = 0, data_size = 0;
    std::vector<uint8_t> recs;  // raw offset records
    std::mutex m;
    std::list<std::pair<uint64_t, std::vector<uint8_t>>> cache;  // front = most recent
    std::vector<uint8_t> packed;
    ZSTD_DCtx* dctx = nullptr;
    ~Wua() {
        if (dctx) ZSTD_freeDCtx(dctx);
        if (fd >= 0) ::close(fd);
    }
    const std::vector<uint8_t>* block(uint64_t index) {  // under m
        for (auto it = cache.begin(); it != cache.end(); ++it)
            if (it->first == index) {
                cache.splice(cache.begin(), cache, it);
                return &cache.front().second;
            }
        const uint64_t rec = index / 16, sub = index % 16;
        if ((rec + 1) * kRec > recs.size()) return nullptr;
        const uint8_t* r = recs.data() + rec * kRec;
        uint64_t off = be64(r);
        for (uint64_t i = 0; i < sub; i++) off += (uint64_t)be16(r + 8 + 2 * i) + 1;
        const uint64_t size = (uint64_t)be16(r + 8 + 2 * sub) + 1;
        if (off > data_size || size > data_size - off) return nullptr;
        std::vector<uint8_t> out;
        if (cache.size() >= kCacheBlocks) {
            out = std::move(cache.back().second);
            cache.pop_back();
        }
        out.resize(kBlock);
        if (size == kBlock) {
            if (!read_at(fd, data_off + off, out.data(), kBlock)) return nullptr;
        } else {
            packed.resize(size);
            if (!read_at(fd, data_off + off, packed.data(), size)) return nullptr;
            const size_t n = ZSTD_decompressDCtx(dctx, out.data(), kBlock, packed.data(), size);
            if (ZSTD_isError(n) || n != kBlock) return nullptr;
        }
        cache.emplace_front(index, std::move(out));
        return &cache.front().second;
    }
    int64_t read(uint64_t offset, void* dst, uint64_t bytes) {
        std::lock_guard<std::mutex> lk(m);
        uint64_t done = 0;
        while (done < bytes) {
            const uint64_t at = offset + done, index = at / kBlock, in = at % kBlock;
            const std::vector<uint8_t>* b = block(index);
            if (!b) return -1;
            const uint64_t n = std::min(bytes - done, kBlock - in);
            memcpy((uint8_t*)dst + done, b->data() + in, n);
            done += n;
        }
        return (int64_t)done;
    }
};

}  // namespace

std::unique_ptr<ContentPack> ContentPack::open_wua(const std::string& wua_path, const Log& log) {
    auto refuse = [&](const std::string& why) {
        if (log) log("archive " + wua_path + " refused: " + why);
        return std::unique_ptr<ContentPack>();
    };
    auto w = std::make_shared<Wua>();
    w->fd = ::open(wua_path.c_str(), O_RDONLY);
    if (w->fd < 0) return refuse("cannot open");
    const off_t len = ::lseek(w->fd, 0, SEEK_END);
    if (len < (off_t)kFooter) return refuse("too short");
    uint8_t f[kFooter];
    if (!read_at(w->fd, (uint64_t)len - kFooter, f, kFooter)) return refuse("footer read error");
    if (be32(f + 140) != kMagic || be32(f + 136) != kVersion) return refuse("not a ZArchive (magic / version)");
    if (be64(f + 128) != (uint64_t)len) return refuse("size in the footer does not match the file");
    uint64_t sec_off[6], sec_size[6];
    for (int i = 0; i < 6; i++) {
        sec_off[i] = be64(f + 16 * i);
        sec_size[i] = be64(f + 16 * i + 8);
        if (sec_off[i] > (uint64_t)len || sec_size[i] > (uint64_t)len - sec_off[i]) return refuse("section out of range");
    }
    if (sec_size[1] > (256u << 20) || sec_size[2] > (256u << 20) || sec_size[3] > (256u << 20))
        return refuse("index sections too large");
    w->data_off = sec_off[0];
    w->data_size = sec_size[0];
    w->recs.resize(sec_size[1]);
    std::vector<uint8_t> names(sec_size[2]), tree(sec_size[3]);
    if (!read_at(w->fd, sec_off[1], w->recs.data(), w->recs.size()) || !read_at(w->fd, sec_off[2], names.data(), names.size()) ||
        !read_at(w->fd, sec_off[3], tree.data(), tree.size()))
        return refuse("index read error");
    const size_t nodes = tree.size() / kNode;
    if (nodes == 0) return refuse("empty file tree");
    w->dctx = ZSTD_createDCtx();
    if (!w->dctx) return refuse("zstd context");

    auto name_of = [&](uint32_t off, std::string& out) {
        if (off == 0x7FFFFFFFu) return out.clear(), true;
        if (off >= names.size()) return false;
        uint32_t n = names[off] & 0x7F, at = off + 1;
        if (names[off] & 0x80) {
            if (off + 1 >= names.size()) return false;
            n |= (uint32_t)names[off + 1] << 7;
            at = off + 2;
        }
        if ((uint64_t)at + n > names.size()) return false;
        out.assign((const char*)names.data() + at, n);
        return true;
    };
    struct Item {
        std::string path;  // true case, relative to content/
        bool dir;
        uint64_t offset, size;
    };
    std::map<std::string, Item> items;  // lower-cased path -> item, merged over the title folders
    std::string err;
    // walk a directory node; depth-limited, every node visited once per walk
    std::function<bool(uint32_t, const std::string&, int)> walk = [&](uint32_t node, const std::string& prefix, int depth) {
        if (depth > 64 || node >= nodes) return false;
        const uint8_t* d = tree.data() + (size_t)node * kNode;
        const uint32_t first = be32(d + 4), count = be32(d + 8);
        if ((uint64_t)first + count > nodes) return false;
        for (uint32_t i = first; i < first + count; i++) {
            const uint8_t* e = tree.data() + (size_t)i * kNode;
            const uint32_t t = be32(e);
            std::string n;
            if (!name_of(t & 0x7FFFFFFFu, n) || n.empty() || n.find('/') != std::string::npos) return err = "bad name", false;
            const std::string path = prefix.empty() ? n : prefix + "/" + n;
            if (t & 0x80000000u) {
                const uint32_t hi = be32(e + 12);
                const uint64_t off = be32(e + 4) | (uint64_t)(hi & 0xFFFF) << 32;
                const uint64_t size = be32(e + 8) | (uint64_t)(hi & 0xFFFF0000u) << 16;
                items[lower(path)] = {path, false, off, size};
            } else {
                items[lower(path)] = {path, true, 0, 0};
                if (!walk(i, path, depth + 1)) return false;
            }
        }
        return true;
    };
    // title folders at the root, by version (the number after the last "_v"; 0 without one)
    const uint8_t* root = tree.data();
    if (be32(root) & 0x80000000u) return refuse("root is a file");
    std::vector<std::pair<uint32_t, uint32_t>> titles;  // version, content/ node
    std::string title_names;
    {
        const uint32_t first = be32(root + 4), count = be32(root + 8);
        if ((uint64_t)first + count > nodes) return refuse("bad root");
        for (uint32_t i = first; i < first + count; i++) {
            const uint8_t* e = tree.data() + (size_t)i * kNode;
            std::string n;
            if ((be32(e) & 0x80000000u) || !name_of(be32(e) & 0x7FFFFFFFu, n)) continue;
            const uint32_t sf = be32(e + 4), sc = be32(e + 8);
            if ((uint64_t)sf + sc > nodes) return refuse("bad title folder");
            for (uint32_t k = sf; k < sf + sc; k++) {
                const uint8_t* c = tree.data() + (size_t)k * kNode;
                std::string cn;
                if (!(be32(c) & 0x80000000u) && name_of(be32(c) & 0x7FFFFFFFu, cn) && lower(cn) == "content") {
                    const size_t v = n.rfind("_v");
                    titles.push_back({v == std::string::npos ? 0u : (uint32_t)strtoul(n.c_str() + v + 2, nullptr, 10), k});
                    title_names += (title_names.empty() ? "" : ", ") + n;
                }
            }
        }
    }
    if (titles.empty()) return refuse("no <title>/content folder at the root");
    std::stable_sort(titles.begin(), titles.end());
    for (const auto& t : titles)
        if (!walk(t.second, "", 0)) return refuse("damaged file tree" + (err.empty() ? std::string() : ": " + err));

    std::unique_ptr<ContentPack> pack(new ContentPack());
    pack->version_ = 0x5755u;  // "WU": not a pack version
    pack->children_[""];
    for (const auto& [key, it] : items)
        if (it.dir) pack->children_[key];
    uint64_t total = 0;
    for (const auto& [key, it] : items) {
        const size_t slash = it.path.rfind('/');
        const std::string parent = slash == std::string::npos ? std::string() : lower(it.path.substr(0, slash));
        auto p = pack->children_.find(parent);
        if (p == pack->children_.end()) return refuse("entry without a parent: " + it.path);
        p->second.push_back({slash == std::string::npos ? it.path : it.path.substr(slash + 1), it.dir, it.size});
        if (it.dir) {
            pack->dir_count_++;
            continue;
        }
        if (it.offset > UINT64_MAX - it.size) return refuse("file out of range: " + it.path);
        pack->by_name_.emplace(key, (uint32_t)pack->files_.size());
        pack->files_.push_back({0, it.offset, it.size});
        total += it.size;
    }
    for (auto& [dir, v] : pack->children_)
        std::sort(v.begin(), v.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });
    pack->total_ = total;
    pack->reader_ = [w](uint64_t offset, void* dst, uint64_t bytes) { return w->read(offset, dst, bytes); };
    if (log) log("archive " + wua_path + ": title folders " + title_names);
    return pack;
}
#endif

}  // namespace yexp
