#include "runtime/thread_cpu.h"
#include "runtime/thread_role.h"
#include "runtime/fs_replace.h"
#include "runtime/zcache.h"
#include "runtime/nxpak.h"

#include <zdict.h>
#include <zstd.h>

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <thread>

namespace nwii::runtime::zcache {
namespace {

void put32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
void put64(uint8_t* p, uint64_t v) { std::memcpy(p, &v, 8); }
uint32_t get32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
uint64_t get64(const uint8_t* p) { uint64_t v; std::memcpy(&v, p, 8); return v; }

std::string hex8(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "%08x", v);
    return b;
}

bool read_all(const std::filesystem::path& p, std::vector<uint8_t>& out) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto size = in.tellg();
    if (size < 0) return false;
    out.resize(static_cast<size_t>(size));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(out.data()), size);
    return static_cast<bool>(in);
}

struct Ctx {
    ZSTD_CCtx* c = ZSTD_createCCtx();
    ZSTD_DCtx* d = ZSTD_createDCtx();
    ~Ctx() { ZSTD_freeCCtx(c); ZSTD_freeDCtx(d); }
};
Ctx& ctx() {
    thread_local Ctx c;
    return c;
}

}  // namespace

bool is_packed(std::span<const uint8_t> b) {
    return b.size() >= 4 && get32(b.data()) == kMagic;
}

bool write_enabled() {
    const char* v = std::getenv("NWIIU_SHADER_CACHE_ZSTD");
    return v != nullptr && v[0] == '1';
}

int level_from_env() {
    const char* v = std::getenv("NWIIU_SHADER_CACHE_ZSTD_LEVEL");
    const int l = v != nullptr ? std::atoi(v) : 3;
    return std::clamp(l <= 0 ? 3 : l, 1, 19);
}

struct Codec::Impl {
    std::filesystem::path dir;
    std::map<uint32_t, std::vector<uint8_t>> dict_bytes;
    std::map<uint32_t, ZSTD_DDict*> ddicts;
    std::mutex mu;
    std::map<std::pair<uint32_t, int>, ZSTD_CDict*> cdicts;
    ~Impl() {
        for (auto& [id, d] : ddicts) ZSTD_freeDDict(d);
        for (auto& [k, c] : cdicts) ZSTD_freeCDict(c);
    }
};

Codec::Codec(const std::filesystem::path& dir) : impl_(std::make_unique<Impl>()) {
    impl_->dir = dir;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (name.size() != 6 + 8 + 4 || name.compare(0, 6, "zdict.") != 0 ||
            name.compare(14, 4, ".bin") != 0) continue;
        std::vector<uint8_t> bytes;
        if (!read_all(it->path(), bytes) || bytes.empty()) continue;
        const uint32_t id = ZDICT_getDictID(bytes.data(), bytes.size());
        if (id == 0) continue;
        auto* dd = ZSTD_createDDict(bytes.data(), bytes.size());
        if (dd == nullptr) continue;
        impl_->dict_bytes[id] = std::move(bytes);
        impl_->ddicts[id] = dd;
    }
    std::ifstream cur(dir / "zdict.current");
    std::string text;
    if (cur >> text) {
        const uint32_t id = static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, 16));
        if (impl_->ddicts.count(id) != 0) current_id_ = id;
    }
}

Codec::~Codec() = default;

size_t Codec::dict_count() const { return impl_->ddicts.size(); }

std::vector<uint8_t> Codec::pack(std::span<const uint8_t> raw, int level, bool use_dict) const {
    if (level <= 0) level = level_from_env();
    const uint32_t id = use_dict ? current_id_ : 0;
    ZSTD_CDict* cd = nullptr;
    if (id != 0) {
        std::lock_guard lock(impl_->mu);
        auto& slot = impl_->cdicts[{id, level}];
        if (slot == nullptr) {
            const auto& b = impl_->dict_bytes.at(id);
            slot = ZSTD_createCDict(b.data(), b.size(), level);
        }
        cd = slot;
    }
    std::vector<uint8_t> out(kHeader + ZSTD_compressBound(raw.size()));
    auto& c = ctx();
    ZSTD_CCtx_reset(c.c, ZSTD_reset_session_and_parameters);
    ZSTD_CCtx_setParameter(c.c, ZSTD_c_compressionLevel, level);
    ZSTD_CCtx_setParameter(c.c, ZSTD_c_checksumFlag, 1);
    ZSTD_CCtx_setParameter(c.c, ZSTD_c_contentSizeFlag, 1);
    if (cd != nullptr) ZSTD_CCtx_refCDict(c.c, cd);
    const size_t n = ZSTD_compress2(c.c, out.data() + kHeader, out.size() - kHeader,
                                    raw.data(), raw.size());
    if (ZSTD_isError(n)) return {};
    out.resize(kHeader + n);
    put32(out.data(), kMagic);
    put32(out.data() + 4, 1);
    put32(out.data() + 8, cd != nullptr ? id : 0);
    put32(out.data() + 12, 0);
    put64(out.data() + 16, raw.size());
    return out;
}

