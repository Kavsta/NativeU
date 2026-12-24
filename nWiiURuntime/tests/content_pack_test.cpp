// nxcpak: content pack reader (runtime/content_pack.h) on synthetic trees.
//   content_pack_test                      unit tests
//   content_pack_test <index> <content>    cross-check: every file of <content> read back from the pack (e.g. an index
//                                          written by tools/nx_cpak.py) must be byte-identical; listings must match
#include "runtime/content_pack.h"

#include "cpak_test_util.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <istream>
#include <iterator>
#include <set>
#include <string>

namespace fs = std::filesystem;
namespace cpak = nwii::runtime::cpak;

static void require(bool ok, const std::string& what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what.c_str()); std::exit(1); }
}

static std::string pattern(size_t n, uint32_t seed) {
    std::string s(n, '\0');
    for (size_t i = 0; i < n; ++i) { seed = seed * 1103515245u + 12345u; s[i] = char(seed >> 16); }
    return s;
}
static void write(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary).write(bytes.data(), std::streamsize(bytes.size()));
}
static std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
static std::string read_stream(const cpak::Pack& pk, uint32_t file) {
    auto buf = pk.open_stream(file);
    std::istream in(buf.get());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

static int cross_check(const fs::path& index, const fs::path& content) {
    std::string error;
    auto pk = cpak::Pack::open(index, &error);
    require(pk != nullptr, "open " + index.string() + ": " + error);
    size_t n = 0;
    uint64_t bytes = 0;
    for (auto it = fs::recursive_directory_iterator(content); it != fs::recursive_directory_iterator(); ++it) {
        const auto rel = it->path().lexically_relative(content).generic_string();
        const auto name = it->path().filename().string();
        if (name.rfind("._", 0) == 0 || name == ".DS_Store") continue;
        const auto node = pk->find(rel);
        require(node.has_value(), "in pack: " + rel);
        if (it->is_directory()) {
            require(node->is_dir, "dir: " + rel);
            std::set<std::string> want, got;
            for (const auto& e : fs::directory_iterator(it->path())) {
                const auto leaf = e.path().filename().string();
                if (leaf.rfind("._", 0) != 0 && leaf != ".DS_Store") want.insert(leaf);
            }
            for (const auto& c : *pk->list(rel)) got.insert(c.name);
            require(want == got, "listing of " + rel);
            continue;
        }
        const auto src = slurp(it->path());
        std::string back(src.size(), '\0');
        require(pk->read(node->file, 0, back.data(), back.size()) == src.size() && back == src, "bytes of " + rel);
        ++n;
        bytes += src.size();
    }
    require(n == pk->files().size(), "file count " + std::to_string(n) + " vs pack " + std::to_string(pk->files().size()));
    std::printf("content_pack cross-check OK: %zu files, %llu bytes, %zu parts\n", n,
                static_cast<unsigned long long>(bytes), pk->part_count());
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 3) return cross_check(argv[1], argv[2]);
    const auto root = fs::temp_directory_path() /
                      ("nwiiu-cpak-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto content = root / "title" / "content";
    const std::string big = pattern(300000, 1), mid = pattern(70000, 2);
    write(content / "Common" / "Big.BIN", big);
    write(content / "Common" / "a.txt", "hello");
    write(content / "Common" / "Sub" / "Mid.dat", mid);
    write(content / "Model" / "x.bfres", pattern(1000, 3));
    write(content / "empty.bin", "");
    fs::create_directories(content / "EmptyDir");
    const auto index = root / "title" / "content.cpak";
    // cap 350000: Big (300000) fills part 0, the rest goes to part 1 -> part boundary + files in both parts
    const size_t parts = cpak_test::pack(content, index, 350000);
    require(parts >= 2, "test pack spans two parts");

    std::string error;
    auto pk = cpak::Pack::open(index, &error);
    require(pk != nullptr, "open: " + error);
    require(pk->files().size() == 5 && pk->part_count() == parts, "index counts");
    require(pk->total_bytes() == big.size() + 5 + mid.size() + 1000, "total bytes");

    // index build + case-insensitive lookup + canonical true case
    std::string canon;
    auto n = pk->find("common/big.bin", &canon);
    require(n && !n->is_dir && n->size == big.size() && canon == "Common/Big.BIN", "case-insensitive file + canonical");
    n = pk->find("COMMON//./sub", &canon);
    require(n && n->is_dir && canon == "Common/Sub", "dir lookup, empty and . components, canonical");
    n = pk->find("", &canon);
    require(n && n->is_dir && canon.empty(), "root is a directory");
    require(pk->find("emptydir") && pk->find("emptydir")->is_dir, "empty directory kept");
    require(pk->list("EmptyDir") && pk->list("EmptyDir")->empty(), "empty directory lists nothing");
    require(!pk->find("Common/none.bin"), "missing file");
    require(pk->miss_reason("Common/a.txt/x") == cpak::Miss::NotDir, "path through a file is NotDir");
    require(pk->miss_reason("Nope/x") == cpak::Miss::NotFound, "missing dir is NotFound");
    const auto* top = pk->list("");
    require(top && top->size() == 4 && (*top)[0].name == "Common" && (*top)[1].name == "EmptyDir" &&
                (*top)[2].name == "Model" && (*top)[3].name == "empty.bin",
            "root listing sorted bytewise, dirs and files");
    const auto* common = pk->list("common");
    require(common && common->size() == 3 && (*common)[0].name == "Big.BIN" && (*common)[0].size == big.size() &&
                (*common)[2].name == "a.txt" && (*common)[1].is_dir,
            "dir listing true case + sizes");
    require(pk->list("Common/a.txt") == nullptr, "file does not list");

    // reads: whole files on both sides of the part boundary, clamped tails, empty file
    for (const auto& f : pk->files()) {
        const auto src = slurp(content / f.name);
        std::string back(src.size() + 10, '\0');
        const auto id = pk->find(f.name)->file;
        require(pk->read(id, 0, back.data(), back.size()) == src.size(), "read clamps at EOF: " + f.name);
        back.resize(src.size());
        require(back == src, "bytes: " + f.name);
        require(read_stream(*pk, id) == src, "stream bytes: " + f.name);
    }
    require(pk->files()[pk->find("Common/Big.BIN")->file].part != pk->files()[pk->find("Model/x.bfres")->file].part,
            "files in different parts");
    // streambuf: reads spanning the 64 KiB window, seeks inside/outside the window, large direct reads
    {
        auto buf = pk->open_stream(pk->find("Common/Big.BIN")->file);
        std::istream in(buf.get());
        std::string chunk(3000, '\0');
        uint64_t pos = 0;
        while (pos < 140000) {  // 3000-byte reads cross 64 KiB boundaries
            in.read(chunk.data(), 3000);
            require(in.gcount() == 3000 && chunk == big.substr(pos, 3000), "odd-size read at " + std::to_string(pos));
            pos += 3000;
        }
        in.seekg(65530);
        in.read(chunk.data(), 12);
        require(in.gcount() == 12 && chunk.substr(0, 12) == big.substr(65530, 12), "seek inside window");
        in.seekg(10);
        std::string large(200000, '\0');
        in.read(large.data(), std::streamsize(large.size()));
        require(in.gcount() == 200000 && large == big.substr(10, 200000), "large direct read after a back seek");
        require(in.tellg() == std::streampos(200010), "tellg after a direct read");
        in.seekg(-5, std::ios::end);
        in.read(chunk.data(), 100);
        require(in.gcount() == 5 && chunk.substr(0, 5) == big.substr(big.size() - 5), "short read at EOF");
        in.clear();
        in.seekg(0);
        require(in.get() == static_cast<unsigned char>(big[0]), "reread from 0");
    }
    const auto st = pk->stats();
    require(st.reads > 0 && st.errors == 0, "stats");

    // registry + fallback: no pack file -> nullptr (loose content), env 0 -> off, valid pack -> attached
    const std::string key = content.string();
    require(cpak::attach(key, root / "nowhere") == nullptr && cpak::for_root(key) == nullptr, "no pack -> loose");
    require(cpak::attach(key, root / "title") != nullptr && cpak::for_root(key) != nullptr, "pack attached");
    setenv("NWIIU_FS_CPAK", "0", 1);
    require(cpak::attach(key, root / "title") == nullptr && cpak::for_root(key) == nullptr, "NWIIU_FS_CPAK=0 off");
    unsetenv("NWIIU_FS_CPAK");

    // damaged copies are refused (the loose files serve instead)
    {
        std::string idx = slurp(index);
        idx[idx.size() - 1] ^= 1;
        write(root / "bad" / "content.cpak", idx);
        for (size_t i = 0; i < parts; ++i) {
            char s[8];
            std::snprintf(s, sizeof s, ".%03zu", i);
            fs::copy_file(index.string() + s, root / "bad" / ("content.cpak" + std::string(s)));
        }
        require(!cpak::Pack::open(root / "bad" / "content.cpak", &error) && error.find("checksum") != std::string::npos,
                "corrupt index refused");
        write(root / "bad" / "content.cpak", slurp(index));
        require(cpak::Pack::open(root / "bad" / "content.cpak", &error) != nullptr, "copy opens");
        {
            // nxreview: a file entry whose offset + size wraps past 2^64 (valid checksum) is refused, not accepted
            // with a wrapped bound check (reads would then seek to a huge offset)
            std::string w = slurp(index);
            uint32_t nparts = 0;
            std::memcpy(&nparts, w.data() + 20, 4);
            const size_t f0 = cpak::kHeaderBytes + size_t(nparts) * cpak::kPartBytes;
            const uint64_t off = ~uint64_t{0} - 0xF, size = 0x20;  // off + size wraps to 0x10
            std::memcpy(w.data() + f0 + 8, &off, 8);
            std::memcpy(w.data() + f0 + 16, &size, 8);
            const uint64_t sum = cpak::fnv1a64(w.data() + cpak::kHeaderBytes, w.size() - cpak::kHeaderBytes);
            std::memcpy(w.data() + 40, &sum, 8);
            write(root / "bad" / "content.cpak", w);
            require(!cpak::Pack::open(root / "bad" / "content.cpak", &error) &&
                        error.find("outside its part") != std::string::npos,
                    "wrapping file range refused");
            write(root / "bad" / "content.cpak", slurp(index));
        }
        fs::resize_file(root / "bad" / "content.cpak.001", 10);
        require(!cpak::Pack::open(root / "bad" / "content.cpak", &error) && error.find("wrong size") != std::string::npos,
                "truncated part refused");
        fs::remove(root / "bad" / "content.cpak.001");
        require(!cpak::Pack::open(root / "bad" / "content.cpak", &error), "missing part refused");
        write(root / "bad" / "content.cpak", "NXCPAK01");
        require(!cpak::Pack::open(root / "bad" / "content.cpak", &error), "short index refused");
    }
    require(cpak::fold("A/./b//C.BIN/") == "a/b/c.bin", "fold");
    fs::remove_all(root);
    std::puts("content_pack_test OK");
    return 0;
}
