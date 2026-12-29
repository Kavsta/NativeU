// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) content pack reader: yexp_cpak.h
#include "yexp_cpak.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace yexp {
namespace {

constexpr size_t kHeader = 64, kPartRec = 16, kFileRec = 56, kDirRec = 8;
constexpr uint64_t kMaxIndex = 64u << 20;

uint16_t u16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
uint32_t u32(const uint8_t* p) { return (uint32_t)u16(p) | (uint32_t)u16(p + 2) << 16; }
uint64_t u64(const uint8_t* p) { return (uint64_t)u32(p) | (uint64_t)u32(p + 4) << 32; }

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}

int open_ro(const std::string& path) {
#ifdef _WIN32
    return _open(path.c_str(), _O_RDONLY | _O_BINARY);
#else
    return ::open(path.c_str(), O_RDONLY);
#endif
}
void close_fd(int fd) {
#ifdef _WIN32
    _close(fd);
#else
    ::close(fd);
#endif
}
int64_t seek_fd(int fd, int64_t off, int whence) {
#ifdef _WIN32
    return _lseeki64(fd, off, whence);
#else
    return (int64_t)::lseek(fd, (off_t)off, whence);
#endif
}
// up to `bytes` from the current position; short only at end of file; -1 on error
int64_t read_fd(int fd, void* dst, uint64_t bytes) {
    uint64_t done = 0;
    while (done < bytes) {
        const unsigned want = (unsigned)std::min<uint64_t>(bytes - done, 8u << 20);
#ifdef _WIN32
        const int n = _read(fd, (char*)dst + done, want);
#else
        const ssize_t n = ::read(fd, (char*)dst + done, want);
#endif
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return -1;
        if (n == 0) break;
        done += (uint64_t)n;
    }
    return (int64_t)done;
}

std::string part_name(const std::string& index, uint32_t i) {
    std::string n = std::to_string(i);
    while (n.size() < 3) n.insert(0, 1, '0');
    return index + "." + n;
}

}  // namespace

ContentPack::~ContentPack() {
    reader_ = nullptr;  // (pmcs-exp) the archive's state goes with it
    for (auto& p : parts_)
        if (p && p->fd >= 0) close_fd(p->fd);
}

