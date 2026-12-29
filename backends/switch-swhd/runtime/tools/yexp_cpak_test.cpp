// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) host unit test of hle/yexp_cpak (content pack reader) on a synthetic pack; needs no game and nothing
// else of the runtime. From the fork's root (one command):
//   c++ -std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread
//       runtime/tools/yexp_cpak_test.cpp runtime/src/hle/yexp_cpak.cpp -o /tmp/yexp_cpak_test && /tmp/yexp_cpak_test
// Options:
//   --index <content.cpak>            only load that index (no parts) and print its counts (a real layout check)
//   --index <content.cpak> <files> <dirs> <parts>   ... and require these counts
// Cross-check against a pack of the same synthetic files made by another writer (nxcpak's packer):
//   YEXP_CPAK_TEST_SRC_OUT=<empty dir> <test>              writes the synthetic files there
//   <packer> pack <that dir> <out> --part-cap 4194304
//   YEXP_CPAK_TEST_PACK=<out>/content.cpak <test>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "../src/hle/yexp_cpak.h"

namespace fs = std::filesystem;
using yexp::ContentPack;

static int g_pass = 0, g_fail = 0;
#define CHECK(x)                                                              \
    do {                                                                      \
        if (x) g_pass++;                                                      \
        else g_fail++, fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x);   \
    } while (0)

static std::string g_log;
static void log_line(const std::string& s) { g_log = s; }

static void le(std::string& s, uint64_t v, int n) {
    for (int i = 0; i < n; i++) s += (char)(v >> (8 * i));
}
static uint64_t fnv(const std::string& s) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (unsigned char c : s) h = (h ^ c) * 0x100000001b3ull;
    return h;
}
static void put(const fs::path& p, const std::string& data) {
    std::ofstream(p, std::ios::binary).write(data.data(), (std::streamsize)data.size());
}
static std::string get(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}
static std::string made_up(size_t n, uint32_t seed) {
    std::string s(n, 0);
    uint32_t x = seed * 2654435761u + 1;
    for (char& c : s) x ^= x << 13, x ^= x >> 17, x ^= x << 5, c = (char)x;
    return s;
}

// a tiny writer of the format (sha256 fields left 0: the reader does not check them)
static std::string write_pack(const fs::path& dir, const std::map<std::string, std::string>& files,
                              const std::vector<std::string>& dirs, uint32_t align, uint64_t cap, uint32_t version) {
    std::vector<std::string> parts(1);
    std::string frec, drec, strtab, prec;
    uint64_t total = 0;
    for (const auto& [name, data] : files) {  // std::map: bytewise order
        uint64_t at = (parts.back().size() + align - 1) / align * align;
        if (!parts.back().empty() && at + data.size() > cap) parts.emplace_back(), at = 0;
        parts.back().resize(at, 0);
        parts.back() += data;
        le(frec, strtab.size(), 4), le(frec, name.size(), 2), le(frec, parts.size() - 1, 2), le(frec, at, 8);
        le(frec, data.size(), 8), frec.append(32, 0);
        strtab += name;
        total += data.size();
    }
    for (const auto& d : dirs) le(drec, strtab.size(), 4), le(drec, d.size(), 2), le(drec, 0, 2), strtab += d;
    for (const auto& p : parts) le(prec, p.size(), 8), le(prec, 0, 8);
    const std::string body = prec + frec + drec + strtab;
    std::string head = "NXCPAK01";
    le(head, version, 4), le(head, files.size(), 4), le(head, dirs.size(), 4), le(head, parts.size(), 4);
    le(head, align, 4), le(head, strtab.size(), 4), le(head, total, 8), le(head, fnv(body), 8);
    head.resize(64, 0);
    fs::create_directories(dir);
    put(dir / "content.cpak", head + body);
    for (size_t i = 0; i < parts.size(); i++) {
        char n[32];
        snprintf(n, sizeof n, "content.cpak.%03zu", i);
        put(dir / n, parts[i]);
    }
    return (dir / "content.cpak").string();
}

static std::string read_all(ContentPack& p, const std::string& name) {
    ContentPack::Info i{};
    if (!p.stat(name, i) || i.dir) return "<missing>";
    std::string out(i.size + 16, '#');
    const int64_t n = p.read(i.file, 0, out.data(), out.size());
    if (n < 0) return "<error>";
    out.resize((size_t)n);
    return out;
}

