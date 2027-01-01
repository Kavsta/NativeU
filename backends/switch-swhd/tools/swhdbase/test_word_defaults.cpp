// SPDX-License-Identifier: MPL-2.0
// (base/p6) MPL-2.0. Host test of package 6's built-in word defaults (runtime/src/yexp/yexp_word_defaults.h):
// the word table. For every default word, through the reader the build uses: unset -> after the defaults it is ON (the
// 09-best value); =0 in the env -> OFF (the old behaviour). Plus: apply() keeps explicit values, the Yoshi table wins
// over the common table (WWHD_DYNAMIC_RES 0.55, not 0), SO_REUSE is not a default, every key has a reader check here.
// Synthetic env (a map), no game data.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <map>
#include <set>
#include <string>

#include "yexp_word_defaults.h"
#include "dynres_steady.h"
#include "tex_check.h"
#include "yexp_core3.h"
#include "yexp_so_cpu.h"
#include "strict_mul.h"
#include "yexp_gs.h"
#include "yexp_rect.h"  // (gapsrect proposal) parse_mode
#include "postcut.h"    // (post1231) word_on
#include "detile_fast.h"  // (best1231) word_on
#include "image_chunks_start.h"  // (best0101) chunks_start::parse
#include "padkit/padkit.h"  // (pmcs-gamepad0101) the pop-up + pointer words as the Switch glue parses them

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

using Env = std::map<std::string, std::string>;
static const char* word(const Env& e, const char* k) {
    auto it = e.find(k);
    return it == e.end() ? nullptr : it->second.c_str();
}
static constexpr size_t kYoshi = std::size(yexpwords::kYoshiP6) + std::size(yexpwords::kYoshiP8) +
                                 std::size(yexpwords::kYoshiS2) + std::size(yexpwords::kYoshiF1) +
                                 std::size(yexpwords::kYoshiB1) +
                                 std::size(yexpwords::kYoshiC1) +
                                 std::size(yexpwords::kYoshiD1) +
                                 std::size(yexpwords::kYoshiE1);  // (base/p8, shared2, feat, best1230, post1231, best1231, best0101)
static constexpr size_t kAll = kYoshi + std::size(yexpwords::kYoshiP6Core3);
// (base/generic) generic words a title's boot adds beyond its own tables: Yoshi AUDOUT_DRAIN, FS_CPAK (DYNRES_STEADY
// is already Yoshi's); pmcs also DYNRES_STEADY (and, dev builds, the agent word YEXP_REMOTE_FRESH); both the three dev-only
// diagnostics (WWHD_FPS, YEXP_STATS, YEXP_SHOT_CHORD). Values: test_generic_words.cpp.
// (shared2) a player build (YEXP_DEV_TOOLS=0, which defines YEXP_RELEASE) has no dev rows; pmcs dev adds YEXP_REMOTE_FRESH
static constexpr size_t kGenericNewYoshi = YEXP_DEV_TOOLS ? 5 : 2, kGenericNewPmcs = YEXP_DEV_TOOLS ? 7 : 3;
static bool is_generic(const yexpwords::Default* t, size_t n, const char* k) {
    for (size_t i = 0; i < n; i++)
        if (!std::strcmp(t[i].key, k)) return true;
    return false;
}

