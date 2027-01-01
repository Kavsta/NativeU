#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Mutation check of nxpointer.h (the Switch pointer) and nxfps.h (the frame-rate meter), boomblox-switch-1231: each
# mutation breaks one rule in a temporary copy of the header (the tree is never touched); test_nxpointer.c /
# test_nxfps.c must fail for every one. Mutant 0 is the unmutated copy, which must pass.
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
WII = HERE.parent
SRC = WII / "platform/switch/src"
RUNTIME = WII / "recomp/runtime"

POINTER = [
    ("gyro bit not read", "c->mode = ((ini_pointer & 2) ? NXPTR_GYRO : 0)", "c->mode = ((ini_pointer & 1) ? NXPTR_GYRO : 0)"),
    ("stick bit not read", "| ((ini_pointer & 4) ? NXPTR_STICK : 0);", "| 0;"),
    ("none = gyro", "if (!ini_pointer) c->mode = 0;", "if (!ini_pointer) c->mode = NXPTR_GYRO;"),
    ("mouse only = off", "else if (!c->mode) c->mode = NXPTR_GYRO;", "else if (!c->mode) c->mode = 0;"),
    ("word both = gyro", 'else if (!strcmp(w_mode, "both")) c->mode = NXPTR_GYRO | NXPTR_STICK;', 'else if (!strcmp(w_mode, "both")) c->mode = NXPTR_GYRO;'),
    ("unknown word kept", "    else c->mode = 0;  // off, none", "    else (void)0;  // off, none"),
    ("unset word = settings", "if (!w_mode || !*w_mode) c->mode = 0;", "if (!w_mode || !*w_mode) (void)0;"),
    ("speed word ignored", "c->speed = nxpointer_number(w_speed, 0.05f, 20.0f, speed);", "c->speed = speed;"),
    ("ini speed ignored", "float speed = ini_speed > 0 ? ini_speed : 1.0f;", "float speed = 1.0f;"),
    ("range open top", "!(v >= lo && v <= hi)", "!(v >= lo)"),
    ("junk taken", "if (end == word || *end ||", "if (end == word ||"),
    ("recentre none kept", 'if (!strcmp(w_recentre, "none")) c->recentre = 0;', 'if (!strcmp(w_recentre, "none")) (void)0;'),
    ("misspelt recentre clears", "else if (named) c->recentre = named;", "else c->recentre = named;"),
    ("dead zone hard edge", "return c->speed * (turn - c->deadzone) / turn;", "return c->speed;"),
    ("dead zone inclusive", "if (!(turn > c->deadzone)) return 0;", "if (!(turn >= c->deadzone)) return 0;"),
    ("bias not taken off", "float t0 = gyro[0] - pad->bias[0], t1 = gyro[1] - pad->bias[1]", "float t0 = gyro[0], t1 = gyro[1]"),
    ("gyro moves in stick mode", "float speed = (c->mode & NXPTR_GYRO) && !c->gyro_off ? nxpointer_turn_speed(c, &p->pad, gyro) * c->scale : 0;", "float speed = !c->gyro_off ? nxpointer_turn_speed(c, &p->pad, gyro) * c->scale : 0;"),
    ("no stick fallback", "if ((c->mode & NXPTR_STICK) || !sample || c->gyro_off) {", "if ((c->mode & NXPTR_STICK) || c->gyro_off) {"),
    ("stick always", "if ((c->mode & NXPTR_STICK) || !sample || c->gyro_off) {", "if (1) {"),
    # (boomblox-meterzones-0102) the settings screen's choices
    ("gyro off ignored", "(c->mode & NXPTR_GYRO) && !c->gyro_off ?", "(c->mode & NXPTR_GYRO) ?"),
    ("gyro off no stick", "if ((c->mode & NXPTR_STICK) || !sample || c->gyro_off) {", "if ((c->mode & NXPTR_STICK) || !sample) {"),
    ("speed step ignored", "nxpointer_turn_speed(c, &p->pad, gyro) * c->scale : 0;", "nxpointer_turn_speed(c, &p->pad, gyro) : 0;"),
    ("invert dropped", "p->pad.invert_x = c->invert_x, p->pad.invert_y = c->invert_y;", "p->pad.invert_y = c->invert_y;"),
    ("invert y dropped", "p->pad.invert_x = c->invert_x, p->pad.invert_y = c->invert_y;", "p->pad.invert_x = c->invert_x;"),
    ("bad scale kept", "c->scale = scale > 0 ? scale : 1;", "c->scale = scale;"),
    ("prefs not reset", "c->gyro_off = 0, c->scale = 1, c->invert_x = c->invert_y = 0;", "c->invert_x = c->invert_y = 0;"),
    ("stick dead zone gone", "if (length > c->stick_dead) {", "if (length > 0) {"),
    ("stick hard edge", "float keep = (length - c->stick_dead) / ((1 - c->stick_dead) * length);", "float keep = 1;"),
    ("recentre ignored", "if (c->recentre && (pressed & c->recentre)) {", "if (0) {"),
    ("recentre leaves smoothed", "    p->x = p->y = 0;\n    p->started = 1;\n  }", "    p->started = 1;\n  }"),
    ("no smoothing", "} else {\n    float take = 1 - powf(c->smooth, seconds * 60);", "} else {\n    float take = 1;"),
    ("smoothing per step", "float take = 1 - powf(c->smooth, seconds * 60);", "float take = 1 - c->smooth;"),
    ("first step smoothed", "if (!p->started || c->smooth <= 0) {", "if (c->smooth <= 0) {"),
    ("long gap kept", "if (seconds > 0.1f) seconds = 0.1f;", ""),
    ("negative gap kept", "if (!(seconds > 0)) seconds = 0;", ""),
    ("off still sends", "if (!c->mode) return 0;", ""),
    ("sideways ignored", "pad_pointer_update(&p->pad, accel, gyro, seconds, speed, sideways);", "pad_pointer_update(&p->pad, accel, gyro, seconds, speed, 0);"),
]
FPS = [
    ("window never ends", "if (gone < every_ns) return 0;", "if (gone <= every_ns * 2) return 0;"),
    ("frames not counted", "  m->frames++;\n", "\n"),
    ("rate per window not per second", "m->shown = (float)((double)m->frames * 1e9 / (double)gone);", "m->shown = (float)m->frames;"),
    ("clock back kept", "if (!m->since_ns || now_ns < m->since_ns) {", "if (!m->since_ns) {"),
    ("window not restarted", "  m->since_ns = now_ns, m->frames = 0;\n  return 1;", "  return 1;"),
    ("no dashes", 'snprintf(out, 8, "--");', 'snprintf(out, 8, "0");'),
    ("no cap", "if (fps > 999) fps = 999;", ""),
    ("tenths at 100", "if (fps >= 99.95f)", "if (fps >= 1000)"),
    ("green too low", "if (fps >= 55) rgb[0]", "if (fps >= 50) rgb[0]"),
    ("red never", "else if (fps >= 30) rgb[0]", "else if (fps >= -1e9f) rgb[0]"),
    ("digit 2 = 5", "0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d", "0x3f, 0x06, 0x6d, 0x4f, 0x66, 0x6d"),
    ("digit 7 = 1", "0x7d, 0x07, 0x7f", "0x7d, 0x06, 0x7f"),
    ("digit 0 has a middle", "{0x3f, 0x06,", "{0x7f, 0x06,"),
    ("segment b on the left", "{0, 0, 4, 1}, {3, 0, 1, 4}", "{0, 0, 4, 1}, {0, 0, 1, 4}"),
    ("middle at the bottom", "{0, 0, 1, 4}, {0, 3, 4, 1},", "{0, 0, 1, 4}, {0, 6, 4, 1},"),
    ("point advance 5", "      at += 2 * unit;\n", "      at += 5 * unit;\n"),
    ("no box", "out[n++] = (NxFpsRect){x - unit, y - unit, width + unit, 9 * unit};", "(void)width;"),
    ("max ignored", "if (!(bits & (1u << s)) || n >= max) continue;", "if (!(bits & (1u << s))) continue;"),
    ("dash blank", "*c == '-' ? 0x40 : 0", "0"),
]


