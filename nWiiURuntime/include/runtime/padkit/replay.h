// SPDX-License-Identifier: MPL-2.0
// padkit (input-lib): input-replay harness. A recorded (or written) input stream is played through a Session at a
// fixed poll rate; `expect` lines say what the guest must see (buttons, touch, pop-up state). The same stream files
// (tests/replays/*.txt) run in both repos, so the Mac and Switch paths share one test set: the platforms differ only
// in their `screen` line and word prefixes, which the stream states itself.
//
// Stream format, one statement per line ('#' starts a comment):
//   words popup=<word> [pointer=<word>] [hotspots=<word>] [mark=<word>]   the title's words (before the first `at`); "-" = unset
//   rate <hz>                               poll rate, default 60
//   screen [touch=0|1] [docked=0|1] [mouse=0|1] [full=0|1] [diag=<inches>]
//   window <w> <h> [pic <w> <h>]            the window and the GamePad picture (default 1280 720, 854 480): the
//                                           popped panel is padpopup::popped_rect of them (80 %, centred, aspect kept)
//   at <ms> [buttons=<A+X|none>] [gyro=<yaw>,<pitch>] [stick=<x>,<y>] [hasgyro=0|1] [direct=<u>,<v>|up]
//           [screen_touch=<x>,<y>|up]  a finger / mouse at window pixels: mapped through the popped panel's
//                                      rectangle like the glue does (outside it = no touch; a drag is pinned)
//           [popped=auto|0|1] [panel=0|1] [blocked=0|1] [owner=0|1]
//       polls run up to <ms> with the inputs so far, then these inputs change (they stay until changed again).
//       popped=auto (default): the harness is the renderer: a toggle flips the panel for the next poll.
//   expect [buttons=<..>] [touch=0|1] [u=<f>] [v=<f>] [cursor=0|1] [popped=0|1] [toggles=<n>] [pointer=0|1]
//          [touches=<n>] [stick_taken=0|1] [gx=<raw>] [gy=<raw>] [mark=0|1] [from_cursor=0|1] [gyro_used=0|1]
//          [badwords=<bits>] [tol=<f>]
//       checked against the state after the last poll (run to the last `at` time first). toggles / touches count
//       since the start (touches = touch-down edges).
//   run <ms>                                poll up to <ms> without changing inputs
// Times are stream milliseconds from 0. Pure C++ (std::string, vector): tests only, never in a runtime build.
#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "padkit.h"

namespace padkit::replay {

struct State {
    Out out;
    bool popped = false;
    uint64_t toggles = 0;
    uint64_t touches = 0;
    uint64_t polls = 0;
};

struct Result {
    std::vector<std::string> failures;  // "line N: ..." (parse errors and failed expectations)
    State last;
    unsigned checks = 0;
    bool ok() const { return failures.empty() && checks > 0; }
};

inline bool buttons_from(const std::string& v, uint32_t& out) {
    out = 0;
    if (v == "none" || v.empty()) return true;
    size_t i = 0;
    while (i <= v.size()) {
        const size_t e = v.find('+', i);
        const size_t n = (e == std::string::npos ? v.size() : e) - i;
        const uint32_t bit = padpopup::button_bit(v.c_str() + i, n);
        if (!bit) return false;
        out |= bit;
        if (e == std::string::npos) break;
        i = e + 1;
    }
    return true;
}

inline bool two_floats(const std::string& v, float& a, float& b) {
    char* end = nullptr;
    a = std::strtof(v.c_str(), &end);
    if (end == v.c_str() || *end != ',') return false;
    const char* p = end + 1;
    b = std::strtof(p, &end);
    return end != p && *end == '\0';
}

class Player {
public:
    Result play(const std::string& text) {
        Result r;
        size_t pos = 0;
        int line_no = 0;
        while (pos <= text.size()) {
            const size_t nl = text.find('\n', pos);
            std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            pos = nl == std::string::npos ? text.size() + 1 : nl + 1;
            ++line_no;
            if (const size_t hash = line.find('#'); hash != std::string::npos) line.resize(hash);
            std::vector<std::string> tok;
            for (size_t i = 0; i < line.size();) {
                while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
                size_t j = i;
                while (j < line.size() && line[j] != ' ' && line[j] != '\t' && line[j] != '\r') ++j;
                if (j > i) tok.push_back(line.substr(i, j - i));
                i = j;
            }
            if (tok.empty()) continue;
            std::string err;
            if (!statement(tok, r, err)) {
                r.failures.push_back("line " + std::to_string(line_no) + ": " + err);
                if (fatal_) break;
            }
        }
        r.last = state_;
        return r;
    }