// yexp_main.cpp's boot: env file / --set= first (here: `given`), then yexpwords::apply_boot (the function the build calls)
// with the core-3 rule as cores::allowed() (the launch's mask + YEXP_CORE3, read after the Yoshi words are in)
static Env boot(const Env& given, bool yoshi = true, int* setCount = nullptr, uint64_t mask = 0xf) {
    Env env = given;
    auto get = [&env](const char* k) -> const char* {
        auto it = env.find(k);
        return it == env.end() ? nullptr : it->second.c_str();
    };
    auto set = [&env](const char* k, const char* v) { env[k] = v; };
    int logged = 0, yoshiSet = 0;  // yoshiSet: sets of a Yoshi-table key (the common table's rows not counted)
    static constexpr yexpwords::Default kCommon[] = {{"WWHD_DYNAMIC_RES", "0"}, {"SCBL_FSR", "0"}};  // (yexp_main.cpp's)
    auto log = [&](const char* k, const char* v) {
        logged++;
        bool common = false;
        for (const auto& c : kCommon) common |= !std::strcmp(c.key, k) && !std::strcmp(c.value, v);
        yoshiSet += !common;
    };
    const int n = yexpwords::apply_boot(yoshi, kCommon, get, set, log,
                                        [&] { return yexpcore3::allowed(true, true, mask, get("YEXP_CORE3")); });
    CHECK(logged == n);
    if (setCount) *setCount = yoshiSet;
    return env;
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
    {"WWHD_DYNAMIC_RES", [](const char* e) { return yexpwords::dynres_on(e) && std::fabs(yexpwords::dynres_lo(e) - 0.55f) < 1e-6f; }},
    {"YEXP_DYNRES_STEADY", [](const char* e) { return steadyres::on_from_env(e); }},
    {"YEXP_CORE3", [](const char* e) { return yexpcore3::allowed(true, true, 0xf, e); }},
    {"WWHD_DK_ASYNC_COPY", [](const char* e) { return yexpwords::async_copy_on(e, false); }},
    {"WWHD_DK_ASYNC_COPY_CORE", [](const char* e) { return yexpwords::async_copy_core(e, true, false) == 3; }},
    {"YEXP_TEX_FIRST_N", [](const char* e) { return gfxdk::tex_first_n_parse(e) == 256; }},
    // (base/p8)
    {"YEXP_SO_WHOLE", [](const char* e) { return yexp_so::parse_whole(e) == 1; }},
    {"YEXP_JOIN_FAST", [](const char* e) { return yexpwords::exact_one(e); }},
    {"YEXP_MUTEX_SPIN_US", [](const char* e) { return yexpwords::mutex_spin_ns(e) == 50000; }},
    // (shared2) surfaces.cpp env_flag(name, false): a value not starting with '0' is on
    {"WWHD_DK_DEPTH_COMPRESSION", [](const char* e) { return e && *e ? *e != '0' : false; }},
    // (feat-yoshifeat) yexp_so_glue.cpp mode(): parse_mode != 0 runs stream-out on the CPU; strict_mul.h: vertex stage only
    {"YEXP_SO_CPU", [](const char* e) { return yexp_so::parse_mode(e) == 1; }},
    {"YEXP_STRICT_MUL", [](const char* e) { return gfxdk::strict_mul_parse(e) == gfxdk::kStrictMulVertex; }},
    // (best1230) yexp_heapidx.cpp yexp_hx_decide: exactly "1"; threads.cpp mutex_fast(): exact_one; yexp_gs.cpp parse_mode
    {"YEXP_HEAPIDX", [](const char* e) { return yexpwords::exact_one(e); }},
    {"YEXP_HEAPIDX_ALLOC", [](const char* e) { return yexpwords::exact_one(e); }},
    {"YEXP_MUTEX_FAST", [](const char* e) { return yexpwords::exact_one(e); }},
    {"YEXP_GS", [](const char* e) { return yexp_gs::parse_mode(e) == 1; }},
    // yexp_rect.cpp yexp_rect_mode(): 1 = on, no log
    {"YEXP_RECT", [](const char* e) { return yexp_rect::parse_mode(e) == 1; }},
    // (post1231) surfaces.cpp / backend.cpp: postcut::word_on
    {"YEXP_PAD_MIRROR", [](const char* e) { return postcut::word_on(e); }},
    {"YEXP_PRESENT_PLAIN", [](const char* e) { return postcut::word_on(e); }},
    // (best1231) surfaces.cpp fast_thick: detilefast::word_on
    {"WWHD_DK_FAST_DETILE_THICK", [](const char* e) { return detilefast::word_on(e); }},
    // (best0101) threads.cpp mutex_lean_decide: exact_one (and MUTEX_FAST on: kYoshiB1); memory.cpp memory_init: parse
    {"YEXP_MUTEX_LEAN", [](const char* e) { return yexpwords::exact_one(e); }},
    {"WWHD_DK_IMAGE_CHUNKS_START", [](const char* e) { return gfxdk::chunks_start::parse(e) == 4; }},
};

