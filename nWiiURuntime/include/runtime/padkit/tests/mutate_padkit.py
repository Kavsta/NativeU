#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""padkit (input-lib) mutation check: each mutant of the library must make a test fail.

  mutate_padkit.py <padkit dir> [CXX] [--only SUBSTR] [--jobs N]

Each mutant is applied to a private copy of the library (the tree itself is never touched), both test programs are
built against it (no sanitizers: speed) and run. A mutant that still passes is a SURVIVOR; one whose old text is not
found exactly once is STALE (the list needs updating). Known-equivalent mutants are listed in EQUIVALENT with the
reason and are expected to survive. Exit 0 = every other mutant killed and none stale.
"""
import concurrent.futures
import pathlib
import shutil
import subprocess
import sys
import tempfile

# (file, name, old, new)
M = [
    # ---- popup.h (the pop-up's hold; the same list as the pop-up's own test script, run here through the Session)
    ("popup.h", "pulse 50", "pulse_ns = 100'000'000ull", "pulse_ns = 50'000'000ull"),
    ("popup.h", "x bit", '{"X", 0x2000}', '{"X", 0x1000}'),
    ("popup.h", "stickr bit", '{"StickR", 0x00020000}', '{"StickR", 0x00040000}'),
    ("popup.h", "default 1000", "uint64_t ms = 2000;", "uint64_t ms = 1000;"),
    ("popup.h", "min 300", "ms < 300 ||", "ms < 200 ||"),
    ("popup.h", "toggle at hold", "now - since >= c.hold_ns) fired", "now - since > c.hold_ns) fired"),
    ("popup.h", "backwards clock", "now >= since && now - since", "now - since"),
    ("popup.h", "toggle twice", "if (!fired && now", "if (now"),
    ("popup.h", "fired reset", "down = true, fired = false, since = now", "down = true, since = now"),
    ("popup.h", "release pulse after toggle", "            if (!fired) pulse_until", "            pulse_until"),
    ("popup.h", "no pulse", "pulse_until = now + c.pulse_ns;", "pulse_until = now;"),
    ("popup.h", "held passes", "uint32_t out = held & ~c.mask;", "uint32_t out = held;"),
    ("popup.h", "others dropped", "uint32_t out = held & ~c.mask;", "uint32_t out = 0;"),
    ("popup.h", "pulse edge", "if (now < pulse_until)", "if (now <= pulse_until)"),
    ("popup.h", "progress after fire", "|| fired || !c.hold_ns", "|| !c.hold_ns"),
    ("popup.h", "fraction height", "if (h > win_h * fraction) h = win_h * fraction, w = h * a;", "if (h > win_h) h = win_h, w = h * a;"),
    ("popup.h", "centre x", "r.x = (win_w - w) / 2.0f;", "r.x = win_w - w;"),
    ("popup.h", "centre y", "r.y = (win_h - h) / 2.0f;", "r.y = 0;"),
    ("popup.h", "aspect", "const float a = float(pic_w) / float(pic_h);", "const float a = float(pic_h) / float(pic_w);"),
    ("popup.h", "fraction default", "float fraction = 0.8f", "float fraction = 0.9f"),
    # ---- screen.h
    ("screen.h", "large 20", "kLargeInches = 20.0f", "kLargeInches = 24.0f"),
    ("screen.h", "docked not large", "    if (h.docked) return true;\n", ""),
    ("screen.h", "size >", "return h.diag_inches >= large_inches;", "return h.diag_inches > large_inches;"),
    ("screen.h", "nan size", "if (std::isfinite(h.diag_inches) && h.diag_inches > 0)", "if (h.diag_inches > 0 || h.diag_inches != h.diag_inches)"),
    ("screen.h", "inf size", "if (std::isfinite(h.diag_inches) && h.diag_inches > 0)", "if (h.diag_inches > 0)"),
    ("screen.h", "negative size", "std::isfinite(h.diag_inches) && h.diag_inches > 0)", "std::isfinite(h.diag_inches))"),
    ("screen.h", "unknown fullscreen", "return h.fullscreen && !h.touch;", "return h.fullscreen;"),
    ("screen.h", "unknown window", "return h.fullscreen && !h.touch;", "return !h.touch;"),
    ("screen.h", "touch docked", "d.touch_direct = h.touch && !h.docked;", "d.touch_direct = h.touch;"),
    ("screen.h", "touch none", "d.touch_direct = h.touch && !h.docked;", "d.touch_direct = !h.docked;"),
    ("screen.h", "mouse", "d.mouse_pointer = h.mouse;", "d.mouse_pointer = false;"),
    ("screen.h", "policy on", "if (policy == Policy::on) d.controller_pointer = true;", "if (policy == Policy::on) d.controller_pointer = large_screen(h, large_inches);"),
    ("screen.h", "policy off", "else if (policy == Policy::automatic)", "else"),
    ("screen.h", "large arg", "d.controller_pointer = large_screen(h, large_inches);", "d.controller_pointer = large_screen(h);"),
    ("screen.h", "policy prefix", "if (std::strlen(k.n) == len && std::memcmp(k.n, word, len) == 0) return out = k.p, true;", "if (std::memcmp(k.n, word, len) == 0) return out = k.p, true;"),
    ("screen.h", "policy 1", '{"1", Policy::on}', '{"1", Policy::automatic}'),
    ("screen.h", "policy 0", '{"0", Policy::off}', '{"0", Policy::on}'),
    ("screen.h", "decision eq touch", "return touch_direct == o.touch_direct && mouse_pointer", "return mouse_pointer"),
    ("screen.h", "decision eq mouse", "mouse_pointer == o.mouse_pointer &&\n", "\n"),
    ("screen.h", "decision eq pointer", "o.mouse_pointer &&\n               controller_pointer == o.controller_pointer;", "o.mouse_pointer;"),
    ("screen.h", "settle 500", "kSettleNs = 500'000'000ull", "kSettleNs = 400'000'000ull"),
    ("screen.h", "first not at once", "started = true, current = seen, waiting = false;", "started = true, waiting = false;"),
    ("screen.h", "same keeps waiting", "        if (seen == current) {\n            waiting = false;", "        if (seen == current) {"),
    ("screen.h", "flap no restart", "if (!waiting || seen != pending || now < pending_since)", "if (!waiting || now < pending_since)"),
    ("screen.h", "clock back", "|| seen != pending || now < pending_since)", "|| seen != pending)"),
    ("screen.h", "settle edge", "if (now - pending_since >= settle_ns)", "if (now - pending_since > settle_ns)"),
    ("screen.h", "no changed", "current = seen, waiting = false, changed = true;", "current = seen, waiting = false;"),
    ("screen.h", "change not taken", "current = seen, waiting = false, changed = true;", "waiting = false, changed = true;"),
    # ---- pointer.h: words
    ("pointer.h", "click default", "uint32_t click = 0x8000;", "uint32_t click = 0x1000;"),
    ("pointer.h", "close default", "uint32_t close = 0x4000;", "uint32_t close = 0;"),
    ("pointer.h", "precise default", "uint32_t precise = 0x0020;", "uint32_t precise = 0x0010;"),
    ("pointer.h", "dpad default", "bool dpad = true;", "bool dpad = false;"),
    ("pointer.h", "fov default", "float fov_deg = 40.0f;", "float fov_deg = 45.0f;"),
    ("pointer.h", "snap default", "float snap = 0.04f;", "float snap = 0.05f;"),
    ("pointer.h", "min down", "min_down_ns = 50'000'000ull", "min_down_ns = 40'000'000ull"),
    ("pointer.h", "freeze", "freeze_ns = 80'000'000ull", "freeze_ns = 60'000'000ull"),
    ("pointer.h", "number len", "if (len == 0 || len > 6) return false;", "if (len == 0) return false;"),
    ("pointer.h", "number empty", "if (len == 0 || len > 6) return false;", "if (len > 6) return false;"),
    ("pointer.h", "number digits", "if (p[i] < '0' || p[i] > '9') return false;\n        v = v * 10", "v = v * 10"),
    ("pointer.h", "number max", "    if (v > max) return false;\n", ""),
    ("pointer.h", "nogyro", 'if (len == 6 && std::memcmp(p, "nogyro", 6) == 0) r.policy = screen::Policy::off;', 'if (len == 6 && std::memcmp(p, "nogyro", 6) == 0) r.policy = screen::Policy::on;'),
    ("pointer.h", "nogyro len", 'if (len == 6 && std::memcmp(p, "nogyro", 6) == 0)', 'if (len >= 5 && std::memcmp(p, "nogyro", 5) == 0)'),
    ("pointer.h", "off is on", "    if (off) return false;  // (off: c stays Config{}, enabled false)\n", ""),
    ("pointer.h", "no eq", "            if (!eq) return false;\n", "            if (!eq) { if (!end) break; p = end + 1; continue; }\n"),
    ("pointer.h", "key prefix", "return std::strlen(k) == klen && std::memcmp(k, p, klen) == 0; };", "return std::memcmp(k, p, klen) == 0; };"),
    ("pointer.h", "click none", "if (!button(r.click, false)) return false;", "if (!button(r.click, true)) return false;"),
    ("pointer.h", "close none", "if (!button(r.close, true)) return false;", "if (!button(r.close, false)) return false;"),
    ("pointer.h", "fov min", "if (!parse_number(v, vlen, 120, n) || n < 10) return false;", "if (!parse_number(v, vlen, 120, n)) return false;"),
    ("pointer.h", "fov max", "parse_number(v, vlen, 120, n)", "parse_number(v, vlen, 180, n)"),
    ("pointer.h", "smooth max", "parse_number(v, vlen, 200, n)) return false;\n                r.smooth_ms", "parse_number(v, vlen, 300, n)) return false;\n                r.smooth_ms"),
    ("pointer.h", "dead max", "parse_number(v, vlen, 20, n)", "parse_number(v, vlen, 30, n)"),
    ("pointer.h", "stick tenths", "r.stick_speed = float(n) / 10.0f;", "r.stick_speed = float(n);"),
    ("pointer.h", "stick max", "parse_number(v, vlen, 50, n)", "parse_number(v, vlen, 60, n)"),
    ("pointer.h", "snap thousandths", "r.snap = float(n) / 1000.0f;", "r.snap = float(n) / 100.0f;"),
    ("pointer.h", "snap max", "parse_number(v, vlen, 200, n)) return false;\n                r.snap", "parse_number(v, vlen, 300, n)) return false;\n                r.snap"),
    ("pointer.h", "invert x", "if (vlen == 1 && *v == 'x') r.invert_x = true;", "if (vlen == 1 && *v == 'x') r.invert_y = true;"),
    ("pointer.h", "invert xy", "r.invert_x = r.invert_y = true;", "r.invert_x = true;"),
    ("pointer.h", "invert bad", "                else return false;\n            } else if (key(\"owner\"))", "            } else if (key(\"owner\"))"),
    ("pointer.h", "owner min", "if (!parse_number(v, vlen, 4, n) || n < 1) return false;", "if (!parse_number(v, vlen, 4, n)) return false;"),
    ("pointer.h", "owner max", "parse_number(v, vlen, 4, n)", "parse_number(v, vlen, 5, n)"),
    ("pointer.h", "owner base", "r.owner = int(n) - 1;", "r.owner = int(n);"),
    ("pointer.h", "unknown key", "            } else {\n                return false;\n            }\n        }\n        if (!end) break;", "            }\n        }\n        if (!end) break;"),
    ("pointer.h", "dpad word", "r.dpad = n != 0;", "r.dpad = true;"),
    ("pointer.h", "dpad max", "if (!parse_number(v, vlen, 1, n)) return false;", "if (!parse_number(v, vlen, 9, n)) return false;"),
    ("pointer.h", "one job", "        if (j & seen) return false;\n", ""),
    ("pointer.h", "dpad job", "r.precise, r.dpad ? kDpad : 0};", "r.precise, 0};"),
    ("pointer.h", "precise job", "r.recentre, r.precise, r.dpad", "r.recentre, 0, r.dpad"),
    ("pointer.h", "enabled", "    r.enabled = true;\n    c = r;", "    c = r;"),
    # ---- pointer.h: hotspots
    ("pointer.h", "hot max", "if (n >= max || n >= kMaxHotspots) return -1;", "if (n >= kMaxHotspots) return -1;"),
    ("pointer.h", "hot 64", "if (n >= max || n >= kMaxHotspots) return -1;", "if (n >= max) return -1;"),
    ("pointer.h", "hot range", "if (!parse_number(p, len, 1000, f[i])) return -1;", "if (!parse_number(p, len, 2000, f[i])) return -1;"),
    ("pointer.h", "hot comma", "                if (*p != ',') return -1;\n", ""),
    ("pointer.h", "hot empty w", "if (f[2] == 0 || f[3] == 0 ||", "if (f[3] == 0 ||"),
    ("pointer.h", "hot empty h", "if (f[2] == 0 || f[3] == 0 ||", "if (f[2] == 0 ||"),
    ("pointer.h", "hot outside x", "f[0] + f[2] > 1000 || f[1] + f[3] > 1000) return -1;", "f[1] + f[3] > 1000) return -1;"),
    ("pointer.h", "hot outside y", "f[0] + f[2] > 1000 || f[1] + f[3] > 1000) return -1;", "f[0] + f[2] > 1000) return -1;"),
    ("pointer.h", "hot trailing ;", "            if (!*p) return -1;\n", ""),
    ("pointer.h", "hot junk", "        } else if (*p) {\n            return -1;\n        }", "        } else if (*p) {\n            break;\n        }"),
    ("pointer.h", "hot scale", "float(f[1]) / 1000.0f, float(f[2])", "float(f[1]) / 100.0f, float(f[2])"),
    ("pointer.h", "snap inside moves", "if (u >= h.x && u <= h.x + h.w && v >= h.y && v <= h.y + h.h) return i;", "if (false) return i;"),
    ("pointer.h", "snap inset", "const float inx = h.w * 0.02f, iny = h.h * 0.02f;", "const float inx = 0, iny = 0;"),
    ("pointer.h", "snap aspect", "const float du = cu - u, dv = (cv - v) / aspect;\n        const float d = std::sqrt", "const float du = cu - u, dv = (cv - v);\n        const float d = std::sqrt"),
    ("pointer.h", "snap farthest", "if (best < 0 || d < best_d) best = i, best_d = d, bu = cu, bv = cv;", "if (best < 0 || d > best_d) best = i, best_d = d, bu = cu, bv = cv;"),
    ("pointer.h", "snap radius", "if (best < 0 || !(best_d <= radius)) return -1;", "if (best < 0) return -1;"),
    ("pointer.h", "snap no move", "    u = bu, v = bv;\n    return best;", "    return best;"),
    ("pointer.h", "jump behind", "if (!(ahead > 0.005f) || side > 2.0f * ahead) continue;", "if (side > 2.0f * ahead) continue;"),
    ("pointer.h", "jump cone", "if (!(ahead > 0.005f) || side > 2.0f * ahead) continue;", "if (!(ahead > 0.005f)) continue;"),
    ("pointer.h", "jump side weight", "const float score = ahead + 2.0f * side;", "const float score = ahead;"),
    ("pointer.h", "jump farthest", "if (best < 0 || score < best_s) best = i, best_s = score;", "if (best < 0 || score > best_s) best = i, best_s = score;"),
    ("pointer.h", "jump aspect", "const float du = cu - u, dv = (cv - v) / aspect;\n        const float ahead", "const float du = cu - u, dv = (cv - v);\n        const float ahead"),
    # ---- pointer.h: the cursor
    ("pointer.h", "owned click", "return c.click | c.close | c.recentre | (c.dpad ? kDpad : 0); }", "return c.close | c.recentre | (c.dpad ? kDpad : 0); }"),
    ("pointer.h", "owned close", "return c.click | c.close | c.recentre | (c.dpad ? kDpad : 0); }", "return c.click | c.recentre | (c.dpad ? kDpad : 0); }"),
    ("pointer.h", "owned recentre", "return c.click | c.close | c.recentre | (c.dpad ? kDpad : 0); }", "return c.click | c.close | (c.dpad ? kDpad : 0); }"),
    ("pointer.h", "owned dpad", "return c.click | c.close | c.recentre | (c.dpad ? kDpad : 0); }", "return c.click | c.close | c.recentre; }"),
    ("pointer.h", "place inactive", "if (active && std::isfinite(pu) && std::isfinite(pv))", "if (std::isfinite(pu) && std::isfinite(pv))"),
    ("pointer.h", "place nan", "if (active && std::isfinite(pu) && std::isfinite(pv))", "if (active)"),
    ("pointer.h", "place clamp", "u = clamp01(pu), v = clamp01(pv);\n    }", "u = pu, v = pv;\n    }"),
    ("pointer.h", "no swallow", "const uint32_t keep = active ? (s.buttons & owned(c)) : (swallow & s.buttons);", "const uint32_t keep = 0;"),
    ("pointer.h", "swallow forever", "const uint32_t keep = active ? (s.buttons & owned(c)) : (swallow & s.buttons);", "const uint32_t keep = active ? (s.buttons & owned(c)) : swallow;"),
    ("pointer.h", "swallow all", "const uint32_t keep = active ? (s.buttons & owned(c)) : (swallow & s.buttons);", "const uint32_t keep = active ? s.buttons : (swallow & s.buttons);"),
    ("pointer.h", "off keeps state", "            *this = Cursor{};\n            swallow = keep;", "            down = false, active = false;\n            swallow = keep;"),
    ("pointer.h", "wait_up none", "wait_up = s.buttons & take;  // a button already held", "wait_up = 0;  // a button already held"),
    ("pointer.h", "wait_up forever", "        wait_up &= s.buttons;\n", ""),
    ("pointer.h", "take none", "        o.buttons = s.buttons & ~take;\n        // time step", "        o.buttons = s.buttons;\n        // time step"),
    ("pointer.h", "bad aspect", "if (!(aspect > 0.0f) || !std::isfinite(aspect)) aspect = 854.0f / 480.0f;", "if (!(aspect > 0.0f)) aspect = 854.0f / 480.0f;"),
    ("pointer.h", "bad aspect 2", "if (!(aspect > 0.0f) || !std::isfinite(aspect)) aspect = 854.0f / 480.0f;", "if (!std::isfinite(aspect)) aspect = 854.0f / 480.0f;"),
    ("pointer.h", "close held", "if (c.close && (pressed & c.close)) o.close = true;", "if (c.close && (held & c.close)) o.close = true;"),
    ("pointer.h", "close never", "if (c.close && (pressed & c.close)) o.close = true;", ""),
    ("pointer.h", "recentre held", "if (c.recentre && (pressed & c.recentre)) u = v = 0.5f", "if (c.recentre && (held & c.recentre)) u = v = 0.5f"),
    ("pointer.h", "recentre never", "if (c.recentre && (pressed & c.recentre)) u = v = 0.5f, fy = fp = 0.0f;", ""),
    ("pointer.h", "gyro invert x", "            if (c.invert_x) yaw = -yaw;\n", ""),
    ("pointer.h", "gyro invert y", "            if (c.invert_y) pitch = -pitch;\n", ""),
    ("pointer.h", "dead off", "if (!(mag > c.dead_dps)) yaw = pitch = 0.0f;", "if (false) yaw = pitch = 0.0f;"),
    ("pointer.h", "dead step", "                const float k = (mag - c.dead_dps) / mag;\n                yaw *= k, pitch *= k;", ""),
    ("pointer.h", "no smoothing", "const float a = tau > 0.0f ? 1.0f - std::exp(-dt / tau) : 1.0f;", "const float a = 1.0f;"),
    ("pointer.h", "gyro u", "u += fy * 360.0f * dt / c.fov_deg;", "u += fy * 180.0f * dt / c.fov_deg;"),
    ("pointer.h", "gyro v aspect", "v += fp * 360.0f * dt / c.fov_deg * aspect;", "v += fp * 360.0f * dt / c.fov_deg;"),
    ("pointer.h", "gyro v sign", "v += fp * 360.0f * dt / c.fov_deg * aspect;", "v -= fp * 360.0f * dt / c.fov_deg * aspect;"),
    ("pointer.h", "filter kept", "        } else {\n            fy = fp = 0.0f;\n        }\n        // right stick", "        }\n        // right stick"),
    ("pointer.h", "stick off ignored", "if (c.stick_speed > 0.0f) {\n            float sx", "{\n            float sx"),
    ("pointer.h", "stick invert x", "            if (c.invert_x) sx = -sx;\n", ""),
    ("pointer.h", "stick invert y", "            if (c.invert_y) sy = -sy;\n", ""),
    ("pointer.h", "stick dead", "kStickDead = 0.15f", "kStickDead = 0.05f"),
    ("pointer.h", "stick not taken", "                o.stick_taken = true;\n", ""),
    ("pointer.h", "stick linear", "float speed = c.stick_speed * t * t;", "float speed = c.stick_speed * t;"),
    ("pointer.h", "stick cap", "const float m = mag > 1.0f ? 1.0f : mag;", "const float m = mag;"),
    ("pointer.h", "precise off", "if (c.precise && (s.buttons & c.precise)) speed *= kPreciseFactor;", ""),
    ("pointer.h", "precise factor", "kPreciseFactor = 0.25f", "kPreciseFactor = 0.5f"),
    ("pointer.h", "stick dir", "u += sx / mag * speed * dt;", "u += sx * speed * dt;"),
    ("pointer.h", "stick y sign", "v -= sy / mag * speed * dt * aspect;", "v += sy / mag * speed * dt * aspect;"),
    ("pointer.h", "stick y aspect", "v -= sy / mag * speed * dt * aspect;", "v -= sy / mag * speed * dt;"),
    ("pointer.h", "dpad off ignored", "        if (c.dpad) {\n            const uint32_t dir", "        {\n            const uint32_t dir"),
    ("pointer.h", "dpad delay", "kDpadDelayNs = 300'000'000ull", "kDpadDelayNs = 200'000'000ull"),
    ("pointer.h", "dpad repeat", "kDpadRepeatNs = 80'000'000ull", "kDpadRepeatNs = 40'000'000ull"),
    ("pointer.h", "dpad step", "kDpadStep = 1.0f / 16.0f", "kDpadStep = 1.0f / 8.0f"),
    ("pointer.h", "dpad diagonal jump", "const int jump = (dx != 0) != (dy != 0) ? next_hotspot", "const int jump = true ? next_hotspot"),
    ("pointer.h", "dpad jump centre", "u = hs[jump].x + hs[jump].w * 0.5f, v = hs[jump].y + hs[jump].h * 0.5f, o.hotspot = jump;", "u = hs[jump].x, v = hs[jump].y, o.hotspot = jump;"),
    ("pointer.h", "dpad jump id", "v = hs[jump].y + hs[jump].h * 0.5f, o.hotspot = jump;", "v = hs[jump].y + hs[jump].h * 0.5f;"),
    ("pointer.h", "dpad free step with hotspots", "                } else {\n                    u += float(dx) * kDpadStep", "                }\n                {\n                    u += float(dx) * kDpadStep"),
    ("pointer.h", "dpad v aspect", "v += float(dy) * kDpadStep * aspect;", "v += float(dy) * kDpadStep;"),
    ("pointer.h", "no clamp", "        u = clamp01(u), v = clamp01(v);\n        // click", "        // click"),
    ("pointer.h", "click not armed", "const bool ck = (held & c.click) != 0;", "const bool ck = (s.buttons & c.click) != 0;"),
    ("pointer.h", "click no snap", "if (nhs > 0) o.hotspot = snap_point(hs, nhs, c.snap, aspect, u, v);", ""),
    ("pointer.h", "no cursor flag", "o.down = down, o.u = u, o.v = v, o.cursor = true;", "o.down = down, o.u = u, o.v = v;"),
    # ---- pointer.h: mapping, raw values, the arbiter
    ("pointer.h", "map nan", "if (!(panel.w > 0.0f) || !(panel.h > 0.0f) || !std::isfinite(x) || !std::isfinite(y) ||", "if (!(panel.w > 0.0f) || !(panel.h > 0.0f) ||"),
    ("pointer.h", "map empty w", "if (!(panel.w > 0.0f) || !(panel.h > 0.0f) ||", "if (!(panel.h > 0.0f) ||"),
    ("pointer.h", "map empty h", "if (!(panel.w > 0.0f) || !(panel.h > 0.0f) ||", "if (!(panel.w > 0.0f) ||"),
    ("pointer.h", "map inf rect", "        !std::isfinite(panel.x) || !std::isfinite(panel.y) || !std::isfinite(panel.w) || !std::isfinite(panel.h))\n", "        false)\n"),
    ("pointer.h", "map origin", "const float pu = (x - panel.x) / panel.w,", "const float pu = x / panel.w,"),
    ("pointer.h", "map origin y", "pv = (y - panel.y) / panel.h;", "pv = y / panel.h;"),
    ("pointer.h", "map right edge", "pu >= 0.0f && pu < 1.0f && pv >= 0.0f && pv < 1.0f;", "pu >= 0.0f && pu <= 1.0f && pv >= 0.0f && pv <= 1.0f;"),
    ("pointer.h", "map outside ok", "    if (!inside && !clamp) return false;\n", ""),
    ("pointer.h", "map clamp refused", "    if (!inside && !clamp) return false;\n", "    if (!inside) return false;\n"),
    ("pointer.h", "raw x", "x = uint16_t(std::lround(clamp01(u) * 4095.0f));", "x = uint16_t(std::lround(clamp01(u) * 4096.0f));"),
    ("pointer.h", "raw y flip", "y = uint16_t(std::lround((1.0f - clamp01(v)) * 4094.0f + 1.0f));", "y = uint16_t(std::lround(clamp01(v) * 4094.0f + 1.0f));"),
    ("pointer.h", "raw y base", "* 4094.0f + 1.0f));", "* 4095.0f));"),
    ("pointer.h", "arb direct stale kept", "        if (!direct.down) direct_stale = false;\n", ""),
    ("pointer.h", "arb cursor stale kept", "        if (!cursor.down) cursor_stale = false;\n", ""),
    ("pointer.h", "arb cursor first", "if (direct.down && !direct_stale) owner = kDirect;  // (both in one poll: the finger / mouse wins)\n            else if (cursor.down && !cursor_stale) owner = kCursor;", "if (cursor.down && !cursor_stale) owner = kCursor;\n            else if (direct.down && !direct_stale) owner = kDirect;"),
    ("pointer.h", "arb hand-over to cursor", "        if (owner == kDirect && cursor.down) cursor_stale = true;\n", ""),
    ("pointer.h", "arb hand-over to direct", "        if (owner == kCursor && direct.down) direct_stale = true;\n", ""),
    ("pointer.h", "arb drop keeps", "owner = kNone, direct_stale = true, cursor_stale = true;", "direct_stale = true, cursor_stale = true;"),
    ("pointer.h", "arb drop direct fresh", "owner = kNone, direct_stale = true, cursor_stale = true;", "owner = kNone, cursor_stale = true;"),
    ("pointer.h", "arb drop cursor fresh", "owner = kNone, direct_stale = true, cursor_stale = true;", "owner = kNone, direct_stale = true;"),
    # ---- marker.h
    ("marker.h", "mark default off", "return !(word && word[0] == '0' && word[1] == '\\0'); }", "return word && word[0] == '1'; }"),
    ("marker.h", "mark 00", "word[0] == '0' && word[1] == '\\0'); }", "word[0] == '0'); }"),
    ("marker.h", "fade 400", "kFadeNs = 400'000'000ull", "kFadeNs = 300'000'000ull"),
    ("marker.h", "no edge", "const bool edge = t.down && !down;", "const bool edge = t.down;"),
    ("marker.h", "pos unclamped", "if (t.down) u = pointer::clamp01(t.u), v = pointer::clamp01(t.v), seen = true;", "if (t.down) u = t.u, v = t.v, seen = true;"),
    ("marker.h", "pos follows up", "if (t.down) u = pointer::clamp01(t.u)", "if (true) u = pointer::clamp01(t.u)"),
    ("marker.h", "release restarts", "        else if (down) released = now;", "        else released = now;"),
    ("marker.h", "no count", "        if (edge) ++downs;\n", ""),
    ("marker.h", "never seen", "        if (!seen) return 0.0f;\n", ""),
    ("marker.h", "down alpha", "        if (down) return 1.0f;\n", ""),
    ("marker.h", "old clock", "        if (now < released) return 1.0f;", "        if (now < released) return 0.0f;"),
    ("marker.h", "fade end", "return d >= kFadeNs ? 0.0f : 1.0f - float(double(d) / double(kFadeNs));", "return d > kFadeNs ? 0.0f : 1.0f - float(double(d) / double(kFadeNs));"),
    ("marker.h", "fade shape", "1.0f - float(double(d) / double(kFadeNs));", "1.0f;"),
    ("marker.h", "log no screen", "if (sx < 0 || sy < 0 || !std::isfinite(sx) || !std::isfinite(sy))", "if (sx < 0 || !std::isfinite(sx) || !std::isfinite(sy))"),
    ("marker.h", "log nan", "if (sx < 0 || sy < 0 || !std::isfinite(sx) || !std::isfinite(sy))", "if (sx < 0 || sy < 0)"),
    ("marker.h", "log guest", "    pointer::to_vpad_raw(u, v, gx, gy);\n", ""),
    # ---- players.h
    ("players.h", "count clamp", "return n > kMaxPlayers ? kMaxPlayers : n;", "return n;"),
    ("players.h", "count parse", "word[1] != '\\0') return 1;", "word[1] != '\\0') return 2;"),
    ("players.h", "count zero", "word[0] < '1' || word[0] > '9'", "word[0] < '0' || word[0] > '9'"),
    ("players.h", "count upper", "word[0] < '1' || word[0] > '9'", "word[0] < '1'"),
    ("players.h", "plan clamp low", "p.count = count < 1 ? 1 :", "p.count = count < 0 ? 1 :"),
    ("players.h", "plan clamp high", "(count > kMaxPlayers ? kMaxPlayers : count);", "count;"),
    ("players.h", "p1 channel", "    if (p1_pro) p.channel[0] = 0;\n", ""),
    ("players.h", "p1 flag", "    p.p1_pro = p1_pro;\n", ""),
    ("players.h", "not pro", "        p.guest[i] = Guest::pro;\n", ""),
    ("players.h", "channel offset", "p.channel[i] = int8_t(p1_pro ? i : i - 1);", "p.channel[i] = int8_t(i);"),
    ("players.h", "channel pro offset", "p.channel[i] = int8_t(p1_pro ? i : i - 1);", "p.channel[i] = int8_t(i - 1);"),
    ("players.h", "owner outside", "p.pointer_owner = owner >= 0 && owner < p.count ? owner : 0;", "p.pointer_owner = owner >= 0 ? owner : 0;"),
    ("players.h", "owner negative", "p.pointer_owner = owner >= 0 && owner < p.count ? owner : 0;", "p.pointer_owner = owner < p.count ? owner : 0;"),
    ("players.h", "channel limit", "    if (chan >= uint32_t(kChannels)) return -1;\n", ""),
    ("players.h", "channel beyond count", "for (int i = 0; i < p.count; ++i)\n        if (p.channel[i] == int8_t(chan)) return i;", "for (int i = 0; i < kMaxPlayers; ++i)\n        if (p.channel[i] == int8_t(chan)) return i;"),
    ("players.h", "owner not live", "o < slots && live && live[o] ? o : -1;", "o < slots && live ? o : -1;"),
    ("players.h", "owner slots", "return o >= 0 && o < p.count && o < slots && live", "return o >= 0 && o < p.count && live"),
    ("players.h", "owner fallback", "live && live[o] ? o : -1;", "live && live[o] ? o : 0;"),
    # ---- padkit.h: words + the Session
    ("padkit.h", "popup bad bit", "!(popup[0] == '0' && !popup[1])) bad |= 1;", "!(popup[0] == '0' && !popup[1])) bad |= 0;"),
    ("padkit.h", "popup 0 is bad", "&& popup && *popup && !(popup[0] == '0' && !popup[1])) bad |= 1;", "&& popup && *popup) bad |= 1;"),
    ("padkit.h", "pointer off is bad", "if (!(screen::parse_policy(pointer_word, len, p) && p == screen::Policy::off)) bad |= 2;", "bad |= 2;"),
    ("padkit.h", "pointer bad silent", "p == screen::Policy::off)) bad |= 2;", "p == screen::Policy::off)) bad |= 0;"),
    ("padkit.h", "pointer without popup", "    if (!w.popup.mask) w.pointer = pointer::Config{};\n", ""),
    ("padkit.h", "popup button shared", "        w.pointer = pointer::Config{}, bad |= 8;", "        bad |= 8;"),
    ("padkit.h", "popup button shared silent", "        w.pointer = pointer::Config{}, bad |= 8;", "        w.pointer = pointer::Config{};"),
    ("padkit.h", "precise shared", "((pointer::Cursor::owned(w.pointer) | w.pointer.precise) & w.popup.mask)", "(pointer::Cursor::owned(w.pointer) & w.popup.mask)"),
    ("padkit.h", "hotspots bad silent", "        if (n < 0) bad |= 4;", "        if (n < 0) bad |= 0;"),
    ("padkit.h", "hotspots without pointer", "    if (w.pointer.enabled) {\n        const int n", "    {\n        const int n"),
    ("padkit.h", "hotspots kept", "    w.hotspot_count = 0;\n", ""),
    ("padkit.h", "mark word", "w.touch_mark = marker::word_on(touch_mark);", "w.touch_mark = true;"),
    ("padkit.h", "poll buttons not chained", "        rest.buttons = o.buttons;\n", ""),
    ("padkit.h", "poll loses hold toggle", "o.toggled = o.toggled || toggled, o.progress = progress;", "o.progress = progress;"),
    ("padkit.h", "poll loses close toggle", "o.toggled = o.toggled || toggled, o.progress = progress;", "o.toggled = toggled, o.progress = progress;"),
    ("padkit.h", "poll loses progress", "o.toggled = o.toggled || toggled, o.progress = progress;", "o.toggled = o.toggled || toggled;"),
    ("padkit.h", "on while down", "const bool on = words.pointer.enabled && in.popped && in.panel", "const bool on = words.pointer.enabled && in.panel"),
    ("padkit.h", "on without panel", "in.popped && in.panel && !in.blocked && in.owner_live;", "in.popped && !in.blocked && in.owner_live;"),
    ("padkit.h", "on while blocked", "in.popped && in.panel && !in.blocked && in.owner_live;", "in.popped && in.panel && in.owner_live;"),
    ("padkit.h", "on without owner", "in.popped && in.panel && !in.blocked && in.owner_live;", "in.popped && in.panel && !in.blocked;"),
    ("padkit.h", "gyro on any screen", "s.gyro = in.gyro && o.mode.controller_pointer;", "s.gyro = in.gyro;"),
    ("padkit.h", "gyro without sensor", "s.gyro = in.gyro && o.mode.controller_pointer;", "s.gyro = o.mode.controller_pointer;"),
    ("padkit.h", "no place", "            cursor.place(direct.u, direct.v);\n", "            ;\n"),
    ("padkit.h", "place during click", "if (direct.down && arbiter.owner != pointer::Arbiter::kCursor && !arbiter.direct_stale)", "if (direct.down && !arbiter.direct_stale)"),
    ("padkit.h", "place stale", "if (direct.down && arbiter.owner != pointer::Arbiter::kCursor && !arbiter.direct_stale)", "if (direct.down && arbiter.owner != pointer::Arbiter::kCursor)"),
    ("padkit.h", "no hotspots", "in.aspect, words.hotspots, words.hotspot_count);", "in.aspect, words.hotspots, 0);"),
    ("padkit.h", "no aspect", "cursor.step(words.pointer, s, on, in.aspect, words.hotspots", "cursor.step(words.pointer, s, on, 854.0f / 480.0f, words.hotspots"),
    ("padkit.h", "cursor buttons lost", "o.buttons = p.buttons, o.cursor = p.cursor,", "o.cursor = p.cursor,"),
    ("padkit.h", "stick flag lost", "o.cv = p.v, o.stick_taken = p.stick_taken;", "o.cv = p.v;"),
    ("padkit.h", "gyro_used", "o.gyro_used = p.cursor && s.gyro;", "o.gyro_used = s.gyro;"),
    ("padkit.h", "close no toggle", "        if (p.close) o.toggled = true;\n", ""),
    ("padkit.h", "cursor touch lost", "o.touch = arbiter.route(direct, pointer::Touch{p.down, p.u, p.v});", "o.touch = arbiter.route(direct, pointer::Touch{});"),
    ("padkit.h", "from_cursor", "o.from_cursor = o.touch.down && arbiter.owner == pointer::Arbiter::kCursor;", "o.from_cursor = arbiter.owner == pointer::Arbiter::kCursor;"),
    ("padkit.h", "from_cursor always", "o.from_cursor = o.touch.down && arbiter.owner == pointer::Arbiter::kCursor;", "o.from_cursor = o.touch.down;"),
    # ---- (review fixes) timers on forward time, D-pad edges, hand-over, the hold's one fate per press, the gate
    ("pointer.h", "last kept", "if (s.now > last) el = s.now - last, last = s.now;", "if (s.now > last) el = s.now - last;"),
    ("pointer.h", "small reversal rebases", "else if (last - s.now > 100'000'000ull) last = s.now;", "else last = s.now;"),
    ("pointer.h", "far back stalls", "        else if (last - s.now > 100'000'000ull) last = s.now;\n", ""),
    ("pointer.h", "undelivered counted", "if (down && !undelivered && down_for < c.min_down_ns)", "if (down && down_for < c.min_down_ns)"),
    ("pointer.h", "undelivered kept", "        undelivered = false;\n", ""),
    ("padkit.h", "undelivered not told", "        if (p.down && arbiter.owner == pointer::Arbiter::kNone && !arbiter.cursor_stale) cursor.undelivered = true;\n", ""),
    ("padkit.h", "undelivered when stale", "arbiter.owner == pointer::Arbiter::kNone && !arbiter.cursor_stale) cursor.undelivered = true;", "arbiter.owner == pointer::Arbiter::kNone) cursor.undelivered = true;"),
    ("pointer.h", "dt cap", "const float dt = el > 100'000'000ull ? 0.1f : float(double(el) * 1e-9);", "const float dt = float(double(el) * 1e-9);"),
    ("pointer.h", "dt cap value", "const float dt = el > 100'000'000ull ? 0.1f :", "const float dt = el > 100'000'000ull ? 0.0f :"),
    ("pointer.h", "down_for not counted", "if (down && !undelivered && down_for < c.min_down_ns) down_for += el > c.min_down_ns ? c.min_down_ns : el;", ";"),
    ("pointer.h", "freeze never ends", "        freeze_left = freeze_left > el ? freeze_left - el : 0;\n", ""),
    ("pointer.h", "freeze edge", "freeze_left = freeze_left > el ? freeze_left - el : 0;", "freeze_left = freeze_left >= el ? freeze_left - el + 1 : 0;"),
    ("pointer.h", "dpad wait never ends", "        dpad_wait = dpad_wait > el ? dpad_wait - el : 0;\n", ""),
    ("pointer.h", "no freeze", "            if (!freeze_left) {", "            if (true) {"),
    ("pointer.h", "dpad release steps", "go = dir & ~dpad_dir;", "go = dir;"),
    ("pointer.h", "dpad no repeat", "            } else if (dir && !dpad_wait) {\n                go = dir;", "            } else if (false) {\n                go = dir;"),
    ("pointer.h", "dpad every poll", "                dpad_dir = dir;\n                dpad_wait = kDpadDelayNs;", "                dpad_dir = dir;\n                dpad_wait = 0;"),
    ("pointer.h", "dpad x", "(go & kDpadRight ? 1 : 0) - (go & kDpadLeft ? 1 : 0);", "(go & kDpadLeft ? 1 : 0) - (go & kDpadRight ? 1 : 0);"),
    ("pointer.h", "dpad y", "(go & kDpadDown ? 1 : 0) - (go & kDpadUp ? 1 : 0);", "(go & kDpadUp ? 1 : 0) - (go & kDpadDown ? 1 : 0);"),
    ("pointer.h", "click no freeze", "down = true, down_for = 0, freeze_left = c.freeze_ns;", "down = true, down_for = 0;"),
    ("pointer.h", "click keeps down_for", "down = true, down_for = 0, freeze_left", "down = true, freeze_left"),
    ("pointer.h", "no min down", "if (down && !click_held && down_for >= c.min_down_ns) down = false;", "if (down && !click_held) down = false;"),
    ("pointer.h", "min down edge", "down_for >= c.min_down_ns) down = false;", "down_for > c.min_down_ns) down = false;"),
    ("pointer.h", "touch stuck", "if (down && !click_held && down_for", "if (down && click_held && down_for"),
    ("pointer.h", "arb direct stuck", "if (owner == kDirect && !direct.down) owner = kNone, freed = true;", "if (false) owner = kNone, freed = true;"),
    ("pointer.h", "arb cursor stuck", "if (owner == kCursor && !cursor.down) owner = kNone, freed = true;", "if (false) owner = kNone, freed = true;"),
    ("pointer.h", "arb no up direct->cursor", "if (owner == kDirect && !direct.down) owner = kNone, freed = true;", "if (owner == kDirect && !direct.down) owner = kNone;"),
    ("pointer.h", "arb no up cursor->direct", "if (owner == kCursor && !cursor.down) owner = kNone, freed = true;", "if (owner == kCursor && !cursor.down) owner = kNone;"),
    # (input-lib2) the sensors' axis signs and the raw touch way back
    ("pointer.h", "hos yaw sign", "yaw = sane(-z, 64.0f), pitch = sane(-x, 64.0f);", "yaw = sane(z, 64.0f), pitch = sane(-x, 64.0f);"),
    ("pointer.h", "hos pitch sign", "yaw = sane(-z, 64.0f), pitch = sane(-x, 64.0f);", "yaw = sane(-z, 64.0f), pitch = sane(x, 64.0f);"),
    ("pointer.h", "hos axes swapped", "yaw = sane(-z, 64.0f), pitch = sane(-x, 64.0f);", "yaw = sane(-x, 64.0f), pitch = sane(-z, 64.0f);"),
    ("pointer.h", "hos limit", "yaw = sane(-z, 64.0f), pitch = sane(-x, 64.0f);", "yaw = -z, pitch = sane(-x, 64.0f);"),
    ("pointer.h", "sdl yaw sign", "yaw = sane(-y / kTurn, 64.0f)", "yaw = sane(y / kTurn, 64.0f)"),
    ("pointer.h", "sdl pitch sign", "pitch = sane(-x / kTurn, 64.0f);\n}", "pitch = sane(x / kTurn, 64.0f);\n}"),
    ("pointer.h", "sdl yaw axis", "yaw = sane(-y / kTurn, 64.0f)", "yaw = sane(-x / kTurn, 64.0f)"),
    ("pointer.h", "sdl degrees", "kTurn = 6.28318530718f;", "kTurn = 360.0f;"),
    ("pointer.h", "sdl nan", "yaw = sane(-y / kTurn, 64.0f)", "yaw = -y / kTurn"),
    ("pointer.h", "raw back x", "u = clamp01(float(x) / 4095.0f);", "u = clamp01(float(x) / 4096.0f);"),
    ("pointer.h", "raw back y offset", "v = clamp01(1.0f - (float(y) - 1.0f) / 4094.0f);", "v = clamp01(1.0f - float(y) / 4094.0f);"),
    ("pointer.h", "raw back y flip", "v = clamp01(1.0f - (float(y) - 1.0f) / 4094.0f);", "v = clamp01((float(y) - 1.0f) / 4094.0f);"),
    ("pointer.h", "raw back clamp", "u = clamp01(float(x) / 4095.0f);", "u = float(x) / 4095.0f;"),
    ("padkit.h", "hold: release keeps cancel", "            hold_cancel = hold_pass = false;\n", "            hold_pass = false;\n"),
    ("padkit.h", "hold: release keeps pass", "            hold_cancel = hold_pass = false;\n", "            hold_cancel = false;\n"),
    ("padkit.h", "hold: pulse behind menu", "            if (!panel || blocked) {\n                hold = padpopup::Hold{};\n                return buttons;\n            }\n", ""),
    ("padkit.h", "hold: pulse behind menu 2", "            if (!panel || blocked) {\n                hold = padpopup::Hold{};\n                return buttons;", "            if (!panel) {\n                hold = padpopup::Hold{};\n                return buttons;"),
    ("padkit.h", "hold: pulse without panel", "            if (!panel || blocked) {\n                hold = padpopup::Hold{};\n                return buttons;", "            if (blocked) {\n                hold = padpopup::Hold{};\n                return buttons;"),
    ("padkit.h", "hold: state kept (released)", "            if (!panel || blocked) {\n                hold = padpopup::Hold{};\n                return buttons;", "            if (!panel || blocked) {\n                return buttons;"),
    ("padkit.h", "hold: cancel leaks", "        } else if (hold_cancel) {\n            return buttons & ~m;", "        } else if (hold_cancel) {\n            return buttons;"),
    ("padkit.h", "hold: cancel ignored", "        } else if (hold_cancel) {\n            return buttons & ~m;\n        } else if (hold_pass) {", "        } else if (hold_pass) {"),
    ("padkit.h", "hold: pass withheld", "        } else if (hold_pass) {\n            return buttons;", "        } else if (hold_pass) {\n            return buttons & ~m;"),
    ("padkit.h", "hold: pass ignored", "        } else if (hold_pass) {\n            return buttons;\n        } else if (!panel || blocked) {", "        } else if (!panel || blocked) {"),
    ("padkit.h", "hold: menu ignored", "        } else if (!panel || blocked) {\n            const bool withheld", "        } else if (!panel) {\n            const bool withheld"),
    ("padkit.h", "hold: no panel ignored", "        } else if (!panel || blocked) {\n            const bool withheld", "        } else if (blocked) {\n            const bool withheld"),
    ("padkit.h", "hold: mid-hold press given", "const bool withheld = hold.down || (panel && blocked);", "const bool withheld = (panel && blocked);"),
    ("padkit.h", "hold: menu press given", "const bool withheld = hold.down || (panel && blocked);", "const bool withheld = hold.down;"),
    ("padkit.h", "hold: no-panel press withheld", "const bool withheld = hold.down || (panel && blocked);", "const bool withheld = hold.down || blocked;"),
    ("padkit.h", "hold: state kept (held)", "            hold = padpopup::Hold{};\n            if (withheld)", "            if (withheld)"),
    ("padkit.h", "hold: cancel not kept", "if (withheld) return hold_cancel = true, buttons & ~m;", "if (withheld) return buttons & ~m;"),
    ("padkit.h", "hold: pass not kept", "return hold_pass = true, buttons;", "return buttons;"),
    ("padkit.h", "no progress", "        progress = hold.progress(words.popup, now);\n", ""),
    ("padkit.h", "hold: unplugged", "in.blocked || !in.owner_live, o.toggled, o.progress);", "in.blocked, o.toggled, o.progress);"),
    ("padkit.h", "pointer mode without word", "            o.mode.controller_pointer = false;\n            o.touch = in.direct;", "            o.touch = in.direct;"),
    ("padkit.h", "legacy touch filtered", "            mark_touch(o, in);\n            return o;\n        }\n", "        }\n"),
    ("padkit.h", "legacy no mark", "            o.touch = in.direct;\n            mark_touch(o, in);", "            o.touch = in.direct;"),
    ("padkit.h", "no drop on toggle", "if (started && (in.popped != was_popped || mode_changed)) arbiter.drop();", "if (started && mode_changed) arbiter.drop();"),
    ("padkit.h", "no drop on mode", "if (started && (in.popped != was_popped || mode_changed)) arbiter.drop();", "if (started && in.popped != was_popped) arbiter.drop();"),
    ("padkit.h", "drop at start", "if (started && (in.popped", "if ((in.popped"),
    ("padkit.h", "was_popped stale", "was_popped = in.popped, started = true;", "started = true;"),
    ("padkit.h", "gate never opens", "        if (!in.direct.down) direct_gate = false;\n        else if", "        if"),
    ("padkit.h", "direct on any screen", "else if (!(o.mode.touch_direct || o.mode.mouse_pointer) || in.blocked ||", "else if (in.blocked ||"),
    ("padkit.h", "direct while blocked", "else if (!(o.mode.touch_direct || o.mode.mouse_pointer) || in.blocked ||", "else if (!(o.mode.touch_direct || o.mode.mouse_pointer) ||"),
    ("padkit.h", "direct touch only", "else if (!(o.mode.touch_direct || o.mode.mouse_pointer) || in.blocked ||", "else if (!o.mode.touch_direct || in.blocked ||"),
    ("padkit.h", "direct mouse only", "else if (!(o.mode.touch_direct || o.mode.mouse_pointer) || in.blocked ||", "else if (!o.mode.mouse_pointer || in.blocked ||"),
    ("padkit.h", "direct nan", "                 !(pointer::finite01(direct.u) && pointer::finite01(direct.v)))", "                 false)"),
    ("padkit.h", "gate not applied", "        if (direct_gate) direct.down = false;\n", ""),
    ("padkit.h", "no touch edge", "o.touch_edge = mark.update(o.touch, in.now);", "mark.update(o.touch, in.now);"),
    ("padkit.h", "mark always", "if (words.touch_mark && words.popup.mask) o.mark_alpha", "if (words.popup.mask) o.mark_alpha"),
    ("padkit.h", "mark without popup word", "if (words.touch_mark && words.popup.mask) o.mark_alpha", "if (words.touch_mark) o.mark_alpha"),
    ("padkit.h", "mark pos", "o.mark_u = mark.u, o.mark_v = mark.v;", "o.mark_u = mark.v, o.mark_v = mark.u;"),
]

# Mutants that cannot change what any caller sees, with the reason. They are run and must SURVIVE (if one is killed
# the reason is wrong: take it off this list).
EQUIVALENT = {
    "pointer.h: hot range": "a field above 1000 is refused by the inside-the-panel sum check anyway (width and height are at least 1)",
    "pointer.h: off keeps state": "every field but `swallow` is reset again when the pointer next comes up, and none is read while it is away",
    "marker.h: fade end": "at exactly the fade time the fade's own value is 0: both sides of the comparison give 0",
    "padkit.h: from_cursor": "the arbiter owns a touch only while its source is down, so owner == cursor implies the touch is down",
}


def build_and_run(args):
    lib, tests, cxx, work, idx, fname, name, old, new = args
    d = pathlib.Path(work) / f"m{idx}"
    shutil.copytree(lib, d / "padkit", ignore=shutil.ignore_patterns("tests"))
    shutil.copytree(tests, d / "padkit" / "tests")
    f = d / "padkit" / fname
    s = f.read_text()
    if s.count(old) != 1:
        shutil.rmtree(d)
        return (fname, name, "STALE")
    f.write_text(s.replace(old, new))
    verdict = "SURVIVED"
    for t in ("padkit_test", "padkit_replay_test"):
        exe = d / t
        c = subprocess.run([cxx, "-std=c++20", "-O1", "-w", str(d / "padkit" / "tests" / (t + ".cpp")), "-o", str(exe)],
                           capture_output=True)
        if c.returncode != 0:
            verdict = "KILLED (does not build)"
            break
        argv = [str(exe)] + ([str(d / "padkit" / "tests" / "replays")] if t == "padkit_replay_test" else [])
        try:
            r = subprocess.run(argv, capture_output=True, timeout=600)
            if r.returncode != 0:
                verdict = "KILLED by " + t
                break
        except subprocess.TimeoutExpired:
            verdict = "KILLED by " + t + " (hang)"
            break
    shutil.rmtree(d)
    return (fname, name, verdict)


def main():
    a = [x for x in sys.argv[1:] if not x.startswith("--")]
    lib = pathlib.Path(a[0]).resolve()
    cxx = a[1] if len(a) > 1 else "clang++"
    only = None
    jobs = 6
    for i, x in enumerate(sys.argv):
        if x == "--only":
            only = sys.argv[i + 1]
        if x == "--jobs":
            jobs = int(sys.argv[i + 1])
    a = [x for x in a if x not in (only, str(jobs))]
    names = [(f, n) for f, n, _, _ in M]
    assert len(set(names)) == len(names), "duplicate mutant names"
    work = tempfile.mkdtemp(prefix="padkit-mut.")
    todo = [(str(lib), str(lib / "tests"), cxx, work, i, f, n, o, w) for i, (f, n, o, w) in enumerate(M)
            if only is None or only in n or only in f]
    killed = survived = stale = equivalent = wrong_equiv = 0
    try:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
            for fname, name, verdict in ex.map(build_and_run, todo):
                key = f"{fname}: {name}"
                if verdict == "STALE":
                    stale += 1
                    print(f"STALE     {key}")
                elif key in EQUIVALENT:
                    if verdict == "SURVIVED":
                        equivalent += 1
                        print(f"EQUIVALENT {key}: {EQUIVALENT[key]}")
                    else:
                        wrong_equiv += 1
                        print(f"NOT EQUIVALENT (killed) {key}")
                elif verdict == "SURVIVED":
                    survived += 1
                    print(f"SURVIVED  {key}")
                else:
                    killed += 1
    finally:
        shutil.rmtree(work, ignore_errors=True)
    total = killed + survived
    print(f"padkit mutants: {killed} of {total} killed, {survived} survived, {equivalent} equivalent (explained), "
          f"{stale} stale, {wrong_equiv} wrongly listed as equivalent")
    return 0 if survived == 0 and stale == 0 and wrong_equiv == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
