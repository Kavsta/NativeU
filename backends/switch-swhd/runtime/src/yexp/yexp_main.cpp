// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) The boot of Yoshi's Woolly World's recompiled code (pj023.rpx), adapted from scbl_main.cpp
// (pmcs-exp) the same boot for any YEXP_TITLE: the executable name and the default game folder come from CMake
// (scbl-nx, MPL-2.0). On the Switch everything it writes lives in the home folder (yexp_home.h);
// env.txt there or the --overlay file has KEY=VALUE lines put into the environment before the runtime starts.
// Headless (null renderer): yexp --game <dir> [--save <dir>] [--trace] [--missing].
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <vector>

#include "recomp_table.h"
#include "runtime.h"
#include "hle/yexp_cpak_fs.h"
#include "nativeu_settings.h"
#include "yexp_home.h"
#include "yexp_code_blocks.h"
#include "yexp_word_defaults.h"  // (base/p6) the Yoshi build's best words as defaults
#include "yexp_debug.h"  // (release defaults) the debug=off boot line
#include "yexp_run_place.h"  // (shared2) run folders: developer builds only
#include <thread>
#ifdef __SWITCH__
#include <switch.h>
#include "../platform/cores_switch.h"  // (base/steady) the [cores] line
#include <unistd.h>
namespace render { void register_deko3d(); }  // gfx/deko/backend.cpp
extern "C" { extern int __system_argc; extern char** __system_argv; }  // libnx: set before the constructors run
void scbl_install_crash_handler();  // scbl/crash_switch.cpp
#endif
#if defined(WWHD_HAS_VULKAN) || defined(WWHD_HAS_DEKO3D)
#define SCBL_HAS_RENDERER 1
#include "gfx/renderer.h"
#include "input.h"
#include "scbl/pad.h"
#endif

void mem_setup_heaps(uint32_t data_end);
void mem_init_data_imports(uint32_t alloc_slot, uint32_t alloc_ex_slot, uint32_t free_slot);
extern "C" const char g_guest_build_name[];
extern "C" const char g_guest_build_title_id[];
extern "C" const char g_guest_build_rpx_sha256[];

namespace {

#ifndef YEXP_RPX  // (pmcs-exp) CMakeLists.txt sets it per YEXP_TITLE
#define YEXP_RPX "pj023.rpx"
#endif
#ifndef YEXP_DEFAULT_GAME_DIR
#define YEXP_DEFAULT_GAME_DIR "sdmc:/switch/nxport-yoshi/content"
#endif
constexpr const char* kRpx = YEXP_RPX;

void init_data_imports() {
    uint32_t alloc = 0, alloc_ex = 0, free_ = 0;
    for (unsigned i = 0; i < g_recomp_import_count; i++) {
        const RecompImport& im = g_recomp_imports[i];
        if (im.is_func) continue;
        std::string n = im.name;
        if (n == "MEMAllocFromDefaultHeap") alloc = im.addr;
        else if (n == "MEMAllocFromDefaultHeapEx") alloc_ex = im.addr;
        else if (n == "MEMFreeToDefaultHeap") free_ = im.addr;
        else if (n == "__gh_FOPEN_MAX") st32(im.addr, 20);
        else if (n == "environ") st32(im.addr, im.addr + 0x10);  // an empty environment list
    }
    mem_init_data_imports(alloc, alloc_ex, free_);
}

}  // namespace

// A start that cannot work: one line that says why, and the normal way out (on the Switch back to the loader).
[[noreturn]] static void stop_boot(const std::string& why) {
    LOG("[boot] STOP: %s", why.c_str());
    log_flush();
#ifdef __SWITCH__
    yexp::leave(("boot stopped: " + why).c_str());
#else
    std::_Exit(3);
#endif
}

