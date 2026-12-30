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

bool route_down(const RouteStep& s, const uint64_t* fired, uint64_t swap) {
    if (!route_in_range(s, fired, swap)) return false;
    uint64_t from = 0;
    resolve(s.from, fired, from);
    return !s.period || (swap - from) % s.period < s.hold;
}

#ifndef YEXP_ROUTE_TEST
namespace {

struct Player {
    RoutePlan plan;
    std::unique_ptr<uint64_t[]> fired;  // under mu
    std::vector<uint8_t> open, shot;    // the log's state (swap hook only, under mu)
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
        loaded = true;
        LOG("[route] %s: %zu marks, %zu steps, %zu shots; the host's controller is not read", e, plan.marks.size(),
            plan.steps.size(), plan.shots.size());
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
    for (size_t i = 0; i < p.plan.shots.size(); i++) {
        const RoutePlan::Action& a = p.plan.shots[i];
        uint64_t at;
        if (p.shot[i] || !resolve(a.at, p.fired.get(), at) || swap < at) continue;
        p.shot[i] = 1;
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
    for (const RouteStep& s : p.plan.steps) {
        if (!route_down(s, p.fired.get(), swap)) continue;
        out.buttons |= s.buttons;
        if (s.lx) out.lx = s.lx;
        if (s.ly) out.ly = s.ly;
        if (s.rx) out.rx = s.rx;
        if (s.ry) out.ry = s.ry;
    }
    return true;
}
#endif  // YEXP_ROUTE_TEST

}  // namespace yexp
