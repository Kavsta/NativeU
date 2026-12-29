// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) YEXP_LEVEL30=1: levels run in the game's own 30 fps mode. The game has one function that asks for a
// frame mode (0x02B38D54, r3: 0 = 60 fps, 1 = 30 fps): it sets the swap interval and the length of a game step together. The
// title and the maps ask for 1, everything else for 0; with the word every 0 becomes 1. The link wraps the recompiled
// function (cmake/ScblSwitch.cmake). Each request is logged, with or without the word.
//
// YEXP_MODE_TOGGLE=1: ZL + ZR + Minus held 1 s turns the level-30 rule on or off while playing. At the
// next swap the game's own requestFrameMode is called again with the last mode the game asked for, so the game sets its
// step, its 1/fps words and the swap interval itself, exactly as at a scene start. The data words of the 30 mode (below)
// follow the mode the game is in at every swap, both ways. The FPS line says MODE 60 / MODE 30.
#ifdef YEXP_HOME
#include <switch.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "../../runtime.h"
#include "../yexp_home.h"
#include "../yexp_keys.h"

extern "C" void __real_f_02B38D54(Cpu* c);
namespace render { uint64_t frame_count(); }

namespace {
constexpr uint32_t kRequestFrameMode = 0x02B38D54, kModeWord = 0x102C2074;
bool env_on(const char* name) {
    const char* e = getenv(name);
    return e && *e == '1';
}
std::atomic<bool> g_level30{false};    // the rule in effect (YEXP_LEVEL30 at the start, then the toggle)
std::atomic<bool> g_toggled{false};    // the toggle was pressed: ask again at the next swap
std::atomic<int> g_asked{-1};          // the last mode the game itself asked for (-1: none yet)
std::atomic<uint64_t> g_told_until{0}; // the overlay shows what the toggle did until then (ns)
std::atomic<bool> g_tell{false};
std::atomic<bool> g_file_seen{false};  // YEXP_MODE_TOGGLE_FILE opened: YEXP_MODE_TOGGLE_SWAPS counts from there
bool g_forcing = false;                // (game thread) our own call: the wrap passes it through
// (read at first use: env.txt is put into the environment by a constructor of yexp_main.cpp)
bool toggle_on() {
    static const bool on = env_on("YEXP_MODE_TOGGLE");
    return on;
}
bool start30() {
    static const bool on = [] {
        const bool v = env_on("YEXP_LEVEL30");
        g_level30 = v;
        LOG("[yexp] frame mode words: YEXP_LEVEL30=%d YEXP_MODE_TOGGLE=%d", v, toggle_on());
        return v;
    }();
    return on;
}
uint64_t now_ns() { return armTicksToNs(armGetSystemTick()); }
}  // namespace

extern "C" void __wrap_f_02B38D54(Cpu* c) {
    const uint32_t asked = c->r[3];
    start30();
    if (!g_forcing) {
        g_asked = int(asked);
        c->r[3] = yexp::keys::mode_to_give(g_level30.load(), asked);
    }
    LOG("[yexp] frame mode asked %u, given %u (caller %08X, frame %llu%s)", asked, c->r[3], c->lr,
        (unsigned long long)render::frame_count(), g_forcing ? ", toggle" : "");
    __real_f_02B38D54(c);
    g_tell = true;
}

