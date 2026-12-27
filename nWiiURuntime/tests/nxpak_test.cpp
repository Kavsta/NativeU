// nxpak (single-file shader set): synthetic data only.
#include "runtime/dksh_info.h"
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

// A minimal DKSH: header at 0, one program header inside the control section asking `scratch` bytes per warp.
std::vector<uint8_t> fake_dksh(uint32_t scratch) {
    std::vector<uint8_t> f(512, 0);
    const uint32_t hdr[6] = {0x48534B44u, 24, 256, 256, 32, 1};  // magic, header_sz, control_sz, code_sz, programs_off, n
    std::memcpy(f.data(), hdr, sizeof hdr);
    std::memcpy(f.data() + 32 + 20, &scratch, 4);
    return f;
}

void test_dksh_scratch() {
    const auto f = fake_dksh(6656);
    const auto i = dksh::parse(f.data(), f.size());
    test::require(i.ok && i.scratch == 6656 && i.code_size == 256, "parse scratch");
    test::require(!dksh::parse(f.data(), 10).ok, "short DKSH refused");
    test::require(dksh::queue_scratch_bytes(0) == 0x2000, "pack without the meta entry: safe floor");
    test::require(dksh::queue_scratch_bytes(100) == 2048, "never below the deko3d default");
    test::require(dksh::queue_scratch_bytes(6656) == 6656, "pack max");
    test::require(dksh::queue_scratch_bytes(3000) == 3072, "rounded to 0x200");
    test::require(dksh::queue_scratch_bytes(0xffffffffu) == 0x10000, "garbage capped");

    const auto base = fresh_dir("scratch");
    write_raw(base / "dksh_fc" / "a.frag.dksh", fake_dksh(2560));
    write_raw(base / "dksh_fc" / "b.vert.dksh", fake_dksh(6656));
    write_raw(base / "dksh_fc" / "c.vert.dksh", fake_dksh(0));
    const auto out = base / "p.nxpak";
    test::require(nxpak::pack_dirs(base, {"dksh_fc"}, out, {}).ok, "pack dksh");
    auto rd = nxpak::Reader::open(out);
    test::require(rd != nullptr && nxpak::pack_scratch(*rd) == 6656, "pack records the max scratch request");
    test::require(nxpak::verify_pack(out) == 0, "meta entry verifies");
    // no DKSH -> no meta entry
    write_raw(base / "shcache_fc" / "x.nwtr", blob(64, 1, false));
    test::require(nxpak::pack_dirs(base, {"shcache_fc"}, out, {}).ok, "pack cache only");
    rd = nxpak::Reader::open(out);
    test::require(rd != nullptr && rd->count() == 1 && nxpak::pack_scratch(*rd) == 0, "no DKSH, no meta");
    // nxrswview: nx_dksh_build --rsw-fold leaves a marker; the pack records meta/rsw_fold instead of it
    test::require(rd != nullptr && !nxpak::pack_rsw_fold(*rd), "no marker, no rsw_fold record");
    write_raw(base / "dksh_fc" / nxpak::kRswFoldMarker, blob(1, 1, false));
    test::require(nxpak::pack_dirs(base, {"dksh_fc"}, out, {}).ok, "pack with the fold marker");
    rd = nxpak::Reader::open(out);
    test::require(rd != nullptr && nxpak::pack_rsw_fold(*rd), "meta/rsw_fold recorded");
    test::require(rd != nullptr && !rd->find(std::string("dksh_fc/") + nxpak::kRswFoldMarker), "marker not packed");
    fs::remove_all(base);
}

