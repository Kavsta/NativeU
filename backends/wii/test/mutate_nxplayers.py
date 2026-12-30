#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Mutation check of the nxplayers tests: each mutation breaks one rule of nxplayers.h in a temporary copy (the source
# tree is never touched); test_nxplayers.c must fail for every one. Kept identical in swhd-base and NativeU.
# Usage: mutate_nxplayers.py [path/to/nxplayers.h path/to/test_nxplayers.c]  (defaults: this repo's copies)
import os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
CANDIDATES = [
    (os.path.join(HERE, "../../runtime/src/platform/nxplayers.h"), os.path.join(HERE, "test_nxplayers.c")),
    (os.path.join(HERE, "../platform/switch/src/nxplayers.h"), os.path.join(HERE, "c/test_nxplayers.c")),
]
MUTATIONS = [
    ("left Down not A", "{NXP_DOWN, NXP_A}, {NXP_LEFT, NXP_B}", "{NXP_DOWN, NXP_B}, {NXP_LEFT, NXP_A}"),
    ("left SL/SR swapped", "{NXP_LEFT_SL, NXP_L}, {NXP_LEFT_SR, NXP_R}", "{NXP_LEFT_SL, NXP_R}, {NXP_LEFT_SR, NXP_L}"),
    ("left Minus not Plus", "{NXP_MINUS, NXP_PLUS}, {NXP_STICKL", "{NXP_MINUS, NXP_MINUS}, {NXP_STICKL"),
    ("right X not A", "{NXP_X, NXP_A}, {NXP_A, NXP_B}", "{NXP_A, NXP_A}, {NXP_X, NXP_B}"),
    ("right Y/B swapped", "{NXP_Y, NXP_X}, {NXP_B, NXP_Y}", "{NXP_Y, NXP_Y}, {NXP_B, NXP_X}"),
    ("left stick unturned", "out->lx = nxp_axis(-d->ly), out->ly = nxp_axis(d->lx);", "out->lx = nxp_axis(d->lx), out->ly = nxp_axis(d->ly);"),
    ("left stick turned the wrong way", "out->lx = nxp_axis(-d->ly), out->ly = nxp_axis(d->lx);", "out->lx = nxp_axis(d->ly), out->ly = nxp_axis(-d->lx);"),
    ("right stick turned the wrong way", "out->lx = nxp_axis(d->ry), out->ly = nxp_axis(-d->rx);", "out->lx = nxp_axis(-d->ry), out->ly = nxp_axis(d->rx);"),
    ("right reads the left stick", "out->lx = nxp_axis(d->ry), out->ly = nxp_axis(-d->rx);", "out->lx = nxp_axis(d->ly), out->ly = nxp_axis(-d->lx);"),
    ("pair counted single", "return !(style & (NXP_STYLE_JOYDUAL | NXP_STYLE_HANDHELD | NXP_STYLE_FULLKEY)) &&", "return !(style & (NXP_STYLE_HANDHELD | NXP_STYLE_FULLKEY)) &&"),
    ("SL kept on full", "out->buttons = d->buttons & NXP_FULL_BUTTONS;\n", "out->buttons = d->buttons;\n"),
    ("rotate word ignored", "if (!rotate) {", "if (0) {"),
    ("no clamp", "return f < -1.0f ? -1.0f : f > 1.0f ? 1.0f : f;", "return f;"),
    ("handheld not first", "{NXP_HANDHELD, 0, 1, 2, 3, 4, 5, 6, 7, NXP_SYNTH}", "{0, 1, 2, 3, 4, 5, 6, 7, NXP_HANDHELD, NXP_SYNTH}"),
    ("no own-slot return", "if (s->slot_dev[i] == d && !s->slot_live[i] && nxp_kind(s->slot_style[i]) == nxp_kind(style)) return i;", ""),
    ("own slot any kind", "&& nxp_kind(s->slot_style[i]) == nxp_kind(style)) return i;", ") return i;"),
    ("P1 left empty", "if (!s->slot_live[0]) return 0;", ""),
    ("no race move", "if (!joys_now && !handheld_now) continue;", "continue;"),
    ("race moves a Pro", "if (!joys_now && !handheld_now) continue;", "if (0) continue;"),
    ("race any age", "now_ms - s->slot_since[j] > kNxpSwapMs", "0"),
    ("reset keeps slots", "s->slot_dev[i] = -1, s->slot_live[i] = 0, s->slot_style[i] = 0, s->slot_since[i] = 0;", "s->slot_live[i] = 0;"),
    ("split without a free slot", "if (free_slot) {", "if (1) {"),
    ("no quiet", "const int quiet = now_ms < s->quiet_until;", "const int quiet = 0;"),
    ("merge early", "held_ms >= kNxpMergeMs", "held_ms >= kNxpSplitMs"),
    ("no applet on handheld", "for (d = 0; d <= NXP_HANDHELD; d++) {", "for (d = 0; d < NXP_HANDHELD; d++) {"),
    ("no detach continuity", "if ((style & NXP_JOYS) && (s->slot_style[i] & NXP_STYLE_HANDHELD)) return i;", ""),
    ("no reattach continuity", "if ((style & NXP_STYLE_HANDHELD) && (s->slot_style[i] & NXP_JOYS)) return i;", ""),
    ("reuse before new", "        if (s->slot_dev[i] < 0) return i;\n", "        if (!s->slot_live[i]) return i;\n"),
    ("no freed-slot reuse", "        if (!s->slot_live[i]) return i;\n    return -1;", "    return -1;"),
    ("leave not noticed", "        if (dev[d].style) continue;\n        s->slot_live[i] = 0;", "        continue;\n        s->slot_live[i] = 0;"),
    ("style change not logged", "if (dev[d].style == s->slot_style[i]) continue;", "continue;"),
    ("split at once", "held_ms >= kNxpSplitMs && (x->style", "held_ms >= 0 && (x->style"),
    ("split repeats", "                s->hold_fired[d] = 1;\n                if (free_slot) {", "                if (free_slot) {"),
    ("split on any SL+SR", "return nxp_both(d->buttons, NXP_LEFT_SL, NXP_LEFT_SR) || nxp_both(d->buttons, NXP_RIGHT_SL, NXP_RIGHT_SR);",
     "return (d->buttons & (NXP_LEFT_SL | NXP_RIGHT_SL)) && (d->buttons & (NXP_LEFT_SR | NXP_RIGHT_SR));"),
    ("split on Pro", "held_ms >= kNxpSplitMs && (x->style & NXP_STYLE_JOYDUAL) &&", "held_ms >= kNxpSplitMs &&"),
    ("gestures in 1 player", "if (s->max_players > 1) {", "if (1) {"),
    ("merge needs one", "if (merge_left >= 0 && merge_right >= 0 &&", "if ((merge_left >= 0 || merge_right >= 0) &&"),
    ("applet early", ">= kNxpAppletMs", ">= kNxpSplitMs"),
    ("applet repeats", "act.kind = NXP_ACT_APPLET, act.a = d;\n                s->applet_fired[d] = 1;", "act.kind = NXP_ACT_APPLET, act.a = d;"),
    ("applet without Minus", "return (d->buttons & NXP_L) && (d->buttons & NXP_R) && (d->buttons & NXP_MINUS);", "return (d->buttons & NXP_L) && (d->buttons & NXP_R);"),
    ("players 5 ok", "return v[0] >= '1' && v[0] <= '4'", "return v[0] >= '1' && v[0] <= '5'"),
    ("players long ok", "if (!v || !v[0] || v[1]) return 1;", "if (!v || !v[0]) return 1;"),
    ("synth no A", "if (ms % 1000 < 150) out->buttons |= NXP_A;", ""),
    ("synth no left", "else if (phase >= 2000 && phase < 3800) out->lx = -NXP_STICK_MAX;", ""),
    ("max players unclamped", "max_players > NXP_MAX_PLAYERS ? NXP_MAX_PLAYERS : max_players", "max_players"),
]