static void test_table() {
    std::set<std::string> keys;
    for (const auto* t : {&yexpwords::kYoshiP6[0], &yexpwords::kYoshiP8[0], &yexpwords::kYoshiS2[0], &yexpwords::kYoshiF1[0],
                          &yexpwords::kYoshiB1[0], &yexpwords::kYoshiC1[0],
                          &yexpwords::kYoshiD1[0], &yexpwords::kYoshiE1[0], &yexpwords::kYoshiP6Core3[0]}) {
        const size_t n = t == yexpwords::kYoshiP6   ? std::size(yexpwords::kYoshiP6)
                         : t == yexpwords::kYoshiP8 ? std::size(yexpwords::kYoshiP8)
                         : t == yexpwords::kYoshiS2 ? std::size(yexpwords::kYoshiS2)
                         : t == yexpwords::kYoshiF1 ? std::size(yexpwords::kYoshiF1)
                         : t == yexpwords::kYoshiB1 ? std::size(yexpwords::kYoshiB1)
                         : t == yexpwords::kYoshiC1 ? std::size(yexpwords::kYoshiC1)
                         : t == yexpwords::kYoshiD1 ? std::size(yexpwords::kYoshiD1)
                         : t == yexpwords::kYoshiE1 ? std::size(yexpwords::kYoshiE1)
                                                    : std::size(yexpwords::kYoshiP6Core3);
        for (size_t i = 0; i < n; i++) {
            CHECK(keys.insert(t[i].key).second);  // unique over both tables
            bool covered = false;
            for (const auto& r : kReaders) covered |= !std::strcmp(r.key, t[i].key);
            CHECK(covered);  // every default has its reader check below
        }
    }
    CHECK(!std::strcmp(yexpwords::kYoshiP6Core3[0].key, "WWHD_DK_ASYNC_COPY") && std::size(yexpwords::kYoshiP6Core3) == 2);
    CHECK(keys.size() == std::size(kReaders));
    CHECK(!keys.count("YEXP_SO_REUSE"));  // never measured alone on HW: not a default
    CHECK(!keys.count("YEXP_IDX_KEEP") && !keys.count("YEXP_IDX_PERSIST"));  // (base/p8) words until an HW verify arm
    CHECK(keys.count("YEXP_SO_WHOLE") && keys.count("YEXP_SO_AOT"));  // whole needs AOT: both defaults
    CHECK(std::size(yexpwords::kYoshiP8) == 3);
    CHECK(std::size(yexpwords::kYoshiS2) == 1 && keys.count("WWHD_DK_DEPTH_COMPRESSION"));  // (shared2, 12-29)
    // (feat-yoshifeat) exactly the two picture fixes; STRICT_MUL is the vertex stage only (the pack's translation mode:
    // titles/yoshi/title.toml strict_mul = "vs"; "1"/"all" would ask ~116 PS the pack does not have)
    CHECK(std::size(yexpwords::kYoshiF1) == 3 && keys.count("YEXP_SO_CPU") && keys.count("YEXP_STRICT_MUL") &&
          keys.count("YEXP_RECT"));  // (+ the clear helper's rects)
    for (const auto& d : yexpwords::kYoshiF1)
        if (!std::strcmp(d.key, "YEXP_STRICT_MUL")) CHECK(!std::strcmp(d.value, "vs"));
        else CHECK(!std::strcmp(d.value, "1"));  // SO_CPU=1, not the verify mode 2
    CHECK(keys.count("YEXP_DYNRES_STEADY") && keys.count("WWHD_DYNAMIC_RES"));  // steady only with its floor
    // (best1230) exactly the HW-proven four, all "1"; ALLOC only together with the index; no verify / stats word
    CHECK(std::size(yexpwords::kYoshiB1) == 4 && keys.count("YEXP_HEAPIDX") && keys.count("YEXP_HEAPIDX_ALLOC") &&
          keys.count("YEXP_MUTEX_FAST") && keys.count("YEXP_GS"));
    for (const auto& d : yexpwords::kYoshiB1) CHECK(!std::strcmp(d.value, "1"));
    CHECK(!keys.count("YEXP_HEAPIDX_VERIFY") && !keys.count("YEXP_HEAPIDX_STATS"));
    // (post1231) exactly the two post-chain cuts, both "1"
    CHECK(std::size(yexpwords::kYoshiC1) == 2 && keys.count("YEXP_PAD_MIRROR") && keys.count("YEXP_PRESENT_PLAIN"));
    for (const auto& d : yexpwords::kYoshiC1) CHECK(!std::strcmp(d.value, "1"));
    // (best1231) exactly the thick detiling word, "1"
    CHECK(std::size(yexpwords::kYoshiD1) == 1 && keys.count("WWHD_DK_FAST_DETILE_THICK"));
    for (const auto& d : yexpwords::kYoshiD1) CHECK(!std::strcmp(d.value, "1"));
    // (best0101) exactly LEAN=1 + CHUNKS_START=4; LEAN needs the word mutex, so YEXP_MUTEX_FAST must be a default too
    CHECK(std::size(yexpwords::kYoshiE1) == 2 && keys.count("YEXP_MUTEX_LEAN") && keys.count("WWHD_DK_IMAGE_CHUNKS_START"));
    for (const auto& d : yexpwords::kYoshiE1)
        if (!std::strcmp(d.key, "YEXP_MUTEX_LEAN")) CHECK(!std::strcmp(d.value, "1"));
        else CHECK(!std::strcmp(d.value, "4"));
    CHECK(keys.count("YEXP_MUTEX_FAST"));
    CHECK(gfxdk::chunks_start::parse("4") == 4 && gfxdk::chunks_start::parse("0") == 0);
}

