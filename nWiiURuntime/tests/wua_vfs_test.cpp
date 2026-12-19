// .wua (ZArchive) reader: title selection, update overlay, case-insensitive
// lookup, directory listing, random access across 64 KiB block boundaries,
// seekable streambuf, missing file, corrupt block, integrity hash + negative
// controls. Synthetic data only.
#include "runtime/wua_vfs.h"
#include "test_support.h"
#include "wua_test_util.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <fstream>
#include <istream>
#include <set>

namespace {
using nwii::runtime::wua::Archive;

constexpr const char* kBase = "0005000010143600_v0";
constexpr const char* kOlderUpdate = "0005000e10143600_v16";
constexpr const char* kUpdate = "0005000e10143600_v288";
constexpr const char* kDlc = "0005000c10143600_v3";

void set_option(const char* key, const char* value = nullptr) {
#ifdef _WIN32
    _putenv_s(key, value ? value : "");
#else
    if (value) setenv(key, value, 1);
    else unsetenv(key);
#endif
}

std::string big_a() { return wua_test::pattern(200 * 1024 + 123, 1); }   // 4 blocks
std::string big_b() { return wua_test::pattern(70000, 2); }

std::map<std::string, std::string> sample_files() {
    return {
        {std::string(kBase) + "/content/Cafe/Data.BIN", big_a()},
        {std::string(kBase) + "/content/Cafe/small.txt", "hello"},
        {std::string(kBase) + "/content/Cafe/patched.txt", "old"},
        {std::string(kBase) + "/code/app.rpx", "RPX0"},
        {std::string(kBase) + "/meta/meta.xml", "<x/>"},
        {std::string(kOlderUpdate) + "/content/Cafe/patched.txt", "older update"},
        {std::string(kOlderUpdate) + "/content/Cafe/old-only.bin", "old only"},
        {std::string(kUpdate) + "/content/Cafe/patched.txt", "new!"},
        {std::string(kUpdate) + "/content/Cafe/added.bin", big_b()},
        {std::string(kDlc) + "/content/0010/dlc.bin", "dlc"},
    };
}

std::string read_via_stream(Archive& archive, const std::string& path, uint64_t seek,
                            size_t count) {
    auto buf = archive.open_file(path);
    test::require(buf != nullptr, "open_file " + path);
    std::istream in(buf.get());
    in.seekg(static_cast<std::streamoff>(seek));
    std::string out(count, '\0');
    in.read(out.data(), static_cast<std::streamsize>(count));
    out.resize(static_cast<size_t>(in.gcount()));
    return out;
}

void test_titles_and_layers() {
    using namespace nwii::runtime::wua;
    test::require(parse_title_dir("0005000010143600_v0")->version == 0, "parse v0");
    test::require(parse_title_dir("0005000e10143600_v16")->version == 16, "parse v16");
    test::require(parse_title_dir("0005000e10143600_v16")->title_id == 0x0005000e10143600ull, "id");
    test::require(!parse_title_dir("0005000e10143600_v"), "no version");
    test::require(!parse_title_dir("0005000e1014360_v1"), "short id");
    test::require(!parse_title_dir("zzzz000e10143600_v1"), "bad hex");
    test::require(!parse_title_dir("0005000e10143600_v1x"), "bad digits");
    test::require(!parse_title_dir("0005000e10143600_v99999999999"), "version overflow");
    std::vector<TitleDir> titles;
    for (const auto* n : {kDlc, kOlderUpdate, kUpdate, kBase}) {
        titles.push_back(*parse_title_dir(n));
    }
    const auto layers = pick_layers(titles, "");
    test::require(layers.size() == 2 && layers[0] == kUpdate && layers[1] == kBase,
                  "highest matching update overlays base, dlc and older update are not layers");
    test::require(pick_layers(titles, kBase) == std::vector<std::string>({kUpdate, kBase}),
                  "explicit base keeps its update");
    test::require(pick_layers(titles, "nope").empty(), "unknown title override");
    const auto base16 = *parse_title_dir("0005000010143600_v16");
    const auto base32 = *parse_title_dir("0005000010143600_v32");
    const auto update16 = *parse_title_dir(kOlderUpdate);
    const auto other = *parse_title_dir("0005000099999999_v0");
    const auto foreign = *parse_title_dir("0005000e99999999_v1");
    test::require(pick_layers({base32, base16}, "") == std::vector<std::string>{base32.dir},
                  "newest version of one base ID wins");
    test::require(pick_layers({base32, base16}, base16.dir) == std::vector<std::string>{base16.dir},
                  "explicit version wins");
    test::require(pick_layers({base16, update16}, "").size() == 2, "equal version allowed");
    test::require(pick_layers({base32, update16}, "").empty(), "older update rejected");
    test::require(pick_layers({base16, foreign}, "").empty(), "unmatched update rejected");
    test::require(pick_layers({base16, update16, *parse_title_dir("0005000e10143600_v016")}, "").empty(),
                  "alternate decimal spellings cannot duplicate a version");
    test::require(pick_layers({foreign}, "").empty(), "update alone is not a game");
    test::require(pick_layers({*parse_title_dir(kDlc)}, "").empty(), "DLC alone is not a game");
    std::string error;
    const std::vector<TitleDir> editions{base16, update16, other, foreign};
    test::require(pick_layers(editions, "", true, &error).empty() &&
                  error.find("NWIIU_WUA_TITLE") != std::string::npos &&
                  error.find(base16.dir) != std::string::npos && error.find(other.dir) != std::string::npos,
                  "ambiguity reports selectable bases");
    test::require(pick_layers(editions, base16.dir) == std::vector<std::string>{update16.dir, base16.dir},
                  "only selected edition gets its update");
    test::require(pick_layers(editions, other.dir) == std::vector<std::string>{foreign.dir, other.dir},
                  "selecting a different edition picks its own update");
}

void test_lookup_list_read() {
    test::TempDir dir;
    const auto path = dir.path() / "g.wua";
    wua_test::build(path, sample_files());
    test::require(nwii::runtime::wua::is_wua_file(path), "is_wua_file");
    test::require(!nwii::runtime::wua::is_wua_file(dir.path() / "missing.wua"), "missing is not wua");
    std::string error;
    auto archive = Archive::open(path, "", &error);
    test::require(archive != nullptr, "open: " + error);
    test::require(archive->titles().size() == 4, "base, two updates and DLC are listed");
    test::require(archive->layers().size() == 2, "two layers");
    test::require(nwii::runtime::wua::main_rpx_sha256(path, &error).has_value(),
                  "content update inherits the base executable");

    std::string canonical;
    auto node = archive->find("CONTENT/cafe/data.bin", &canonical);
    test::require(node && !node->is_dir && node->size == big_a().size(), "case-insensitive find");
    test::require(canonical == "content/Cafe/Data.BIN", "canonical true-case path");
    test::require(archive->find("content\\Cafe\\small.txt").has_value(), "backslash separators");
    test::require(!archive->find("content/Cafe/nope.bin"), "missing file");
    test::require(!archive->find("content/Cafe/small.txt/x"), "descend into a file");
    test::require(!archive->find("content/../code/app.rpx"), "dotdot rejected");
    test::require(archive->find("content")->is_dir, "dir node");

    // overlay: update wins, added file visible, base file still visible
    test::require(*archive->read_all("content/Cafe/patched.txt") == std::vector<uint8_t>({'n','e','w','!'}),
                  "highest update file wins over older update and base");
    test::require(archive->find("content/Cafe/added.bin")->size == 70000, "update-only file");
    test::require(!archive->find("content/Cafe/old-only.bin"),
                  "older update-only file is not mounted");
    test::require(archive->find("code/app.rpx").has_value(), "base code reachable");
    test::require(!archive->find("content/0010/dlc.bin"), "dlc not overlaid");

    const auto listing = archive->list("content/cafe");
    test::require(listing.has_value(), "list");
    std::vector<std::string> names;
    for (const auto& e : *listing) {
        names.push_back(e.name);
    }
    test::require(names == std::vector<std::string>({"Data.BIN", "added.bin", "patched.txt", "small.txt"}) ||
                      names == std::vector<std::string>({"Data.BIN", "added.bin", "patched.txt", "small.txt"}),
                  "merged sorted listing without duplicates");
    test::require(!archive->list("content/Cafe/small.txt"), "list of a file fails");
    test::require(!archive->list("content/nope"), "list of missing dir fails");

    // random-access reads across 64 KiB block boundaries
    const auto a = big_a();
    const auto data = *archive->find("content/Cafe/Data.BIN");
    for (const auto& [off, len] : std::vector<std::pair<uint64_t, uint64_t>>{
             {0, 10}, {65530, 20}, {65536, 1}, {65535, 2}, {65536 * 2 - 1, 65538}, {a.size() - 5, 100},
             {1, a.size() - 1}}) {
        std::string out(len, '\0');
        const auto got = archive->read(data, off, len, out.data());
        const auto expected = std::min<uint64_t>(len, a.size() - off);
        test::require(got == expected, "read count at " + std::to_string(off));
        test::require(std::memcmp(out.data(), a.data() + off, expected) == 0,
                      "read bytes at " + std::to_string(off));
    }
    char sink = 0;
    test::require(archive->read(data, a.size(), 4, &sink) == 0, "read at EOF is empty");
    test::require(archive->read(data, a.size() + 100, 4, &sink) == 0, "read past EOF is empty");

    // streambuf: seek (beg/cur/end), read across blocks, EOF, backwards seek
    test::require(read_via_stream(*archive, "content/Cafe/Data.BIN", 65530, 20) == a.substr(65530, 20),
                  "stream read across block boundary");
    test::require(read_via_stream(*archive, "content/Cafe/Data.BIN", 3, a.size()) == a.substr(3),
                  "stream read to EOF returns the tail");
    {
        auto buf = archive->open_file("content/Cafe/Data.BIN");
        std::istream in(buf.get());
        std::string chunk(100, '\0');
        in.seekg(150000);
        in.read(chunk.data(), 100);
        test::require(chunk == a.substr(150000, 100), "forward seek");
        in.seekg(-100, std::ios::cur);
        in.read(chunk.data(), 100);
        test::require(chunk == a.substr(150000, 100), "relative seek back reads same bytes");
        in.seekg(-10, std::ios::end);
        in.read(chunk.data(), 100);
        test::require(in.gcount() == 10 && chunk.substr(0, 10) == a.substr(a.size() - 10),
                      "seek from end, short read");
        in.clear();
        in.seekg(5);
        in.read(chunk.data(), 100);
        test::require(chunk == a.substr(5, 100), "backward seek after EOF");
        in.clear();
        test::require(in.seekg(0).tellg() == 0, "tellg after seek");
        std::string whole(a.size(), '\0');
        in.read(whole.data(), static_cast<std::streamsize>(whole.size()));
        test::require(whole == a, "one big read (bypasses the window)");
    }
    test::require(archive->open_file("content/Cafe") == nullptr, "no stream for a directory");
    test::require(archive->open_file("content/none.bin") == nullptr, "no stream for a missing file");
    test::require(archive->read_errors() == 0, "no read errors on a healthy archive");
}

void test_override_and_errors() {
    test::TempDir dir;
    const auto path = dir.path() / "g.wua";
    wua_test::build(path, sample_files());
    std::string error;
    const auto mismatch = dir.path() / "mismatch.wua";
    wua_test::build(mismatch, {{std::string(kBase) + "/code/game.rpx", "base"},
                               {std::string(kUpdate) + "/code/other.rpx", "update"}});
    test::require(!nwii::runtime::wua::main_rpx_sha256(mismatch, &error),
                  "incompatible RPX filename rejected");
    set_option("NWIIU_WUA_RPX", "other.rpx");
    test::require(!nwii::runtime::wua::main_rpx_sha256(mismatch, &error),
                  "an override cannot select an unrelated update RPX");
    set_option("NWIIU_WUA_RPX");
    test::require(!Archive::open(path, kUpdate, &error), "cannot bind an update as the base game");
    auto archive = Archive::open(path, kUpdate, &error, false);
    test::require(archive != nullptr && archive->layers().size() == 1 && archive->layers()[0] == kUpdate,
                  "explicit update-only title");
    test::require(Archive::open(path, "0005000010143600_v9", &error) == nullptr && !error.empty(),
                  "unknown title reports an error");
    // not a zarchive
    std::ofstream(dir.path() / "bad.wua", std::ios::binary) << "this is not a zarchive at all, just text padding ........................";
    test::require(Archive::open(dir.path() / "bad.wua", "", &error) == nullptr, "garbage rejected");
    // archive with no title folder
    wua_test::build(dir.path() / "nt.wua", {{"stuff/a.txt", "a"}});
    test::require(Archive::open(dir.path() / "nt.wua", "", &error) == nullptr, "no title folder rejected");
    // truncated archive
    {
        std::ifstream in(path, std::ios::binary);
        std::string all(std::istreambuf_iterator<char>(in), {});
        std::ofstream(dir.path() / "trunc.wua", std::ios::binary) << all.substr(0, all.size() - 40);
    }
    test::require(Archive::open(dir.path() / "trunc.wua", "", &error) == nullptr, "truncated footer rejected");
}

void test_corrupt_block_and_integrity() {
    test::TempDir dir;
    const auto path = dir.path() / "g.wua";
    // incompressible data so the corrupted block is not a stored block we can survive
    wua_test::build(path, sample_files());
    std::string error;
    test::require(Archive::verify_integrity(path, &error), "integrity hash verifies: " + error);

    // negative control: flip one byte inside the compressed data section
    std::string all;
    {
        std::ifstream in(path, std::ios::binary);
        all.assign(std::istreambuf_iterator<char>(in), {});
    }
    // find the compressed region: the Data.BIN content sits at the start of the data section
    auto corrupt = all;
    corrupt[70000] = static_cast<char>(corrupt[70000] ^ 0x5A);
    const auto bad = dir.path() / "bad.wua";
    std::ofstream(bad, std::ios::binary) << corrupt;
    test::require(!Archive::verify_integrity(bad, &error), "flipped byte fails the integrity hash");
    test::require(error.find("mismatch") != std::string::npos, "integrity error text");

    // a corrupt block must not crash and must not return silent garbage as a full read
    auto archive = Archive::open(bad, "", &error);
    if (archive) {   // the footer/tree are intact, only data is damaged
        const auto node = archive->find("content/Cafe/Data.BIN");
        test::require(node.has_value(), "tree still readable");
        std::string out(big_a().size(), '\0');
        bool any_failure = false;
        for (uint64_t off = 0; off < out.size(); off += 65536) {
            const auto len = std::min<uint64_t>(65536, out.size() - off);
            const auto got = archive->read(*node, off, len, out.data() + off);
            if (got != len) {
                any_failure = true;
            }
        }
        const bool wrong_bytes = out != big_a();
        test::require(any_failure || wrong_bytes, "damage is detected (read error) or visible in the bytes");
        if (any_failure) {
            test::require(archive->read_errors() > 0, "read error counted");
        }
    }
    // compressible file: damage inside a zstd frame must be a counted read error, never garbage
    {
        const auto zpath = dir.path() / "z.wua";
        wua_test::build(zpath, {{std::string(kBase) + "/content/zeros.bin", std::string(300000, 'A')}});
        std::string zall;
        {
            std::ifstream in(zpath, std::ios::binary);
            zall.assign(std::istreambuf_iterator<char>(in), {});
        }
        auto healthy = Archive::open(zpath, "", &error);
        test::require(healthy != nullptr, "compressible archive opens");
        std::string zout(300000, '\0');
        test::require(healthy->read(*healthy->find("content/zeros.bin"), 0, 300000, zout.data()) == 300000 &&
                          zout == std::string(300000, 'A'),
                      "compressible file reads back");
        for (size_t i = 4; i < 40 && i < zall.size(); ++i) {
            zall[i] = static_cast<char>(zall[i] ^ 0xFF);   // the first blocks' zstd frames
        }
        const auto zbad = dir.path() / "zbad.wua";
        std::ofstream(zbad, std::ios::binary) << zall;
        auto damaged = Archive::open(zbad, "", &error);
        test::require(damaged != nullptr, "tree of a damaged compressible archive still opens");
        std::string dout(300000, '\0');
        const auto got = damaged->read(*damaged->find("content/zeros.bin"), 0, 300000, dout.data());
        test::require(got == 0 && damaged->read_errors() == 1, "corrupt zstd block is a read error");
        // the stream layer turns it into a short read, not a crash
        auto buf = damaged->open_file("content/zeros.bin");
        std::istream in(buf.get());
        std::string few(100, '\0');
        in.read(few.data(), 100);
        test::require(in.gcount() == 0 && (in.fail() || in.eof()), "stream read of a corrupt block fails cleanly");
        test::require(!Archive::verify_integrity(zbad, &error), "integrity hash flags it");
    }
    // negative control for the helper itself: the unmodified file reads identically
    auto good = Archive::open(path, "", &error);
    test::require(good != nullptr, "good archive opens");
    std::string out(big_a().size(), '\0');
    test::require(good->read(*good->find("content/Cafe/Data.BIN"), 0, out.size(), out.data()) == out.size() &&
                      out == big_a(),
                  "undamaged archive reads byte-identical");
}
void test_code_cache_and_overlay() {
    using namespace nwii::runtime::wua;
    test::TempDir dir;
    const auto path = dir.path() / "game.wua";
    const auto cache = (dir.path() / "cache").string();
    set_option("NWIIU_WUA_CACHE", cache.c_str());
    auto files = sample_files();
    files[std::string(kBase) + "/code/board.rpl"] = "old";
    files[std::string(kUpdate) + "/code/board.rpl"] = "new";
    files[std::string(kUpdate) + "/code/app.rpx"] = "RPX1";
    files[std::string(kUpdate) + "/code/app.xml"] = "<app/>";
    files[std::string(kUpdate) + "/content/hidden"] = "file";
    files[std::string(kBase) + "/content/hidden/child"] = "masked";
    wua_test::build(path, files);
    std::string error;
    auto archive = Archive::open(path, "", &error);
    test::require(archive && !archive->find("content/hidden/child") &&
                  !archive->list("content/hidden"), "overlay file hides children");
    const auto read = [](const std::filesystem::path& file) {
        std::ifstream input(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), {});
    };
    set_option("NWIIU_WUA_UPDATE", "none");
    test::require(!extract_main_rpx(path, &error), "new update rejected by base-only pin");
    set_option("NWIIU_WUA_UPDATE", kOlderUpdate);
    test::require(!extract_title_code(path, &error), "update pin never forces an old version");
    test::require(Archive::open(path, kOlderUpdate, &error, false) != nullptr, "raw layer read bypasses pin");
    set_option("NWIIU_WUA_UPDATE", kUpdate);
    const auto unpatched = dir.path() / "base.wua";
    wua_test::build(unpatched, {{std::string(kBase) + "/code/app.rpx", "RPX0"}});
    test::require(!Archive::open(unpatched, kBase, &error), "vanished update rejected");
    set_option("NWIIU_WUA_UPDATE", "none");
    test::require(Archive::open(unpatched, kBase, &error) != nullptr, "base-only pin accepted");
    set_option("NWIIU_WUA_UPDATE", kUpdate);
    const auto* digest = "25e8ee65f9c3ad773036331f57f30bb3402db972fd591cb9aa940377f70c898d";
    test::require(main_rpx_sha256(path, &error) == digest && !std::filesystem::exists(cache),
                  "inspect effective RPX without materializing code");
    set_option("NWIIU_WUA_RPX_SHA256", digest);
    const auto rpx = extract_main_rpx(path, &error);
    test::require(rpx && read(*rpx) == "RPX1", "extract updated RPX: " + error);
    test::require(!std::filesystem::exists(rpx->parent_path() / "board.rpl"), "RPX only");
    std::ofstream(*rpx, std::ios::binary) << "junk";
    test::require(extract_main_rpx(path, &error) == rpx && read(*rpx) == "RPX1",
                  "repair same-length cache corruption");
    const auto full = extract_title_code(path, &error);
    test::require(full && full != rpx && read(*full) == "RPX1", "separate code cache");
    const auto code = full->parent_path();
    test::require(read(code / "board.rpl") == "new" && read(code / "app.xml") == "<app/>" &&
                  read(code.parent_path() / "meta/meta.xml") == "<x/>", "overlay RPL and base metadata");
    files[std::string(kUpdate) + "/code/board.rpl"] = "v02";
    const auto next = dir.path() / "another.wua";
    wua_test::build(next, files);
    const auto changed = extract_title_code(next, &error);
    test::require(changed && changed != full && read(changed->parent_path() / "board.rpl") == "v02"
                  && read(code / "board.rpl") == "new", "RPL-only update gets a separate cache");
    files[std::string(kUpdate) + "/code/app.rpx"] = "RPX2";
    const auto replaced = dir.path() / "replaced.wua";
    wua_test::build(replaced, files);
    test::require(!extract_main_rpx(replaced, &error) && !extract_title_code(replaced, &error) &&
                  error.find("executable changed") != std::string::npos,
                  "same layer with different executable rejected in both runners");
}
} // namespace

int main() {
    for (const auto* key : {"NWIIU_WUA_TITLE", "NWIIU_WUA_UPDATE", "NWIIU_WUA_RPX", "NWIIU_WUA_RPX_SHA256"}) {
        set_option(key);
    }
    test_titles_and_layers();
    test_lookup_list_read();
    test_override_and_errors();
    test_corrupt_block_and_integrity();
    test_code_cache_and_overlay();
    return 0;
}