// nxpredgate: every pred_table.tsv under the packed dirs becomes ONE entry meta/pred_table (lines merged, sorted,
// duplicates once); the per-dir files are not packed under their own names.
void test_pred_table_meta() {
    const auto base = fresh_dir("predtab");
    const std::string a = "00000000000000aa\t0\t4168\ti\tge\t00000002\tpred1_0\n";
    const std::string b = "00000000000000bb\t0\t4304\tf\teq\t3f800000\tpred2_0\n";
    write_raw(base / "dksh_fc" / "a.frag.dksh", fake_dksh(0));
    const std::string ba = b + a;
    write_raw(base / "dksh_fc" / "pred_table.tsv", std::vector<uint8_t>(ba.begin(), ba.end()));
    write_raw(base / "dksh_spv" / "pred_table.tsv", std::vector<uint8_t>(a.begin(), a.end()));
    const auto out = base / "p.nxpak";
    test::require(nxpak::pack_dirs(base, {"dksh_fc", "dksh_spv"}, out, {}).ok, "pack with tables");
    auto rd = nxpak::Reader::open(out);
    test::require(rd != nullptr, "open");
    test::require(rd->find("dksh_fc/pred_table.tsv") == nullptr && rd->find("dksh_spv/pred_table.tsv") == nullptr,
                  "per-dir tables not packed");
    test::require(nxpak::pack_text(*rd, nxpak::kPredTableKey) == a + b, "merged, sorted, once");
    test::require(nxpak::verify_pack(out) == 0, "verifies");
    // the variant list merges the same way, into its own entry
    const std::string va = "00000000000000aa\t10\n";
    write_raw(base / "dksh_fc" / "pred_variants.tsv", std::vector<uint8_t>(va.begin(), va.end()));
    write_raw(base / "dksh_spv" / "pred_variants.tsv", std::vector<uint8_t>(va.begin(), va.end()));
    test::require(nxpak::pack_dirs(base, {"dksh_fc", "dksh_spv"}, out, {}).ok, "pack with variants");
    rd = nxpak::Reader::open(out);
    test::require(rd && nxpak::pack_text(*rd, nxpak::kPredVariantsKey) == va &&
                      nxpak::pack_text(*rd, nxpak::kPredTableKey) == a + b && !rd->find("dksh_fc/pred_variants.tsv"),
                  "variants merged");
    fs::remove(base / "dksh_fc" / "pred_variants.tsv");
    fs::remove(base / "dksh_spv" / "pred_variants.tsv");
    // no table file -> no entry, empty text
    fs::remove(base / "dksh_fc" / "pred_table.tsv");
    fs::remove(base / "dksh_spv" / "pred_table.tsv");
    test::require(nxpak::pack_dirs(base, {"dksh_fc"}, out, {}).ok, "pack without");
    rd = nxpak::Reader::open(out);
    test::require(rd && rd->find(nxpak::kPredTableKey) == nullptr && nxpak::pack_text(*rd, nxpak::kPredTableKey).empty(),
                  "no table, no entry");
    fs::remove_all(base);
}