// the word table: unset -> on, =0 -> off, each word alone (the others stay at their defaults)
static void test_unset_on_zero_off() {
    int n = 0;
    const Env plain = boot({}, true, &n);
    CHECK(n == int(kAll + kGenericNewYoshi));
    for (const auto& r : kReaders) {
        const char* v = word(plain, r.key);
        CHECK(v != nullptr);
        CHECK(r.on(v));
        CHECK(!r.on(nullptr));  // no reader is on without the word: the table is what turns it on
        const Env off = boot({{r.key, "0"}});
        CHECK(!std::strcmp(word(off, r.key), "0"));  // an explicit 0 is kept
        CHECK(!r.on(word(off, r.key)));
        const bool c3off = !std::strcmp(r.key, "YEXP_CORE3");  // (YEXP_CORE3=0 also drops the async pair: test_core3_gate)
        for (const auto& o : kReaders)  // the other words keep their defaults
            if (std::strcmp(o.key, r.key) && !(c3off && !std::strncmp(o.key, "WWHD_DK_ASYNC_COPY", 18))) CHECK(o.on(word(off, o.key)));
    }
}

// without the defaults (the old build / non-Yoshi titles) every word is off: the table is what turns them on
static void test_off_without_table() {
    for (const auto t : {yexpwords::Title::yoshi, yexpwords::Title::pmcs, yexpwords::Title::other}) {  // (base/generic)
        Env e;
        const int n = yexpwords::apply_generic(
            t, [&](const char* k) -> const char* { return word(e, k); }, [&](const char* k, const char* v) { e[k] = v; },
            [](const char*, const char*) {});
        CHECK(n == int(t == yexpwords::Title::yoshi ? 3 + 3 * YEXP_DEV_TOOLS : 3 + 4 * YEXP_DEV_TOOLS) && e.size() == size_t(n));  // generic + dev rows (dev builds)
    }
    const Env other = boot({}, false);
    CHECK(!std::strcmp(word(other, "WWHD_DYNAMIC_RES"), "0"));  // the common table's value for other titles
    for (const auto& r : kReaders)  // only the generic words are on without a title table
        if (!is_generic(yexpwords::kGenericOther, yexpwords::kGenericOtherCount, r.key)) CHECK(!r.on(word(other, r.key)));
}