static std::string names(const ContentPack& p, const std::string& dir) {
    std::vector<ContentPack::Entry> v;
    if (!p.list(dir, v)) return "<not a dir>";
    std::string s;
    for (auto& e : v) s += e.name + (e.dir ? "/" : ":" + std::to_string(e.size)) + " ";
    return s;
}

int main(int argc, char** argv) {
    if (argc >= 3 && !strcmp(argv[1], "--index")) {
        auto p = ContentPack::open(argv[2], false, log_line);
        if (!p) return fprintf(stderr, "%s\n", g_log.c_str()), 1;
        printf("version %u, files %u, dirs %u, parts %u, align %u, total %llu bytes: index and checksum OK\n",
               p->version(), p->files(), p->dirs(), p->parts(), p->align(), (unsigned long long)p->total_bytes());
        if (argc >= 6 && (p->files() != strtoul(argv[3], nullptr, 10) || p->dirs() != strtoul(argv[4], nullptr, 10) ||
                          p->parts() != strtoul(argv[5], nullptr, 10)))
            return fprintf(stderr, "counts differ from the expected ones\n"), 1;
        return 0;
    }

    const fs::path tmp = fs::temp_directory_path() / ("yexp_cpak_test_" + std::to_string((unsigned long long)std::hash<std::thread::id>{}(std::this_thread::get_id())));
    fs::remove_all(tmp);
    constexpr uint32_t A = 4096;
    std::map<std::string, std::string> files;
    files["Empty.bin"] = "";
    files["one.bin"] = made_up(1, 1);
    files["a/alignm1.bin"] = made_up(A - 1, 2);
    files["a/align.bin"] = made_up(A, 3);
    files["a/alignp1.bin"] = made_up(A + 1, 4);
    files["Sound/Stream/BIG.bfstm"] = made_up(3 * 1024 * 1024 + 123, 5);
    files["Sound/list.txt"] = made_up(100, 6);
    files["z/second_part.bin"] = made_up(2 * 1024 * 1024, 7);
    const std::vector<std::string> dirs = {"Sound", "Sound/Stream", "a", "hollow", "hollow/inner", "z"};
    const std::string index = write_pack(tmp / "good", files, dirs, A, 4 * 1024 * 1024, 1);

    auto p = ContentPack::open(index, true, log_line);
    CHECK(p);
    if (!p) return fprintf(stderr, "%s\n", g_log.c_str()), 1;
    CHECK(p->version() == 1 && p->files() == files.size() && p->dirs() == dirs.size() && p->align() == A);
    CHECK(p->parts() == 2);  // the last file does not fit the 4 MiB cap: part 1
    for (const auto& [name, data] : files) CHECK(read_all(*p, name) == data);

    // lookup: any case; misses
    ContentPack::Info i{};
    CHECK(p->stat("sound/STREAM/big.BFSTM", i) && !i.dir && i.size == files["Sound/Stream/BIG.bfstm"].size());
    CHECK(p->stat("empty.bin", i) && !i.dir && i.size == 0);
    CHECK(p->stat("", i) && i.dir);
    CHECK(p->stat("SOUND/stream", i) && i.dir && i.size == 0);
    CHECK(p->stat("hollow/inner", i) && i.dir);
    CHECK(!p->stat("Sound/Stream/BIG.bfst", i));
    CHECK(!p->stat("Sound/Stream/BIG.bfstm/x", i));
    CHECK(!p->stat("nope", i));
    CHECK(!p->stat("/one.bin", i));

    // partial reads, reads across and past the end
    const std::string& big = files["Sound/Stream/BIG.bfstm"];
    CHECK(p->stat("Sound/Stream/BIG.bfstm", i));
    std::string buf(5000, '#');
    CHECK(p->read(i.file, 1234567, buf.data(), 5000) == 5000 && buf == big.substr(1234567, 5000));
    buf.assign(5000, '#');
    CHECK(p->read(i.file, big.size() - 7, buf.data(), 5000) == 7 && buf.substr(0, 7) == big.substr(big.size() - 7));
    CHECK(buf[7] == '#');
    CHECK(p->read(i.file, big.size(), buf.data(), 10) == 0);
    CHECK(p->read(i.file, ~0ull, buf.data(), 10) == 0);
    CHECK(p->read(i.file, 10, buf.data(), 0) == 0);
    CHECK(p->read(1000000, 0, buf.data(), 1) == -1);

    // listing
    CHECK(names(*p, "") == "Empty.bin:0 Sound/ a/ hollow/ one.bin:1 z/ ");
    CHECK(names(*p, "A") == "align.bin:4096 alignm1.bin:4095 alignp1.bin:4097 ");
    CHECK(names(*p, "sound") == "Stream/ list.txt:100 ");
    CHECK(names(*p, "hollow") == "inner/ ");
    CHECK(names(*p, "hollow/inner") == "");
    CHECK(names(*p, "one.bin") == "<not a dir>");
    CHECK(names(*p, "nope") == "<not a dir>");

    // 4 threads, both parts
    std::atomic<int> bad{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; t++)
        threads.emplace_back([&, t] {
            const char* which[2] = {"Sound/Stream/BIG.bfstm", "z/second_part.bin"};
            uint32_t x = 12345u + t;
            std::string b(70000, 0);
            for (int k = 0; k < 500; k++) {
                const std::string name = which[(k + t) & 1];
                const std::string& data = files.at(name);
                ContentPack::Info fi{};
                if (!p->stat(name, fi)) { bad++; continue; }
                x = x * 1103515245u + 12345u;
                const size_t off = x % data.size(), len = 1 + (x >> 7) % b.size();
                const size_t want = std::min(len, data.size() - off);
                if (p->read(fi.file, off, b.data(), len) != (int64_t)want || memcmp(b.data(), data.data() + off, want)) bad++;
            }
        });
    for (auto& t : threads) t.join();
    CHECK(bad == 0);

    // refusals
    auto refused = [&](const std::string& path, const char* why) {
        g_log.clear();
        auto q = ContentPack::open(path, true, log_line);
        return !q && g_log.find(why) != std::string::npos;
    };
    const std::string good = get(index);
    auto variant = [&](const std::string& tag, const std::string& data) {
        write_pack(tmp / tag, files, dirs, A, 4 * 1024 * 1024, 1);
        put(tmp / tag / "content.cpak", data);
        return (tmp / tag / "content.cpak").string();
    };
    std::string d = good;
    d[0] = 'X';
    CHECK(refused(variant("magic", d), "bad magic"));
    d = good;
    d[d.size() - 1] ^= 1;
    CHECK(refused(variant("sum", d), "checksum"));
    CHECK(refused(variant("trunc", good.substr(0, good.size() - 3)), "truncated"));
    CHECK(refused(variant("short", good.substr(0, 40)), "too short"));
    CHECK(refused(write_pack(tmp / "v2", files, dirs, A, 4 * 1024 * 1024, 2), "version 2"));
    CHECK(refused((tmp / "absent" / "content.cpak").string(), "cannot open"));
    const std::string miss = write_pack(tmp / "nopart", files, dirs, A, 4 * 1024 * 1024, 1);
    fs::remove(miss + ".001");
    CHECK(refused(miss, "missing part"));
    CHECK(ContentPack::open(miss, false, log_line) != nullptr);  // index-only mode needs no parts
    const std::string cut = write_pack(tmp / "cutpart", files, dirs, A, 4 * 1024 * 1024, 1);
    fs::resize_file(cut + ".000", fs::file_size(cut + ".000") - 1);
    CHECK(refused(cut, "wrong size"));
    CHECK(refused(write_pack(tmp / "noparent", {{"q/f", "x"}}, {}, A, 1 << 20, 1), "without a parent"));

    // optional: a pack written by the NativeU packer (nx_cpak.py) from the same synthetic files
    if (const char* dir = getenv("YEXP_CPAK_TEST_SRC_OUT")) {
        for (const auto& [name, data] : files) {
            fs::create_directories((fs::path(dir) / name).parent_path());
            put(fs::path(dir) / name, data);
        }
        for (const auto& dn : dirs) fs::create_directories(fs::path(dir) / dn);
    }
    if (const char* ext = getenv("YEXP_CPAK_TEST_PACK")) {
        auto q = ContentPack::open(ext, true, log_line);
        CHECK(q);
        if (q) {
            CHECK(q->files() == files.size() && q->dirs() == dirs.size() && q->parts() == 2);
            for (const auto& [name, data] : files) CHECK(read_all(*q, name) == data);
            CHECK(names(*q, "") == names(*p, ""));
        }
    }

    p.reset();
    fs::remove_all(tmp);
    printf("yexp_cpak_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