#ifdef __SWITCH__
// The program's arguments, as a remote-test agent gives them: --overlay=<folder with env.txt, or a .txt file>
// --remote-home=<the agent's nro>, and others that are not ours. The emulator passes none: for the rig, the lines of
// <home>/argv.txt stand in for them (read only when the loader gave no arguments) and take the same way from here on.
static const std::vector<std::string>& launch_args() {
    static const std::vector<std::string> args = [] {
        std::vector<std::string> v;
        for (int i = 0; i < __system_argc; i++) v.push_back(__system_argv[i]);
        if (v.size() > 1 || !YEXP_DEV_TOOLS) return v;  // argv.txt: the rig's, development builds only
        if (FILE* f = fopen((yexp::home_dir() + "/argv.txt").c_str(), "r")) {
            if (v.empty()) v.push_back("(argv.txt)");
            char line[1024];
            while (fgets(line, sizeof line, f)) {
                line[strcspn(line, "\r\n")] = 0;
                if (*line) v.push_back(line);
            }
            fclose(f);
        }
        return v;
    }();
    return args;
}
static const char* arg_value(const char* name) {
    const size_t n = strlen(name);
    const auto& args = launch_args();
    for (size_t i = 1; i < args.size(); i++)
        if (!args[i].compare(0, n, name) && args[i].size() > n && args[i][n] == '=') return args[i].c_str() + n + 1;
    return nullptr;
}
static std::string overlay_file(std::string path) {
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    if (path.size() >= 4 && path.compare(path.size() - 4, 4, ".txt") == 0) return path;
    return path + "/env.txt";
}
// What a word is when nothing sets it: this build starts as the player's review without any env file.
static constexpr yexpwords::Default kDefaults[] = {
    {"YEXP_GAME_DIR", YEXP_DEFAULT_GAME_DIR}, {"YEXP_SAVE_DIR", YEXP_HOME "/save"},
    {"SCBL_GAMEPAD", "1"},   {"YEXP_UNIMPL_CONTINUE", "1"}, {"WWHD_DYNAMIC_RES", "0"},
    {"SCBL_FSR", "0"},       {"WWHD_RES_SCALE", "0.875"}, {"WWHD_SALTYNX", "0"},        {"WWHD_CORE3", "0"},
    {"WWHD_GUEST_CORE3", "0"}, {"YEXP_WATCHDOG_S", "0"},
    // (base/generic) diagnostics (WWHD_FPS, YEXP_STATS) are dev-only rows of generic/overrides.tsv
};
// KEY=VALUE lines into the environment (the renderer's and the runtime's switches), before any static initialiser
// reads them (priority 101: libnx has mounted the SD card; the lines are logged in main): the --overlay file, or
// <home>/env.txt without one; then the defaults. (function statics: globals would be constructed after this)
static std::string& env_lines() {
    static std::string s;
    return s;
}
__attribute__((constructor(101))) static void read_env_txt() {
    yexp::install_write_guard();
    const char* overlay = arg_value("--overlay");
    const std::string path = overlay && *overlay ? overlay_file(overlay) : yexp::home_dir() + "/env.txt";
    std::string words;
    int count = 0;
    FILE* f = fopen(path.c_str(), "r");
    if (f) {
        char line[1024];
        size_t total = 0;
        while (fgets(line, sizeof line, f) && (total += strlen(line)) <= 64 * 1024) {
            char* e = strchr(line, '=');
            if (!e || line[0] == '#') continue;
            *e = 0;
            char* v = e + 1;
            v[strcspn(v, "\r\n")] = 0;
            setenv(nativeu::runtime_key(line).c_str(), v, 1);
            words += std::string("[env] ") + line + "=" + v + "\n";
            count++;
        }
        fclose(f);
    }
    for (const std::string& w : launch_args())  // --set=KEY=VALUE: single words over the file's (rig runs, comparisons)
        if (const size_t e = w.find('=', 6); w.compare(0, 6, "--set=") == 0 && e != std::string::npos) {
            setenv(nativeu::runtime_key(w.substr(6, e - 6)).c_str(), w.c_str() + e + 1, 1);
            words += "[env] argument " + w.substr(6) + "\n";
        }
    const auto env_get = [](const char* k) -> const char* { return getenv(k); };
    const auto env_set = [](const char* k, const char* v) { setenv(k, v, 1); };
    const auto log_default = [&words](const char* k, const char* v) { words += std::string("[env] default ") + k + "=" + v + "\n"; };
    if (yexpwords::alias_words(env_get, env_set)) words += "[env] alias YEXP_NO_PCV -> WWHD_STUDY_NO_PCV=1\n";
    // (swhd-base titles) the title's word-default table: titles/<t>/title.toml words = (CMake: YEXP_WORDS_TITLE)
#ifndef YEXP_WORDS_TITLE
#define YEXP_WORDS_TITLE other
#endif
    constexpr auto title = yexpwords::Title::YEXP_WORDS_TITLE;
    constexpr bool yoshi = title == yexpwords::Title::yoshi;
    // (base/p6) package 6: the measured best words first (yexp_word_defaults.h; =0 in the env turns each off), the async
    // copy pair only when core 3 is usable (cores::allowed() reads the mask + YEXP_CORE3, now set), then kDefaults
    yexpwords::apply_boot(title, kDefaults, env_get, env_set, log_default, [] { return cores::allowed(); });
    if (title == yexpwords::Title::pmcs) words += std::string("[env] ") + yexpwords::kPmcsMarker + "\n";
    if (yoshi) words += std::string("[env] ") + yexpwords::kMarker + (cores::allowed() ? " (core 3 usable)" : " (no core 3: async copy not defaulted)") + "\n";
    words += std::string("[env] ") + yexpwords::kGenericMarker + "\n";
    // (release defaults) one line a release smoke run asserts: debug=off, or the diagnostics that are on (yexp_debug.h)
    words += yexpdebug::boot_marker(env_get, YEXP_DEV_TOOLS) + "\n";
    // the file log from here on: a player build keeps error lines only (YEXP_LOG=1 = everything)
    yexpdebug::g_log_mode.store(yexpdebug::log_mode_from(env_get("YEXP_LOG"), YEXP_DEV_TOOLS));
    env_lines() = std::string("[env] --overlay ") + (overlay ? overlay : "(not given)") + " -> " + path + ": " +
                  (f ? "read OK" : "CANNOT BE READ") + ", " + std::to_string(count) + " words; game dir in effect " +
                  getenv("YEXP_GAME_DIR") + "\n" + words;
    yexp::code_blocks_start();  // (swhd-base port) YEXP_CODE_BLOCKS: before any thread of ours runs
}
// Save, shader caches and the rest live in the home folder; the log and pictures in the run folder
// sdmc:/nxport/runs/yexp-<unix time>/ (a remote-test agent fetches files from there only); <home>/logs if that fails.
// Player builds: <home>/logs/yexp.log only (yexp_run_place.h).
static void switch_start() {
    const std::string& home = yexp::home_dir();
    mkdir(home.c_str(), 0777);
    chdir(home.c_str());
    const char* agent = arg_value("--remote-home");
    if (!agent || !*agent) agent = getenv("YEXP_NEXT_LOAD");
    if (agent && *agent) yexp::set_next_load(agent);
    yexp::set_launch_args(launch_args());
    const std::string stamp = std::to_string((long long)time(nullptr));
    // (shared2) yexp_run_place.h: a player build (YEXP_DEV_TOOLS=OFF) never makes sdmc:/nxport/runs/yexp-<stamp>;
    // it keeps one rolling <home>/logs/yexp.log
    yexp::RunPlace place = yexp::run_place(YEXP_DEV_TOOLS, home, stamp);
    // the run folder first: the fs guard (yexp_home.cpp) lets a write through only below home or the run folder, so the
    // mkdir of sdmc:/nxport/runs/yexp-<stamp> is refused unless the run folder is set before it (shared2 rig s2g-p1)
    yexp::set_run_dir(place.dir);  // before the mkdir
    if (place.runFolder) {
        mkdir("sdmc:/nxport", 0777);
        mkdir(yexp::kRunsRoot, 0777);
        if (mkdir(place.dir.c_str(), 0777) != 0) place = yexp::run_place(YEXP_DEV_TOOLS, home, stamp, false);
    }
    if (!place.runFolder) mkdir(place.dir.c_str(), 0777);
    yexp::set_run_dir(place.dir);
    const std::string name = place.log;
    // the run folder's name for a remote-test agent (as NativeU does): the console clock is not the laptop's, so a
    // harness reads this instead of guessing the stamp. Folder name only ("yexp-<unix>"), or the whole path on the fallback.
    if (FILE* f = YEXP_DEV_TOOLS ? fopen("sdmc:/nxport/latest.txt", "w") : nullptr) {  // (agent only)
        const std::string& d = yexp::run_dir();
        const size_t cut = d.rfind('/');
        fprintf(f, "%s\n", d.compare(0, 18, "sdmc:/nxport/runs/") == 0 && cut != std::string::npos ? d.c_str() + cut + 1 : d.c_str());
        fclose(f);
    }
    // (fully buffered: core_switch.cpp's writer thread flushes it four times a second, the crash handler at once)
    if (freopen(yexp::run_file(name).c_str(), "w", stderr)) setvbuf(stderr, nullptr, _IOFBF, 64 * 1024);
    scbl_install_crash_handler();
    fprintf(stderr, "[yexp] run folder %s, home %s, next program %s; build %s %s\n", yexp::run_dir().c_str(), home.c_str(),
            agent && *agent ? agent : "(the loader's own)", __DATE__, __TIME__);
    fputs(env_lines().c_str(), stderr);
    fputs(yexp::code_blocks_lines().c_str(), stderr);
    fprintf(stderr, "[yexp] loader argc %d%s\n", __system_argc, __system_argc <= 1 && launch_args().size() > 1 ? ", arguments from argv.txt" : "");
    for (size_t i = 0; i < launch_args().size(); i++) fprintf(stderr, "[yexp] argv[%zu] %s\n", i, launch_args()[i].c_str());
    render::register_deko3d();
}
#endif

