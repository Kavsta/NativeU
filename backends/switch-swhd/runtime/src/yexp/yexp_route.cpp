// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// yexp route: see yexp_route.h.
#include "yexp_route.h"

#include <algorithm>
#include <chrono>
#include <thread>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <sstream>

#include "../scbl/pad.h"
#ifndef YEXP_ROUTE_TEST
#include "yexp/lab_frames.h"
#include "../runtime.h"
#ifdef __SWITCH__
#include "../gfx/switch_renderer.h"
#include "yexp_keys.h"  // (yexprect2) kRouteShot
#endif
#endif

#ifndef YEXP_ROUTE_TEST
extern std::atomic<bool> g_yexp_draw_table_request, g_yexp_blame_request;  // gx2/yexp_draw_table.cpp
#endif

namespace yexp {
#if !defined(YEXP_ROUTE_TEST) && defined(__SWITCH__)
extern std::atomic<int> g_shot_second;  // yexp_exit_switch.cpp: the next picture's name (keys::kRouteShot: a route shot)
#endif

namespace {

bool parse_number(const std::string& s, uint64_t& v) {
    if (s.empty() || s.size() > 12) return false;
    v = 0;
    for (char ch : s) {
        if (ch < '0' || ch > '9') return false;
        v = v * 10 + uint64_t(ch - '0');
    }
    return true;
}

// (yshgather2) hex word: optional 0x, 1..8 digits
bool parse_hex32(const std::string& s, uint32_t& v) {
    const size_t o = s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X') ? 2 : 0;
    if (s.size() == o || s.size() - o > 8) return false;
    v = 0;
    for (size_t i = o; i < s.size(); i++) {
        const char ch = s[i];
        const int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
        if (d < 0) return false;
        v = v << 4 | uint32_t(d);
    }
    return true;
}
bool guest_word_ok(uint32_t addr, uint32_t words) {
    return (addr & 3) == 0 && addr >= kPokeLo && addr < kPokeHi && words <= (kPokeHi - addr) / 4;
}

bool parse_pos(const std::string& s, const RoutePlan& p, RoutePos& out) {
    out = RoutePos{};
    if (parse_number(s, out.off)) return true;
    const size_t plus = s.find('+');
    const std::string name = s.substr(0, plus);
    for (size_t i = 0; i < p.marks.size(); i++)
        if (p.marks[i].name == name) out.mark = int(i);
    if (out.mark < 0) return false;
    return plus == std::string::npos || parse_number(s.substr(plus + 1), out.off);
}

// (asa-light2) a decimal 0..1: "0", "1", "0.5", ".25", "1.0" (digits, at most one '.', at most 8 characters)
bool parse_unit(const std::string& s, float& v) {
    if (s.empty() || s.size() > 8) return false;
    double whole = 0, frac = 0, scale = 1;
    bool dot = false, digit = false;
    for (char ch : s) {
        if (ch == '.') {
            if (dot) return false;
            dot = true;
        } else if (ch >= '0' && ch <= '9') {
            digit = true;
            if (dot) frac += (scale /= 10) * (ch - '0');
            else whole = whole * 10 + (ch - '0');
        } else
            return false;
    }
    const double d = whole + frac;
    if (!digit || d > 1.0) return false;
    v = float(d);
    return true;
}

bool parse_buttons(const std::string& s, RouteStep& st) {
    static const struct { const char* name; uint32_t bit; } kButtons[] = {
        {"A", pad::kA}, {"B", pad::kB}, {"X", pad::kX}, {"Y", pad::kY}, {"L", pad::kL}, {"R", pad::kR},
        {"ZL", pad::kZL}, {"ZR", pad::kZR}, {"PLUS", pad::kPlus}, {"MINUS", pad::kMinus}, {"UP", pad::kUp},
        {"DOWN", pad::kDown}, {"LEFT", pad::kLeft}, {"RIGHT", pad::kRight},
    };
    std::istringstream in(s);
    std::string b;
    bool any = false;
    while (std::getline(in, b, '+')) {
        bool ok = false;
        if (b.compare(0, 6, "TOUCH@") == 0) {  // (asa-light2) TOUCH@x,y
            const size_t comma = b.find(',', 6);
            if (st.touch || comma == std::string::npos || !parse_unit(b.substr(6, comma - 6), st.tx) ||
                !parse_unit(b.substr(comma + 1), st.ty))
                return false;
            st.touch = true;
            any = true;
            continue;
        }
        for (const auto& k : kButtons)
            if (b == k.name) { st.buttons |= k.bit; ok = true; }
        if (b.compare(0, 7, "LSTICK_") == 0 || b.compare(0, 7, "RSTICK_") == 0) {
            float& x = b[0] == 'L' ? st.lx : st.rx;
            float& y = b[0] == 'L' ? st.ly : st.ry;
            const std::string d = b.substr(7);
            ok = true;
            if (d == "UP") y = 1; else if (d == "DOWN") y = -1; else if (d == "LEFT") x = -1; else if (d == "RIGHT") x = 1;
            else ok = false;
        }
        if (!ok) return false;
        any = true;
    }
    return any;
}

bool resolve(const RoutePos& p, const uint64_t* fired, uint64_t& at) {
    if (p.mark >= 0 && fired[p.mark] == kNotFired) return false;
    at = p.off + (p.mark >= 0 ? fired[p.mark] : 0);
    return true;
}

}  // namespace

std::string route_parse(const std::string& text, RoutePlan& out) {
    out = RoutePlan{};
    std::istringstream in(text);
    std::string line;
    for (int n = 1; std::getline(in, line); n++) {
        line = line.substr(0, line.find('#'));
        std::istringstream ls(line);
        std::vector<std::string> w;
        for (std::string t; ls >> t;) w.push_back(t);
        if (w.empty()) continue;
        const std::string at = "line " + std::to_string(n) + ": ";
        if (w[0] == "mark") {
            uint64_t num;
            if (w.size() != 3 || w[2].compare(0, 5, "file=") != 0 || w[2].size() == 5) return at + "mark <name> file=<text>";
            if (parse_number(w[1], num) || w[1].find('+') != std::string::npos) return at + "bad mark name " + w[1];
            for (const RouteMark& m : out.marks)
                if (m.name == w[1]) return at + "mark " + w[1] + " twice";
            out.marks.push_back({w[1], w[2].substr(5)});
        } else if (w[0] == "shot" || w[0] == "capture" || w[0] == "blame") {
            RoutePos p;
            if (w.size() != 2 || !parse_pos(w[1], out, p)) return at + w[0] + " <at>";
            out.shots.push_back({p, w[0][0], 0, false});
        } else if (w[0] == "poke") {
            RoutePoke k;
            if (w.size() != 5 || !parse_pos(w[1], out, k.from) || !parse_pos(w[2], out, k.to) || !parse_hex32(w[3], k.addr) ||
                !parse_hex32(w[4], k.value) || !guest_word_ok(k.addr, 1))
                return at + "poke <from> <to> <addr hex, 4-aligned, guest data range> <value hex>";
            out.pokes.push_back(k);
        } else if (w[0] == "peek") {
            RoutePos p;
            uint32_t addr;
            uint64_t num;
            if (w.size() != 4 || !parse_pos(w[1], out, p) || !parse_hex32(w[2], addr) || !parse_number(w[3], num) || num < 1 ||
                num > 256 || !guest_word_ok(addr, uint32_t(num)))
                return at + "peek <at> <addr hex, 4-aligned, guest data range> <n 1..256>";
            out.shots.push_back({p, 'p', int(num), false, addr});
        } else if (w[0] == "opt") {
            RoutePos p;
            uint64_t num, on;
            if (w.size() != 4 || !parse_pos(w[1], out, p) || !parse_number(w[2], num) || num > 99 || !parse_number(w[3], on) || on > 1)
                return at + "opt <at> <n> <0|1>";
            out.shots.push_back({p, 'o', int(num), on == 1});
        } else {
            RouteStep s;
            uint64_t period = 0, hold = 0;
            if (w.size() != 3 && w.size() != 5) return at + "<from> <to> <buttons> [<period> <hold>]";
            if (!parse_pos(w[0], out, s.from) || !parse_pos(w[1], out, s.to)) return at + "bad position (a mark must be defined above)";
            if (!parse_buttons(w[2], s)) return at + "bad buttons " + w[2];
            if (w.size() == 5 && (!parse_number(w[3], period) || !parse_number(w[4], hold) || !hold || hold >= period || period > 1000000))
                return at + "bad period / hold";
            s.period = uint32_t(period);
            s.hold = uint32_t(hold);
            s.text = w[2];
            out.steps.push_back(s);
        }
    }
    return "";
}

bool route_in_range(const RouteStep& s, const uint64_t* fired, uint64_t swap) {
    uint64_t from, to;
    if (!resolve(s.from, fired, from) || swap < from) return false;
    return !resolve(s.to, fired, to) || swap < to;
}

bool route_poke_active(const RoutePoke& k, const uint64_t* fired, uint64_t swap) {
    uint64_t from, to;
    if (!resolve(k.from, fired, from) || swap < from) return false;
    return !resolve(k.to, fired, to) || swap < to;
}

bool route_down(const RouteStep& s, const uint64_t* fired, uint64_t swap) {
    if (!route_in_range(s, fired, swap)) return false;
    uint64_t from = 0;
    resolve(s.from, fired, from);
    return !s.period || (swap - from) % s.period < s.hold;
}

void route_apply(const RoutePlan& plan, const uint64_t* fired, uint64_t swap, pad::State& out) {
    for (const RouteStep& s : plan.steps) {
        if (!route_down(s, fired, swap)) continue;
        out.buttons |= s.buttons;
        if (s.lx) out.lx = s.lx;
        if (s.ly) out.ly = s.ly;
        if (s.rx) out.rx = s.rx;
        if (s.ry) out.ry = s.ry;
        if (s.touch) out.touch = true, out.tx = s.tx, out.ty = s.ty;  // (asa-light2)
    }
}

#ifndef YEXP_ROUTE_TEST
namespace {

struct Player {
    RoutePlan plan;
    std::unique_ptr<uint64_t[]> fired;  // under mu
    std::vector<uint8_t> open, shot;    // the log's state (swap hook only, under mu)
    std::vector<uint8_t> pokeOpen;      // (yshgather2) per poke: held last swap
    std::vector<uint64_t> pokeWrites;   // (yshgather2) per poke: writes made (logged at the range's end)
    size_t next_mark = 0;
    std::mutex mu;
    bool loaded = false, log_files = false;
    Player() {
        const char* f = getenv("YEXP_ROUTE_FILES");
        log_files = f && *f && *f != '0';
        const char* e = getenv("YEXP_ROUTE");
        if (!e || !*e) return;
        std::string text;
        FILE* in = fopen(e, "rb");
        if (!in) fatal("[route] cannot open YEXP_ROUTE=%s", e);
        char buf[4096];
        for (size_t n; (n = fread(buf, 1, sizeof buf, in)) > 0;) text.append(buf, n);
        fclose(in);
        const std::string err = route_parse(text, plan);
        if (!err.empty()) fatal("[route] %s: %s", e, err.c_str());
        fired.reset(new uint64_t[plan.marks.size() + 1]);
        for (size_t i = 0; i <= plan.marks.size(); i++) fired[i] = kNotFired;
        open.assign(plan.steps.size(), 0);
        shot.assign(plan.shots.size(), 0);
        pokeOpen.assign(plan.pokes.size(), 0);
        pokeWrites.assign(plan.pokes.size(), 0);
        loaded = true;
        LOG("[route] %s: %zu marks, %zu steps, %zu shots, %zu pokes; the host's controller joins once a person uses it (route_merge.h)", e, plan.marks.size(),
            plan.steps.size(), plan.shots.size(), plan.pokes.size());
    }
};
Player& player() {
    static Player p;
    return p;
}
std::atomic<uint64_t> g_swap{0};

}  // namespace

long route_pace_us() {
    static const long pace = [] { const char* e = getenv("YEXP_ROUTE_PACE_US"); return e ? atol(e) : 0L; }();
    return player().loaded ? pace : 0;
}

void route_pace() {
    static auto due = std::chrono::steady_clock::now();
    std::this_thread::sleep_until(due);
    due = std::max(due + std::chrono::microseconds(route_pace_us()), std::chrono::steady_clock::now());
}

void route_on_swap() {
    Player& p = player();
    const uint64_t swap = g_swap.fetch_add(1) + 1;
    if constexpr (labframes::kOn) labframes::swap=swap;
    if (!p.loaded) return;
    std::lock_guard<std::mutex> lk(p.mu);
    for (size_t i = 0; i < p.plan.steps.size(); i++) {
        const RouteStep& s = p.plan.steps[i];
        const bool in = route_in_range(s, p.fired.get(), swap);
        if (in == bool(p.open[i])) continue;
        p.open[i] = in;
        if (s.period) LOG("[route] swap %llu: %s %s (every %u for %u)", (unsigned long long)swap, s.text.c_str(), in ? "start" : "end", s.period, s.hold);
        else LOG("[route] swap %llu: %s %s", (unsigned long long)swap, s.text.c_str(), in ? "down" : "up");
    }
    // (yshgather2) pokes: the game's own word is overwritten whenever it differs (a freeze)
    for (size_t i = 0; i < p.plan.pokes.size(); i++) {
        const RoutePoke& k = p.plan.pokes[i];
        const bool in = route_poke_active(k, p.fired.get(), swap);
        if (in) {
            const uint32_t now = ld32(k.addr);
            if (now != k.value) {
                st32(k.addr, k.value);
                if (p.pokeWrites[i]++ == 0)
                    LOG("[route] swap %llu: poke %08X: %08X -> %08X (first write)", (unsigned long long)swap, k.addr, now, k.value);
            }
        }
        if (in != bool(p.pokeOpen[i])) {
            p.pokeOpen[i] = in;
            LOG("[route] swap %llu: poke %08X = %08X %s (%llu writes)", (unsigned long long)swap, k.addr, k.value,
                in ? "held" : "released", (unsigned long long)p.pokeWrites[i]);
        }
    }
    for (size_t i = 0; i < p.plan.shots.size(); i++) {
        const RoutePlan::Action& a = p.plan.shots[i];
        uint64_t at;
        if (p.shot[i] || !resolve(a.at, p.fired.get(), at) || swap < at) continue;
        p.shot[i] = 1;
        if (a.kind == 'p') {  // (yshgather2) peek
            for (int w = 0; w < a.n; w += 8) {
                char line[8 * 9 + 1];
                int len = 0;
                for (int j = w; j < a.n && j < w + 8; j++)
                    len += snprintf(line + len, sizeof line - size_t(len), " %08X", ld32(a.addr + 4u * uint32_t(j)));
                LOG("[route] swap %llu: peek %08X:%s", (unsigned long long)swap, a.addr + 4u * uint32_t(w), line);
            }
            continue;
        }
        if (a.kind == 'o') {
            LOG("[route] swap %llu: opt %d %s", (unsigned long long)swap, a.n, a.on ? "on" : "off");
#ifdef __SWITCH__
            gfxsw::set_draw_opt(a.n, a.on);
#endif
            continue;
        }
        if (a.kind == 'b') {
            LOG("[route] swap %llu: blame", (unsigned long long)swap);
            g_yexp_blame_request = true;
            continue;
        }
        static const bool table = getenv("YEXP_DRAW_TABLE") != nullptr;
        if (table) g_yexp_draw_table_request = true;
        uint64_t frame = 0;
        const char* name = "frame_";  // (captures/<frame>/frame_<frame>.png)
#ifdef __SWITCH__
        if (a.kind == 'c') gfxsw::request_capture();
        else {
            // (yexprect2) the window picture into the run folder as route-<frame>.png (gfx/deko/capture.cpp).
            // While another named picture is pending (shot chord, YEXP_SHOT_AT_S), both requests are
            // one picture under that name (review: the request is a single flag)
            int idle = -1;
            const bool named = g_shot_second.compare_exchange_strong(idle, keys::kRouteShot);
            frame = gfxsw::request_pictures();
            if (named) name = "route-";
            else LOG("[route] swap %llu: a named picture is pending: this shot is that picture",
                            (unsigned long long)swap);
        }
#endif
        LOG("[route] swap %llu: %s %zu, %s%llu.png", (unsigned long long)swap, a.kind == 'c' ? "capture" : "shot", i + 1,
            name, (unsigned long long)frame);
    }
}

void route_file_open(const std::string& path) {
    Player& p = player();
    const uint64_t swap = g_swap.load();
    if (p.log_files) LOG("[route-file] swap %llu: %s", (unsigned long long)swap, path.c_str());
    if (!p.loaded) return;
    std::lock_guard<std::mutex> lk(p.mu);
    if (p.next_mark >= p.plan.marks.size()) return;
    const RouteMark& m = p.plan.marks[p.next_mark];
    if (path.find(m.file) == std::string::npos) return;
    p.fired[p.next_mark++] = swap;
    if constexpr (labframes::kOn) if(m.name=="port")labframes::port=swap;
    LOG("[route] swap %llu: mark %s (%s)", (unsigned long long)swap, m.name.c_str(), path.c_str());
}

bool route_since_mark(const char* name, uint64_t& swaps) {
    Player& p = player();
    if (!p.loaded) return false;
    std::lock_guard<std::mutex> lk(p.mu);
    for (size_t i = 0; i < p.plan.marks.size(); i++)
        if (p.plan.marks[i].name == name && p.fired[i] != kNotFired) return swaps = g_swap.load() - p.fired[i], true;
    return false;
}

bool route_pad(pad::State& out) {
    Player& p = player();
    if (!p.loaded) return false;
    const uint64_t swap = g_swap.load();
    std::lock_guard<std::mutex> lk(p.mu);
    route_apply(p.plan, p.fired.get(), swap, out);
    return true;
}
#endif  // YEXP_ROUTE_TEST

}  // namespace yexp