def run(header, test, workdir):
    exe = os.path.join(workdir, "t")
    r = subprocess.run(["cc", "-std=c99", "-I", os.path.dirname(header), test, "-o", exe, "-lm"], capture_output=True, text=True)
    if r.returncode:
        return "build"
    return "pass" if subprocess.run([exe], capture_output=True).returncode == 0 else "fail"


def main():
    if len(sys.argv) == 3:
        header, test = sys.argv[1], sys.argv[2]
    else:
        header, test = next(((h, t) for h, t in CANDIDATES if os.path.exists(h) and os.path.exists(t)), (None, None))
        if not header:
            sys.exit("nxplayers.h / test_nxplayers.c not found")
    text = open(header).read()
    survivors = []
    with tempfile.TemporaryDirectory() as tmp:
        shutil.copy(test, os.path.join(tmp, "test_nxplayers.c"))
        copy = os.path.join(tmp, "nxplayers.h")
        shutil.copy(header, copy)
        if run(copy, os.path.join(tmp, "test_nxplayers.c"), tmp) != "pass":
            sys.exit("the unmutated tests do not pass")
        for name, old, new in MUTATIONS:
            if old not in text:
                survivors.append(name + " (text not found)")
                continue
            open(copy, "w").write(text.replace(old, new, 1))
            result = run(copy, os.path.join(tmp, "test_nxplayers.c"), tmp)
            if result == "pass":
                survivors.append(name)
            print(f"{name}: {'killed' if result != 'pass' else 'SURVIVED'} ({result})")
    print(f"{len(MUTATIONS) - len(survivors)}/{len(MUTATIONS)} mutations killed")
    if survivors:
        print("survivors:", ", ".join(survivors))
        sys.exit(1)


if __name__ == "__main__":
    main()