// nxhwalpha: alpha_hw.tsv -> meta/alpha_hw; a pack with the record is refused without NWIIU_NX_HW_ALPHA.
void test_alpha_hw_record() {
    const auto base = fresh_dir("alphahw");
    write_raw(base / "dksh_fc" / "a.frag.dksh", fake_dksh(0));
    const std::string t1 = "# alpha_hw 1\n0123456789abcdef\t80\t0\n", t2 = "fedcba9876543210\t96\t1";
    write_raw(base / "dksh_fc" / "alpha_hw.tsv", {t1.begin(), t1.end()});
    write_raw(base / "spv" / "alpha_hw.tsv", {t2.begin(), t2.end()});
    const auto hw = base / "hw.nxpak";
    test::require(nxpak::pack_dirs(base, {"dksh_fc", "spv"}, hw, {}).ok, "pack with alpha_hw.tsv");
    auto rd = nxpak::Reader::open(hw);
    test::require(rd != nullptr, "open hw pack");
    test::require(rd->find(nxpak::kAlphaHwKey) != nullptr, "meta/alpha_hw present");
    test::require(rd->find("dksh_fc/alpha_hw.tsv") == nullptr && rd->find("spv/alpha_hw.tsv") == nullptr,
                  "the tsv files themselves are not packed");
    test::require(nxpak::pack_alpha_hw(*rd) == t1 + t2 + "\n", "both files merged, newline-terminated");
    test::require(nxpak::verify_pack(hw) == 0, "verifies");
    // default pack (no record)
    fs::remove(base / "dksh_fc" / "alpha_hw.tsv");
    fs::remove_all(base / "spv");
    const auto def = base / "shaders.nxpak";
    test::require(nxpak::pack_dirs(base, {"dksh_fc"}, def, {}).ok, "pack default");
    rd = nxpak::Reader::open(def);
    test::require(rd && rd->find(nxpak::kAlphaHwKey) == nullptr && nxpak::pack_alpha_hw(*rd).empty(), "no record");
    // word parse
    test::require(!nxpak::hw_alpha_word_on(nullptr) && !nxpak::hw_alpha_word_on("0") &&
                      !nxpak::hw_alpha_word_on("2") && nxpak::hw_alpha_word_on("1") &&
                      nxpak::hw_alpha_word_on("verify"),
                  "word values");
    std::string note;
    auto r = nxpak::open_checked(hw, def, "1", &note);
    test::require(r && r->find(nxpak::kAlphaHwKey) && note.empty(), "word on: the alpha-hw pack is used");
    r = nxpak::open_checked(hw, def, nullptr, &note);
    test::require(r && r->find(nxpak::kAlphaHwKey) == nullptr && r->file_size() == fs::file_size(def),
                  "word off: refused, default pack loaded");
    test::require(note.find("refused") != std::string::npos, "refusal note");
    note.clear();
    r = nxpak::open_checked(def, def, nullptr, &note);
    test::require(r && note.empty(), "a pack without the record is never refused");
    note.clear();
    r = nxpak::open_checked(hw, hw, "0", &note);
    test::require(!r && !note.empty(), "the record in the default pack itself: no pack (loose files)");
    // prof11: an override that does not open falls back to the default pack
    note.clear();
    r = nxpak::open_checked(base / "absent.nxpak", def, nullptr, &note);
    test::require(r && r->file_size() == fs::file_size(def) && note.find("missing") != std::string::npos,
                  "missing override: default pack");
    const auto cut = base / "cut.nxpak";
    fs::copy_file(def, cut);
    fs::resize_file(cut, fs::file_size(cut) - 1);
    note.clear();
    r = nxpak::open_checked(cut, def, "1", &note);
    test::require(r && r->file_size() == fs::file_size(def) && !note.empty(), "truncated override: default pack");
    note.clear();
    r = nxpak::open_checked(base / "absent.nxpak", hw, nullptr, &note);
    test::require(!r && note.find("no usable default") != std::string::npos,
                  "missing override never loads an alpha-hw default without the word");
    fs::remove_all(base);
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

// sopack: pack_layers copies layer entries verbatim (renamed by prefix), later layers / dirs replace same keys, and the
// meta records merge (scratch max, table lines union, alpha_hw concatenation, rsw_fold).
void test_layers() {
    const auto base = fresh_dir("layers");
    // layer A: two DKSH (scratch 2560), a cache file, a pred table, the rsw marker
    write_raw(base / "a" / "dksh_fc" / "x.frag.dksh", fake_dksh(2560));
    write_raw(base / "a" / "dksh_fc" / "y.vert.dksh", fake_dksh(512));
    write_raw(base / "a" / "shcache_fc" / "tr" / "k.nwtr", blob(9000, 7, true));
    const std::string ta = "00000000000000aa\t0\t1\ti\tge\t0\tp\n";
    write_raw(base / "a" / "dksh_fc" / "pred_table.tsv", {ta.begin(), ta.end()});
    write_raw(base / "a" / "dksh_fc" / nxpak::kRswFoldMarker, blob(1, 1, false));
    const auto pa = base / "a.nxpak";
    nxpak::PackOptions o;
    o.level = 3;
    test::require(nxpak::pack_dirs(base / "a", {"dksh_fc", "shcache_fc"}, pa, o).ok, "layer A packed");
    // layer B: replaces y (scratch 6656), adds an alpha_hw record and a spv
    write_raw(base / "b" / "dksh_fc" / "y.vert.dksh", fake_dksh(6656));
    const std::string hb = "0123456789abcdef\t80\t0\n";
    write_raw(base / "b" / "dksh_fc" / "alpha_hw.tsv", {hb.begin(), hb.end()});
    write_raw(base / "b" / "spv" / "s.spv", blob(300, 8, false));
    const auto pb = base / "b.nxpak";
    test::require(nxpak::pack_dirs(base / "b", {"dksh_fc", "spv"}, pb, o).ok, "layer B packed");
    // dirs: a new spv and a replacement of the cache file
    const auto newtr = blob(100, 9, false);
    write_raw(base / "d" / "spv" / "t.spv", blob(200, 10, false));
    write_raw(base / "d" / "shcache_cg" / "tr" / "k.nwtr", newtr);
    const auto out = base / "out.nxpak";
    const std::vector<nxpak::Layer> layers{{pa, {{"dksh_fc/", "dksh_cg/"}, {"shcache_fc/", "shcache_cg/"}}},
                                           {pb, {{"dksh_fc/", "dksh_cg/"}}}};
    const auto r = nxpak::pack_layers(layers, base / "d", {"spv", "shcache_cg"}, out, o);
    test::require(r.ok, "layered pack ok");
    auto rd = nxpak::Reader::open(out);
    test::require(rd != nullptr && nxpak::verify_pack(out) == 0, "layered pack verifies");
    auto ra = nxpak::Reader::open(pa), rb = nxpak::Reader::open(pb);
    const auto same = [&](const nxpak::Reader& src, const char* from, const char* to) {
        const auto* e = src.find(from);
        const auto* f = rd->find(to);
        std::vector<uint8_t> x, y;
        return e && f && e->method == f->method && e->hash == f->hash && e->stored_len == f->stored_len &&
               src.read_stored(*e, x) && rd->read_stored(*f, y) && x == y;
    };
    test::require(same(*ra, "dksh_fc/x.frag.dksh", "dksh_cg/x.frag.dksh"), "layer entry copied verbatim, renamed");
    test::require(same(*rb, "dksh_fc/y.vert.dksh", "dksh_cg/y.vert.dksh"), "later layer replaces the same key");
    test::require(same(*rb, "spv/s.spv", "spv/s.spv"), "unrenamed layer key kept");
    std::vector<uint8_t> got;
    test::require(rd->read(*rd->find("shcache_cg/tr/k.nwtr"), got, true) && got == newtr, "dir file replaces layer entry");
    test::require(rd->find("spv/t.spv") != nullptr, "dir file added");
    test::require(rd->find("dksh_fc/x.frag.dksh") == nullptr && rd->find("shcache_fc/tr/k.nwtr") == nullptr,
                  "old prefixes gone");
    test::require(nxpak::pack_scratch(*rd) == 6656, "scratch = max of the layers");
    test::require(nxpak::pack_text(*rd, nxpak::kPredTableKey) == ta, "pred table carried");
    test::require(nxpak::pack_text(*rd, nxpak::kAlphaHwKey) == hb, "alpha_hw carried");
    test::require(nxpak::pack_rsw_fold(*rd), "rsw_fold carried");
    test::require(rd->count() == 9, "entries: 2 dksh + tr + 2 spv + scratch + pred + alpha + rsw");
    // no layers == pack_dirs (byte-identical output)
    const auto o1 = base / "o1.nxpak", o2 = base / "o2.nxpak";
    test::require(nxpak::pack_dirs(base / "a", {"dksh_fc"}, o1, o).ok &&
                      nxpak::pack_layers({}, base / "a", {"dksh_fc"}, o2, o).ok && slurp(o1) == slurp(o2),
                  "pack_layers without layers is pack_dirs");
    // drops: a layer's prefix left out (meta records still merge)
    const std::vector<nxpak::Layer> dl{{pa, {}, {"shcache_fc/"}}};
    test::require(nxpak::pack_layers(dl, base / "d", {"spv"}, o2, o).ok, "pack with a drop");
    rd = nxpak::Reader::open(o2);
    test::require(rd && rd->find("shcache_fc/tr/k.nwtr") == nullptr && rd->find("dksh_fc/x.frag.dksh") != nullptr &&
                      nxpak::pack_scratch(*rd) == 2560,
                  "dropped prefix absent, rest kept");
    test::require(!nxpak::pack_layers({{base / "missing.nxpak", {}}}, base / "d", {"spv"}, o2, o).ok,
                  "missing layer refused");
    fs::remove_all(base);
}

// relsize: identical blobs stored once; method 2 (zstd with a pack dictionary), lazy dictionary load, damage handling,
// layers over a dictionary pack.
void test_dedupe_and_dicts() {
    const auto base = fresh_dir("dict");
    // 30 cache entries = one shared incompressible 20 KB body with a few entry-specific bytes: plain zstd gains nothing,
    // a dictionary holding the body shrinks each to a few hundred bytes
    const auto body = blob(20000, 42, false);
    std::map<std::string, std::vector<uint8_t>> files;
    for (int i = 0; i < 30; ++i) {
        auto v = body;
        for (int j = 0; j < 40; ++j) v[size_t(i * 131 + j * 487) % v.size()] ^= uint8_t(i + j + 1);
        char name[64];
        std::snprintf(name, sizeof name, "shcache_fc/tr/%02d.nwtr", i);
        files[name] = v;
    }
    const auto same_dksh = blob(6000, 50, true);
    files["dksh_fc/a.frag.dksh"] = same_dksh;
    files["dksh_fc/b.frag.dksh"] = same_dksh;
    files["dksh_fc/c.frag.dksh"] = same_dksh;
    files["dksh_fc/d.vert.dksh"] = blob(3000, 51, true);
    files["shcache_fc/src/x.nwsrc"] = blob(500, 52, true);
    for (const auto& [k, v] : files) write_raw(base / "in" / k, v);
    nxpak::PackOptions plain;
    plain.level = 3;
    plain.dedupe = false;
    const auto p_plain = base / "plain.nxpak", p_dedupe = base / "dedupe.nxpak", p_dict = base / "dict.nxpak";
    const auto r0 = nxpak::pack_dirs(base / "in", {"dksh_fc", "shcache_fc"}, p_plain, plain);
    test::require(r0.ok && r0.dedup_entries == 0 && r0.dict_entries == 0, "plain pack");
    // dedupe only: still a version-1 pack, two of the three equal DKSH share the first one's blob
    nxpak::PackOptions dd = plain;
    dd.dedupe = true;
    const auto r1 = nxpak::pack_dirs(base / "in", {"dksh_fc", "shcache_fc"}, p_dedupe, dd);
    test::require(r1.ok && r1.dedup_entries == 2 && r1.file_bytes < r0.file_bytes, "dedupe: 2 entries share a blob");
    {
        auto rd = nxpak::Reader::open(p_dedupe);
        test::require(rd && rd->version() == nxpak::kVersion, "dedupe-only pack keeps header version 1");
        const auto* a = rd->find("dksh_fc/a.frag.dksh");
        const auto* b = rd->find("dksh_fc/b.frag.dksh");
        const auto* c = rd->find("dksh_fc/c.frag.dksh");
        test::require(a && b && c && a->off == b->off && b->off == c->off && a->stored_len == c->stored_len, "shared offset");
        test::require(rd->find("dksh_fc/d.vert.dksh")->off != a->off, "different blob, different offset");
        for (const auto& [k, v] : files) {
            std::vector<uint8_t> got;
            test::require(rd->read(*rd->find(k), got, true) && got == v, "dedupe bytes: " + k);
        }
        test::require(nxpak::verify_pack(p_dedupe) == 0, "dedupe pack verifies");
    }
    // dictionary for shcache_fc/*.nwtr
    nxpak::PackOptions od = dd;
    od.dicts.push_back({"shcache_fc/", ".nwtr", body});
    const auto r2 = nxpak::pack_dirs(base / "in", {"dksh_fc", "shcache_fc"}, p_dict, od);
    test::require(r2.ok && r2.dict_entries == 30 && r2.dict_bytes == body.size(), "30 dictionary entries");
    test::require(r2.file_bytes * 4 < r1.file_bytes, "dictionary pack is several times smaller");
    {
        auto rd = nxpak::Reader::open(p_dict);
        test::require(rd && rd->version() == nxpak::kVersionDict, "dictionary pack has header version 2");
        test::require(rd->find("meta/zdict/1") != nullptr && rd->count() == files.size() + 1, "the dictionary is one more entry");
        test::require(rd->stats().dicts_loaded == 0, "dictionary not loaded at open");
        std::vector<uint8_t> got;
        test::require(rd->read(*rd->find("dksh_fc/d.vert.dksh"), got, true) && rd->stats().dicts_loaded == 0,
                      "a plain entry does not load the dictionary");
        const auto* e = rd->find("shcache_fc/tr/07.nwtr");
        test::require(e && e->method == nxpak::kZstdDict && e->dict == 1 && e->stored_len < 2000, "method 2 entry");
        test::require(rd->read(*e, got, true) && got == files["shcache_fc/tr/07.nwtr"], "dictionary entry bytes");
        test::require(rd->stats().dicts_loaded == 1 && rd->stats().dict_bytes == body.size() && rd->stats().dict_decodes == 1,
                      "dictionary loaded on first use");
        std::vector<uint8_t> part(9);
        test::require(rd->read_range(*e, 100, 9, part.data()) &&
                          std::memcmp(part.data(), files["shcache_fc/tr/07.nwtr"].data() + 100, 9) == 0,
                      "range read of a dictionary entry");
        test::require(!nxpak::Reader::is_raw(*e), "dictionary entry is not raw");
        test::require(rd->find("shcache_fc/src/x.nwsrc")->method != nxpak::kZstdDict, "other suffix: no dictionary");
        // concurrent lookups
        std::vector<std::thread> pool;
        std::atomic<int> bad{0};
        for (int t = 0; t < 4; ++t)
            pool.emplace_back([&, t] {
                std::vector<uint8_t> g;
                for (int i = 0; i < 60; ++i) {
                    char name[64];
                    std::snprintf(name, sizeof name, "shcache_fc/tr/%02d.nwtr", (i * 7 + t) % 30);
                    const auto* x = rd->find(name);
                    if (!x || !rd->read(*x, g, true) || g != files[name]) ++bad;
                }
            });
        for (auto& t : pool) t.join();
        test::require(bad == 0 && rd->stats().dicts_loaded == 1, "concurrent dictionary lookups, one load");
        test::require(nxpak::verify_pack(p_dict) == 0, "dictionary pack verifies");
        const auto dest = base / "unp";
        test::require(nxpak::unpack_to(p_dict, dest) == int64_t(rd->count()), "unpack");
        for (const auto& [k, v] : files) test::require(slurp(dest / k) == v, "unpacked equal: " + k);
    }
    // damage: one dictionary entry's stored bytes -> only that lookup fails
    {
        auto rd = nxpak::Reader::open(p_dict);
        const auto e = *rd->find("shcache_fc/tr/11.nwtr");
        const auto dz = *rd->find("meta/zdict/1");
        rd.reset();
        auto bytes = slurp(p_dict);
        auto hit = bytes;
        hit[size_t(e.off + e.stored_len / 2)] ^= 0x33;
        write_raw(base / "hit.nxpak", hit);
        auto rh = nxpak::Reader::open(base / "hit.nxpak");
        std::vector<uint8_t> got;
        test::require(rh && !rh->read(*rh->find("shcache_fc/tr/11.nwtr"), got, true) && got.empty(), "damaged entry fails");
        test::require(rh->read(*rh->find("shcache_fc/tr/12.nwtr"), got, true) && got == files["shcache_fc/tr/12.nwtr"],
                      "its neighbour reads");
        test::require(nxpak::verify_pack(base / "hit.nxpak") == 1, "verify counts the damaged entry");
        // damaged dictionary: every dictionary entry fails (hash check on the dictionary), plain entries still read
        auto hd = bytes;
        hd[size_t(dz.off + dz.stored_len / 2)] ^= 0x33;
        write_raw(base / "hd.nxpak", hd);
        auto rdd = nxpak::Reader::open(base / "hd.nxpak");
        test::require(rdd && !rdd->read(*rdd->find("shcache_fc/tr/03.nwtr"), got, true), "entry of a damaged dictionary fails");
        test::require(!rdd->read(*rdd->find("shcache_fc/tr/04.nwtr"), got, true), "and the next one (no retry storm)");
        test::require(rdd->read(*rdd->find("dksh_fc/a.frag.dksh"), got, true) && got == same_dksh, "plain entries unaffected");
        test::require(nxpak::verify_pack(base / "hd.nxpak") == 31, "verify: 30 entries + the dictionary itself");
        // index rules: method 2 under header version 1, dictionary id 0, unknown method 3
        const size_t idx = nxpak::kHeaderBytes;
        size_t at = 0;
        for (size_t i = 0; i < files.size() + 1; ++i)
            if (bytes[idx + i * nxpak::kIndexEntryBytes + 6] == nxpak::kZstdDict) { at = idx + i * nxpak::kIndexEntryBytes; break; }
        test::require(at != 0, "found a method-2 index entry");
        auto v1 = bytes;
        v1[8] = 1;
        write_raw(base / "v1.nxpak", v1);
        test::require(nxpak::Reader::open(base / "v1.nxpak") == nullptr, "method 2 under version 1 refused");
        auto id0 = bytes;
        id0[at + 7] = 0;
        write_raw(base / "id0.nxpak", id0);
        test::require(nxpak::Reader::open(base / "id0.nxpak") == nullptr, "dictionary id 0 refused");
        auto m3 = bytes;
        m3[at + 6] = 3;
        write_raw(base / "m3.nxpak", m3);
        test::require(nxpak::Reader::open(base / "m3.nxpak") == nullptr, "unknown method refused");
        auto v3 = bytes;
        v3[8] = 3;
        write_raw(base / "v3.nxpak", v3);
        test::require(nxpak::Reader::open(base / "v3.nxpak") == nullptr, "unknown version refused");
        auto nod = bytes;  // dictionary id that the pack does not hold
        nod[at + 7] = 9;
        write_raw(base / "nod.nxpak", nod);
        auto rn = nxpak::Reader::open(base / "nod.nxpak");
        test::require(rn != nullptr, "pack with a dangling dictionary id opens");
        bool failed = false;
        for (size_t i = 0; i < rn->count(); ++i)
            if (rn->entry(i).dict == 9) failed = !rn->read(rn->entry(i), got, true);
        test::require(failed, "its lookup fails");
    }
    // layers over a dictionary pack: entries are re-encoded (the dictionary stays behind), content equal
    {
        nxpak::PackOptions o2;
        o2.level = 3;
        const auto out = base / "layered.nxpak";
        write_raw(base / "extra" / "spv" / "n.spv", blob(400, 60, true));
        const auto r = nxpak::pack_layers({{p_dict, {{"shcache_fc/", "shcache_cg/"}}}}, base / "extra", {"spv"}, out, o2);
        test::require(r.ok && r.dict_entries == 0, "layered pack without dictionaries");
        auto rd = nxpak::Reader::open(out);
        test::require(rd && rd->version() == nxpak::kVersion && rd->find("meta/zdict/1") == nullptr, "layer dictionary not copied");
        std::vector<uint8_t> got;
        for (const auto& [k, v] : files) {
            std::string key = k;
            if (key.rfind("shcache_fc/", 0) == 0) key = "shcache_cg/" + key.substr(11);
            const auto* e = rd->find(key);
            test::require(e && e->method != nxpak::kZstdDict && rd->read(*e, got, true) && got == v, "layered bytes: " + key);
        }
        test::require(rd->find("spv/n.spv") != nullptr, "dir file added");
        // recode_layers + a new dictionary: the plain layer entries become dictionary entries
        nxpak::PackOptions o3 = o2;
        o3.recode_layers = true;
        o3.dicts.push_back({"shcache_cg/", ".nwtr", body});
        const auto out3 = base / "recoded.nxpak";
        const auto r3 = nxpak::pack_layers({{out, {}}}, base / "extra", {}, out3, o3);
        test::require(r3.ok && r3.dict_entries == 30 && r3.file_bytes * 3 < r.file_bytes, "recoded with a dictionary");
        test::require(nxpak::verify_pack(out3) == 0, "recoded pack verifies");
        // without recode_layers the plain entries are copied verbatim even when a dictionary matches
        o3.recode_layers = false;
        const auto r4 = nxpak::pack_layers({{out, {}}}, base / "extra", {}, base / "kept.nxpak", o3);
        test::require(r4.ok && r4.dict_entries == 0, "verbatim layer copy without recode_layers");
    }
    // reserved prefix
    write_raw(base / "res" / "meta" / "zdict" / "1", blob(10, 1, true));
    nxpak::PackOptions o4;
    test::require(!nxpak::pack_dirs(base / "res", {"meta"}, base / "res.nxpak", o4).ok, "meta/zdict/ from a dir refused");
    fs::remove_all(base);
}

int main() {
    test_dedupe_and_dicts();
    test_layers();
    test_alpha_hw_record();
    test_dksh_scratch();
    test_fdread_concurrent();
    test_pred_table_meta();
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