std::unique_ptr<ContentPack> ContentPack::open(const std::string& index_path, bool open_parts, const Log& log) {
    auto refuse = [&](const std::string& why) {
        if (log) log("content pack " + index_path + " refused: " + why);
        return std::unique_ptr<ContentPack>();
    };
    const int fd = open_ro(index_path);
    if (fd < 0) return refuse("cannot open the index");
    const int64_t len = seek_fd(fd, 0, SEEK_END);
    if (len < (int64_t)kHeader || (uint64_t)len > kMaxIndex || seek_fd(fd, 0, SEEK_SET) != 0) {
        close_fd(fd);
        return refuse("index too short or too long");
    }
    std::vector<uint8_t> data((size_t)len);
    const int64_t got = read_fd(fd, data.data(), data.size());
    close_fd(fd);
    if (got != len) return refuse("index read error");

    const uint8_t* h = data.data();
    if (memcmp(h, "NXCPAK01", 8) != 0) return refuse("bad magic");
    std::unique_ptr<ContentPack> pack(new ContentPack());
    pack->version_ = u32(h + 8);
    if (pack->version_ != 1)
        return refuse("version " + std::to_string(pack->version_) + " is not supported (this build reads version 1, raw)");
    const uint32_t nfiles = u32(h + 12), ndirs = u32(h + 16), nparts = u32(h + 20), sbytes = u32(h + 28);
    pack->align_ = u32(h + 24);
    pack->total_ = u64(h + 32);
    const uint64_t want = kHeader + (uint64_t)nparts * kPartRec + (uint64_t)nfiles * kFileRec + (uint64_t)ndirs * kDirRec + sbytes;
    if (want != (uint64_t)len) return refuse("index truncated or damaged (size does not match its header)");
    if (nparts > 1000) return refuse("too many parts");
    uint64_t sum = 0xcbf29ce484222325ull;
    for (size_t i = kHeader; i < data.size(); i++) sum = (sum ^ data[i]) * 0x100000001b3ull;
    if (sum != u64(h + 40)) return refuse("checksum mismatch");

    const uint8_t* prec = h + kHeader;
    const uint8_t* frec = prec + (size_t)nparts * kPartRec;
    const uint8_t* drec = frec + (size_t)nfiles * kFileRec;
    const char* strtab = (const char*)(drec + (size_t)ndirs * kDirRec);
    for (uint32_t i = 0; i < nparts; i++) {
        auto part = std::make_unique<Part>();
        part->size = u64(prec + i * kPartRec);
        pack->parts_.push_back(std::move(part));
    }
    auto name_at = [&](const uint8_t* rec, std::string& out) {
        const uint32_t off = u32(rec), n = u16(rec + 4);
        if (n == 0 || off > sbytes || n > sbytes - off) return false;
        out.assign(strtab + off, n);
        return out.front() != '/' && out.back() != '/' && out.find('\0') == std::string::npos;
    };
    // the entry of `path` in its parent directory; false when the parent is not a directory of the index
    auto add_child = [&](const std::string& path, bool dir, uint64_t size) {
        const size_t slash = path.rfind('/');
        const std::string parent = slash == std::string::npos ? std::string() : lower(path.substr(0, slash));
        auto it = pack->children_.find(parent);
        if (it == pack->children_.end()) return false;
        it->second.push_back({slash == std::string::npos ? path : path.substr(slash + 1), dir, size});
        return true;
    };

    pack->children_[""];
    std::vector<std::string> dir_names(ndirs);
    for (uint32_t i = 0; i < ndirs; i++) {
        if (!name_at(drec + i * kDirRec, dir_names[i])) return refuse("bad directory name");
        if (!pack->children_.emplace(lower(dir_names[i]), std::vector<Entry>()).second) return refuse("duplicate directory");
    }
    for (const std::string& d : dir_names)
        if (!add_child(d, true, 0)) return refuse("directory without a parent: " + d);
    pack->dir_count_ = ndirs;

    uint64_t total = 0;
    pack->files_.reserve(nfiles);
    pack->by_name_.reserve(nfiles);
    for (uint32_t i = 0; i < nfiles; i++) {
        const uint8_t* r = frec + (size_t)i * kFileRec;
        std::string name;
        if (!name_at(r, name)) return refuse("bad file name");
        const File f{u16(r + 6), u64(r + 8), u64(r + 16)};
        if (f.part >= nparts || f.offset > pack->parts_[f.part]->size || f.size > pack->parts_[f.part]->size - f.offset)
            return refuse("file outside its part: " + name);
        const std::string key = lower(name);
        if (pack->children_.count(key) || !pack->by_name_.emplace(key, i).second) return refuse("duplicate name: " + name);
        if (!add_child(name, false, f.size)) return refuse("file without a parent directory: " + name);
        total += f.size;
        pack->files_.push_back(f);
    }
    if (total != pack->total_) return refuse("total size mismatch");
    for (auto& [dir, v] : pack->children_)
        std::sort(v.begin(), v.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });

    if (open_parts) {
        for (uint32_t i = 0; i < nparts; i++) {
            const std::string name = part_name(index_path, i);
            Part& part = *pack->parts_[i];
            part.fd = open_ro(name);
            if (part.fd < 0) return refuse("missing part " + name);
            const int64_t size = seek_fd(part.fd, 0, SEEK_END);
            if (size < 0 || (uint64_t)size != part.size) return refuse("wrong size of part " + name);
        }
    }
    return pack;
}

bool ContentPack::stat(const std::string& rel, Info& out) const {
    const std::string key = lower(rel);
    if (auto it = by_name_.find(key); it != by_name_.end()) {
        out = {false, files_[it->second].size, it->second};
        return true;
    }
    if (children_.count(key)) {
        out = {true, 0, 0};
        return true;
    }
    return false;
}

int64_t ContentPack::read(uint32_t file, uint64_t offset, void* dst, uint64_t bytes) {
    if (file >= files_.size()) return -1;
    const File& f = files_[file];
    if (offset >= f.size) return 0;
    bytes = std::min(bytes, f.size - offset);
    if (reader_) {  // (pmcs-exp) a .wua archive (hle/yexp_wua.cpp)
        const int64_t n = reader_(f.offset + offset, dst, bytes);
        return n == (int64_t)bytes ? n : -1;
    }
    Part& part = *parts_[f.part];
    std::lock_guard<std::mutex> lk(part.m);
    if (part.fd < 0 || seek_fd(part.fd, (int64_t)(f.offset + offset), SEEK_SET) < 0) return -1;
    const int64_t n = read_fd(part.fd, dst, bytes);
    return n == (int64_t)bytes ? n : -1;  // a short part is an error, not an end of file
}

bool ContentPack::list(const std::string& rel, std::vector<Entry>& out) const {
    auto it = children_.find(lower(rel));
    if (it == children_.end()) return false;
    out = it->second;
    return true;
}

}  // namespace yexp
