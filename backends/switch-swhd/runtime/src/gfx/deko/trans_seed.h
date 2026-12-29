// SPDX-License-Identifier: MPL-2.0
// (base/p8) MPL-2.0. YEXP_DK_TRANS_SEED: a new shader cache dir starts from another dir's translation
// records (shaders_dk.cpp). Copies `seed` to `path` only when `path` does not exist (via <path>.seed + rename, so an
// interrupted copy leaves no partial file under the real name). Pure stdio: tools/swhdbase/test_trans_seed.sh.
#pragma once
#include <sys/stat.h>

#include <cctype>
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

// (base/transstd) the package's translation records load without a word: a package keeps them beside its pack,
// "<pack name without -dkshcache.nxpak>-dktrans.bin" (yexp-dkshcache.nxpak -> yexp-dktrans.bin, pmcs-s1-dkshcache.nxpak ->
// pmcs-s1-dktrans.bin; another pack name: without its extension, + "-dktrans.bin"). Empty for no pack.
inline std::string records_beside(const std::string& pack) {
    if (pack.empty()) return {};
    const size_t slash = pack.find_last_of('/');
    const std::string dir = slash == std::string::npos ? std::string() : pack.substr(0, slash + 1);
    std::string name = slash == std::string::npos ? pack : pack.substr(slash + 1);
    static const char kSuffix[] = "-dkshcache.nxpak";
    const size_t n = sizeof kSuffix - 1;
    if (name.size() > n && name.compare(name.size() - n, n, kSuffix) == 0) {
        name.resize(name.size() - n);
    } else {
        const size_t dot = name.find_last_of('.');
        if (dot != std::string::npos && dot > 0) name.resize(dot);
    }
    if (name.empty()) return {};
    return dir + name + "-dktrans.bin";
}

// (base/transstd review) every folder of `dir` made (parents first; "sdmc:" / "/" roots skipped): the derived cache dir
// is made at static init, before yexp_main makes the home folder, so a first start without one still gets its dir
inline void make_dirs(const std::string& dir) {
    for (size_t at = dir.find('/', 1); ; at = dir.find('/', at + 1)) {
        const std::string part = dir.substr(0, at);
        if (!part.empty() && part.back() != ':') mkdir(part.c_str(), 0777);
        if (at == std::string::npos) break;
    }
}

// a stamp as a folder-name part: [A-Za-z0-9+._-] kept, anything else '_', empty -> "unstamped"
inline std::string stamp_part(const char* stamp) {
    std::string s;
    for (const char* c = stamp ? stamp : ""; *c && s.size() < 40; ++c)
        s.push_back((isalnum((unsigned char)*c) || strchr("+._-", *c)) ? *c : '_');
    return s.empty() ? std::string("unstamped") : s;
}

// Where the shader caches live and which records seed them (shaders_dk.cpp, at static init):
//   seed  YEXP_DK_TRANS_SEED when set (override); else, unless YEXP_DK_TRANS_AUTO=0, the records file beside
//         YEXP_DKSH_PACK when it exists (auto)
//   dir   WWHD_DK_SHADER_CACHE_DIR when set (override); else, with a seed file that exists and a home folder,
//         <home>/dk-<stamp>-<seed size hex>: one dir per package stamp and records file, so a dir an older package
//         (or older records) filled never blocks the seed (seed_copy fills only a dir without its own file);
//         else none (the working directory, as before)
// size_of(path): the file's size, < 0 when missing.
struct Plan {
    std::string dir;   // "" = the working directory
    std::string seed;  // "" = no seed
    bool autoSeed = false, derivedDir = false;
    std::string note;  // what was decided, for the log ("" when nothing was asked or found)
};
inline bool word_set(const char* w) { return w && *w; }
inline Plan plan(const char* cacheDirWord, const char* seedWord, const char* packWord, const char* autoWord,
                 const char* home, const char* stamp, long long (*size_of)(const char*)) {
    Plan p;
    long long seedSize = -1;
    if (word_set(seedWord)) {
        p.seed = seedWord;
        seedSize = size_of(seedWord);
    } else if (word_set(packWord) && !(word_set(autoWord) && !strcmp(autoWord, "0"))) {
        const std::string r = records_beside(packWord);
        const long long sz = r.empty() ? -1 : size_of(r.c_str());
        if (sz > 8) {  // more than the WDT1 header
            p.seed = r;
            p.autoSeed = true;
            seedSize = sz;
            p.note = "records beside the pack: " + r;
        } else if (!r.empty()) {
            p.note = "no records beside the pack (" + r + "): every new variant runs the decompiler";
        }
    } else if (word_set(packWord)) {
        p.note = "records beside the pack not used (YEXP_DK_TRANS_AUTO=0)";
    }
    if (word_set(cacheDirWord)) {
        p.dir = cacheDirWord;
    } else if (seedSize > 0 && word_set(home)) {
        std::string h = home;
        while (h.size() > 1 && h.back() == '/') h.pop_back();
        char hex[24];
        snprintf(hex, sizeof hex, "%llx", seedSize);
        p.dir = h + "/dk-" + stamp_part(stamp) + "-" + hex;
        p.derivedDir = true;
        p.note += std::string(p.note.empty() ? "" : "; ") + "cache dir " + p.dir + " (package stamp + records size)";
    }
    return p;
}

}  // namespace dkseed
