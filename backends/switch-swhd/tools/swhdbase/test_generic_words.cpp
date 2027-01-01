// SPDX-License-Identifier: MPL-2.0
// (base/generic) Host test: the compiled generic word tables (yexp_generic_words.h) match generic_set.tsv +
// overrides.tsv + detected.tsv (parsed here on its own, not with generic_gen.py), the boot applies them, and the Yoshi
// boot behaves as before the generic set. argv[1] = tools/swhdbase/generic. Synthetic env, no game data.
#include <cstdio>
#include <cstring>
#include <cstddef>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "yexp_word_defaults.h"
#include "audio_health.h"
#include "dynres_steady.h"
#include "yexp_keys.h"

static int g_fail = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        if (!(c)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            g_fail++;                                                         \
        }                                                                     \
    } while (0)

using Env = std::map<std::string, std::string>;
using Rows = std::vector<std::vector<std::string>>;
using Table = std::vector<std::pair<std::string, std::string>>;

static Rows tsv(const std::string& path, size_t cols) {
    std::ifstream f(path);
    CHECK(f.good());
    Rows out;
    for (std::string line; std::getline(f, line);) {
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> r;
        size_t from = 0;
        for (size_t tab; (tab = line.find('\t', from)) != std::string::npos; from = tab + 1) r.push_back(line.substr(from, tab - from));
        r.push_back(line.substr(from));
        CHECK(r.size() == cols);
        if (r.size() == cols) out.push_back(r);
    }
    return out;
}

static auto getter(Env& e) {
    return [&e](const char* k) -> const char* {
        const auto it = e.find(k);
        return it == e.end() ? nullptr : it->second.c_str();
    };
}
static auto setter(Env& e) {
    return [&e](const char* k, const char* v) { e[k] = v; };
}
static constexpr yexpwords::Default kCommon[] = {{"WWHD_DYNAMIC_RES", "0"}, {"SCBL_FSR", "0"}};
// the common table's rows before the generic set took the diagnostics over
static constexpr yexpwords::Default kCommonBefore[] = {
    {"WWHD_DYNAMIC_RES", "0"}, {"SCBL_FSR", "0"}, {"WWHD_FPS", "1"}, {"YEXP_STATS", "300"}};