    const State& state() const { return state_; }

private:
    static bool kv(const std::string& t, std::string& k, std::string& v) {
        const size_t eq = t.find('=');
        if (eq == std::string::npos || eq == 0) return false;
        k = t.substr(0, eq), v = t.substr(eq + 1);
        return true;
    }
    static bool flag(const std::string& v, bool& out) {
        if (v == "1") return out = true, true;
        if (v == "0") return out = false, true;
        return false;
    }
    bool bad(std::string& err, const std::string& what) {
        fatal_ = true, err = what;
        return false;
    }

    void poll_until(double ms) {
        const double step = 1000.0 / rate_;
        while (next_ms_ <= ms + 1e-9) {
            in_.now = base_ns_ + uint64_t(std::llround(next_ms_ * 1e6));
            if (auto_popped_) in_.popped = state_.popped;
            if (screen_down_ || screen_drag_) {
                // the glue's direct path: a press must start inside the popped panel; a drag is pinned to it
                const padpopup::Rect q = padpopup::popped_rect(pic_w_, pic_h_, win_w_, win_h_);
                float u = 0, v = 0;
                const bool hit = screen_down_ && in_.popped &&
                                 pointer::map_to_panel(pointer::Rect{q.x, q.y, q.w, q.h}, screen_x_, screen_y_, u, v, screen_drag_);
                screen_drag_ = hit;
                in_.direct = pointer::Touch{hit, u, v};
            }
            const Out o = session_.poll(in_);
            dirty_ = false, seen_buttons_ |= o.buttons, seen_touch_ = seen_touch_ || o.touch.down;
            if (o.toggled) ++state_.toggles;
            if (o.touch.down && !state_.out.touch.down) ++state_.touches;
            if (auto_popped_) {
                if (o.toggled) state_.popped = !state_.popped;
            } else {
                state_.popped = in_.popped;
            }
            state_.out = o;
            ++state_.polls;
            next_ms_ += step;
        }
    }

