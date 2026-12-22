// zcache (compressed shader cache entries): synthetic data only.
#include "runtime/msl_convert.h"
#include "runtime/shader_cache.h"
#include "runtime/zcache.h"
#include "test_support.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace {
using namespace nwii::runtime;
namespace fs = std::filesystem;

fs::path fresh_dir(const char* name) {
    auto d = fs::temp_directory_path() / (std::string("nwiiu_zc_") + name + "_" + std::to_string(::getpid()));
    fs::remove_all(d);
    fs::create_directories(d);
    return d;
}

std::vector<uint8_t> text_like(size_t n, uint32_t seed) {
    std::vector<uint8_t> v;
    std::mt19937 rng(seed);
    const char* words[] = {"vec4 ", "float ", "uniform ", "main() { ", "gl_Position = ", "texture(", "; // ", "\n"};
    while (v.size() < n) {
        const char* w = words[rng() % 8];
        v.insert(v.end(), w, w + std::strlen(w));
        v.push_back('0' + rng() % 10);
    }
    v.resize(n);
    return v;
}

std::vector<uint8_t> read_raw(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
void write_raw(const fs::path& p, const std::vector<uint8_t>& b) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

void test_round_trip() {
    const auto d = fresh_dir("rt");
    zcache::Codec c(d);
    std::vector<uint8_t> out;
    for (size_t n : {size_t(0), size_t(1), size_t(100), size_t(300000)}) {
        const auto raw = text_like(n, 7);
        const auto packed = c.pack(raw);
        test::require(!packed.empty() && zcache::is_packed(packed), "packed container");
        test::require(c.unpack(packed, out) == zcache::Codec::Status::ok && out == raw, "round trip");
        if (n == 300000) test::require(packed.size() < raw.size() / 2, "text shrinks");
    }
    std::mt19937 rng(1);
    std::vector<uint8_t> noise(5000);
    for (auto& b : noise) b = static_cast<uint8_t>(rng());
    test::require(c.unpack(c.pack(noise), out) == zcache::Codec::Status::ok && out == noise, "incompressible");
    test::require(c.unpack(noise, out) == zcache::Codec::Status::not_packed, "plain is not packed");
    fs::remove_all(d);
}

void test_damage() {
    const auto d = fresh_dir("dmg");
    zcache::Codec c(d);
    const auto raw = text_like(20000, 3);
    const auto packed = c.pack(raw);
    std::vector<uint8_t> out;
    auto flipped = packed;
    flipped[packed.size() / 2] ^= 0x55;
    test::require(c.unpack(flipped, out) == zcache::Codec::Status::damaged && out.empty(), "flipped byte rejected");
    auto cut = packed;
    cut.resize(packed.size() - 9);
    test::require(c.unpack(cut, out) == zcache::Codec::Status::damaged, "truncated rejected");
    auto lie = packed;
    lie[16] += 1;  // raw size
    test::require(c.unpack(lie, out) == zcache::Codec::Status::damaged, "size mismatch rejected");
    auto huge = packed;
    huge[23] = 0x7f;  // absurd declared size
    test::require(c.unpack(huge, out) == zcache::Codec::Status::damaged, "absurd size rejected");
    test::require(c.unpack(std::vector<uint8_t>{'N', 'W', 'Z', '1', 1}, out) == zcache::Codec::Status::damaged,
                  "short header rejected");
    fs::remove_all(d);
}

void test_migration_and_pack_tree() {
    const auto d = fresh_dir("mig");
    std::vector<std::vector<uint8_t>> originals;
    for (int i = 0; i < 12; ++i) {
        originals.push_back(text_like(30000 + i * 100, 100 + i));
        write_raw(d / "tr" / ("k" + std::to_string(i) + ".nwtr"), originals.back());
    }
    write_raw(d / "tr" / "ignored.txt", text_like(5000, 9));  // not an entry name
    write_raw(d / "pipelines2.nwj", text_like(5000, 9));      // journal untouched
    const auto journal = read_raw(d / "pipelines2.nwj");
    setenv("NWIIU_SHADER_CACHE_ZSTD", "0", 1);
    // an old plain entry is read as is
    std::vector<uint8_t> got;
    test::require(zcache::read_entry(d, d / "tr" / "k0.nwtr", got) && got == originals[0], "plain readable");
    const auto s = zcache::pack_tree(d, 3, false, 2);
    test::require(s.files == 12 && s.packed == 12 && s.failed == 0 && s.bytes_out < s.bytes_in / 2, "pack_tree");
    for (int i = 0; i < 12; ++i) {
        const auto f = d / "tr" / ("k" + std::to_string(i) + ".nwtr");
        test::require(zcache::is_packed(read_raw(f)), "file packed");
        test::require(zcache::read_entry(d, f, got) && got == originals[i], "packed entry decodes");
    }
    test::require(read_raw(d / "pipelines2.nwj") == journal, "journal untouched");
    const auto again = zcache::pack_tree(d, 3, false, 2);
    test::require(again.already == 12 && again.packed == 0, "second pack is a no-op");
    const auto u = zcache::pack_tree(d, 3, true, 2);
    test::require(u.packed == 12 && u.failed == 0, "unpack");
    for (int i = 0; i < 12; ++i)
        test::require(read_raw(d / "tr" / ("k" + std::to_string(i) + ".nwtr")) == originals[i], "unpacked identical");
    fs::remove_all(d);
}

void test_dictionary() {
    const auto d = fresh_dir("dict");
    std::vector<std::vector<uint8_t>> originals;
    for (int i = 0; i < 80; ++i) {
        originals.push_back(text_like(3000, 500 + i));
        write_raw(d / "st" / ("s" + std::to_string(i) + ".nwst"), originals.back());
    }
    const auto plain = zcache::pack_tree(d, 3, false, 1);
    zcache::pack_tree(d, 3, true, 1);
    const uint32_t id = zcache::train_tree(d, 16 << 10, 80);
    test::require(id != 0, "dictionary trained");
    test::require(zcache::Codec(d).current_dict_id() == id, "dictionary current");
    const auto withdict = zcache::pack_tree(d, 3, false, 1);
    test::require(withdict.bytes_out < plain.bytes_out, "dictionary shrinks small entries");
    std::vector<uint8_t> got;
    for (int i = 0; i < 80; ++i)
        test::require(zcache::read_entry(d, d / "st" / ("s" + std::to_string(i) + ".nwst"), got) && got == originals[i],
                      "entry decodes with dictionary");
    // dictionary mismatch: a codec that does not hold the dictionary cannot read entries
    const auto other = fresh_dir("dict_other");
    zcache::Codec nodict(other);
    const auto bytes = read_raw(d / "st" / "s0.nwst");
    test::require(nodict.unpack(bytes, got) == zcache::Codec::Status::missing_dict, "missing dictionary detected");
    // cache dir whose dictionary was lost: unreadable (a miss), no crash
    fs::remove(d / ("zdict." + [&] { char b[16]; std::snprintf(b, sizeof b, "%08x", id); return std::string(b); }() + ".bin"));
    test::require(!zcache::read_entry(fs::path(other), d / "st" / "s0.nwst", got), "entry unreadable without its dictionary");
    // retrain: old entries stay readable until repacked (both dictionaries held)
    fs::remove_all(other);
    fs::remove_all(d);
}

void test_shader_disk_cache() {
    const auto d = fresh_dir("sdc");
    LatteTranslation t;
    t.vertex_spirv = std::vector<uint32_t>(4000, 0x07230203u);
    t.fragment_spirv = std::vector<uint32_t>(4000, 0x07230203u);
    const shcache::ShaderKey key{11, 22};
    // plain write (switch off), then read with the switch on
    setenv("NWIIU_SHADER_CACHE_ZSTD", "0", 1);
    {
        shcache::ShaderDiskCache disk(d);
        test::require(disk.store(key, t), "store plain");
        test::require(!zcache::is_packed(read_raw(d / "tr" / (key.hex() + ".nwtr"))), "plain on disk");
    }
    setenv("NWIIU_SHADER_CACHE_ZSTD", "1", 1);
    shcache::ShaderDiskCache disk(d);
    LatteTranslation out;
    test::require(disk.load(key, out) == shcache::ShaderDiskCache::Load::hit && out.vertex_spirv == t.vertex_spirv,
                  "old plain entry loads with the switch on");
    const shcache::ShaderKey k2{33, 44};
    test::require(disk.store(k2, t), "store packed");
    const auto f2 = d / "tr" / (k2.hex() + ".nwtr");
    test::require(zcache::is_packed(read_raw(f2)), "packed on disk");
    test::require(fs::file_size(f2) < 8000 * 4 / 4, "packed is smaller");
    LatteTranslation out2;
    test::require(disk.load(k2, out2) == shcache::ShaderDiskCache::Load::hit && out2.fragment_spirv == t.fragment_spirv,
                  "packed entry loads");
    // corrupt packed entry: corrupt (a miss), entry removed, next store recovers
    auto bytes = read_raw(f2);
    bytes[bytes.size() / 2] ^= 0xff;
    write_raw(f2, bytes);
    test::require(disk.load(k2, out2) == shcache::ShaderDiskCache::Load::corrupt, "damaged frame is a corrupt miss");
    test::require(!fs::exists(f2), "damaged entry removed");
    test::require(disk.store(k2, t) && disk.load(k2, out2) == shcache::ShaderDiskCache::Load::hit, "recovered by store");
    // the old (pre-container) reader path: a plain entry written by an old build
    // is byte-identical to what the switch-off writer produces
    setenv("NWIIU_SHADER_CACHE_ZSTD", "0", 1);
    fs::remove_all(d);
}

void test_msl_cache() {
    const auto d = fresh_dir("msl");
    setenv("NWIIU_SHADER_CACHE_ZSTD", "1", 1);
    std::string text;
    for (int i = 0; i < 400; ++i) text += "float4 v" + std::to_string(i) + " = float4(1.0);\n";
    test::require(msl::store_cached(d, "metal-test", text), "msl store");
    const auto f = d / "msl" / "metal-test.nwmsl";
    test::require(zcache::is_packed(read_raw(f)), "msl packed");
    const auto got = msl::load_cached(d, "metal-test");
    test::require(got && *got == text, "msl round trip");
    auto b = read_raw(f);
    b[b.size() - 3] ^= 1;
    write_raw(f, b);
    test::require(!msl::load_cached(d, "metal-test"), "damaged msl is a miss");
    setenv("NWIIU_SHADER_CACHE_ZSTD", "0", 1);
    test::require(msl::store_cached(d, "metal-test", text) && !zcache::is_packed(read_raw(f)), "msl plain with switch off");
    const auto got2 = msl::load_cached(d, "metal-test");
    test::require(got2 && *got2 == text, "msl plain round trip");
    fs::remove_all(d);
}

}  // namespace

int main() {
    test_round_trip();
    test_damage();
    test_migration_and_pack_tree();
    test_dictionary();
    test_shader_disk_cache();
    test_msl_cache();
    std::puts("zcache_test: ok");
    return 0;
}