static const auto kNoLog = [](const char*, const char*) {};
static Env boot(yexpwords::Title t, Env env = {}) {
    yexpwords::apply_boot(t, kCommon, getter(env), setter(env), kNoLog, [] { return true; });
    return env;
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string dir = argv[1];
    const Rows set = tsv(dir + "/generic_set.tsv", 7), over = tsv(dir + "/overrides.tsv", 5), det = tsv(dir + "/detected.tsv", 3);
    CHECK(!set.empty());
    const struct {
        const char* name;
        yexpwords::Title title;
        const yexpwords::Default* table;
        size_t n;
    } titles[] = {
        {"yoshi", yexpwords::Title::yoshi, yexpwords::kGenericYoshi, yexpwords::kGenericYoshiCount},
        {"pmcs", yexpwords::Title::pmcs, yexpwords::kGenericPmcs, yexpwords::kGenericPmcsCount},
        {"other", yexpwords::Title::other, yexpwords::kGenericOther, yexpwords::kGenericOtherCount},
    };
    for (const auto& t : titles) {
        Table want;
        std::set<std::string> absent;
        for (const auto& r : set) {
            if (r[2] != "runtime") {
                absent.insert(r[0]);
                continue;
            }
            std::string v;
            bool found = false;
            for (const auto& o : over)
                if (o[0] == t.name && o[1] == r[0]) found = true, v = o[2];
            if (!found) {
                bool detected = false;
                for (const auto& d : det) detected |= d[0] == t.name && d[1] == r[0];
                if (r[3] == "on" || (r[3] == "on-detected" && detected)) v = r[1];
                else v = "-";
            }
            if (v != "-") want.emplace_back(r[0], v);
            else absent.insert(r[0]);
        }
        Table have;
        for (size_t i = 0; i < t.n; i++) have.emplace_back(t.table[i].key, t.table[i].value);
        CHECK(have == want);
        for (const auto& [k, v] : have) CHECK(!absent.count(k));
        const Env plain = boot(t.title);
        for (const auto& [k, v] : want) {
            CHECK(plain.count(k) && plain.at(k) == v);
            CHECK(boot(t.title, {{k, "0"}}).at(k) == "0");  // the env file / --set= still wins
        }
    }
    CHECK(!std::strncmp(yexpwords::kGenericMarker, "word defaults generic-", 22));

    // Yoshi: the boot without the generic set vs with it. Only words whose reader gives the same answer unset may differ.
    Env before;
    const auto get = getter(before);
    const auto put = setter(before);
    yexpwords::apply(yexpwords::kYoshiP6, std::size(yexpwords::kYoshiP6), get, put, kNoLog);
    yexpwords::apply(yexpwords::kYoshiP8, std::size(yexpwords::kYoshiP8), get, put, kNoLog);
    yexpwords::apply(yexpwords::kYoshiS2, std::size(yexpwords::kYoshiS2), get, put, kNoLog);  // (shared2)
    yexpwords::apply(yexpwords::kYoshiF1, std::size(yexpwords::kYoshiF1), get, put, kNoLog);  // (feat-yoshifeat)
    yexpwords::apply(yexpwords::kYoshiB1, std::size(yexpwords::kYoshiB1), get, put, kNoLog);  // (best1230)
    yexpwords::apply(yexpwords::kYoshiC1, std::size(yexpwords::kYoshiC1), get, put, kNoLog);  // (post1231)
    yexpwords::apply(yexpwords::kYoshiD1, std::size(yexpwords::kYoshiD1), get, put, kNoLog);  // (best1231)
    yexpwords::apply(yexpwords::kYoshiE1, std::size(yexpwords::kYoshiE1), get, put, kNoLog);  // (best0101)
    yexpwords::apply(yexpwords::kYoshiP6Core3, std::size(yexpwords::kYoshiP6Core3), get, put, kNoLog);
    yexpwords::apply(kCommonBefore, std::size(kCommonBefore), get, put, kNoLog);
    const Env after = boot(yexpwords::Title::yoshi);
    std::set<std::string> added;
    for (const auto& [k, v] : before) {
#ifdef YEXP_RELEASE
        if (k == "WWHD_FPS" || k == "YEXP_STATS") {  // the dev-only diagnostics: a release build has none
            CHECK(!after.count(k));
            continue;
        }
#endif
        CHECK(after.count(k) && after.at(k) == v);
    }
    for (const auto& [k, v] : after)
        if (!before.count(k)) added.insert(k);
    #ifndef YEXP_RELEASE
    CHECK((added == std::set<std::string>{"YEXP_AUDOUT_DRAIN", "YEXP_FS_CPAK", "YEXP_SHOT_CHORD"}));
    CHECK(yexp::keys::shot_chord_on(nullptr) == yexp::keys::shot_chord_on(after.at("YEXP_SHOT_CHORD").c_str()));
#endif
    CHECK(audiohealth::drain_word(nullptr) == audiohealth::drain_word(after.at("YEXP_AUDOUT_DRAIN").c_str()));
    CHECK(after.at("YEXP_FS_CPAK") == "1");  // yexp_cpak_fs.cpp treats "1" as unset (test_generic_gen.py pins that line)
    CHECK(steadyres::on_from_env(after.at("YEXP_DYNRES_STEADY").c_str()));
    // no diag word after a boot, except (dev builds only) a title's dev: override
    for (const auto& t : titles) {
        const Env e = boot(t.title);
        for (const auto& r : set) {
            if (r[2] != "diag") continue;
            std::string v;
#ifndef YEXP_RELEASE
            for (const auto& o : over)
                if (o[0] == t.name && o[1] == r[0] && o[2].rfind("dev:", 0) == 0) v = o[2].substr(4);
#endif
            if (v.empty()) CHECK(!e.count(r[0]));
            else CHECK(e.count(r[0]) && e.at(r[0]) == v);
        }
    }

    if (g_fail) {
        std::fprintf(stderr, "%d checks failed\n", g_fail);
        return 1;
    }
    std::printf("generic words: %zu set rows, all checks passed\n", set.size());
    return 0;
}