static void test_precedence_and_values() {
    // Yoshi value beats the common table; an explicit value beats both
    CHECK(!std::strcmp(word(boot({}), "WWHD_DYNAMIC_RES"), "0.55"));
    CHECK(!std::strcmp(word(boot({{"WWHD_DYNAMIC_RES", "0.7"}}), "WWHD_DYNAMIC_RES"), "0.7"));
    CHECK(!std::strcmp(word(boot({{"YEXP_TEX_FIRST_N", "64"}}), "YEXP_TEX_FIRST_N"), "64"));
    int n = 0;
    boot({{"YEXP_RDV_FAST", "1"}, {"YEXP_CORE3", "0"}}, true, &n);
    CHECK(n == int(kYoshi + kGenericNewYoshi) - 2);  // YEXP_CORE3=0: the async pair is not defaulted either
    // an empty value counts as set (getenv returns ""): the default is not applied, the readers read "" as off/fallback
    const Env empty = boot({{"YEXP_MP_QUIET", ""}});
    CHECK(!std::strcmp(word(empty, "YEXP_MP_QUIET"), ""));
    CHECK(!yexpwords::exact_one(""));
}

// the async copy pair needs core 3: a launch without it, or YEXP_CORE3=0, keeps the copy off (the old behaviour)
static bool async_on(const Env& e) {
    return yexpwords::async_copy_on(word(e, "WWHD_DK_ASYNC_COPY"), false);  // (fallback core3(): off, WWHD_CORE3=0)
}
static void test_core3_gate() {
    int n = 0;
    const Env nomask = boot({}, true, &n, 0x7);
    CHECK(n == int(kYoshi + kGenericNewYoshi));
    CHECK(!word(nomask, "WWHD_DK_ASYNC_COPY") && !word(nomask, "WWHD_DK_ASYNC_COPY_CORE") && !async_on(nomask));
    CHECK(yexpwords::exact_one(word(nomask, "YEXP_RDV_FAST")));  // the rest still defaulted
    const Env off = boot({{"YEXP_CORE3", "0"}});
    CHECK(!word(off, "WWHD_DK_ASYNC_COPY") && !async_on(off));
    CHECK(async_on(boot({})));
    // asked explicitly without core 3: the env decides, clamped to core 2 as before
    const Env asked = boot({{"WWHD_DK_ASYNC_COPY", "1"}, {"WWHD_DK_ASYNC_COPY_CORE", "3"}}, true, nullptr, 0x7);
    CHECK(async_on(asked) && yexpwords::async_copy_core(word(asked, "WWHD_DK_ASYNC_COPY_CORE"), false, false) == 2);
    CHECK(!std::strcmp(yexpwords::kMarker, "word defaults p8 s2 f1 b1 c1 d1 e1"));  // the packager greps the ELF for it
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
    // (base/p8) YEXP_MUTEX_SPIN_US: microseconds -> ns, <= 0 off, capped at 2000 us
    CHECK(mutex_spin_ns(nullptr) == 0 && mutex_spin_ns("") == 0 && mutex_spin_ns("0") == 0 && mutex_spin_ns("-5") == 0);
    CHECK(mutex_spin_ns("1") == 1000 && mutex_spin_ns("2000") == 2000000 && mutex_spin_ns("5000") == 2000000);
    CHECK(yexp_so::parse_whole("2") == 2 && yexp_so::parse_whole("0") == 0 && yexp_so::parse_whole(nullptr) == 0);
}