Codec::Status Codec::unpack(std::span<const uint8_t> file, std::vector<uint8_t>& out) const {
    out.clear();
    if (!is_packed(file)) return Status::not_packed;
    if (file.size() < kHeader || get32(file.data() + 4) != 1) return Status::damaged;
    const uint32_t id = get32(file.data() + 8);
    const uint64_t raw = get64(file.data() + 16);
    if (raw > kMaxRaw) return Status::damaged;
    const ZSTD_DDict* dd = nullptr;
    if (id != 0) {
        const auto it = impl_->ddicts.find(id);
        if (it == impl_->ddicts.end()) return Status::missing_dict;
        dd = it->second;
    }
    out.resize(static_cast<size_t>(raw));
    auto& c = ctx();
    const size_t n = dd != nullptr
        ? ZSTD_decompress_usingDDict(c.d, out.data(), out.size(), file.data() + kHeader,
                                     file.size() - kHeader, dd)
        : ZSTD_decompressDCtx(c.d, out.data(), out.size(), file.data() + kHeader,
                              file.size() - kHeader);
    if (ZSTD_isError(n) || n != raw) {
        out.clear();
        return Status::damaged;
    }
    return Status::ok;
}

uint32_t Codec::train(const std::filesystem::path& dir,
                      const std::vector<std::vector<uint8_t>>& samples, size_t dict_size) {
    std::vector<uint8_t> all;
    std::vector<size_t> sizes;
    for (const auto& s : samples) {
        if (s.empty()) continue;
        all.insert(all.end(), s.begin(), s.end());
        sizes.push_back(s.size());
    }
    if (sizes.size() < 8 || dict_size < 1024) return 0;
    std::vector<uint8_t> dict(dict_size);
    const size_t n = ZDICT_trainFromBuffer(dict.data(), dict.size(), all.data(), sizes.data(),
                                           static_cast<unsigned>(sizes.size()));
    if (ZDICT_isError(n)) return 0;
    dict.resize(n);
    const uint32_t id = ZDICT_getDictID(dict.data(), dict.size());
    if (id == 0) return 0;
    return write_atomic(dir / ("zdict." + hex8(id) + ".bin"), dict) ? id : 0;
}

bool Codec::set_current(const std::filesystem::path& dir, uint32_t id) {
    const std::string s = hex8(id) + "\n";
    return write_atomic(dir / "zdict.current", std::vector<uint8_t>(s.begin(), s.end()));
}

Codec& codec_for(const std::filesystem::path& dir) {
    static std::mutex mu;
    static std::map<std::filesystem::path, Codec*> codecs;
    std::lock_guard lock(mu);
    auto& slot = codecs[dir];
    if (slot == nullptr) slot = new Codec(dir);
    return *slot;
}

bool write_atomic(const std::filesystem::path& p, const std::vector<uint8_t>& bytes) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    static std::atomic<uint64_t> counter{0};
    auto tmp = p;
    tmp += ".tmp" + std::to_string(::getpid()) + "_" + std::to_string(counter.fetch_add(1));
    bool ok = false;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (out) {
            out.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
            ok = static_cast<bool>(out.flush());
        }
    }
    if (ok) {
        ::nwii::runtime::fsx::replace(tmp, p, ec);
        ok = !ec;
    }
    if (!ok) std::filesystem::remove(tmp, ec);
    return ok;
}

bool read_entry(const std::filesystem::path& cache_dir, const std::filesystem::path& file,
                std::vector<uint8_t>& out) {
    std::vector<uint8_t> bytes;
    // nxpak (shaders.nxpak next to the cache dir): shipped read-only set first, loose files are the fallback.
    if (!nxpak::read_path(file, bytes) && !read_all(file, bytes)) return false;
    if (!is_packed(bytes)) {
        out = std::move(bytes);
        return true;
    }
    std::vector<uint8_t> raw;
    if (codec_for(cache_dir).unpack(bytes, raw) != Codec::Status::ok) return false;
    out = std::move(raw);
    return true;
}

