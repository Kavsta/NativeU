// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (base/p8) licence TBD by USER. Host tests of runtime/src/gfx/deko/trans_seed.h (YEXP_DK_TRANS_SEED), synthetic files.
#include "trans_seed.h"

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
    printf("trans_seed tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
