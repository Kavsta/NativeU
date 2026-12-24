// nxpak (single-file shader set): synthetic data only.
#include "runtime/msl_convert.h"
#include "runtime/nxpak.h"
#include "runtime/zcache.h"
#include "test_support.h"

#include <unistd.h>

#include <cstring>
#include <map>
#include <fstream>
#include <thread>
#include <atomic>
#include <random>

namespace {
using namespace nwii::runtime;
namespace fs = std::filesystem;

fs::path fresh_dir(const char* name) {
    auto d = fs::temp_directory_path() / (std::string("nwiiu_nxpak_") + name + "_" + std::to_string(::getpid()));
    fs::remove_all(d);
    fs::create_directories(d);
    return d;
}
void write_raw(const fs::path& p, const std::vector<uint8_t>& b) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
}
std::vector<uint8_t> blob(size_t n, uint32_t seed, bool compressible) {
    std::mt19937 rng(seed);
    std::vector<uint8_t> v(n);
    for (auto& b : v) b = compressible ? uint8_t("abcd"[rng() % 4]) : uint8_t(rng());
    return v;
}
std::vector<uint8_t> slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

struct Set {
    fs::path base;
    std::map<std::string, std::vector<uint8_t>> files;
};
Set make_set(const char* name) {
    Set s;
    s.base = fresh_dir(name);
    s.files["dksh_fc/aaaa.vert.dksh"] = blob(5000, 1, true);
    s.files["dksh_fc/aaaa.frag.dksh"] = blob(777, 2, true);
    s.files["dksh_fc/zz.comp.dksh"] = blob(40000, 3, false);  // incompressible: stays raw even in zstd mode
    s.files["shcache_fc/tr/00112233445566778899aabbccddeeff.nwtr"] = blob(12000, 4, true);
    s.files["shcache_fc/src/x.nwsrc"] = blob(1, 5, true);
    s.files["shcache_fc/empty.bin"] = {};
    for (const auto& [k, v] : s.files) write_raw(s.base / k, v);
    write_raw(s.base / "shcache_fc/.DS_Store", blob(10, 6, true));  // skipped
    return s;
}

void test_pack_both_methods() {
    for (const bool z : {true, false}) {
        auto s = make_set(z ? "z" : "r");
        nxpak::PackOptions o;
        o.zstd = z;
        o.level = 3;
        const auto out = s.base / "shaders.nxpak";
        const auto r = nxpak::pack_dirs(s.base, {"dksh_fc", "shcache_fc"}, out, o);
        test::require(r.ok && r.files == s.files.size(), "pack ok, .DS_Store skipped");
        auto rd = nxpak::Reader::open(out);
        test::require(rd && rd->count() == s.files.size(), "reader opens");
        for (const auto& [k, v] : s.files) {
            const auto* e = rd->find(k);
            test::require(e != nullptr, "key found: " + k);
            std::vector<uint8_t> got;
            test::require(rd->read(*e, got, true) && got == v, "bytes equal: " + k);
            if (v.size() > 10) {
                std::vector<uint8_t> part(7);
                test::require(rd->read_range(*e, 3, 7, part.data()) &&
                                  std::memcmp(part.data(), v.data() + 3, 7) == 0, "range read: " + k);
                test::require(!rd->read_range(*e, v.size() - 3, 7, part.data()), "range past end refused");
            }
        }
        test::require(z == (rd->find("dksh_fc/aaaa.vert.dksh")->method == nxpak::kZstd), "method byte per mode");
        test::require(rd->find("dksh_fc/zz.comp.dksh")->method == nxpak::kRaw, "incompressible stays raw");
        test::require(rd->find("dksh_fc/nope") == nullptr && rd->find("") == nullptr && rd->find("zzzz") == nullptr, "misses");
        if (z) test::require(r.file_bytes < r.raw_bytes, "zstd pack is smaller");
        test::require(nxpak::verify_pack(out) == 0, "verify clean");
        const auto dest = s.base / "unp";
        test::require(nxpak::unpack_to(out, dest) == int64_t(s.files.size()), "unpack count");
        for (const auto& [k, v] : s.files) test::require(slurp(dest / k) == v, "unpacked equal: " + k);
        fs::remove_all(s.base);
    }
}

void test_aligned_raw() {
    auto s = make_set("al");
    nxpak::PackOptions o;
    o.zstd = false;
    o.align = 4096;
    const auto out = s.base / "p.nxpak";
    test::require(nxpak::pack_dirs(s.base, {"dksh_fc"}, out, o).ok, "pack aligned");
    auto rd = nxpak::Reader::open(out);
    test::require(rd != nullptr, "open aligned");
    for (size_t i = 0; i < rd->count(); ++i) test::require(rd->entry(i).off % 4096 == 0, "raw blob 4 KiB aligned");
    fs::remove_all(s.base);
}