def run(header_name, mutations, test, extra):
    killed = 0
    original = (SRC / header_name).read_text()
    for index, (name, old, new) in enumerate([("unmutated", "", "")] + mutations):
        if index and original.count(old) != 1:
            print(f"BAD MUTANT {name}: pattern found {original.count(old)} times")
            return False
        with tempfile.TemporaryDirectory() as folder:
            tree = Path(folder) / "wii"
            (tree / "platform/switch/src").mkdir(parents=True)
            (tree / "test/c").mkdir(parents=True)
            shutil.copytree(RUNTIME, tree / "recomp/runtime")
            text = original.replace(old, new, 1) if index else original
            (tree / "platform/switch/src" / header_name).write_text(text)
            shutil.copy(HERE / "c" / test, tree / "test/c" / test)
            program = Path(folder) / "t"
            built = subprocess.run(["clang", "-std=c99", "-O1", "-w", f"-I{tree / 'recomp/runtime'}", str(tree / "test/c" / test),
                                    *[str(tree / "recomp/runtime" / e) for e in extra], "-o", str(program), "-lm"],
                                   capture_output=True, text=True)
            passed = built.returncode == 0 and subprocess.run([str(program)], capture_output=True, timeout=30).returncode == 0
        if index == 0:
            if not passed:
                print(f"{header_name}: the unmutated copy fails")
                return False
            continue
        if passed:
            print(f"SURVIVED {header_name}: {name}")
        else:
            killed += 1
    print(f"{header_name}: {killed}/{len(mutations)} killed")
    return killed == len(mutations)