static bool is_dir(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
// (pmcs-exp) the system's language table (shared title 0005001B-1005C000, content/language.txt: the ISO codes of the
// console languages in their order), which SCIGetContentPath-based titles (Color Splash) read at boot and stop without.
// Not game content: a fixed list, written into the home folder where fs.cpp puts every other /vol/storage_mlc01 path.
static void write_sci_language() {
    std::string d = yexp::home_dir();
    for (const char* part : {"/vol", "/storage_mlc01", "/sys", "/title", "/0005001b", "/1005c000", "/content"}) {
        d += part;
        mkdir(d.c_str(), 0777);
    }
    const std::string f = d + "/language.txt";
    struct stat st;
    if (stat(f.c_str(), &st) == 0) return;
    if (FILE* o = fopen(f.c_str(), "wb")) {
        fputs("\"ja\",\"en\",\"fr\",\"de\",\"it\",\"es\",\"zh\",\"ko\",\"nl\",\"pt\",\"ru\",\"zh\"\n", o);
        fclose(o);
    }
}

// The game folder, its executable (the one this code was recompiled from) and its content, before anything starts
static void check_game() {
    if (!is_dir(config::game_dir)) stop_boot("no game folder " + config::game_dir);
    const std::string rpx = config::game_dir + "/code/" + kRpx;
    FILE* f = fopen(rpx.c_str(), "rb");
    if (!f) stop_boot("cannot open " + rpx);
#ifdef __SWITCH__
    Sha256Context ctx;
    sha256ContextCreate(&ctx);
    std::vector<uint8_t> buf(1 << 20);
    uint64_t size = 0;
    for (size_t n; (n = fread(buf.data(), 1, buf.size(), f)) > 0; size += n) sha256ContextUpdate(&ctx, buf.data(), n);
    uint8_t hash[SHA256_HASH_SIZE];
    sha256ContextGetHash(&ctx, hash);
    char hex[65];
    for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", hash[i]);
    if (strcasecmp(hex, g_guest_build_rpx_sha256) != 0) {
        fclose(f);
        stop_boot(rpx + " is not the executable this program was made from: sha256 " + hex + " (" + std::to_string(size) +
                  " bytes), expected " + g_guest_build_rpx_sha256);
    }
    LOG("[boot] %s: sha256 matches the recompiled build (%llu bytes)", kRpx, (unsigned long long)size);
#endif
    fclose(f);
    write_sci_language();
    yexp_cpak_fs::init();  // (logs why a pack is refused: missing part, version)
    if (!yexp_cpak_fs::ready() && !is_dir(config::game_dir + "/content"))
        stop_boot("no usable content pack (content.cpak and its parts, version 1), no content.wua and no loose content folder in " + config::game_dir);
}

int main(int argc, char** argv) {
#ifdef __SWITCH__
    switch_start();
    yexp::gpu_clock_start();   // before the boost: the clock it saves for the way out must not be FastLoad's GPU minimum
    yexp::load_boost_start();  // (swhd-base port) YEXP_LOAD_BOOST: from the start (the RPX check and load are boot work)
#endif
    config::game_dir.clear();  // (core.cpp starts them as "game" and "save": YEXP_GAME_DIR would never be read)
    config::save_dir.clear();
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--game") && i + 1 < argc) config::game_dir = argv[++i];
        else if (!strcmp(argv[i], "--save") && i + 1 < argc) config::save_dir = argv[++i];
        else if (!strcmp(argv[i], "--trace")) g_trace_hle = true;
        else if (!strcmp(argv[i], "--missing")) {
            // the imported functions the runtime does not implement yet, one "lib name" a line
            unsigned n = 0;
            for (unsigned k = 0; k < g_recomp_import_count; k++) {
                const RecompImport& im = g_recomp_imports[k];
                if (im.is_func && !hle_find(im.lib, im.name)) printf("%s %s\n", im.lib, im.name), n++;
            }
            fprintf(stderr, "%u of %u imported functions missing\n", n, g_recomp_import_count);
            return 0;
        }
#ifdef __SWITCH__
        else continue;  // (--overlay=, --remote-home= and whatever else an agent passes: read above, or not ours)
#else
        else {
            fprintf(stderr, "usage: %s --game <extracted game: code/ content/ meta/> [--save <dir>] [--trace] [--missing]\n", argv[0]);
            return 2;
        }
#endif
    }
    // (yoshi-exp) YEXP_GAME_DIR / YEXP_SAVE_DIR (env.txt): a game folder (code/ content/ meta/, loose files) or save
    // folder elsewhere on the card, absolute ("sdmc:/...") or relative to sdmc:/switch/yexp
    if (config::game_dir.empty()) { const char* e = getenv("YEXP_GAME_DIR"); if (e && *e) config::game_dir = e; }
    if (config::save_dir.empty()) { const char* e = getenv("YEXP_SAVE_DIR"); if (e && *e) config::save_dir = e; }
    if (config::game_dir.empty()) config::game_dir = "game";
    if (config::save_dir.empty()) config::save_dir = "save";
#ifdef __SWITCH__
    {  // (base/steady) always: does this launch give the process core 3 (keyless hbl / exefs route)? YEXP_CORE3=1 uses it
        bool ok = false;
        const uint64_t mask = cores::core_mask(&ok);
        LOG("[cores] mask=0x%llx core3=%s YEXP_CORE3=%s in use=%s background=%s guest=%s%s", (unsigned long long)mask,
            ok && yexpcore3::mask_has_core3(mask) ? "yes" : "no", getenv("YEXP_CORE3") ? getenv("YEXP_CORE3") : "(unset)",
            cores::allowed() ? "yes" : "no", cores::core3() ? "core3" : "0-2",
            cores::allowed() && cores::guest_wanted().load() ? "0/2+3" : "0/2", ok ? "" : " (svcGetInfo failed)");
    }
#endif
    LOG("[boot] game dir %s, save dir %s", config::game_dir.c_str(), config::save_dir.c_str());
#ifdef __SWITCH__
    auto word = [](const char* n) { const char* e = getenv(n); return e && *e ? e : "(unset)"; };
    LOG("[boot] in effect: pad %s, WWHD_FPS %s, WWHD_RES_SCALE %s, WWHD_DYNAMIC_RES %s, SCBL_FSR %s, YEXP_STATS %s",
        pad::pro_controller() ? "Pro Controller" : "GamePad", word("WWHD_FPS"), word("WWHD_RES_SCALE"), word("WWHD_DYNAMIC_RES"),
        word("SCBL_FSR"), word("YEXP_STATS"));
#endif

    check_game();
    mem::init();
    LoadedModule m{};
    std::string rpx = config::game_dir + "/code/" + kRpx;
    if (!load_rpx(rpx, m)) fatal("cannot load %s", rpx.c_str());
    if (m.entry != g_recomp_entry_point) fatal("%s does not match the recompiled code", rpx.c_str());
    LOG("[boot] loaded %s (%s build, title %s): entry %08X sda %08X sda2 %08X data end %08X", rpx.c_str(),
        g_guest_build_name, g_guest_build_title_id, m.entry, m.sda_base, m.sda2_base, m.data_end);
    dispatch::init();
    // the Green Hills C library's syscall stub (.syscall, outside .text): "nop; blr" on the console, so every
    // __ghs_syscall returns at once and takes its error path
    dispatch::set(0x02000000, [](Cpu*) {});
    init_data_imports();
    mem_setup_heaps(m.data_end);
    threads::init(m);

    uint32_t argv_arr = mem::runtime_alloc(16);
    uint32_t arg0 = mem::runtime_alloc(16);
    mem::write_cstr(arg0, kRpx, 16);
    st32(argv_arr, arg0);
#ifdef SCBL_HAS_RENDERER
    // the window belongs to this thread (SDL); the game's main thread runs on its own
    // the host's controllers and keyboard (SDL, input_map) are the game's controller
    pad::set_source([] {
        input::PadState p = input::read();
        return pad::State{p.buttons, p.lx, p.ly, p.rx, p.ry, p.touch, p.tx, p.ty};
    });
    input::set_pro_controller(pad::pro_controller());  // the host's GamePad window stays hidden then
#ifdef __SWITCH__
    yexp::export_start();
#endif
    render::choose(argc, argv);
    render::init();
    static LoadedModule mod = m;
    static uint32_t args = argv_arr;
    std::thread([] {
        threads::run_main(mod, 1, args);
        LOG("[boot] game main thread returned");
        log_flush();
#ifdef __SWITCH__
        yexp::leave("the game's main thread returned");
#else
        std::exit(0);
#endif
    }).detach();
    render::run_main_loop();
#else
    threads::run_main(m, 1, argv_arr);
    LOG("[boot] game main thread returned");
#endif
    log_flush();
    return 0;
}