void test_damage_and_truncation() {
    auto s = make_set("dm");
    const auto out = s.base / "p.nxpak";
    test::require(nxpak::pack_dirs(s.base, {"dksh_fc", "shcache_fc"}, out, {}).ok, "pack");
    auto bytes = slurp(out);
    // truncated copy (SD copy cut short): refused
    auto cut = bytes;
    cut.resize(cut.size() - 5);
    write_raw(s.base / "cut.nxpak", cut);
    test::require(nxpak::Reader::open(s.base / "cut.nxpak") == nullptr, "truncated pack refused");
    // bad magic / not a pack
    auto bad = bytes;
    bad[0] ^= 1;
    write_raw(s.base / "bad.nxpak", bad);
    test::require(nxpak::Reader::open(s.base / "bad.nxpak") == nullptr, "bad magic refused");
    test::require(nxpak::Reader::open(s.base / "missing.nxpak") == nullptr, "missing file");
    // flipped byte in the last blob: verify reports it, a hash-checked read refuses it
    auto flip = bytes;
    flip[flip.size() - 2] ^= 0x55;
    write_raw(s.base / "flip.nxpak", flip);
    test::require(nxpak::verify_pack(s.base / "flip.nxpak") >= 1, "verify finds the damaged entry");
    fs::remove_all(s.base);
}

void test_xxh64_vectors() {
    // known XXH64 (seed 0) values
    test::require(nxpak::xxh64("", 0) == 0xEF46DB3751D8E999ull, "xxh64 empty");
    test::require(nxpak::xxh64("a", 1) == 0xD24EC4F1A98C6E5Bull, "xxh64 'a'");
    test::require(nxpak::xxh64("abc", 3) == 0x44BC2CF5AD770999ull, "xxh64 'abc'");
}

void test_runtime_lookup_and_fallback() {
    auto s = make_set("rt");
    const auto out = s.base / "shaders.nxpak";
    test::require(nxpak::pack_dirs(s.base, {"dksh_fc", "shcache_fc"}, out, {}).ok, "pack");
    nxpak::set_global_for_test(nxpak::Reader::open(out));
    const fs::path cache = s.base / "shcache_fc";
    const auto tr = cache / "tr/00112233445566778899aabbccddeeff.nwtr";
    const auto want = s.files["shcache_fc/tr/00112233445566778899aabbccddeeff.nwtr"];
    fs::remove(tr);  // only the pack holds it now
    test::require(nxpak::has_path(tr), "path in pack");
    std::vector<uint8_t> got;
    test::require(zcache::read_entry(cache, tr, got) && got == want, "zcache read_entry served from the pack");
    // not in the pack, only loose (a NEW cache entry written after shipping): fallback to the loose file
    const auto loose = cache / "tr/ffffffffffffffffffffffffffffffff.nwtr";
    write_raw(loose, blob(100, 9, true));
    test::require(!nxpak::has_path(loose), "new entry not in pack");
    test::require(zcache::read_entry(cache, loose, got) && got == slurp(loose), "loose fallback");
    test::require(!zcache::read_entry(cache, cache / "tr/nothere.nwtr", got), "absent everywhere is a miss");
    // path outside the pack root is never looked up
    test::require(!nxpak::has_path(fs::temp_directory_path() / "elsewhere"), "outside root");
    // writing a NEW entry stays a loose file
    const std::vector<uint8_t> fresh = blob(300, 11, true);
    const auto wr = cache / "st/00000000000000000000000000000001.nwst";
    test::require(zcache::write_entry(cache, wr, fresh) && fs::exists(wr), "new entries are loose files");
    nxpak::set_global_for_test(nullptr);
    fs::remove_all(s.base);
}

void test_zstd_store_from_pack_via_msl() {
    auto base = fresh_dir("msl");
    std::string text;
    for (int i = 0; i < 300; ++i) text += "float4 v" + std::to_string(i) + " = float4(1.0);\n";
    setenv("NWIIU_SHADER_CACHE_ZSTD", "0", 1);
    test::require(msl::store_cached(base / "shcache_fc", "metal-test", text), "msl store");
    const auto out = base / "shaders.nxpak";
    test::require(nxpak::pack_dirs(base, {"shcache_fc"}, out, {}).ok, "pack msl");
    fs::remove_all(base / "shcache_fc");
    nxpak::set_global_for_test(nxpak::Reader::open(out));
    const auto got = msl::load_cached(base / "shcache_fc", "metal-test");
    test::require(got && *got == text, "msl entry loaded from the pack with no loose file");
    nxpak::set_global_for_test(nullptr);
    fs::remove_all(base);
}

