// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (pmcs-exp) host unit test of ContentPack::open_wua (hle/yexp_wua.cpp) on a synthetic ZArchive written here: two
// title folders (v0 and an update v32 that replaces one file and adds one), files across block edges, a raw
// (incompressible) block and compressed ones, a 200-byte name (two-byte length). No game data.
//   c++ -std=c++20 -O1 -DYEXP_HAVE_ZSTD=1 -I/opt/homebrew/include runtime/tools/yexp_wua_test.cpp
//       runtime/src/hle/yexp_wua.cpp runtime/src/hle/yexp_cpak.cpp /opt/homebrew/lib/libzstd.a -o /tmp/yexp_wua_test
//   /tmp/yexp_wua_test                       synthetic archive
//   /tmp/yexp_wua_test --wua <file.wua> [rel] [rel...]   open a real one: counts, and the size + fnv1a64 of each rel
#include <zstd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../src/hle/yexp_cpak.h"

namespace {

int g_fail = 0;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x); g_fail++; } } while (0)

void put16(std::vector<uint8_t>& v, uint16_t x) { v.push_back(x >> 8); v.push_back(x & 0xFF); }
void put32(std::vector<uint8_t>& v, uint32_t x) { put16(v, x >> 16); put16(v, x & 0xFFFF); }
void put64(std::vector<uint8_t>& v, uint64_t x) { put32(v, x >> 32); put32(v, (uint32_t)x); }

struct Node {
    std::string name;
    bool file;
    std::vector<uint8_t> data;
    std::vector<Node> kids;
};

// writes a ZArchive of `root` (a directory node) to `path`
void write_archive(const std::string& path, Node& root) {
    std::vector<uint8_t> stream, names;
    // the tree, breadth first: each directory's children contiguous
    struct Flat { Node* n; uint32_t name; uint64_t off; uint32_t first, count; };
    std::vector<Flat> flat{{&root, 0x7FFFFFFF, 0, 0, 0}};
    for (size_t i = 0; i < flat.size(); i++) {
        Node* n = flat[i].n;
        if (n->file) continue;
        flat[i].first = (uint32_t)flat.size();
        flat[i].count = (uint32_t)n->kids.size();
        for (Node& k : n->kids) {
            const uint32_t at = (uint32_t)names.size();
            if (k.name.size() < 0x80) names.push_back((uint8_t)k.name.size());
            else { names.push_back(0x80 | (k.name.size() & 0x7F)); names.push_back((uint8_t)(k.name.size() >> 7)); }
            names.insert(names.end(), k.name.begin(), k.name.end());
            Flat f{&k, at, 0, 0, 0};
            if (k.file) { f.off = stream.size(); stream.insert(stream.end(), k.data.begin(), k.data.end()); }
            flat.push_back(f);
        }
    }
    const size_t kB = 64 * 1024;
    stream.resize((stream.size() + kB - 1) / kB * kB);
    std::vector<uint8_t> out, recs;
    std::vector<uint8_t> tmp(ZSTD_compressBound(kB));
    std::vector<uint16_t> sizes;
    std::vector<uint64_t> bases;
    for (size_t b = 0; b * kB < stream.size(); b++) {
        if (b % 16 == 0) bases.push_back(out.size());
        size_t n = ZSTD_compress(tmp.data(), tmp.size(), stream.data() + b * kB, kB, 3);
        if (ZSTD_isError(n) || n >= kB) { out.insert(out.end(), stream.begin() + b * kB, stream.begin() + (b + 1) * kB); n = kB; }
        else out.insert(out.end(), tmp.begin(), tmp.begin() + n);
        sizes.push_back((uint16_t)(n - 1));
    }
    while (sizes.size() % 16) sizes.push_back(0);
    for (size_t r = 0; r < bases.size(); r++) {
        put64(recs, bases[r]);
        for (int i = 0; i < 16; i++) put16(recs, sizes[r * 16 + i]);
    }
    std::vector<uint8_t> tree;
    for (const Flat& f : flat) {
        if (f.n->file) {
            put32(tree, 0x80000000u | f.name);
            put32(tree, (uint32_t)f.off);
            put32(tree, (uint32_t)f.n->data.size());
            put32(tree, (uint32_t)((f.n->data.size() >> 32) << 16 | (f.off >> 32)));
        } else {
            put32(tree, f.name);
            put32(tree, f.first);
            put32(tree, f.count);
            put32(tree, 0);
        }
    }
    std::vector<uint8_t> file = out;
    const uint64_t o_data = 0, s_data = out.size();
    const uint64_t o_recs = file.size(); file.insert(file.end(), recs.begin(), recs.end());
    const uint64_t o_names = file.size(); file.insert(file.end(), names.begin(), names.end());
    const uint64_t o_tree = file.size(); file.insert(file.end(), tree.begin(), tree.end());
    const uint64_t o_meta = file.size();
    std::vector<uint8_t> foot;
    put64(foot, o_data); put64(foot, s_data);
    put64(foot, o_recs); put64(foot, recs.size());
    put64(foot, o_names); put64(foot, names.size());
    put64(foot, o_tree); put64(foot, tree.size());
    put64(foot, o_meta); put64(foot, 0);
    put64(foot, o_meta); put64(foot, 0);
    foot.resize(foot.size() + 32);
    put64(foot, file.size() + 144);
    put32(foot, 0x61BF3A01u);
    put32(foot, 0x169F52D6u);
    file.insert(file.end(), foot.begin(), foot.end());
    FILE* fp = fopen(path.c_str(), "wb");
    fwrite(file.data(), 1, file.size(), fp);
    fclose(fp);
}