    bool statement(const std::vector<std::string>& tok, Result& r, std::string& err) {
        const std::string& op = tok[0];
        std::string k, v;
        if (op == "words") {
            if (state_.polls) return bad(err, "words after the first poll");
            const char* popup = nullptr;
            const char* ptr = nullptr;
            const char* hot = nullptr;
            const char* mk = nullptr;
            for (size_t i = 1; i < tok.size(); ++i) {
                if (!kv(tok[i], k, v)) return bad(err, "words: " + tok[i]);
                if (k == "popup") popup_word_ = v, popup = v == "-" ? nullptr : popup_word_.c_str();
                else if (k == "pointer") pointer_word_ = v, ptr = v == "-" ? nullptr : pointer_word_.c_str();
                else if (k == "hotspots") hotspot_word_ = v, hot = v == "-" ? nullptr : hotspot_word_.c_str();
                else if (k == "mark") mark_word_ = v, mk = v == "-" ? nullptr : mark_word_.c_str();
                else return bad(err, "words: unknown " + k);
            }
            bad_words_ = parse_words(popup, ptr, session_.words, hot, mk);
            return true;
        }
        if (op == "rate") {
            if (tok.size() != 2 || state_.polls) return bad(err, "rate <hz> before the first poll");
            rate_ = std::atof(tok[1].c_str());
            if (!(rate_ >= 1 && rate_ <= 10000)) return bad(err, "rate out of range");
            return true;
        }
        if (op == "screen") {
            dirty_ = true;
            for (size_t i = 1; i < tok.size(); ++i) {
                bool ok = kv(tok[i], k, v);
                if (ok && k == "touch") ok = flag(v, in_.host.touch);
                else if (ok && k == "docked") ok = flag(v, in_.host.docked);
                else if (ok && k == "mouse") ok = flag(v, in_.host.mouse);
                else if (ok && k == "full") ok = flag(v, in_.host.fullscreen);
                else if (ok && k == "diag") in_.host.diag_inches = std::strtof(v.c_str(), nullptr);
                else ok = false;
                if (!ok) return bad(err, "screen: " + tok[i]);
            }
            return true;
        }
        if (op == "window") {
            if (tok.size() != 3 && !(tok.size() == 6 && tok[3] == "pic")) return bad(err, "window <w> <h> [pic <w> <h>]");
            win_w_ = std::strtof(tok[1].c_str(), nullptr), win_h_ = std::strtof(tok[2].c_str(), nullptr);
            if (tok.size() == 6) pic_w_ = uint32_t(std::atoi(tok[4].c_str())), pic_h_ = uint32_t(std::atoi(tok[5].c_str()));
            if (!(win_w_ > 0 && win_h_ > 0) || !pic_w_ || !pic_h_) return bad(err, "window: bad size");
            in_.aspect = float(pic_w_) / float(pic_h_);
            return true;
        }
        if (op == "at" || op == "run") {
            if (tok.size() < 2) return bad(err, op + " <ms>");
            char* end = nullptr;
            const double ms = std::strtod(tok[1].c_str(), &end);
            if (end == tok[1].c_str() || *end || !(ms >= last_ms_)) return bad(err, op + ": time must not go back");
            if (op == "run" && tok.size() != 2) return bad(err, "run takes a time only");
            // (at: polls strictly before <ms> use the old inputs; the poll at <ms>, if one lands there, the new ones)
            poll_until(op == "at" ? ms - 1e-6 : ms);
            last_ms_ = ms, timed_ = true, dirty_ = dirty_ || tok.size() > 2;
            for (size_t i = 2; i < tok.size(); ++i) {
                bool ok = kv(tok[i], k, v);
                if (ok && k == "buttons") ok = buttons_from(v, in_.buttons);
                else if (ok && k == "gyro") ok = two_floats(v, in_.yaw, in_.pitch);
                else if (ok && k == "stick") ok = two_floats(v, in_.sx, in_.sy);
                else if (ok && k == "hasgyro") ok = flag(v, in_.gyro);
                else if (ok && k == "direct") {
                    if (v == "up") in_.direct.down = false;
                    else ok = two_floats(v, in_.direct.u, in_.direct.v), in_.direct.down = ok;
                } else if (ok && k == "screen_touch") {
                    if (v == "up") screen_down_ = false, in_.direct.down = false;
                    else ok = two_floats(v, screen_x_, screen_y_), screen_down_ = ok;
                } else if (ok && k == "popped") {
                    if (v == "auto") auto_popped_ = true;
                    else ok = flag(v, in_.popped), auto_popped_ = false;
                } else if (ok && k == "panel") ok = flag(v, in_.panel);
                else if (ok && k == "blocked") ok = flag(v, in_.blocked);
                else if (ok && k == "owner") ok = flag(v, in_.owner_live);
                else ok = false;
                if (!ok) return bad(err, "at: " + tok[i]);
            }
            return true;
        }
        if (op == "expect") {
            if (!timed_) return bad(err, "expect before any `at` / `run`");
            if (tok.size() < 2) return bad(err, "expect: nothing to check");
            poll_until(last_ms_);
            // (an `at` between two polls: the next poll is the first to see its inputs)
            if (dirty_) poll_until(next_ms_);
            float tol = 0.01f;
            for (size_t i = 1; i < tok.size(); ++i)
                if (kv(tok[i], k, v) && k == "tol") tol = std::strtof(v.c_str(), nullptr);
            std::string wrong;
            const auto num = [&](const char* name, double got, double want, double t) {
                if (!(std::fabs(got - want) <= t)) {
                    char b[96];
                    std::snprintf(b, sizeof b, " %s=%g (want %g)", name, got, want);
                    wrong += b;
                }
            };
            for (size_t i = 1; i < tok.size(); ++i) {
                if (!kv(tok[i], k, v)) return bad(err, "expect: " + tok[i]);
                char* end = nullptr;
                const double want = std::strtod(v.c_str(), &end);
                if (k != "buttons" && k != "never" && (v.empty() || *end)) return bad(err, "expect: not a number: " + tok[i]);
                const Out& o = state_.out;
                if (k == "never") {
                    // none of these buttons reached the game in ANY poll since the last expect (a one-poll leak)
                    uint32_t b = 0;
                    if (!buttons_from(v, b) || !b) return bad(err, "expect: " + tok[i]);
                    if (b & seen_buttons_) {
                        char t[64];
                        std::snprintf(t, sizeof t, " never=%#x (seen %#x)", unsigned(b), unsigned(seen_buttons_));
                        wrong += t;
                    }
                } else if (k == "touched") num("touched", seen_touch_, want, 0);  // any poll with a touch since
                else if (k == "buttons") {
                    uint32_t b = 0;
                    if (!buttons_from(v, b)) return bad(err, "expect: " + tok[i]);
                    if (b != o.buttons) {
                        char t[64];
                        std::snprintf(t, sizeof t, " buttons=%#x (want %#x)", unsigned(o.buttons), unsigned(b));
                        wrong += t;
                    }
                } else if (k == "touch") num("touch", o.touch.down, want, 0);
                else if (k == "u") num("u", o.touch.down ? o.touch.u : o.cu, want, tol);
                else if (k == "v") num("v", o.touch.down ? o.touch.v : o.cv, want, tol);
                else if (k == "cursor") num("cursor", o.cursor, want, 0);
                else if (k == "popped") num("popped", state_.popped, want, 0);
                else if (k == "toggles") num("toggles", double(state_.toggles), want, 0);
                else if (k == "touches") num("touches", double(state_.touches), want, 0);
                else if (k == "pointer") num("pointer", o.mode.controller_pointer, want, 0);
                else if (k == "stick_taken") num("stick_taken", o.stick_taken, want, 0);
                else if (k == "gx" || k == "gy") {
                    // the guest's raw GamePad values for the touch (VPADTouchData)
                    uint16_t gx = 0, gy = 0;
                    pointer::to_vpad_raw(o.touch.u, o.touch.v, gx, gy);
                    num(k.c_str(), o.touch.down ? double(k == "gx" ? gx : gy) : -1.0, want, tol >= 1 ? tol : 1);
                } else if (k == "mark") num("mark", o.mark_alpha > 0 ? 1 : 0, want, 0);
                else if (k == "from_cursor") num("from_cursor", o.from_cursor, want, 0);
                else if (k == "gyro_used") num("gyro_used", o.gyro_used, want, 0);
                else if (k == "badwords") num("badwords", bad_words_, want, 0);
                else if (k == "tol") {
                    if (tok.size() < 3) return bad(err, "expect: nothing to check");
                    continue;
                }
                else return bad(err, "expect: unknown " + k);
            }
            ++r.checks;
            seen_buttons_ = 0, seen_touch_ = false;
            if (!wrong.empty()) {
                char t[48];
                std::snprintf(t, sizeof t, "at %g ms:", last_ms_);
                err = t + wrong;
                return false;
            }
            return true;
        }
        return bad(err, "unknown statement " + op);
    }

    Session session_;
    In in_;
    State state_;
    std::string popup_word_, pointer_word_, hotspot_word_, mark_word_;
    unsigned bad_words_ = 0;
    double rate_ = 60.0;
    double next_ms_ = 0.0;
    double last_ms_ = 0.0;
    bool auto_popped_ = true;
    bool timed_ = false;
    bool dirty_ = false;         // inputs changed since the last poll
    uint32_t seen_buttons_ = 0;  // every button the game got since the last expect
    bool seen_touch_ = false;    // a touch in any poll since the last expect
    float win_w_ = 1280, win_h_ = 720;
    uint32_t pic_w_ = 854, pic_h_ = 480;
    bool screen_down_ = false, screen_drag_ = false;
    float screen_x_ = 0, screen_y_ = 0;
    bool fatal_ = false;
    // streams start well above zero: a hold that starts at stream time 0 is still a real time for the Session
    static constexpr uint64_t base_ns_ = 1'000'000'000ull;
};

inline Result play(const std::string& text) {
    Player p;
    return p.play(text);
}

}  // namespace padkit::replay
