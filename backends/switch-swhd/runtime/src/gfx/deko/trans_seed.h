// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (base/p8) licence TBD by USER. YEXP_DK_TRANS_SEED: a new shader cache dir starts from another dir's translation
// records (shaders_dk.cpp). Copies `seed` to `path` only when `path` does not exist (via <path>.seed + rename, so an
// interrupted copy leaves no partial file under the real name). Pure stdio: tools/swhdbase/test_trans_seed.sh.
#pragma once
#include <cstdio>
#include <cstring>
#include <string>

namespace dkseed {

// note: what happened (empty when no seed was asked); returns true when a copy was made
inline bool seed_copy(const char* seed, const char* path, std::string* note) {
    note->clear();
    if (!seed || !*seed || !path || !strcmp(seed, path)) return false;
    if (FILE* have = fopen(path, "rb")) {
        fclose(have);
        *note = "seed not used (the dir has its own file)";
        return false;
    }
    FILE* in = fopen(seed, "rb");
    if (!in) {
        *note = std::string("seed ") + seed + " missing";
        return false;
    }
    const std::string tmp = std::string(path) + ".seed";
    FILE* out = fopen(tmp.c_str(), "wb");
    size_t total = 0;
    bool ok = out != nullptr;
    char buf[16 * 1024];
    for (size_t n; ok && (n = fread(buf, 1, sizeof buf, in)) > 0; total += n) ok = fwrite(buf, 1, n, out) == n;
    fclose(in);
    if (out) ok = (fclose(out) == 0) && ok;
    ok = ok && rename(tmp.c_str(), path) == 0;
    if (!ok) remove(tmp.c_str());
    *note = std::string(ok ? "seeded from " : "seed copy FAILED from ") + seed + " (" + std::to_string(total) + " B)";
    return ok;
}

}  // namespace dkseed