bool write_entry(const std::filesystem::path& cache_dir, const std::filesystem::path& file,
                 const std::vector<uint8_t>& raw) {
    if (write_enabled()) {
        const auto packed = codec_for(cache_dir).pack(raw);
        if (!packed.empty() && packed.size() < raw.size()) return write_atomic(file, packed);
    }
    return write_atomic(file, raw);
}

namespace {

bool entry_name(const std::string& n) {
    for (const char* ext : {".nwtr", ".nwst", ".nwsrc", ".nwcm", ".nwmsl"}) {
        const size_t l = std::strlen(ext);
        if (n.size() > l && n.compare(n.size() - l, l, ext) == 0) return true;
    }
    return false;
}

}  // namespace

PackStats pack_tree(const std::filesystem::path& dir, int level, bool unpack, unsigned threads) {
    std::vector<std::filesystem::path> files;
    for (const char* sub : {"tr", "st", "src", "msl"}) {
        std::error_code ec;
        for (std::filesystem::directory_iterator it(dir / sub, ec), end; !ec && it != end;
             it.increment(ec)) {
            if (it->is_regular_file() && entry_name(it->path().filename().string()))
                files.push_back(it->path());
        }
    }
    Codec codec(dir);
    PackStats total;
    std::mutex mu;
    std::atomic<size_t> next{0};
    if (threads == 0) threads = ::nwii::runtime::threadrole::host_cores();  // nxslow: 0 on the Switch
    const auto worker = [&] {
        PackStats s;
        for (size_t i; (i = next.fetch_add(1)) < files.size();) {
            ++s.files;
            std::vector<uint8_t> bytes, raw;
            if (!read_all(files[i], bytes)) { ++s.failed; continue; }
            s.bytes_in += bytes.size();
            std::vector<uint8_t> want;
            if (is_packed(bytes)) {
                if (codec.unpack(bytes, raw) != Codec::Status::ok) { ++s.failed; s.bytes_out += bytes.size(); continue; }
                if (!unpack && get32(bytes.data() + 8) == codec.current_dict_id()) {
                    ++s.already;
                    s.bytes_out += bytes.size();
                    continue;
                }
            } else {
                raw = std::move(bytes);
            }
            if (unpack) {
                want = raw;
            } else {
                want = codec.pack(raw, level);
                std::vector<uint8_t> check;
                if (want.empty() || codec.unpack(want, check) != Codec::Status::ok || check != raw ||
                    want.size() >= raw.size()) {
                    // not smaller or not verified: keep as plain
                    want = raw;
                }
            }
            if (!write_atomic(files[i], want)) { ++s.failed; s.bytes_out += raw.size(); continue; }
            ++s.packed;
            s.bytes_out += want.size();
        }
        std::lock_guard lock(mu);
        total.files += s.files; total.packed += s.packed; total.already += s.already;
        total.failed += s.failed; total.bytes_in += s.bytes_in; total.bytes_out += s.bytes_out;
    };
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t) pool.emplace_back([&worker] { ::nwii::runtime::threadrole::apply(::nwii::runtime::threadrole::Role::worker); worker(); ::nwii::runtime::thrcensus::beat(true); });
    for (auto& t : pool) t.join();
    return total;
}

uint32_t train_tree(const std::filesystem::path& dir, size_t dict_size, size_t max_files) {
    Codec codec(dir);
    std::vector<std::vector<uint8_t>> samples;
    for (const char* sub : {"tr", "st", "src", "msl"}) {
        std::vector<std::filesystem::path> names;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(dir / sub, ec), end; !ec && it != end;
             it.increment(ec)) {
            if (it->is_regular_file() && entry_name(it->path().filename().string()))
                names.push_back(it->path());
        }
        std::sort(names.begin(), names.end());
        const size_t step = std::max<size_t>(1, names.size() / std::max<size_t>(1, max_files));
        for (size_t i = 0; i < names.size(); i += step) {
            std::vector<uint8_t> bytes, raw;
            if (!read_all(names[i], bytes)) continue;
            if (is_packed(bytes)) {
                if (codec.unpack(bytes, raw) != Codec::Status::ok) continue;
            } else {
                raw = std::move(bytes);
            }
            // a dictionary learns from the head of an entry; cap huge ones
            if (raw.size() > (256u << 10)) raw.resize(256u << 10);
            samples.push_back(std::move(raw));
        }
    }
    const uint32_t id = Codec::train(dir, samples, dict_size);
    if (id != 0) Codec::set_current(dir, id);
    return id;
}

}  // namespace nwii::runtime::zcache
