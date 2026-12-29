// SPDX-License-Identifier: MPL-2.0
// (base/p8) MPL-2.0. Host tests of runtime/src/gfx/deko/trans_seed.h (YEXP_DK_TRANS_SEED), synthetic files.
#include "trans_seed.h"

#include <sys/stat.h>

#include <cstdio>
#include <string>
#include <vector>

static int g_fail = 0, g_pass = 0;
#define REQ(c, ...) do { if (c) g_pass++; else { g_fail++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static std::string slurp(const std::string& p) {
    std::string s;
    if (FILE* f = fopen(p.c_str(), "rb")) {
        char b[4096];
        for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) s.append(b, n);
        fclose(f);
    }
    return s;
}
static void put(const std::string& p, const std::string& s) {
    FILE* f = fopen(p.c_str(), "wb");
    fwrite(s.data(), 1, s.size(), f);
    fclose(f);
}
static bool exists(const std::string& p) { FILE* f = fopen(p.c_str(), "rb"); if (f) fclose(f); return f != nullptr; }

int main(int argc, char** argv) {
    const std::string d = argc > 1 ? argv[1] : ".";
    const std::string seed = d + "/old.bin", path = d + "/new.bin";
    std::string big;
    for (int i = 0; i < 70000; i++) big.push_back(char(i * 31 + 7));  // (more than one copy buffer)
    put(seed, big);
    std::string note;
    REQ(!dkseed::seed_copy(nullptr, path.c_str(), &note) && note.empty() && !exists(path), "no word: nothing");
    REQ(!dkseed::seed_copy("", path.c_str(), &note) && note.empty(), "empty word: nothing");
    REQ(!dkseed::seed_copy(path.c_str(), path.c_str(), &note) && note.empty(), "seed = path: nothing");
    REQ(!dkseed::seed_copy((d + "/none.bin").c_str(), path.c_str(), &note) && note.find("missing") != std::string::npos &&
            !exists(path), "missing seed: noted, no file");
    REQ(dkseed::seed_copy(seed.c_str(), path.c_str(), &note), "copied");
    REQ(slurp(path) == big, "same bytes (%zu)", slurp(path).size());
    REQ(note.find("seeded from") == 0 && note.find("(70000 B)") != std::string::npos, "note: %s", note.c_str());
    REQ(!exists(path + ".seed"), "no temporary left");
    put(seed, "other");
    REQ(!dkseed::seed_copy(seed.c_str(), path.c_str(), &note) && note.find("own file") != std::string::npos, "existing file kept");
    REQ(slurp(path) == big, "existing file unchanged");
    // a copy that cannot be written (the dir is missing): no file, noted as failed
    const std::string bad = d + "/no-such-dir/new.bin";
    REQ(!dkseed::seed_copy(seed.c_str(), bad.c_str(), &note) && note.find("FAILED") != std::string::npos && !exists(bad), "unwritable");

    // (base/transstd) the records file beside a pack
    REQ(dkseed::records_beside("sdmc:/switch/nxremote/packs/yexp-dkshcache.nxpak") ==
            "sdmc:/switch/nxremote/packs/yexp-dktrans.bin", "yoshi name");
    REQ(dkseed::records_beside("sdmc:/a/pmcs-s1-dkshcache.nxpak") == "sdmc:/a/pmcs-s1-dktrans.bin", "pmcs name");
    REQ(dkseed::records_beside("sdmc:/a/shadercache_dksh.bin") == "sdmc:/a/shadercache_dksh-dktrans.bin", "other name");
    REQ(dkseed::records_beside("pack.nxpak") == "pack-dktrans.bin", "no dir");
    REQ(dkseed::records_beside("") == "" && dkseed::records_beside("sdmc:/a/") == "" &&
            dkseed::records_beside("sdmc:/a/-dkshcache.nxpak") == "sdmc:/a/-dkshcache-dktrans.bin", "edge names");
    REQ(dkseed::records_beside("sdmc:/a.b/x") == "sdmc:/a.b/x-dktrans.bin", "dot in the dir only");
    REQ(dkseed::records_beside("sdmc:/a/.nxpak") == "sdmc:/a/.nxpak-dktrans.bin", "leading dot kept");
    REQ(dkseed::stamp_part("776b68e+d1a2b3c4d") == "776b68e+d1a2b3c4d" && dkseed::stamp_part("a/b c:") == "a_b_c_" &&
            dkseed::stamp_part("") == "unstamped" && dkseed::stamp_part(nullptr) == "unstamped", "stamp part");

    // plan: a fake file system (path -> size)
    static std::vector<std::pair<std::string, long long>> fs;
    auto size_of = [](const char* p) -> long long {
        for (auto& [n, s] : fs) if (n == p) return s;
        return -1;
    };
    const char* pack = "sdmc:/switch/nxremote/packs/yexp-dkshcache.nxpak";
    const char* rec = "sdmc:/switch/nxremote/packs/yexp-dktrans.bin";
    const char* home = "sdmc:/switch/nxremote/yexp";
    fs = {{pack, 95000000}};
    dkseed::Plan p = dkseed::plan(nullptr, nullptr, pack, nullptr, home, "776b68e", size_of);
    REQ(p.seed.empty() && p.dir.empty() && !p.autoSeed && !p.derivedDir && p.note.find("no records beside") == 0,
        "no records: as before (%s)", p.note.c_str());
    fs.push_back({rec, 7809913});
    p = dkseed::plan(nullptr, nullptr, pack, nullptr, home, "776b68e", size_of);
    REQ(p.seed == rec && p.autoSeed && p.derivedDir && p.dir == "sdmc:/switch/nxremote/yexp/dk-776b68e-772b79", "auto: %s | %s",
        p.seed.c_str(), p.dir.c_str());
    REQ(p.note.find("records beside the pack: ") == 0 && p.note.find("cache dir ") != std::string::npos, "auto note: %s",
        p.note.c_str());
    p = dkseed::plan(nullptr, nullptr, pack, "1", "sdmc:/switch/nxremote/yexp/", "776b68e", size_of);
    REQ(p.autoSeed && p.dir == "sdmc:/switch/nxremote/yexp/dk-776b68e-772b79", "home slash, auto word 1: %s", p.dir.c_str());
    p = dkseed::plan(nullptr, nullptr, pack, "0", home, "776b68e", size_of);
    REQ(p.seed.empty() && p.dir.empty() && p.note.find("YEXP_DK_TRANS_AUTO=0") != std::string::npos, "auto off");
    p = dkseed::plan("sdmc:/x/dk-mine", nullptr, pack, nullptr, home, "776b68e", size_of);
    REQ(p.seed == rec && p.autoSeed && !p.derivedDir && p.dir == "sdmc:/x/dk-mine", "dir word wins, auto seed kept");
    p = dkseed::plan(nullptr, "sdmc:/other.bin", pack, nullptr, home, "776b68e", size_of);
    REQ(p.seed == "sdmc:/other.bin" && !p.autoSeed && p.dir.empty(), "seed word wins; missing seed file: no dir");
    fs.push_back({"sdmc:/other.bin", 4096});
    p = dkseed::plan(nullptr, "sdmc:/other.bin", pack, nullptr, home, "776b68e", size_of);
    REQ(!p.autoSeed && p.derivedDir && p.dir == "sdmc:/switch/nxremote/yexp/dk-776b68e-1000", "seed word: derived dir %s",
        p.dir.c_str());
    p = dkseed::plan(nullptr, nullptr, pack, nullptr, nullptr, "776b68e", size_of);
    REQ(p.autoSeed && p.dir.empty() && !p.derivedDir, "no home: no derived dir");
    p = dkseed::plan(nullptr, nullptr, nullptr, nullptr, home, "776b68e", size_of);
    REQ(p.seed.empty() && p.dir.empty() && p.note.empty(), "no pack: nothing");
    fs = {{pack, 1}, {rec, 8}};
    p = dkseed::plan(nullptr, nullptr, pack, nullptr, home, "776b68e", size_of);
    REQ(p.seed.empty() && !p.autoSeed && p.dir.empty(), "a header-only records file is not used");
    // stale dir: another stamp or other records -> another dir; the old dir's own file never blocks the new seed
    fs = {{pack, 1}, {rec, 7809913}};
    const std::string d1 = dkseed::plan(nullptr, nullptr, pack, nullptr, home, "776b68e", size_of).dir;
    const std::string d2 = dkseed::plan(nullptr, nullptr, pack, nullptr, home, "1234567", size_of).dir;
    fs = {{pack, 1}, {rec, 7900000}};
    const std::string d3 = dkseed::plan(nullptr, nullptr, pack, nullptr, home, "776b68e", size_of).dir;
    REQ(d1 != d2 && d1 != d3 && d2 != d3, "a dir per stamp and records size");
    {  // on disk: the stale dir has its own file, the derived one is new and gets the seed
        const std::string stale = d + "/dk-old", fresh = d + "/dk-new";
        mkdir(stale.c_str(), 0777);
        mkdir(fresh.c_str(), 0777);
        put(stale + "/t.bin", "old records");
        put(d + "/rec.bin", big);
        REQ(!dkseed::seed_copy((d + "/rec.bin").c_str(), (stale + "/t.bin").c_str(), &note), "stale dir blocks");
        REQ(dkseed::seed_copy((d + "/rec.bin").c_str(), (fresh + "/t.bin").c_str(), &note) && slurp(fresh + "/t.bin") == big,
            "derived dir seeded");
    }
    {  // make_dirs: parents first, an existing path is fine
        const std::string deep = d + "/home/yexp/dk-abc-1";
        dkseed::make_dirs(deep);
        struct stat st;
        REQ(stat(deep.c_str(), &st) == 0 && S_ISDIR(st.st_mode), "make_dirs made %s", deep.c_str());
        dkseed::make_dirs(deep);
        REQ(stat(deep.c_str(), &st) == 0, "make_dirs again");
        dkseed::make_dirs(d + "/home/yexp/dk-abc-2/");
        REQ(stat((d + "/home/yexp/dk-abc-2").c_str(), &st) == 0, "trailing slash");
    }
    printf("trans_seed tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