std::vector<uint8_t> pattern(size_t n, uint32_t seed, bool random) {
    std::vector<uint8_t> v(n);
    uint32_t x = seed;
    for (size_t i = 0; i < n; i++) {
        x = x * 1664525u + 1013904223u;
        v[i] = random ? (uint8_t)(x >> 24) : (uint8_t)(i / 97 + seed);
    }
    return v;
}

uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

int real(int argc, char** argv) {
    auto pack = yexp::ContentPack::open_wua(argv[2], [](const std::string& s) { fprintf(stderr, "%s\n", s.c_str()); });
    if (!pack) return 1;
    printf("files %u dirs %u bytes %llu\n", pack->files(), pack->dirs(), (unsigned long long)pack->total_bytes());
    for (int i = 3; i < argc; i++) {
        yexp::ContentPack::Info info{};
        if (!pack->stat(argv[i], info) || info.dir) { printf("%s: not a file\n", argv[i]); continue; }
        std::vector<uint8_t> buf(info.size);
        const int64_t n = pack->read(info.file, 0, buf.data(), buf.size());
        printf("%s: size %llu read %lld fnv %016llx head %02x%02x%02x%02x\n", argv[i], (unsigned long long)info.size,
               (long long)n, (unsigned long long)fnv(buf.data(), buf.size()), buf.size() > 0 ? buf[0] : 0,
               buf.size() > 1 ? buf[1] : 0, buf.size() > 2 ? buf[2] : 0, buf.size() > 3 ? buf[3] : 0);
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 3 && !strcmp(argv[1], "--wua")) return real(argc, argv);
    const std::string path = std::string(getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp") + "/yexp_wua_test.wua";
    const std::string longname(200, 'n');
    auto a = pattern(70000, 1, false), b = pattern(150000, 2, true), c = pattern(10, 3, false), d = pattern(65536 * 3 + 5, 4, false);
    auto a2 = pattern(1234, 9, false), e = pattern(500, 5, true);
    Node root{"", false, {}, {
        {"000500001f600b00_v0", false, {}, {
            {"code", false, {}, {{"main.rpx", true, c, {}}}},
            {"content", false, {}, {
                {"A.bin", true, a, {}},
                {"Sub", false, {}, {{"b.dat", true, b, {}}, {longname, true, d, {}}}},
            }},
        }},
        {"0005000e1f600b00_v32", false, {}, {
            {"content", false, {}, {{"a.BIN", true, a2, {}}, {"Sub", false, {}, {{"new.txt", true, e, {}}}}}},
        }},
    }};
    write_archive(path, root);
    std::string logs;
    auto pack = yexp::ContentPack::open_wua(path, [&](const std::string& s) { logs += s + "\n"; });
    CHECK(pack != nullptr);
    if (!pack) return 1;
    CHECK(pack->is_wua());
    CHECK(pack->files() == 4);  // A.bin (from v32), b.dat, long name, new.txt
    CHECK(pack->dirs() == 1);
    yexp::ContentPack::Info info{};
    CHECK(pack->stat("a.bin", info) && !info.dir && info.size == a2.size());  // the update wins
    std::vector<uint8_t> buf(a2.size());
    CHECK(pack->read(info.file, 0, buf.data(), buf.size()) == (int64_t)a2.size() && buf == a2);
    CHECK(pack->stat("SUB/B.DAT", info) && info.size == b.size());
    buf.assign(b.size(), 0);
    CHECK(pack->read(info.file, 0, buf.data(), buf.size()) == (int64_t)b.size() && buf == b);
    // a read across a block edge from the middle, and one past the end
    std::vector<uint8_t> part(70000);
    CHECK(pack->read(info.file, 60000, part.data(), part.size()) == 70000 && !memcmp(part.data(), b.data() + 60000, 70000));
    CHECK(pack->read(info.file, b.size(), part.data(), 10) == 0);
    CHECK(pack->stat("sub/" + longname, info) && info.size == d.size());
    buf.assign(d.size(), 0);
    CHECK(pack->read(info.file, 0, buf.data(), buf.size()) == (int64_t)d.size() && buf == d);
    CHECK(pack->stat("Sub", info) && info.dir);
    CHECK(pack->stat("", info) && info.dir);
    CHECK(!pack->stat("code/main.rpx", info));  // content/ only
    CHECK(!pack->stat("sub/missing", info));
    std::vector<yexp::ContentPack::Entry> list;
    CHECK(pack->list("sub", list) && list.size() == 3);
    CHECK(pack->list("", list) && list.size() == 2);
    // damaged: wrong magic
    {
        FILE* fp = fopen(path.c_str(), "r+b");
        fseek(fp, -1, SEEK_END);
        fputc(0, fp);
        fclose(fp);
        CHECK(!yexp::ContentPack::open_wua(path, nullptr));
    }
    remove(path.c_str());
    if (g_fail) fprintf(stderr, "%s", logs.c_str());
    printf("yexp_wua_test: %s (%d failures)\n", g_fail ? "FAIL" : "OK", g_fail);
    return g_fail ? 1 : 0;
}