# (boomblox-nxmeter-1231) nxmeter.h, the throw meter per player. Left out as equivalent: clearing the ZL / ZR trigger
# values with their button (pad_map.c's buttons come from the PAD_ZL / PAD_ZR bits only; kept to match pads.c).
METER = [
    ("meter whatever the mode", "if (!motion || motion->throw_mode != THROW_METER || layout == PAD_AS_CLASSIC) return 0;",
     "if (!motion || layout == PAD_AS_CLASSIC) return 0;"),
    ("classic has a meter", "if (!motion || motion->throw_mode != THROW_METER || layout == PAD_AS_CLASSIC) return 0;",
     "if (!motion || motion->throw_mode != THROW_METER) return 0;"),
    ("button not named", "return pad_button_named(motion->throw_button);", "return PAD_R;"),
    ("throw button not reported", "if (throw_button) *throw_button = button;", "if (throw_button) *throw_button = 0;"),
    ("throw button not masked", "mapped.buttons &= ~button;", ";"),
    ("map ignored", "pad_wii_buttons_mapped(&mapped, layout, map);", "pad_wii_buttons_mapped(&mapped, layout, 0);"),
    ("starts while swinging", "(m->meter.held || !input_swinging(player))", "(1)"),
    ("held stops for a swing", "(m->meter.held || !input_swinging(player))", "(!input_swinging(player))"),
    ("never throws", "input_swing(player, (const float (*)[3])swing, count, release, motion->throw_hold);", ";"),
    ("swing for player 0", "input_swing(player, (const float (*)[3])swing,", "input_swing(0, (const float (*)[3])swing,"),
    ("swing holds nothing", "count, release, motion->throw_hold);", "count, release, 0);"),
    ("swing lets go at once", "count, release, motion->throw_hold);", "count, 0, motion->throw_hold);"),
    ("hint never offered", "throw_meter_offer(motion->throw_button, (wii & ~m->last_wii & motion->throw_hold) != 0);", ";"),
    ("hint every A down", "(wii & ~m->last_wii & motion->throw_hold) != 0", "(wii & motion->throw_hold) != 0"),
    ("last buttons not kept", "    m->last_wii = wii;\n    if (m->meter.held)", "    if (m->meter.held)"),
    ("hold not added", "if (m->meter.held) wii |= motion->throw_hold;", ";"),
    ("hold always added", "if (m->meter.held) wii |= motion->throw_hold;", "wii |= motion->throw_hold;"),
    ("never published", "    throw_meter_publish(player, &m->meter, motion);\n  } else", "  } else"),
    ("classic keeps the bar", "    m->meter = (ThrowMeter){0};  // no meter", "    (void)0;  // no meter"),
    ("leave keeps holding", "static inline void nxmeter_leave(NxMeter *m, int player) {\n  m->meter = (ThrowMeter){0};",
     "static inline void nxmeter_leave(NxMeter *m, int player) {\n  (void)0;"),
    ("leave keeps last buttons", "  m->last_wii = 0;\n  throw_meter_publish(player, &m->meter, 0);", "  throw_meter_publish(player, &m->meter, 0);"),
    ("leave not published", "  throw_meter_publish(player, &m->meter, 0);\n}", "}"),
]


if __name__ == "__main__":
    ok = run("nxpointer.h", POINTER, "test_nxpointer.c", ["pad_map.c"])
    ok = run("nxmeter.h", METER, "test_nxmeter.c", ["pad_map.c", "swing.c"]) and ok
    ok = run("nxfps.h", FPS, "test_nxfps.c", []) and ok
    sys.exit(0 if ok else 1)