// (swhd-base shared1) Color Splash's title table: its words for a pmcs boot, never for Yoshi or other titles;
// explicit values win; none of them is a Yoshi speed word; the Yoshi boot is exactly package 8's
static Env boot_title(const Env& given, yexpwords::Title t, int* count = nullptr) {
    Env env = given;
    auto get = [&env](const char* k) -> const char* {
        auto it = env.find(k);
        return it == env.end() ? nullptr : it->second.c_str();
    };
    auto set = [&env](const char* k, const char* v) { env[k] = v; };
    static constexpr yexpwords::Default kCommon[] = {{"WWHD_DYNAMIC_RES", "0"}, {"SCBL_FSR", "0"}};
    int logged = 0;
    const int n = yexpwords::apply_boot(t, kCommon, get, set, [&](const char*, const char*) { logged++; },
                                        [&] { return yexpcore3::allowed(true, true, 0xf, get("YEXP_CORE3")); });
    CHECK(n == logged);
    if (count) *count = n;
    return env;
}
static void test_pmcs_table() {
    using yexpwords::Title;
    const char* want[][2] = {{"PMCS_TV", "1"}, {"WWHD_DK_SKIP_TV", "0"}, {"YEXP_SINGLE_CHANNEL_REPLICATE", "1"},
                             {"YEXP_TEX_PER_USE", "1"}, {"YEXP_HUD_DEPTH", "1"},
                             {"YEXP_SHADER_SPEC", "1"}, {"YEXP_VPAD_TOUCH", "1"}, {"YEXP_PAD_POPUP", "StickR:2000"},
                             {"YEXP_PAD_POINTER", "auto"}};
    // (shared2) YEXP_REMOTE_FRESH: the generic dev table's (agent word, dev builds only), no longer a kPmcs row
    CHECK(!!word(boot_title({}, Title::pmcs), "YEXP_REMOTE_FRESH") == bool(YEXP_DEV_TOOLS));  // agent word: dev builds only
    CHECK(std::size(yexpwords::kPmcs) == std::size(want));
    int n = 0;
    const Env p = boot_title({}, Title::pmcs, &n);
    CHECK(n == int(std::size(want) + kGenericNewPmcs) + 2);  // + generic + the common table
    for (const auto& w : want) CHECK(word(p, w[0]) && !std::strcmp(word(p, w[0]), w[1]));
    for (const auto& r : kReaders)  // no Yoshi speed word for Color Splash beyond the generic set
        if (!is_generic(yexpwords::kGenericPmcs, yexpwords::kGenericPmcsCount, r.key)) CHECK(!r.on(word(p, r.key)));
    CHECK(!std::strcmp(word(p, "WWHD_DYNAMIC_RES"), "0"));
    const Env y = boot_title({}, Title::yoshi), o = boot_title({}, Title::other);
    for (const auto& w : want) {  // Yoshi / others never get them, unless the word is generic for that title
        CHECK(!word(y, w[0]) || is_generic(yexpwords::kGenericYoshi, yexpwords::kGenericYoshiCount, w[0]));
        CHECK(!word(o, w[0]) || is_generic(yexpwords::kGenericOther, yexpwords::kGenericOtherCount, w[0]));
    }
    CHECK(!word(y, "YEXP_REMOTE_FRESH") && !word(y, "PMCS_TV"));
    CHECK(y == boot({}));  // the Yoshi boot = package 8's (bool form)
    CHECK(o == boot({}, false));
    const Env x = boot_title({{"PMCS_TV", "0"}, {"YEXP_REMOTE_FRESH", "0"}}, Title::pmcs, &n);
    CHECK(!std::strcmp(word(x, "PMCS_TV"), "0") && !std::strcmp(word(x, "YEXP_REMOTE_FRESH"), "0") && n == int(8 + kGenericNewPmcs - (YEXP_DEV_TOOLS ? 1 : 0)) + 2);
    CHECK(gfxdk::tex_per_use_parse(word(p, "YEXP_TEX_PER_USE")) && !gfxdk::tex_per_use_parse(word(y, "YEXP_TEX_PER_USE")));
    CHECK(!std::strcmp(yexpwords::kPmcsMarker, "word defaults pmcs-s3"));
    // (pmcs-look + pmcs-gamepad0101) the words as input_switch.cpp parses them: pop-up on the right stick click held
    // 2 s, the pointer on (gyro auto), none refused (a refused pointer = bad & 2, or & 8 when it would share the
    // pop-up's button: the right stick CLICK is not the cursor's, only the stick's movement is)
    padkit::Words pw;
    CHECK(padkit::parse_words(word(p, "YEXP_PAD_POPUP"), word(p, "YEXP_PAD_POINTER"), pw) == 0u);
    CHECK(pw.popup.mask == 0x00020000u && pw.popup.hold_ns == 2000000000ull);
    CHECK(pw.pointer.enabled && pw.pointer.policy == padkit::screen::Policy::automatic);
    CHECK(pw.pointer.click == 0x8000u && pw.pointer.close == 0x4000u);  // A touches, B puts the panel back
    CHECK(!(padkit::pointer::Cursor::owned(pw.pointer) & pw.popup.mask));
    CHECK(!word(p, "YEXP_GAMEPAD_PIP") && !word(p, "YEXP_TOUCH_ON_TV"));  // TV picture whole until popped
    CHECK(!word(y, "YEXP_VPAD_TOUCH") && !word(y, "YEXP_PAD_POPUP") && !word(y, "YEXP_PAD_POINTER"));
    CHECK(!word(o, "YEXP_VPAD_TOUCH") && !word(o, "YEXP_PAD_POPUP") && !word(o, "YEXP_PAD_POINTER"));
    // YEXP_HUD_DEPTH: draw.cpp reads kHudDepthWord through exact_one: on for Color Splash, off for Yoshi
    CHECK(!std::strcmp(yexpwords::kHudDepthWord, "YEXP_HUD_DEPTH"));
    CHECK(yexpwords::exact_one(word(p, yexpwords::kHudDepthWord)) && !yexpwords::exact_one(word(y, yexpwords::kHudDepthWord)));
}

