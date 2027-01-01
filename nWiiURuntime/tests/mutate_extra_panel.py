#!/usr/bin/env python3
"""yoshi3p-ui: mutants of runtime/extra_panel.h; each must make extra_panel_test fail.

  mutate_extra_panel.py BUILD_TOOLS_DIR [CXX]

Same method as mutate_shadow_player.py: the header is mutated in a private copy of the include tree, only the
test TU is compiled per mutant and linked against BUILD_TOOLS_DIR's existing libraries (header-only code).
"""
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
RT = HERE.parent
REL = "runtime/extra_panel.h"

MUTANTS = [
    ("parse: required mask", "if (seen != 63 || s.screen.empty() || s.panel.empty())", "if (seen != 31 || s.screen.empty() || s.panel.empty())"),
    ("parse: screen optional", "if (seen != 63 || s.screen.empty() || s.panel.empty())", "if (seen != 63 || s.panel.empty())"),
    ("parse: null addresses ok", "if (s.root == 0 || s.ctor == 0", "if (s.ctor == 0"),
    ("parse: scale low bound", "if (s.scale < 10 || s.scale > 99)", "if (s.scale > 99)"),
    ("parse: scale high bound", "if (s.scale < 10 || s.scale > 99)", "if (s.scale < 10)"),
    ("parse: scale 100 ok", "if (s.scale < 10 || s.scale > 99)", "if (s.scale < 10 || s.scale > 100)"),
    ("parse: close bound", "if (s.close_frames > 600)", "if (s.close_frames > 6000)"),
    ("parse: name length", "if (s.screen.size() > 19 || s.panel.size() > 19)", "if (false)"),
    ("parse: negative offsets", "            if (n < 0) throw std::runtime_error(\"panel spec: bad value for \" + std::string(k));\n", ""),
    ("parse: expect flag", "if (k == \"expect\") s.has_expect = true;", ""),
    ("parse: positions hex", "const long long n = number(k, v, 10);", "const long long n = number(k, v, 16);"),
    ("enabled: 0 is on", "return env == nullptr || *env == '\\0' || std::strtol(env, nullptr, 10) > 0;", "return true;"),
    ("version: no check", "return memory.read32(spec_.ctor + spec_.expect_at, 0) == spec_.expect;", "return true;"),
    ("version: fault = yes", "        } catch (const GuestFault&) {\n            return false;\n        }\n    }\n\n    struct Frame", "        } catch (const GuestFault&) {\n            return true;\n        }\n    }\n\n    struct Frame"),
    ("mode ignored", "if (!mode_offered(f.mode, &ctx_arg)) {", "if (false) {"),
    # yoshi3p-panelfix: menu modes (ctx_args)
    ("modes: mode_is ignored", "            return mode == spec_.mode_is;", "            return true;"),
    ("modes: past ctx_args ok", "if (mode >= spec_.ctx_args.size()) return false;", "if (mode > spec_.ctx_args.size()) return false;"),
    ("modes: one ctx arg for all", "*ctx_arg = spec_.ctx_args[mode];", "*ctx_arg = spec_.ctx_arg;"),
    ("modes: ctx_args ignored", "        if (spec_.ctx_args.empty()) {", "        if (true) {"),
    ("modes: stale ctx kept", "if (ctx_ != 0 && ctx_mode_ != f.mode) ctx_ = 0;", ""),
    ("modes: ctx mode not noted", "                    ctx_mode_ = f.mode;\n", ""),
    ("modes: ctx arg from spec", "                    f.a1 = ctx_arg;", "                    f.a1 = spec_.ctx_arg;"),
    ("modes: too many ok", "s.ctx_args.size() > 8)", "s.ctx_args.size() > 9)"),
    ("modes: empty ok", "if (s.ctx_args.empty() || s.ctx_args.size() > 8)", "if (s.ctx_args.size() > 8)"),
    ("screens: first always", "                    return owner;\n                if (owner == screen_) mine = owner;", "                    return first;\n                if (owner == screen_) mine = owner;"),
    ("screens: closing one lost", "        return mine != 0 ? mine : first;", "        return first;"),
    ("screens: state ignored", "                    (state == spec_.opening || state == spec_.active) && memory.read32(owner + spec_.panels, 0) != 0 &&", "                    memory.read32(owner + spec_.panels, 0) != 0 &&"),
    ("screens: mode ignored", "                if (mode_offered(memory.read32(owner + spec_.mode, 0), &arg) &&", "                if (true &&"),
    ("claimable: always", "                    if (decision_ == Decision::declined && !claimable(memory, p0, p1, connected)) decision_ = Decision::unknown;", ""),
    ("claimable: never", "            if (((connected >> (dev - 1)) & 1u) && dev != d0 && dev != d1) return true;", "            (void)dev;"),
    ("claimable: holders free", "            if (((connected >> (dev - 1)) & 1u) && dev != d0 && dev != d1) return true;", "            if (((connected >> (dev - 1)) & 1u)) return true;"),
    ("why: fewer", "                f.why = \"fewer than two extra controllers\";", ""),
    ("why: loading", "                f.why = \"the game's panels not built yet\";", ""),
    # (no "GamePad held by a game panel" mutants: with two KPAD controllers connected and both held, neither
    # game panel can hold the GamePad, so those guards are defensive only - equivalent mutants)
    ("gamepad claim: no edge needed", "            if (!gamepad_held(d0) && !gamepad_held(d1) && gamepad_edge_) {", "            if (!gamepad_held(d0) && !gamepad_held(d1)) {"),
    ("gamepad edge: level", "        gamepad_edge_ = (held & confirm) != 0 && (gamepad_held_ & confirm) == 0;", "        gamepad_edge_ = (held & confirm) != 0;"),
    ("reclaim: never", "                const bool taken = owner >= 1 && owner <= 4 && (owner == f.devs[0] || owner == f.devs[1]);", "                const bool taken = false;"),
    ("gamepad owner destroyed", "                if (!gamepad_ok && (owner < 1", "                if ((owner < 1"),
    ("modes: mode not reported", "            f.mode = memory.read32(screen + spec_.mode, 0);", "            f.mode = memory.read32(screen + spec_.mode, 0) & 0;"),
    ("loading ignored", "if (p0 == 0 || p1 == 0) {", "if (p0 == 0 && p1 == 0) {"),
    ("two controllers enough", "std::popcount(connected & 0xFu) >= 2", "std::popcount(connected & 0xFu) >= 1"),
    ("opening is not open", "if (state != spec_.opening && state != spec_.active) {  // closing, done", "if (state != spec_.active) {  // closing, done"),
    ("unknown not reset", "                        decision_ = Decision::unknown;\n", ""),
    ("unknown: controller kept", "                        decision_ = Decision::unknown;\n                        joined_dev_ = 0;\n", "                        decision_ = Decision::unknown;\n"),
    ("decision: always joined", "== 2 ? Decision::joined : Decision::declined;", "== 2 ? Decision::joined : Decision::joined;"),
    ("decision: claimed counts", "memory.read32(third + spec_.p_claim, 0) == 2 ? Decision::joined", "memory.read32(third + spec_.p_claim, 0) != 0 ? Decision::joined"),
    ("no close phase", "                    set_phase(memory, third, spec_.p_close);\n", ""),
    ("close phase every frame", "                if (!closing_) {\n                    closing_ = true;\n                    close_age_ = 0;", "                {\n                    closing_ = true;"),
    ("close frames ignored", "if (close_age_++ >= spec_.close_frames) return destroy(memory, f, third);", "return destroy(memory, f, third);"),
    ("close one frame late", "if (close_age_++ >= spec_.close_frames) return destroy(memory, f, third);", "if (close_age_++ > spec_.close_frames) return destroy(memory, f, third);"),
    ("unplug keeps the panel", "                if (third != 0) return destroy(memory, f, third);  // its controller left\n", ""),
    ("unplug: no restore", "                restore(memory, p0, spec_.x2a, spec_.tint1);\n", ""),
    ("unplug: no restore of panel 2", "                restore(memory, p1, spec_.x2b, spec_.tint2);\n", ""),
    ("restore: any panel", "        if (memory.read32(root + spec_.n_sc, 0) != float_bits(static_cast<float>(spec_.scale) / 100.0f)) return;\n", ""),
    ("restore: any scaled panel", "if (memory.read32(root + spec_.n_sc, 0) != float_bits(static_cast<float>(spec_.scale) / 100.0f)) return;", "if (memory.read32(root + spec_.n_sc, 0) == float_bits(1.0f)) return;"),
    ("unplug keeps the context", "            if (!three) {\n                ctx_ = 0;", "            if (!three) {"),
    ("panel 1 not moved", "            place(memory, p0, spec_.x3a, spec_.scale);\n", ""),
    ("panel 2 not moved", "            place(memory, p1, spec_.x3b, spec_.scale);\n", ""),
    ("ctx arg", "f.a1 = ctx_arg;", "f.a1 = 0;"),
    ("ctx object", "f.a0 = memory.read32(spec_.ctx_obj, 0);", "f.a0 = spec_.ctx_obj;"),
    ("ctor: wrong ctx", "                f.a1 = ctx_;\n", "                f.a1 = 0;\n"),
    ("ctor: prio", "f.a2 = spec_.prio;", "f.a2 = 0;"),
    ("ctor: index", "f.a3 = spec_.index;", "f.a3 = 0;"),
    ("third not placed each frame", "            place(memory, third, spec_.x3c, spec_.scale);\n            level(memory, third, p0);", "            level(memory, third, p0);"),
    ("not dressed", "if (dressed_ != third && dress(memory, third)) dressed_ = third;", ""),
    ("dressed every frame even when failed", "if (dressed_ != third && dress(memory, third)) dressed_ = third;", "if (dressed_ != third) { dress(memory, third); dressed_ = third; }"),
    ("no hold", "if (claim == 1) memory.write32(screen + spec_.hold, 0, 0);", ""),
    ("hold while free", "if (claim == 1) memory.write32(screen + spec_.hold, 0, 0);", "if (claim != 2) memory.write32(screen + spec_.hold, 0, 0);"),
    ("hold when confirmed", "if (claim == 1) memory.write32(screen + spec_.hold, 0, 0);", "if (claim != 0) memory.write32(screen + spec_.hold, 0, 0);"),
    ("press while claimed", "            if (claim != 0 || state != spec_.active) {", "            if (state != spec_.active) {"),
    ("game panels not first", "            if (c0 == 0 || c1 == 0) {  // the game's own panels first", "            if (c0 == 0 && c1 == 0) {  // the game's own panels first"),
    ("claim by a panel owner", "if (dev != d0 && dev != d1 && ((connected >> (dev - 1)) & 1u)) {", "if (((connected >> (dev - 1)) & 1u)) {"),
    ("claim by an unplugged controller", "if (dev != d0 && dev != d1 && ((connected >> (dev - 1)) & 1u)) {", "if (dev != d0 && dev != d1) {"),
    ("claim: wrong panel", "                    f.a0 = third;\n                    f.a1 = dev;", "                    f.a0 = p1;\n                    f.a1 = dev;"),
    ("press asks owners", "if (((connected >> (dev - 1)) & 1u) == 0 || dev == d0 || dev == d1) continue;", "if (((connected >> (dev - 1)) & 1u) == 0) continue;"),
    ("press asks unplugged", "if (((connected >> (dev - 1)) & 1u) == 0 || dev == d0 || dev == d1) continue;", "if (dev == d0 || dev == d1) continue;"),
    ("press: no turns", "                turn_ = dev % 4;\n", ""),
    ("press arg", "f.a1 = spec_.press_arg;", "f.a1 = 0;"),
    ("press mask", "if ((result & spec_.press_mask) != 0) claim_dev_ = press_dev_;", "if (result != 0) claim_dev_ = press_dev_;"),
    ("press never claims", "if ((result & spec_.press_mask) != 0) claim_dev_ = press_dev_;", ""),
    ("create: failed counts", "                if (result == 0) break;\n", ""),
    ("create: not counted", "                ++creates_;\n", ""),
    ("create: not placed", "                place(memory, result, spec_.x3c, spec_.scale);\n                set_phase", "                set_phase"),
    ("create: not opened", "                set_phase(memory, result, spec_.p_open);\n", ""),
    ("create: context kept", "            case Step::create:\n                ctx_ = 0;", "            case Step::create:"),
    ("claim not counted", "                ++claims_;\n", ""),
    ("destroy: remembered", "            case Step::destroy:\n                third_ = 0;", "            case Step::destroy:"),
    ("destroy not counted", "                ++destroys_;\n", ""),
    ("call_failed keeps a dead panel", "if (step_ == Step::destroy) third_ = 0;  // not ours to free any more", ""),
    ("call_failed keeps the context", "        step_ = Step::none;\n        ctx_ = 0;\n    }", "        step_ = Step::none;\n    }"),
    ("reset keeps state", "*this = Panel(std::move(spec_));", "(void)0;"),
    ("reset drops creates", "        creates_ = creates;\n", ""),
    ("reset drops tints", "        tints_ = tints;\n", ""),
    ("name: prefix match", "return memory.read8(at + static_cast<uint32_t>(name.size()), 0) == 0;", "return true;"),
    ("task: owner filter a", "bool skip = owner == 0 || owner == p0 || owner == p1;", "bool skip = owner == 0 || owner == p1;"),
    ("task: owner filter b", "bool skip = owner == 0 || owner == p0 || owner == p1;", "bool skip = owner == 0 || owner == p0;"),
    # reviewfix 01-01: panels any screen task holds are never the third
    ("third: held panels ignored", "            for (size_t i = 0; i < n && !skip && owner != third_; ++i) skip = owner == held[i];  // ours stays ours\n", ""),
    ("third: ours skipped when held", "i < n && !skip && owner != third_; ++i)", "i < n && !skip; ++i)"),
    ("third: only the first held", "held[n++] = memory.read32(owner + spec_.panels, 0);\n                held[n++] = memory.read32(owner + spec_.panels + 4, 0);",
     "held[n++] = memory.read32(owner + spec_.panels, 0);\n                held[n++] = 0;"),
    ("third: held from any task", "if (owner != 0 && n + 2 <= 16 && name_is(memory, child, spec_.screen)) {", "if (owner != 0 && n + 2 <= 16) {"),
    ("third: held list overrun", "n + 2 <= 16 &&", "n + 2 <= 2 &&"),
    ("task: first child only", "            child = memory.read32(child + spec_.t_next, 0);\n", "            child = 0;\n"),
    ("place: x only", "if (memory.read32(root + spec_.n_sc + 4, 0) != scale) memory.write32(root + spec_.n_sc + 4, scale, 0);", ""),
    ("place: y scale only", "if (memory.read32(root + spec_.n_sc, 0) != scale) memory.write32(root + spec_.n_sc, scale, 0);", ""),
    ("place: no position", "if (memory.read32(layout + spec_.l_pos, 0) != xw) memory.write32(layout + spec_.l_pos, xw, 0);", ""),
    ("phase: previous lost", "memory.write32(at + 4, memory.read32(at, 0), 0);", ""),
    ("phase: step kept", "        memory.write32(at + 8, 0, 0);\n", ""),
    ("phase: delay kept", "        memory.write32(at + 0xC, 0, 0);\n", ""),
    ("phase: timer kept", "        memory.write32(at + 0x10, 0, 0);\n", ""),
    ("pane: no descent", "                stack.push_back(child);\n", ""),
    ("tint: content only", "for (uint32_t i = 0; i <= frames && i <= 16; ++i) {", "for (uint32_t i = 0; i < 1; ++i) {"),
    ("tint: frames only", "for (uint32_t i = 0; i <= frames && i <= 16; ++i) {", "for (uint32_t i = 1; i <= frames && i <= 16; ++i) {"),
    ("tint: not counted", "                    ++tints_;\n", ""),
    ("tint: first pane only", "            if (pane == 0) return false;\n            const uint32_t frames", "            if (pane == 0) return false;\n            if (&name != &spec_.tint.front()) continue;\n            const uint32_t frames"),
    ("title: all characters", "spec_.title_dirty), 0);\n                    break;", "spec_.title_dirty), 0);"),
    ("title: no buffer = done", "            if (text == 0) return false;", "            if (text == 0) return true;"),
    ("title: not marked changed", "static_cast<uint8_t>(memory.read8(pane + spec_.title_bits, 0) | spec_.title_dirty), 0);", "memory.read8(pane + spec_.title_bits, 0), 0);"),
    ("title: bits replaced", "static_cast<uint8_t>(memory.read8(pane + spec_.title_bits, 0) | spec_.title_dirty), 0);", "static_cast<uint8_t>(spec_.title_dirty), 0);"),
    ("level: not called", "            level(memory, third, p0);\n", ""),
    ("level: y only", "for (uint32_t o = 4; o <= 8; o += 4) {", "for (uint32_t o = 4; o <= 4; o += 4) {"),
    ("level: x too", "for (uint32_t o = 4; o <= 8; o += 4) {", "for (uint32_t o = 0; o <= 8; o += 4) {"),
    ("parse: one stop ok", "if (s.items.size() == 1 || s.items.size() > 16)", "if (s.items.size() > 16)"),
    ("parse: 17 stops ok", "if (s.items.size() == 1 || s.items.size() > 16)", "if (s.items.size() == 1)"),
    ("parse: items into tint", "k == \"tint2\" ? s.tint2 : s.items;", "k == \"tint2\" ? s.tint2 : s.tint;"),
    ("stops: never fitted", "        fit_stops(memory, panel, layout, root, static_cast<float>(x), static_cast<float>(percent) / 100.0f);\n", ""),
    ("stops: full scale", "fit_stops(memory, panel, layout, root, static_cast<float>(x), static_cast<float>(percent) / 100.0f);", "fit_stops(memory, panel, layout, root, static_cast<float>(x), 1.0f);"),
    ("stops: short list ok", "if (first == 0 || end < first || (end - first) / 4 < count) return;", "if (first == 0 || end < first) return;"),
    ("stops: missing pane ok", "if (!pane_offsets(memory, root, lx, ly)) return;", "pane_offsets(memory, root, lx, ly);"),
    ("stops: zero scale ok", "if (!(now > 0.05f && now < 20.0f)) return;", "if (!(now < 20.0f)) return;"),
    ("stops: NaN ok", "if (!(now > 0.05f && now < 20.0f)) return;", "if (now <= 0.05f) return;"),
    ("stops: origin y not scaled", "const float oy = as_float(memory.read32(stop_a + spec_.i_pos + 4, 0)) - now * ly[a];", "const float oy = as_float(memory.read32(stop_a + spec_.i_pos + 4, 0)) - ly[a];"),
    ("stops: origin x not scaled", "const float ox = xa - now * lx[a];", "const float ox = xa - lx[a];"),
    ("ring: current size not scaled", "            ring(memory, cursor + spec_.c_size, scale);\n", ""),
    ("ring: target size not scaled", "            ring(memory, cursor + spec_.c_size_to, scale);\n", ""),
    ("ring: no mark", "        memory.write32(at + 8, float_bits(scale), 0);\n", ""),
    ("ring: x only", "        memory.write32(at + 4, float_bits(as_float(memory.read32(at + 4, 0)) * k), 0);\n", ""),
    ("ring: zero mark ok", "if (!(z > 0.05f && z < 20.0f) || near(z, scale, 0.0001f)) return;", "if (!(z < 20.0f) || near(z, scale, 0.0001f)) return;"),
    ("ring: NaN mark ok", "if (!(z > 0.05f && z < 20.0f) || near(z, scale, 0.0001f)) return;", "if (z <= 0.05f || near(z, scale, 0.0001f)) return;"),
    ("ring: mark ignored", "const float k = scale / z;", "const float k = scale;"),
    ("cursor: moved without a match", "if (!near(tx, sx, 0.5f) || !(ty - sy <= 0.5f && ty - sy >= -kCursorDrop)) continue;", ""),
    ("cursor: x match only", "if (!near(tx, sx, 0.5f) || !(ty - sy <= 0.5f && ty - sy >= -kCursorDrop)) continue;", "if (!near(tx, sx, 0.5f)) continue;"),
    ("cursor: y match only", "if (!near(tx, sx, 0.5f) || !(ty - sy <= 0.5f && ty - sy >= -kCursorDrop)) continue;", "if (!(ty - sy <= 0.5f && ty - sy >= -kCursorDrop)) continue;"),
    ("cursor: no drop allowed", "ty - sy >= -kCursorDrop", "ty - sy >= -0.5f"),
    ("cursor: drop not scaled", "float_bits(y + scale * ly[i] + ratio * (ty - sy))", "float_bits(y + scale * ly[i] + (ty - sy))"),
    ("cursor: target left", "                memory.write32(cursor + spec_.c_target, float_bits(x + scale * lx[i] + ratio * (tx - sx)), 0);\n", ""),
    ("cursor: target y left", "                memory.write32(cursor + spec_.c_target + 4, float_bits(y + scale * ly[i] + ratio * (ty - sy)), 0);\n", ""),
    ("cursor: position left", "                memory.write32(cursor + spec_.i_pos, float_bits(x + ratio * (px - ox)), 0);\n", ""),
    ("cursor: position y left", "                memory.write32(cursor + spec_.i_pos + 4, float_bits(y + ratio * (py - oy)), 0);\n", ""),
    ("cursor: position not rescaled", "float_bits(x + ratio * (px - ox))", "float_bits(x + (px - ox))"),
    ("stops: always fitted", "if (near(now, scale, 0.01f) && near(ox, x, 0.25f) && near(oy, y, 0.25f)) return;", ""),
    ("stops: scale change missed", "if (near(now, scale, 0.01f) && near(ox, x, 0.25f) && near(oy, y, 0.25f)) return;", "if (near(ox, x, 0.25f) && near(oy, y, 0.25f)) return;"),
    ("stops: origin change missed", "if (near(now, scale, 0.01f) && near(ox, x, 0.25f) && near(oy, y, 0.25f)) return;", "if (near(now, scale, 0.01f) && near(oy, y, 0.25f)) return;"),
    ("stops: x only", "            memory.write32(stop + spec_.i_pos + 4, float_bits(y + scale * ly[i]), 0);\n", ""),
    ("stops: y only", "            memory.write32(stop + spec_.i_pos, float_bits(x + scale * lx[i]), 0);\n", ""),
    ("stops: not counted", "        ++fits_;\n", ""),
    ("stops: root translation counted", "std::vector<Node> stack{{root, 0.0f, 0.0f}};", "std::vector<Node> stack{{root, as_float(memory.read32(root + spec_.n_tr, 0)), 0.0f}};"),
    ("stops: path not summed", "stack.push_back({child, node.x + as_float(memory.read32(child + spec_.n_tr, 0)),", "stack.push_back({child, as_float(memory.read32(child + spec_.n_tr, 0)),"),
    ("stops: y path not summed", "                                 node.y + as_float(memory.read32(child + spec_.n_tr + 4, 0))});", "                                 as_float(memory.read32(child + spec_.n_tr + 4, 0))});"),
    ("reset drops fits", "        fits_ = fits;\n", ""),
    ("tint1: never", "            if (!spec_.tint1.empty() && tinted_[0] != p0 && tint(memory, p0, spec_.tint1, spec_.sel1)) tinted_[0] = p0;\n", ""),
    ("tint2: never", "            if (!spec_.tint2.empty() && tinted_[1] != p1 && tint(memory, p1, spec_.tint2, spec_.sel2)) tinted_[1] = p1;\n", ""),
    ("tint1: each frame", "if (!spec_.tint1.empty() && tinted_[0] != p0 && tint(", "if (!spec_.tint1.empty() && tint("),
    ("tint1: no retry", "tint(memory, p0, spec_.tint1, spec_.sel1)) tinted_[0] = p0;", "(tint(memory, p0, spec_.tint1, spec_.sel1), true)) tinted_[0] = p0;"),
    ("tint2: sel1", "tint(memory, p1, spec_.tint2, spec_.sel2)", "tint(memory, p1, spec_.tint2, spec_.sel1)"),
    ("tint1: panel 2's panes", "tint(memory, p0, spec_.tint1, spec_.sel1)", "tint(memory, p0, spec_.tint2, spec_.sel1)"),
    ("untint: never", "        if (!tinted.empty()) tint(memory, panel, tinted, kPlain);\n", ""),
    ("untint: panel 2 not", "                restore(memory, p1, spec_.x2b, spec_.tint2);", "                restore(memory, p1, spec_.x2b, {});"),
    ("untint: tinted kept", "                tinted_[0] = tinted_[1] = 0;\n", ""),
    ("parse: tint1 into tint", "k == \"tint1\" ? s.tint1 :", "k == \"tint1\" ? s.tint :"),
    ("parse: tint2 into tint1", "k == \"tint2\" ? s.tint2 :", "k == \"tint2\" ? s.tint1 :"),
    ("title: never", "                if (c == spec_.title_from) {", "                if (false) {"),
    ("destroy: flags", "        f.a1 = 3;\n", "        f.a1 = 1;\n"),
    ("destroy: dead panel called", "        if (fn == 0) {  // not a live panel: forget it\n            third_ = 0;\n            return f;\n        }", ""),
    ("destroy: dead panel remembered", "        if (fn == 0) {  // not a live panel: forget it\n            third_ = 0;", "        if (fn == 0) {  // not a live panel: forget it"),
    ("orphan kept", "                claim_dev_ = 0;  // (the create count restarts with the next screen: screen_ above)\n                return drop(memory, f);", "                claim_dev_ = 0;\n                return f;"),
    ("orphan: destroyed though gone", "        if (!is_task(memory, third_)) {", "        if (false) {"),
    ("orphan: any task keeps it", "if (memory.read32(child + spec_.t_owner, 0) == object && name_is(memory, child, spec_.panel)) return true;", "if (name_is(memory, child, spec_.panel)) return true;"),
    ("orphan: any name keeps it", "if (memory.read32(child + spec_.t_owner, 0) == object && name_is(memory, child, spec_.panel)) return true;", "if (memory.read32(child + spec_.t_owner, 0) == object) return true;"),
    ("mode change: kept", "                f.why = \"mode not offered\";\n                return drop(memory, f);", "                f.why = \"mode not offered\";\n                return f;"),
    ("mode change: ctx kept", "            if (!mode_offered(f.mode, &ctx_arg)) {\n                ctx_ = 0;\n", "            if (!mode_offered(f.mode, &ctx_arg)) {\n"),
    ("panel cleared: kept", "                f.why = \"the game's panels not built yet\";\n                return drop(memory, f);", "                f.why = \"the game's panels not built yet\";\n                return f;"),
    ("panel cleared: ctx kept", "            if (p0 == 0 || p1 == 0) {\n                ctx_ = 0;\n", "            if (p0 == 0 || p1 == 0) {\n"),
    ("foreign panel taken", "            if (third != 0 && third != third_ && !fresh_) {", "            if (false) {"),
    ("fresh for ever", "            fresh_ = false;\n", ""),
    ("never fresh", "    bool fresh_ = true;", "    bool fresh_ = false;"),
    ("create: no cap", "                if (tries_ >= kMaxCreates) {", "                if (false) {"),
    ("create: tries not counted", "                ++tries_;\n", ""),
    ("create: cap not per screen", "                if (screen != 0) tries_ = 0;", "                (void)0;"),
    ("owner gone: kept", "if (!gamepad_ok && (owner < 1 || owner > 4 || ((connected >> (owner - 1)) & 1u) == 0)) return destroy(memory, f, third);", ""),
    ("owner gone: id 7 ok", "if (!gamepad_ok && (owner < 1 || owner > 4 || ((connected >> (owner - 1)) & 1u) == 0)) return destroy(memory, f, third);", "if (!gamepad_ok && (owner < 1 || ((connected >> ((owner - 1) & 3)) & 1u) == 0)) return destroy(memory, f, third);"),
    ("owner gone: id 4 refused", "if (!gamepad_ok && (owner < 1 || owner > 4 ||", "if (!gamepad_ok && (owner < 1 || owner > 3 ||"),
    ("owner gone: while opening", "if (claim != 0 && state == spec_.active) {  // its controller left", "if (claim != 0) {  // its controller left"),
    ("owner gone: free panel too", "if (claim != 0 && state == spec_.active) {  // its controller left", "if (state == spec_.active) {  // its controller left"),
    ("joined: controller not kept", "joined_dev_ = decision_ == Decision::joined ? memory.read8(third + spec_.p_dev, 0) : 0;", ""),
    ("declined: controller kept", "joined_dev_ = decision_ == Decision::joined ? memory.read8(third + spec_.p_dev, 0) : 0;", "joined_dev_ = memory.read8(third + spec_.p_dev, 0);"),
    ("joined_gamepad: any decision", "return decision_ == Decision::joined && joined_dev_ == 0;", "return joined_dev_ == 0;"),
    ("joined_gamepad: any controller", "return decision_ == Decision::joined && joined_dev_ == 0;", "return decision_ == Decision::joined;"),
]


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    build = pathlib.Path(sys.argv[1]).resolve()
    cxx = sys.argv[2] if len(sys.argv) > 2 else os.environ.get("CXX", "clang++")
    ninja = (build / "build.ninja").read_text()
    m = re.search(r"^build nWiiURuntime/extra_panel_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M)
    if not m:
        # the shared build tree may be configured from a tree without this test: any runtime test links the same
        # libraries (the code under test is header-only)
        m = re.search(r"^build nWiiURuntime/mac_pcore_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M) or \
            re.search(r"^build nWiiURuntime/alarm_fire_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M)
    if not m:
        print("no extra_panel_test link rule in build.ninja")
        return 2
    libs = []
    for x in m.group(1).split():
        framework = bool(libs) and libs[-1] in ("-framework", "-weak_framework")
        libs.append(x if framework or x.startswith(("/", "-")) else str(build / x))
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="panel_mut_"))
    inc = tmp / "include"
    shutil.copytree(RT / "include", inc)
    hdr = inc / REL
    original = hdr.read_text()
    exe = tmp / "t"
    flags = ["-std=c++20", "-O1", f"-I{inc}", f"-I{RT.parent / 'nWiiUAnalyzer/include'}",
             f"-I{RT.parent / 'nWiiUAnalyzer/tests'}", f"-I{RT / 'tests'}", "-I/opt/homebrew/include"]

    def test():
        r = subprocess.run([cxx, *flags, str(HERE / "extra_panel_test.cpp"), *libs, "-o", str(exe)],
                           stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        if r.returncode != 0:
            return "build-fail: " + r.stderr.strip().splitlines()[-1][:120] if r.stderr.strip() else "build-fail"
        return "pass" if subprocess.run([str(exe)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                        timeout=60).returncode == 0 else "fail"

    try:
        base = test()
        assert base == "pass", f"the unmutated test must pass first ({base})"
        killed = 0
        missing = 0
        for name, old, new in MUTANTS:
            if old not in original:
                print(f"MISSING  {name}")
                missing += 1
                continue
            hdr.write_text(original.replace(old, new, 1))
            r = test()
            ok = r == "fail"
            killed += ok
            print(f"{'KILLED ' if ok else 'SURVIVED'} {name} ({r})")
            hdr.write_text(original)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print(f"{killed}/{len(MUTANTS) - missing} killed, {missing} missing")
    return 0 if killed == len(MUTANTS) - missing and missing == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
