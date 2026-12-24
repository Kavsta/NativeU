// nxcpak: read-only content pack (see runtime/content_pack.h).
#include "runtime/content_pack.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

namespace nwii::runtime::cpak {
namespace fs = std::filesystem;
namespace {

uint16_t rd16(const uint8_t* p) { uint16_t v; std::memcpy(&v, p, 2); return v; }
uint32_t rd32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
uint64_t rd64(const uint8_t* p) { uint64_t v; std::memcpy(&v, p, 8); return v; }

bool read_full(int fd, uint64_t off, void* dst, size_t len) {
    if (::lseek(fd, static_cast<off_t>(off), SEEK_SET) == static_cast<off_t>(-1)) return false;
    auto* out = static_cast<uint8_t*>(dst);
    while (len > 0) {
        const ssize_t n = ::read(fd, out, len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        out += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

std::string parent_of(const std::string& folded) {
    const auto cut = folded.rfind('/');
    return cut == std::string::npos ? std::string{} : folded.substr(0, cut);
}
std::string leaf_of(const std::string& path) {
    const auto cut = path.rfind('/');
    return cut == std::string::npos ? path : path.substr(cut + 1);
}

class PackBuf final : public std::streambuf {
public:
    PackBuf(const Pack& pack, uint32_t file) : pack_(pack), file_(file), size_(pack.files()[file].size) {}

protected:
    int_type underflow() override {
        if (gptr() < egptr()) return traits_type::to_int_type(*gptr());
        pos_ = window_end();
        if (pos_ >= size_) return traits_type::eof();
        buf_.resize(kWindow);
        const size_t n = pack_.read(file_, pos_, buf_.data(), std::min<uint64_t>(kWindow, size_ - pos_));
        if (n == 0) return traits_type::eof();
        setg(buf_.data(), buf_.data(), buf_.data() + n);
        return traits_type::to_int_type(*gptr());
    }
    std::streamsize xsgetn(char* s, std::streamsize count) override {
        std::streamsize done = 0;
        while (done < count) {
            if (gptr() < egptr()) {
                const auto take = std::min<std::streamsize>(egptr() - gptr(), count - done);
                std::memcpy(s + done, gptr(), static_cast<size_t>(take));
                gbump(static_cast<int>(take));
                done += take;
                continue;
            }
            const uint64_t at = window_end();
            if (at >= size_) break;
            const auto left = static_cast<uint64_t>(count - done);
            if (left >= kWindow) {
                // large read: straight into the caller's buffer, window emptied at the new position
                const size_t n = pack_.read(file_, at, s + done, static_cast<size_t>(std::min<uint64_t>(left, size_ - at)));
                pos_ = at + n;
                setg(buf_.data(), buf_.data(), buf_.data());
                done += static_cast<std::streamsize>(n);
                if (n == 0) break;
                continue;
            }
            if (traits_type::eq_int_type(underflow(), traits_type::eof())) break;
        }
        return done;
    }
    std::streamsize showmanyc() override {
        const uint64_t at = window_end();
        return at >= size_ ? -1 : static_cast<std::streamsize>(size_ - at);
    }
    pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which) override {
        if (!(which & std::ios_base::in)) return pos_type(off_type(-1));
        const int64_t cur = static_cast<int64_t>(window_end()) - static_cast<int64_t>(egptr() - gptr());
        int64_t base = dir == std::ios_base::beg ? 0 : dir == std::ios_base::cur ? cur : static_cast<int64_t>(size_);
        const int64_t target = base + static_cast<int64_t>(off);
        if (target < 0) return pos_type(off_type(-1));
        return seekpos(pos_type(off_type(target)), which);
    }
    pos_type seekpos(pos_type sp, std::ios_base::openmode which) override {
        if (!(which & std::ios_base::in) || off_type(sp) < 0) return pos_type(off_type(-1));
        const uint64_t target = static_cast<uint64_t>(off_type(sp));
        // inside the current window: move the get pointer only (no read)
        if (eback() != nullptr && target >= pos_ && target < window_end()) {
            setg(eback(), eback() + (target - pos_), egptr());
        } else {
            pos_ = target;
            setg(buf_.data(), buf_.data(), buf_.data());
        }
        return sp;
    }

private:
    static constexpr size_t kWindow = 64 * 1024;
    uint64_t window_end() const { return pos_ + static_cast<uint64_t>(egptr() - eback()); }
    const Pack& pack_;
    uint32_t file_;
    uint64_t size_;
    uint64_t pos_ = 0;  // file offset of eback()
    std::vector<char> buf_;
};

}  // namespace

uint64_t fnv1a64(const void* data, size_t len, uint64_t h) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

std::string fold(std::string_view relative) {
    std::string out;
    out.reserve(relative.size());
    size_t i = 0;
    while (i <= relative.size()) {
        const size_t cut = std::min(relative.find('/', i), relative.size());
        const auto part = relative.substr(i, cut - i);
        if (!part.empty() && part != ".") {
            if (!out.empty()) out += '/';
            for (const char c : part) out += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        }
        i = cut + 1;
    }
    return out;
}

std::unique_ptr<Pack> Pack::open(const fs::path& index, std::string* error) {
    const auto fail = [&](const std::string& why) -> std::unique_ptr<Pack> {
        if (error) *error = why;
        return nullptr;
    };
    const int ifd = ::open(index.string().c_str(), O_RDONLY);
    if (ifd < 0) return fail("cannot open " + index.string());
    struct stat st {};
    std::vector<uint8_t> bytes;
    if (::fstat(ifd, &st) == 0 && st.st_size >= static_cast<off_t>(kHeaderBytes) && st.st_size < (512ll << 20)) {
        bytes.resize(static_cast<size_t>(st.st_size));
        if (!read_full(ifd, 0, bytes.data(), bytes.size())) bytes.clear();
    }
    ::close(ifd);
    if (bytes.size() < kHeaderBytes || std::memcmp(bytes.data(), kMagic, 8) != 0) return fail("not a content pack index");
    const uint8_t* h = bytes.data();
    const uint32_t version = rd32(h + 8), nfiles = rd32(h + 12), ndirs = rd32(h + 16), nparts = rd32(h + 20);
    const uint32_t strtab = rd32(h + 28);
    const uint64_t total = rd64(h + 32), sum = rd64(h + 40);
    if (version != kVersion) return fail("index version " + std::to_string(version));
    const uint64_t need = kHeaderBytes + uint64_t(nparts) * kPartBytes + uint64_t(nfiles) * kFileBytes +
                          uint64_t(ndirs) * kDirBytes + strtab;
    if (need != bytes.size()) return fail("index size mismatch (truncated copy?)");
    if (fnv1a64(h + kHeaderBytes, bytes.size() - kHeaderBytes) != sum) return fail("index checksum mismatch");
    if (nparts == 0 || nparts > 1000) return fail("bad part count");
    std::unique_ptr<Pack> pk(new Pack);
    pk->index_ = index;
    pk->total_ = total;
    const uint8_t* p = h + kHeaderBytes;
    const uint8_t* files_at = p + size_t(nparts) * kPartBytes;
    const uint8_t* dirs_at = files_at + size_t(nfiles) * kFileBytes;
    const char* str = reinterpret_cast<const char*>(dirs_at + size_t(ndirs) * kDirBytes);
    // parts: open once, size must match (an interrupted copy is refused, the loose files serve instead)
    for (uint32_t i = 0; i < nparts; ++i) {
        Part part;
        part.size = rd64(p + size_t(i) * kPartBytes);
        char suffix[8];
        std::snprintf(suffix, sizeof suffix, ".%03u", i);
        const std::string name = index.string() + suffix;
        part.fd = ::open(name.c_str(), O_RDONLY);
        if (part.fd < 0) return fail("cannot open part " + name);
        pk->parts_.push_back(part);  // closed by ~Pack from here on
        struct stat ps {};
        if (::fstat(part.fd, &ps) != 0 || static_cast<uint64_t>(ps.st_size) != part.size)
            return fail("part " + name + " has the wrong size (interrupted copy?)");
    }
    const auto name_at = [&](uint32_t off, uint16_t len, std::string& out) {
        if (uint64_t(off) + len > strtab) return false;
        out.assign(str + off, len);
        return true;
    };
    pk->nodes_.reserve(size_t(nfiles) + ndirs + 1);
    pk->nodes_.emplace(std::string{}, Node{true, 0, kNoFile});
    pk->dir_children_[std::string{}];
    std::map<std::string, std::string> true_dirs;  // folded -> true case
    for (uint32_t i = 0; i < ndirs; ++i) {
        const uint8_t* d = dirs_at + size_t(i) * kDirBytes;
        std::string name;
        if (!name_at(rd32(d), rd16(d + 4), name) || name.empty()) return fail("bad dir entry");
        true_dirs.emplace(fold(name), name);
    }
    pk->files_.resize(nfiles);
    for (uint32_t i = 0; i < nfiles; ++i) {
        const uint8_t* f = files_at + size_t(i) * kFileBytes;
        FileEntry& e = pk->files_[i];
        if (!name_at(rd32(f), rd16(f + 4), e.name) || e.name.empty()) return fail("bad file entry");
        e.part = rd16(f + 6);
        e.offset = rd64(f + 8);
        e.size = rd64(f + 16);
        std::memcpy(e.sha256.data(), f + 24, 32);
        // nxreview: no wrap-around (offset + size past 2^64 passed the old sum check)
        if (e.part >= nparts || e.offset > pk->parts_[e.part].size || e.size > pk->parts_[e.part].size - e.offset)
            return fail("file outside its part: " + e.name);
        // parent directories are implied even if the dir table missed one
        for (std::string dir = parent_of(e.name); !dir.empty(); dir = parent_of(dir)) true_dirs.emplace(fold(dir), dir);
    }
    for (const auto& [folded, real] : true_dirs) {
        pk->nodes_.emplace(folded, Node{true, 0, kNoFile});
        pk->dir_children_[folded];
    }
    for (const auto& [folded, real] : true_dirs)
        pk->dir_children_[parent_of(folded)].push_back(Child{leaf_of(real), true, 0});
    for (uint32_t i = 0; i < nfiles; ++i) {
        const FileEntry& e = pk->files_[i];
        std::string folded = fold(e.name);
        if (!pk->nodes_.emplace(folded, Node{false, e.size, i}).second) return fail("duplicate path " + e.name);
        pk->dir_children_[parent_of(folded)].push_back(Child{leaf_of(e.name), false, e.size});
    }
    for (auto& [dir, kids] : pk->dir_children_)
        std::sort(kids.begin(), kids.end(), [](const Child& a, const Child& b) { return a.name < b.name; });
    return pk;
}

Pack::~Pack() {
    for (auto& part : parts_)
        if (part.fd >= 0) ::close(part.fd);
}

std::optional<Node> Pack::find(std::string_view relative, std::string* canonical) const {
    const std::string key = fold(relative);
    {
        std::lock_guard lock(mu_);
        ++stats_.lookups;
    }
    const auto it = nodes_.find(key);
    if (it == nodes_.end()) return std::nullopt;
    if (canonical) {
        if (!it->second.is_dir) {
            *canonical = files_[it->second.file].name;
        } else {
            // rebuild the true-case dir path from the children tables
            std::string out, walk;
            size_t i = 0;
            while (i < key.size()) {
                const size_t cut = std::min(key.find('/', i), key.size());
                const std::string comp = key.substr(i, cut - i);
                const auto& kids = dir_children_.at(walk);
                std::string real = comp;
                for (const auto& c : kids)
                    if (c.is_dir && fold(c.name) == comp) { real = c.name; break; }
                if (!out.empty()) out += '/';
                out += real;
                walk = walk.empty() ? comp : walk + "/" + comp;
                i = cut + 1;
            }
            *canonical = out;
        }
    }
    return it->second;
}

Miss Pack::miss_reason(std::string_view relative) const {
    const std::string key = fold(relative);
    for (size_t cut = key.find('/'); cut != std::string::npos; cut = key.find('/', cut + 1)) {
        const auto it = nodes_.find(key.substr(0, cut));
        if (it == nodes_.end()) return Miss::NotFound;
        if (!it->second.is_dir) return Miss::NotDir;
    }
    return Miss::NotFound;
}

const std::vector<Child>* Pack::list(std::string_view relative) const {
    const auto it = dir_children_.find(fold(relative));
    return it == dir_children_.end() ? nullptr : &it->second;
}

size_t Pack::read(uint32_t file, uint64_t offset, void* dst, size_t len) const {
    if (file >= files_.size()) return 0;
    const FileEntry& e = files_[file];
    if (offset >= e.size || len == 0) return 0;
    len = static_cast<size_t>(std::min<uint64_t>(len, e.size - offset));
    std::lock_guard lock(mu_);
    ++stats_.reads;
    if (!read_full(parts_[e.part].fd, e.offset + offset, dst, len)) {
        ++stats_.errors;
        return 0;
    }
    stats_.bytes += len;
    return len;
}

std::unique_ptr<std::streambuf> Pack::open_stream(uint32_t file) const {
    if (file >= files_.size()) return nullptr;
    return std::make_unique<PackBuf>(*this, file);
}

Pack::Stats Pack::stats() const {
    std::lock_guard lock(mu_);
    return stats_;
}

// ---- registry
namespace {
std::mutex g_mu;
std::unordered_map<std::string, std::shared_ptr<Pack>>& registry() {
    static auto* m = new std::unordered_map<std::string, std::shared_ptr<Pack>>;  // never destroyed (shutdown order)
    return *m;
}
}  // namespace

std::shared_ptr<Pack> attach(const std::string& content_root, const fs::path& title_root) {
    std::shared_ptr<Pack> pack;
    fs::path index = title_root / "content.cpak";
    const char* env = std::getenv("NWIIU_FS_CPAK");
    bool wanted = !(env && std::strcmp(env, "0") == 0);
    if (wanted && env && env[0] && std::strcmp(env, "1") != 0) index = env;
    if (wanted) {
        struct stat st {};
        if (::stat(index.string().c_str(), &st) == 0) {
            std::string error;
            pack = Pack::open(index, &error);
            if (pack) {
                std::fprintf(stderr, "cpak: %s: %zu files, %zu dirs, %zu parts, %llu bytes (content served from the pack)\n",
                             index.string().c_str(), pack->files().size(), pack->dir_count(), pack->part_count(),
                             static_cast<unsigned long long>(pack->total_bytes()));
            } else {
                std::fprintf(stderr, "cpak: %s refused: %s (loose content/ files are used)\n", index.string().c_str(),
                             error.c_str());
            }
        }
    }
    set_for_root(content_root, pack);
    return pack;
}

Pack* for_root(const std::string& content_root) {
    std::lock_guard lock(g_mu);
    auto& m = registry();
    if (m.empty()) return nullptr;
    const auto it = m.find(content_root);
    return it == m.end() ? nullptr : it->second.get();
}

void set_for_root(const std::string& content_root, std::shared_ptr<Pack> pack) {
    std::lock_guard lock(g_mu);
    if (pack) registry()[content_root] = std::move(pack);
    else registry().erase(content_root);
}

}  // namespace nwii::runtime::cpak