namespace yexp {
void jprobe_on_swap();  // yexp_jprobe_switch.cpp (YEXP_JUMP_PROBE=1, rig only)
void tprobe_on_swap();  // yexp_tprobe_switch.cpp (YEXP_TONGUE_PROBE=1, rig only)
void tprobe_file_open(const std::string& path);
// (GX2SwapScanBuffers, the game's thread) Five numbers of the levels' code do not follow the frame mode. Three are the
// literal 1/60 of a launch gimmick, used where the length of a step belongs; two are launch speeds from a parameter file
// that is loaded with a level (0.4; 0.64 gives the height of the 60 mode). Addresses and values: our own
// notes, proven there with another runtime. They hold the 30 value while the game runs at 30 fps, the shipped one else.
static constexpr keys::Word kWords[] = {
    {0x101EF910, 0x3C888889, 0x3D088889, "branch trampoline 1/60"},
    {0x101E6478, 0x3C888889, 0x3D088889, "leafy jump platform 1/60"},
    {0x101EAADC, 0x3C888889, 0x3D088889, "spool cannon 1/60"},
    {0x102B7138, 0x3ECCCCCD, 0x3F23D70A, "BLOW_START_GROUND_SPD_Y"},
    {0x102B7140, 0x3ECCCCCD, 0x3F23D70A, "BLOW_START_AIR_SPD_Y"},
};

// The tongue rows of YEXP_TONGUE30=1 (yexptongue; fitted on rig [tprobe] traces, see kTongue30 in the research log).
static std::vector<keys::ScaledWord> kTongue30Rows() {
    std::vector<keys::ScaledWord> v = {
        {0x102B724C, 2.0f, "TNG_SEEK_X_SPD"},
        {0x102B7254, 2.0f, "TNG_SEEK_Y_SPD"},
    };
    return v;
}

// YEXP_JUMP30=1 (yexp30fix): the player's jump parameters that the game counts per step and does not scale with the
// mode (static reading of the jump code 0x028867D0 / 0x02886A8C: the gravity rates grow by *_GRAVRATE_ADD every step,
// and the rise -> top -> fall phases switch on the per-step vertical speed against JUMP_TOP_GRAVFALL_START/END). At 30
// fps a step is twice as long, so each is doubled while the game runs at 30. YEXP_JUMP30_ROWS=<hex addr>:<factor>,...
// replaces the list (rig experiments). Rows are logged with their values.
static std::vector<keys::ScaledWord>& jump_rows() {
    static std::vector<keys::ScaledWord> rows = [] {
        std::vector<keys::ScaledWord> v;
        const char* on = getenv("YEXP_JUMP30");
        if (!on || *on != '1') return v;
        if (const char* e = getenv("YEXP_JUMP30_ROWS"); e && *e) {
            for (const char* p = e; *p;) {
                char* end = nullptr;
                const uint32_t at = uint32_t(strtoul(p, &end, 16));
                if (end == p || *end != ':') break;
                const char* f = end + 1;
                const float factor = strtof(f, &end);
                if (end == f) break;
                if (at >= 0x10000000 && !(at & 3) && factor > 0 && factor < 8) v.push_back({at, factor, "env row"});
                p = *end == ',' ? end + 1 : end;
            }
        } else {
            // x2: per-step quantities (rate growth per step, per-step speed thresholds). UP_GRAVRATE_ADD x2.32 and
            // SMALL_GRAVRATE x1.83 are fitted on rig traces (r2/r3 [jprobe] lines; a step model that reproduces both the
            // 60 and the 30 fps held-jump traces to 0.1 %): r3 had x2.65 / x1.7 and gave a 30 fps apex of 4.30 held (60:
            // 4.60) and 1.857 tapped (60: 1.765); the shipped values give 2.104 tapped at 30. These two put both on the
            // 60 fps apex (the release cut at 30 is seen up to one 60 fps frame late, which SMALL makes up)
            v = {{0x102B7334, 2.32f, "JUMP_UP_GRAVRATE_ADD"},  {0x102B7300, 2.0f, "JUMP_TOP_GRAVRATE_ADD"},
                 {0x102B7308, 2.0f, "JUMP_DOWN_GRAVRATE_ADD"}, {0x102B72F4, 2.0f, "JUMP_TOP_GRAVFALL_START"},
                 {0x102B72F8, 2.0f, "JUMP_TOP_GRAVFALL_END"},  {0x102B7310, 1.83f, "JUMP_SMALL_GRAVRATE"}};
        }
        for (const auto& r : v) LOG("[yexp] jump30 row %08X x%.3f (%s)", r.at, r.factor, r.what);
        return v;
    }();
    return rows;
}

// YEXP_TONGUE30=1 (yexptongue): the tongue's parameters that the game counts per step and does not scale with the mode
// (yexp_tprobe_switch.cpp has the reading). YEXP_TONGUE30_ROWS=<hex addr>:<factor>[i],... replaces the list ('i' = a step
// count, rounded, at least 1). Rows are logged with their values.
static std::vector<keys::ScaledWord>& tongue_rows() {
    static std::vector<keys::ScaledWord> rows = [] {
        std::vector<keys::ScaledWord> v;
        const char* on = getenv("YEXP_TONGUE30");
        if (!on || *on != '1') return v;
        if (const char* e = getenv("YEXP_TONGUE30_ROWS"); e && *e) {
            keys::ScaledWord buf[32];
            const int n = keys::parse_rows(e, buf, 32, "env row");
            v.assign(buf, buf + n);
        } else {
            v = kTongue30Rows();
        }
        for (const auto& r : v) LOG("[yexp] tongue30 row %08X x%.3f%s (%s)", r.at, r.factor, r.integer ? " int" : "", r.what);
        return v;
    }();
    return rows;
}

static void apply_rows(std::vector<keys::ScaledWord>& rows, bool at30, const char* tag) {
    for (auto& r : rows) {
        const uint32_t now = ld32(r.at);
        uint32_t v = 0;
        if (r.step(now, at30, &v)) {
            st32(r.at, v);
            if (r.integer) {
                LOG("[yexp] %s: %08X %d -> %d (%s)", tag, r.at, int(int32_t(now)), int(int32_t(v)), r.what);
            } else {
                float a, b;
                memcpy(&a, &now, 4);
                memcpy(&b, &v, 4);
                LOG("[yexp] %s: %08X %.5f -> %.5f (%s)", tag, r.at, a, b, r.what);
            }
        }
    }
}

void level30_on_swap(Cpu* c) {
    start30();
    jprobe_on_swap();
    tprobe_on_swap();
    if (g_file_seen.load(std::memory_order_relaxed)) {
        // YEXP_MODE_TOGGLE_SWAPS=<n>,...: the toggle as if its keys were held n swaps after the game first opened a file
        // whose path holds YEXP_MODE_TOGGLE_FILE (default stage/map008: level 1-1); rig tests only
        static uint64_t swap = 0;
        static const char* at = getenv("YEXP_MODE_TOGGLE_SWAPS");
        ++swap;
        for (const char* e = at; e && *e;) {
            char* end = nullptr;
            const unsigned long long n = strtoull(e, &end, 10);
            if (end == e) break;
            if (n == swap) {
                g_level30 = !g_level30.load();
                g_toggled = true;
                g_told_until = now_ns() + 3'000'000'000ull;
                LOG("[yexp] mode toggle: scripted, %llu swaps after the file: level 30 %s", n, g_level30.load() ? "on" : "off");
            }
            e = *end == ',' ? end + 1 : end;
        }
    }
    if (g_toggled.exchange(false)) {
        const int asked = g_asked.load();
        const bool on = g_level30.load();
        if (asked < 0) {
            LOG("[yexp] mode toggle: level 30 %s; the game has not asked for a mode yet", on ? "on" : "off");
        } else {
            const uint32_t give = keys::mode_to_give(on, uint32_t(asked));
            const uint32_t before = ld32(kModeWord);
            if (keys::mode_fps(give) == keys::mode_fps(before)) {
                LOG("[yexp] mode toggle: level 30 %s; mode %u stays (the game asked %d)", on ? "on" : "off", before, asked);
            } else {
                // the game's own request, as at a scene start, on this thread: registers saved around it (the swap's
                // caller sees only what a call to GX2SwapScanBuffers may change anyway, but nothing is left to chance)
                Cpu saved;
                memcpy(&saved, c, sizeof saved);
                g_forcing = true;
                guest_call(c, kRequestFrameMode, {give});
                g_forcing = false;
                memcpy(c->r, saved.r, sizeof saved.r);
                memcpy(c->cr, saved.cr, sizeof saved.cr);
                memcpy(c->f, saved.f, sizeof saved.f);
                c->lr = saved.lr, c->ctr = saved.ctr, c->fpscr = saved.fpscr;
                c->xer_so = saved.xer_so, c->xer_ov = saved.xer_ov, c->xer_ca = saved.xer_ca, c->xer_bc = saved.xer_bc;
                LOG("[yexp] mode toggle: level 30 %s; mode %u -> %u (the game asked %d, frame %llu)", on ? "on" : "off", before,
                    ld32(kModeWord), asked, (unsigned long long)render::frame_count());
            }
        }
    }
    if (g_tell) {
        g_tell = false;
        LOG("[yexp] frame mode in effect: mode %u, step %08X, dt %08X (3F800000/3C888889: 60, 40000000/3D088889: 30)", ld32(kModeWord),
            ld32(0x102C2080), ld32(0x1026FC28));
    }
    static bool ever = false;  // (a scripted toggle without the word counts too)
    ever = ever || g_level30.load();
    if (!start30() && !toggle_on() && !ever) return;  // (no word, never on: the game as shipped, nothing written)
    const bool at30 = keys::mode_fps(ld32(kModeWord)) == 30;
    for (const auto& w : kWords) {
        const uint32_t now = ld32(w.at);
        if (const uint32_t v = keys::word_write(w, now, at30)) {
            st32(w.at, v);
            LOG("[yexp] level30: %08X %08X -> %08X (%s)", w.at, now, v, w.what);
        }
    }
    // YEXP_JUMP30_AFTER=<n>: the rows only from n swaps after the scripted toggles' file (one rig run measures both)
    static const long rows_after = [] { const char* e = getenv("YEXP_JUMP30_AFTER"); return e ? atol(e) : 0L; }();
    static uint64_t file_swaps = 0;
    if (g_file_seen.load(std::memory_order_relaxed)) file_swaps++;
    const bool rows_now = rows_after <= 0 || (long)file_swaps >= rows_after;
    if (rows_now) {
        apply_rows(jump_rows(), at30, "jump30");
        apply_rows(tongue_rows(), at30, "tongue30");
    }
}

// every file the game opens (hle/fs.cpp open_file)
void mode_file_open(const std::string& path) {
    tprobe_file_open(path);
    static const char* const swaps = getenv("YEXP_MODE_TOGGLE_SWAPS");
    if (!swaps || !*swaps || g_file_seen.load(std::memory_order_relaxed)) return;
    static const char* const part = [] {
        const char* e = getenv("YEXP_MODE_TOGGLE_FILE");
        return e && *e ? e : "stage/map008";
    }();
    if (path.find(part) == std::string::npos) return;
    g_file_seen = true;
    LOG("[yexp] mode toggle: %s opened, scripted toggles count from here (%s)", path.c_str(), swaps);
}

// the host's input poll (main thread, every few ms)
void mode_toggle_buttons(uint64_t held, uint64_t now) {
    if (!toggle_on()) return;
    start30();
    static keys::Chord chord{"ZL + ZR + Minus", HidNpadButton_ZL | HidNpadButton_ZR | HidNpadButton_Minus, 1'000'000'000ull,
                             400'000'000ull};
    // (HW run T, deea9703: the chord never fired and the log could not say why.) Every change of the three buttons while
    // two or more of them are down goes to the log with the raw mask (first 400), and the chord's down / let-go with
    // how long it was held, as the exit chord does.
    {
        constexpr uint64_t kThree = HidNpadButton_ZL | HidNpadButton_ZR | HidNpadButton_Minus;
        static uint64_t prev = 0;
        static int lines = 0;
        const uint64_t mine = held & kThree;
        if (mine != prev && keys::bits_down(mine | prev) >= 2 && lines < 400) {
            lines++;
            LOG("[yexp] toggle keys: raw 0x%llx (ZL %d ZR %d Minus %d)", (unsigned long long)held, !!(held & HidNpadButton_ZL),
                !!(held & HidNpadButton_ZR), !!(held & HidNpadButton_Minus));
        }
        prev = mine;
    }
    const uint64_t was_ns = chord.held_ns();
    const keys::Chord::Event ev = chord.step(held, now);
    if (ev == keys::Chord::kDown) LOG("[yexp] mode toggle buttons down: %s", chord.name);
    if (ev == keys::Chord::kLetGo)
        LOG("[yexp] mode toggle buttons let go after %llu ms (1000 needed)", (unsigned long long)(was_ns / 1000000));
    if (ev == keys::Chord::kFired) {
        const bool on = !g_level30.load();
        g_level30 = on;
        g_toggled = true;
        g_told_until = now + 3'000'000'000ull;
        LOG("[yexp] mode toggle: ZL + ZR + Minus held: level 30 %s (applied at the next swap)", on ? "on" : "off");
    }
}

void mode_overlay(std::string& fps_line) {
    const int fps = keys::mode_fps(ld32(kModeWord));
    if (!fps) return;
    char b[16];
    snprintf(b, sizeof b, " MODE %d", fps);
    fps_line += b;
}

void mode_overlay_hint(std::vector<std::string>& lines) {
    if (!toggle_on()) return;
    if (now_ns() < g_told_until.load(std::memory_order_relaxed))
        lines.push_back(g_level30.load() ? "LEVELS AT 30 (GAME SPEED)" : "LEVELS AT 60 (UNLOCKED)");
    else
        lines.push_back("ZL+ZR+MINUS 1 S: 30/60");
}
}  // namespace yexp
#endif