// REPACK layout: the pack base holds symlinks named dksh_fc / shcache_fc pointing at the real set dirs elsewhere.
// Keys must use the link names (what the runtime looks up), never the resolved target path.
void test_symlinked_stage_keys() {
    auto root = fresh_dir("stage");
    const auto real = root / "m2" / "dksh_nx2";
    write_raw(real / "abcd.frag.dksh", blob(3000, 9, true));
    write_raw(root / "m2" / "shcache_nx2" / "tr" / "ff.nwtr", blob(2000, 10, true));
    const auto stage = root / "nxpak" / "stage";
    fs::create_directories(stage);
    fs::create_directory_symlink(real, stage / "dksh_fc");
    fs::create_directory_symlink(root / "m2" / "shcache_nx2", stage / "shcache_fc");
    const auto out = root / "shaders.nxpak";
    const auto r = nxpak::pack_dirs(stage, {"dksh_fc", "shcache_fc/tr"}, out, {});
    test::require(r.ok, "pack through symlinked stage dirs");
    auto rd = nxpak::Reader::open(out);
    test::require(rd && rd->count() == 2, "two entries");
    test::require(rd->key_of(0) == "dksh_fc/abcd.frag.dksh", "key uses the link name, not ../../m2/dksh_nx2");
    test::require(rd->key_of(1) == "shcache_fc/tr/ff.nwtr", "nested key uses the link name");
    test::require(rd->find("dksh_fc/abcd.frag.dksh") != nullptr, "runtime-style lookup hits");
    fs::remove_all(root);
}

}  // namespace

// nxprewarm: descriptor reads (NWIIU_NX_PAK_FDREAD=1) return the same bytes as stdio reads, also from several threads
// at once (the prewarm workers), and the reader counters count every read.
void test_fdread_concurrent() {
    test::require(nxpak::fd_read_requested("1") && !nxpak::fd_read_requested("0") && !nxpak::fd_read_requested(nullptr),
                  "FDREAD word parse");
    for (const bool z : {false, true}) {
        auto s = make_set(z ? "fdz" : "fdr");
        nxpak::PackOptions o;
        o.zstd = z;
        o.level = 3;
        const auto out = s.base / "shaders.nxpak";
        test::require(nxpak::pack_dirs(s.base, {"dksh_fc", "shcache_fc"}, out, o).ok, "pack for fd reads");
        for (const char* word : {"1", "0"}) {
            ::setenv("NWIIU_NX_PAK_FDREAD", word, 1);
            auto rd = nxpak::Reader::open(out);
            ::unsetenv("NWIIU_NX_PAK_FDREAD");
            test::require(rd != nullptr, "open with FDREAD word");
            std::atomic<int> bad{0};
            std::vector<std::thread> pool;
            for (int t = 0; t < 4; ++t) {
                pool.emplace_back([&] {
                    for (int round = 0; round < 20; ++round) {
                        for (const auto& [k, v] : s.files) {
                            const auto* e = rd->find(k);
                            std::vector<uint8_t> got;
                            if (!e || !rd->read(*e, got, true) || got != v) bad.fetch_add(1);
                            if (v.size() > 10 && e) {
                                std::vector<uint8_t> part(7);
                                if (!rd->read_range(*e, 3, 7, part.data()) ||
                                    std::memcmp(part.data(), v.data() + 3, 7) != 0) bad.fetch_add(1);
                            }
                        }
                    }
                });
            }
            for (auto& t : pool) t.join();
            test::require(bad.load() == 0, std::string("concurrent reads equal (FDREAD=") + word + ")");
            const auto st = rd->stats();
            test::require(st.reads >= 4 * 20 * s.files.size() && st.hits >= 4 * 20 * (s.files.size() - 1),
                          "reader counters count the reads");
            test::require(st.read_max_us <= st.read_us, "slowest read within the total");
        }
        fs::remove_all(s.base);
    }
}

int main() {
    test_fdread_concurrent();
    test_xxh64_vectors();
    test_pack_both_methods();
    test_aligned_raw();
    test_damage_and_truncation();
    test_runtime_lookup_and_fallback();
    test_zstd_store_from_pack_via_msl();
    test_symlinked_stage_keys();
    std::puts("nxpak_test: ok");
    return 0;
}