int main() {
    test_pmcs_table();
    test_table();
    test_unset_on_zero_off();
    test_off_without_table();
    test_precedence_and_values();
    test_core3_gate();
    test_reader_rules();
    {  // YEXP_NO_PCV implies WWHD_STUDY_NO_PCV, never the other way, and never overwrites it
        const auto alias = [](Env e, bool* changed) {
            *changed = yexpwords::alias_words(
                [&](const char* k) -> const char* { const auto it = e.find(k); return it == e.end() ? nullptr : it->second.c_str(); },
                [&](const char* k, const char* v) { e[k] = v; });
            return e;
        };
        bool c = false;
        CHECK(alias({{"YEXP_NO_PCV", "1"}}, &c).at("WWHD_STUDY_NO_PCV") == "1" && c);
        CHECK(alias({}, &c).empty() && !c);
        CHECK(alias({{"WWHD_STUDY_NO_PCV", "1"}}, &c).size() == 1 && !c);
        CHECK(alias({{"YEXP_NO_PCV", "1"}, {"WWHD_STUDY_NO_PCV", "x"}}, &c).at("WWHD_STUDY_NO_PCV") == "x" && !c);
    }
    if (g_fail) {
        std::fprintf(stderr, "%d checks failed\n", g_fail);
        return 1;
    }
    std::printf("word defaults: %zu words, all checks passed\n", kAll);
    return 0;
}
