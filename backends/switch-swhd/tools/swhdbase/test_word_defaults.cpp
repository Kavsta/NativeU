// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (base/p6) licence TBD by USER. Host test of package 6's built-in word defaults (runtime/src/yexp/yexp_word_defaults.h):
// the word table. For every default word, through the reader the build uses: unset -> after the defaults it is ON (the
// 09-best value); =0 in the env -> OFF (the old behaviour). Plus: apply() keeps explicit values, the Yoshi table wins
// over the common table (WWHD_DYNAMIC_RES 0.6, not 0), SO_REUSE is not a default, every key has a reader check here.
// Synthetic env (a map), no game data.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>

#include "yexp_word_defaults.h"
#include "dynres_steady.h"
#include "tex_check.h"
#include "yexp_core3.h"
#include "yexp_so_cpu.h"

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

using Env = std::map<std::string, std::string>;

// the boot order of yexp_main.cpp: env file / --set= first (here: `given`), then the Yoshi table, then the common table
static Env boot(const Env& given, bool yoshi = true, int* setCount = nullptr) {
    Env env = given;
    auto get = [&env](const char* k) -> const char* {
        auto it = env.find(k);
        return it == env.end() ? nullptr : it->second.c_str();
    };
    auto set = [&env](const char* k, const char* v) { env[k] = v; };
    int logged = 0;
    auto log = [&logged](const char*, const char*) { logged++; };
    int n = 0;
    if (yoshi) n = yexpwords::apply(yexpwords::kYoshiP6, std::size(yexpwords::kYoshiP6), get, set, log);
    static constexpr yexpwords::Default kCommon[] = {{"WWHD_DYNAMIC_RES", "0"}, {"SCBL_FSR", "0"}};  // (yexp_main.cpp's)
    yexpwords::apply(kCommon, std::size(kCommon), get, set, log);
    CHECK(logged >= n);
    if (setCount) *setCount = n;
    return env;
}
static const char* word(const Env& e, const char* k) {
    auto it = e.find(k);
    return it == e.end() ? nullptr : it->second.c_str();
}

// each default word's reader, as the build reads it: true = the feature is on
struct Reader {
    const char* key;
    bool (*on)(const char*);
};
static const Reader kReaders[] = {
    {"YEXP_RDV_FAST", [](const char* e) { return yexpwords::exact_one(e); }},
    {"YEXP_MP_QUIET", [](const char* e) { return yexpwords::exact_one(e); }},
    {"YEXP_SO_AOT", [](const char* e) { return yexp_so::parse_aot(e) == 1; }},
    {"WWHD_DYNAMIC_RES", [](const char* e) { return yexpwords::dynres_on(e) && std::fabs(yexpwords::dynres_lo(e) - 0.6f) < 1e-6f; }},
    {"YEXP_DYNRES_STEADY", [](const char* e) { return steadyres::on_from_env(e); }},
    {"YEXP_CORE3", [](const char* e) { return yexpcore3::allowed(true, true, 0xf, e); }},
    {"WWHD_DK_ASYNC_COPY", [](const char* e) { return yexpwords::async_copy_on(e, false); }},
    {"WWHD_DK_ASYNC_COPY_CORE", [](const char* e) { return yexpwords::async_copy_core(e, true, false) == 3; }},
    {"YEXP_TEX_FIRST_N", [](const char* e) { return gfxdk::tex_first_n_parse(e) == 256; }},
};

static void test_table() {
    std::set<std::string> keys;
    for (const auto& d : yexpwords::kYoshiP6) {
        CHECK(keys.insert(d.key).second);  // unique
        bool covered = false;
        for (const auto& r : kReaders) covered |= !std::strcmp(r.key, d.key);
        CHECK(covered);  // every default has its reader check below
    }
    CHECK(keys.size() == std::size(kReaders));
    CHECK(!keys.count("YEXP_SO_REUSE"));  // never measured alone on HW: not a default
    CHECK(keys.count("YEXP_DYNRES_STEADY") && keys.count("WWHD_DYNAMIC_RES"));  // steady only with its floor
}

// the word table: unset -> on, =0 -> off, each word alone (the others stay at their defaults)
static void test_unset_on_zero_off() {
    int n = 0;
    const Env plain = boot({}, true, &n);
    CHECK(n == int(std::size(yexpwords::kYoshiP6)));
    for (const auto& r : kReaders) {
        const char* v = word(plain, r.key);
        CHECK(v != nullptr);
        CHECK(r.on(v));
        CHECK(!r.on(nullptr));  // no reader is on without the word: the table is what turns it on
        const Env off = boot({{r.key, "0"}});
        CHECK(!std::strcmp(word(off, r.key), "0"));  // an explicit 0 is kept
        CHECK(!r.on(word(off, r.key)));
        for (const auto& o : kReaders)  // the other words keep their defaults
            if (std::strcmp(o.key, r.key)) CHECK(o.on(word(off, o.key)));
    }
}

// without the defaults (the old build / non-Yoshi titles) every word is off: the table is what turns them on
static void test_off_without_table() {
    const Env other = boot({}, false);
    CHECK(!std::strcmp(word(other, "WWHD_DYNAMIC_RES"), "0"));  // the common table's value for other titles
    for (const auto& r : kReaders) CHECK(!r.on(word(other, r.key)));
}

static void test_precedence_and_values() {
    // Yoshi value beats the common table; an explicit value beats both
    CHECK(!std::strcmp(word(boot({}), "WWHD_DYNAMIC_RES"), "0.6"));
    CHECK(!std::strcmp(word(boot({{"WWHD_DYNAMIC_RES", "0.7"}}), "WWHD_DYNAMIC_RES"), "0.7"));
    CHECK(!std::strcmp(word(boot({{"YEXP_TEX_FIRST_N", "64"}}), "YEXP_TEX_FIRST_N"), "64"));
    int n = 0;
    boot({{"YEXP_RDV_FAST", "1"}, {"YEXP_CORE3", "0"}}, true, &n);
    CHECK(n == int(std::size(yexpwords::kYoshiP6)) - 2);
    // an empty value counts as set (getenv returns ""): the default is not applied, the readers read "" as off/fallback
    const Env empty = boot({{"YEXP_MP_QUIET", ""}});
    CHECK(!std::strcmp(word(empty, "YEXP_MP_QUIET"), ""));
    CHECK(!yexpwords::exact_one(""));
}

static void test_reader_rules() {
    using namespace yexpwords;
    CHECK(exact_one("1") && !exact_one("0") && !exact_one("10") && !exact_one("yes") && !exact_one(nullptr));
    CHECK(dynres_on(nullptr) && dynres_on("") && dynres_on("1") && dynres_on("0.6") && !dynres_on("0") && !dynres_on("-1"));
    CHECK(std::fabs(dynres_lo("0.6") - 0.6f) < 1e-6f && std::fabs(dynres_lo("0.3") - 0.5f) < 1e-6f);
    CHECK(dynres_lo(nullptr) == 0.75f && dynres_lo("1") == 0.75f && dynres_lo("0") == 0.75f && dynres_lo("2") == 0.75f);
    CHECK(async_copy_on("1", false) && !async_copy_on("0", true) && async_copy_on(nullptr, true) && !async_copy_on(nullptr, false));
    CHECK(async_copy_on("", true) && !async_copy_on("", false));
    CHECK(async_copy_core("3", true, false) == 3 && async_copy_core("3", false, false) == 2);  // no core 3: clamped
    CHECK(async_copy_core("9", true, true) == 3 && async_copy_core("-1", true, true) == 0);
    CHECK(async_copy_core(nullptr, true, true) == 3 && async_copy_core(nullptr, true, false) == 0 && async_copy_core("", false, true) == 3);
    CHECK(gfxdk::tex_first_n_parse("0") == 32);  // =0: back to the old default interval
}

int main() {
    test_table();
    test_unset_on_zero_off();
    test_off_without_table();
    test_precedence_and_values();
    test_reader_rules();
    if (g_fail) {
        std::fprintf(stderr, "%d checks failed\n", g_fail);
        return 1;
    }
    std::printf("word defaults: %zu words, all checks passed\n", std::size(yexpwords::kYoshiP6));
    return 0;
}
