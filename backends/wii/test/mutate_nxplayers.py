#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Mutation check of the nxplayers tests: each mutation breaks one rule of nxplayers.h in a temporary copy (the source
# tree is never touched); test_nxplayers.c or test_nxplayers_glue.c must fail for every one. Kept identical in swhd-base and NativeU.
# Usage: mutate_nxplayers.py [path/to/nxplayers.h path/to/test_nxplayers.c]  (defaults: this repo's copies)
import os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
CANDIDATES = [
    (os.path.join(HERE, "../../runtime/src/platform/nxplayers.h"), os.path.join(HERE, "test_nxplayers.c")),
    (os.path.join(HERE, "../platform/switch/src/nxplayers.h"), os.path.join(HERE, "c/test_nxplayers.c")),
]
MUTATIONS = [
    # the sideways tables and the stick turn
    ("left Down not A", "{NXP_DOWN, NXP_A}, {NXP_LEFT, NXP_B}", "{NXP_DOWN, NXP_B}, {NXP_LEFT, NXP_A}"),
    ("left Right/Up swapped", "{NXP_RIGHT, NXP_X}, {NXP_UP, NXP_Y}", "{NXP_RIGHT, NXP_Y}, {NXP_UP, NXP_X}"),
    ("left SL/SR swapped", "{NXP_LEFT_SL, NXP_L}, {NXP_LEFT_SR, NXP_R}", "{NXP_LEFT_SL, NXP_R}, {NXP_LEFT_SR, NXP_L}"),
    ("left Minus not Plus", "{NXP_MINUS, NXP_PLUS}, {NXP_STICKL", "{NXP_MINUS, NXP_MINUS}, {NXP_STICKL"),
    ("left stick click lost", "{NXP_STICKL, NXP_MINUS},", ""),
    ("right X not A", "{NXP_X, NXP_A}, {NXP_A, NXP_B}", "{NXP_A, NXP_A}, {NXP_X, NXP_B}"),
    ("right Y/B swapped", "{NXP_Y, NXP_X}, {NXP_B, NXP_Y}", "{NXP_Y, NXP_Y}, {NXP_B, NXP_X}"),
    ("right SL/SR swapped", "{NXP_RIGHT_SL, NXP_L}, {NXP_RIGHT_SR, NXP_R}", "{NXP_RIGHT_SL, NXP_R}, {NXP_RIGHT_SR, NXP_L}"),
    ("right Plus lost", "{NXP_PLUS, NXP_PLUS}, {NXP_STICKR", "{NXP_STICKR"),
    ("unturned SR lost", "{NXP_LEFT_SR | NXP_RIGHT_SR, NXP_R}", "{NXP_LEFT_SR, NXP_R}"),
    ("left stick unturned", "out->lx = nxp_axis(-d->ly), out->ly = nxp_axis(d->lx);", "out->lx = nxp_axis(d->lx), out->ly = nxp_axis(d->ly);"),
    ("left stick turned the wrong way", "out->lx = nxp_axis(-d->ly), out->ly = nxp_axis(d->lx);", "out->lx = nxp_axis(d->ly), out->ly = nxp_axis(-d->lx);"),
    ("right stick turned the wrong way", "out->lx = nxp_axis(d->ry), out->ly = nxp_axis(-d->rx);", "out->lx = nxp_axis(-d->ry), out->ly = nxp_axis(d->rx);"),
    ("right reads the left stick", "out->lx = nxp_axis(d->ry), out->ly = nxp_axis(-d->rx);", "out->lx = nxp_axis(d->ly), out->ly = nxp_axis(-d->lx);"),
    ("unturned right reads left stick", "out->lx = nxp_axis(left ? d->lx : d->rx)", "out->lx = nxp_axis(d->lx)"),
    ("pair counted single", "return !(style & (NXP_STYLE_JOYDUAL | NXP_STYLE_HANDHELD | NXP_STYLE_FULLKEY)) &&", "return !(style & (NXP_STYLE_HANDHELD | NXP_STYLE_FULLKEY)) &&"),
    ("SL kept on full", "out->buttons = d->buttons & NXP_FULL_BUTTONS;\n", "out->buttons = d->buttons;\n"),
    ("rotate word ignored", "if (!rotate) {", "if (0) {"),
    ("no clamp", "return f < -1.0f ? -1.0f : f > 1.0f ? 1.0f : f;", "return f;"),
    ("full right stick lost", "out->rx = nxp_axis(d->rx), out->ry = nxp_axis(d->ry);", "out->rx = 0, out->ry = nxp_axis(d->ry);"),
    # slots
    ("handheld not first", "{NXP_HANDHELD, 0, 1, 2, 3, 4, 5, 6, 7, NXP_SYNTH};\n    static", "{0, 1, 2, 3, 4, 5, 6, 7, NXP_HANDHELD, NXP_SYNTH};\n    static"),
    ("applet order ignored", "const int* order = s->reordered ? kOrderApplet : kOrder;", "const int* order = kOrder;"),
    ("applet order sticks", "    s->reordered = 0;\n", "\n"),
    ("no own-slot return", "if (s->slot_dev[i] == d && !s->slot_live[i] && nxp_kind(s->slot_style[i]) == nxp_kind(style)) return i;", ""),
    ("own slot any kind", "&& nxp_kind(s->slot_style[i]) == nxp_kind(style)) return i;", ") return i;"),
    ("P1 left empty", "if (nxp_open(s, 0, d, waiting, now_ms)) return 0;", ""),
    ("recent swap any age", "now_ms - s->slot_left[i] <= kNxpSwapMs && nxp_open", "nxp_open"),
    ("no late swap", "        if (nxp_swapped(s, i, style) && nxp_open(s, i, d, waiting, now_ms)) return i;\n", ""),
    ("swap Joy-Cons -> handheld only", "return ((style & NXP_JOYS) && (s->slot_style[i] & NXP_STYLE_HANDHELD)) ||", "return 0 ||"),
    ("swap handheld -> Joy-Cons only", "           ((style & NXP_STYLE_HANDHELD) && (s->slot_style[i] & NXP_JOYS));", "           0;"),
    ("no grace", "now_ms - s->slot_left[i] >= kNxpGraceMs;", "1;"),
    ("grace for newcomers too", "return !waiting || s->slot_dev[i] < 0", "return s->slot_dev[i] < 0"),
    ("waiting never marked", "nxp_choose(s, d, dev[d].style, s->prev_style[d] != 0 && !was_held, now_ms);", "nxp_choose(s, d, dev[d].style, 0, now_ms);"),
    ("reuse before new", "        if (s->slot_dev[i] < 0) return i;\n", "        if (!s->slot_live[i]) return i;\n"),
    ("no freed-slot reuse", "        if (nxp_open(s, i, d, waiting, now_ms)) return i;\n    return -1;", "    return -1;"),
    ("leave not noticed", "        if (dev[d].style) continue;\n        s->slot_live[i] = 0;", "        continue;\n        s->slot_live[i] = 0;"),
    ("leave time not kept", "        s->slot_left[i] = now_ms;\n", "\n"),
    ("no race move", "if (!joys_now && !handheld_now) continue;", "continue;"),
    ("race moves a Pro", "if (!joys_now && !handheld_now) continue;", "if (0) continue;"),
    ("race any age", "now_ms - s->slot_since[j] > kNxpSwapMs)", "0)"),
    ("race moves a returning one", "!s->slot_live[j] || !s->slot_new[j] ||", "!s->slot_live[j] ||"),
    ("race moves an older one", "s->slot_since[j] <= s->slot_since[i] ||", ""),
    ("returning not tracked", "s->slot_new[i] = !returning;", "s->slot_new[i] = 1;"),
    ("reset keeps slots", "s->slot_dev[i] = -1, s->slot_live[i] = 0, s->slot_style[i] = 0, s->slot_since[i] = 0, s->slot_left[i] = 0;", "s->slot_live[i] = 0;"),
    ("style change not logged", "if (dev[d].style == s->slot_style[i]) continue;", "continue;"),
    ("max players unclamped", "max_players > NXP_MAX_PLAYERS ? NXP_MAX_PLAYERS : max_players", "max_players"),
    ("wait logged every poll", "if (!s->prev_style[d]) {", "if (1) {"),
    # gestures
    ("split without a free slot", "if (free_slot) {", "if (1) {"),
    ("no quiet", "const int quiet = now_ms < s->quiet_until;", "const int quiet = 0;"),
    ("quiet inclusive", "const int quiet = now_ms < s->quiet_until;", "const int quiet = now_ms <= s->quiet_until;"),
    ("merge early", "held_ms >= kNxpMergeMs", "held_ms >= kNxpSplitMs"),
    ("merge with Plus", "!(x->buttons & (NXP_PLUS | NXP_MINUS))) {", "1) {"),
    ("merge in the quiet", "if (held && !s->hold_fired[d] && !quiet && held_ms >= kNxpMergeMs", "if (held && !s->hold_fired[d] && held_ms >= kNxpMergeMs"),
    ("merge needs one", "if (merge_left >= 0 && merge_right >= 0 &&", "if ((merge_left >= 0 || merge_right >= 0) &&"),
    ("merge repeats", "s->hold_fired[merge_left] = s->hold_fired[merge_right] = 1;", ""),
    ("no applet on handheld", "for (d = 0; d <= NXP_HANDHELD; d++) {", "for (d = 0; d < NXP_HANDHELD; d++) {"),
    ("split at once", "held_ms >= kNxpSplitMs && (x->style", "held_ms >= 0 && (x->style"),
    ("split late", "held_ms >= kNxpSplitMs && (x->style", "held_ms > kNxpSplitMs && (x->style"),
    ("split repeats", "                s->hold_fired[d] = 1;\n                if (free_slot) {", "                if (free_slot) {"),
    ("split on any SL+SR", "return nxp_both(d->buttons, NXP_LEFT_SL, NXP_LEFT_SR) || nxp_both(d->buttons, NXP_RIGHT_SL, NXP_RIGHT_SR);",
     "return (d->buttons & (NXP_LEFT_SL | NXP_RIGHT_SL)) && (d->buttons & (NXP_LEFT_SR | NXP_RIGHT_SR));"),
    ("split on Pro", "held_ms >= kNxpSplitMs && (x->style & NXP_STYLE_JOYDUAL) &&", "held_ms >= kNxpSplitMs &&"),
    ("gestures in 1 player", "if (s->max_players > 1) {", "if (1) {"),
    ("applet early", ">= kNxpAppletMs", ">= kNxpSplitMs"),
    ("applet repeats", "act.kind = NXP_ACT_APPLET, act.a = d;\n                s->applet_fired[d] = 1;", "act.kind = NXP_ACT_APPLET, act.a = d;"),
    ("applet without Minus", "(d->buttons & NXP_R) && (d->buttons & NXP_MINUS) && !(d->buttons & NXP_PLUS);", "(d->buttons & NXP_R) && !(d->buttons & NXP_PLUS);"),
    ("applet on the exit chord", "&& !(d->buttons & NXP_PLUS);", ";"),
    ("single applet without Plus/Minus", "return nxp_split_held(d) && (d->buttons & (NXP_PLUS | NXP_MINUS)) && !(d->buttons", "return nxp_split_held(d) && !(d->buttons"),
    ("timer from 0 fires", "return now_ms + 1 >= since ? now_ms + 1 - since : 0;", "return now_ms + 1 - since;"),
    ("timer off by one", "s->hold_since[d] = now_ms + 1;", "s->hold_since[d] = now_ms;"),
    ("hold timer kept on release", "if (!held) s->hold_since[d] = 0, s->hold_fired[d] = 0;", "if (!held) s->hold_fired[d] = 0;"),
    ("applet timer kept on release", "if (!applet) s->applet_since[d] = 0, s->applet_fired[d] = 0;", "if (!applet) s->applet_fired[d] = 0;"),
    # after the applet
    ("no swallow", "            if (s->swallow[s->slot_dev[i]]) s->players[i].buttons = 0;\n", ""),
    ("swallow never ends", "        if (!dev[d].buttons) s->swallow[d] = 0;\n", ""),
    ("reset re-fires the chord", "s->swallow[d] = 1, s->hold_fired[d] = 1, s->applet_fired[d] = 1;", "s->swallow[d] = 1;"),
    # the exit's put-back
    ("touched by nothing", "if (act.kind == NXP_ACT_SPLIT || act.kind == NXP_ACT_APPLET) s->assign_touched = 1;", ""),
    ("touched by a merge", "if (act.kind == NXP_ACT_SPLIT || act.kind == NXP_ACT_APPLET) s->assign_touched = 1;", "if (act.kind != NXP_ACT_NONE) s->assign_touched = 1;"),
    ("restore untouched", "if (!s->assign_touched || max_ops <= 0) return 0;", "if (max_ops <= 0) return 0;"),
    ("restore no merge", "n = nxp_add_op(ops, n, max_ops, NXP_OP_MERGE, l, r);", ""),
    ("restore right with right", "!(dev[r].style & NXP_STYLE_JOYRIGHT)) continue;", "!(dev[r].style & NXP_STYLE_JOYLEFT)) continue;"),
    ("restore reuses a right", "if (used[r] || !nxp_single", "if (!nxp_single"),
    ("restore half merge", "if (n + 3 > max_ops) return n;", ""),
    ("restore lone singles kept", "if (!used[d] && nxp_single(dev[d].style)) used[d] = 1, n =", "if (0) used[d] = 1, n ="),
    ("split ids forgotten", "if (act.kind == NXP_ACT_SPLIT && act.a < NXP_PADS) s->split_ids |= 1u << act.a;", ""),
    ("split ids not put back", "if (!used[d] && (s->split_ids >> d & 1)) n =", "if (0) n ="),
    ("add op past the room", "if (n < max_ops) ops[n].kind", "if (1) ops[n].kind"),
    # words, synth
    ("players 5 ok", "return v[0] >= '1' && v[0] <= '4'", "return v[0] >= '1' && v[0] <= '5'"),
    ("players long ok", "if (!v || !v[0] || v[1]) return 1;", "if (!v || !v[0]) return 1;"),
    ("synth no A", "if (ms % 1000 < 150) out->buttons |= NXP_A;", ""),
    ("synth no left", "else if (phase >= 2000 && phase < 3800) out->lx = -NXP_STICK_MAX;", ""),
    ("synth longer right", "if (phase < 1800) out->lx", "if (phase < 1900) out->lx"),
    # the libnx glue (test_nxplayers_glue.c)
    ("glue: no hold type saved", "h->hold_saved_ok = R_SUCCEEDED(hidGetNpadJoyHoldType(&h->hold_saved));", "h->hold_saved_ok = 0;"),
    ("glue: not horizontal", "hidSetNpadJoyHoldType(HidNpadJoyHoldType_Horizontal);", "hidSetNpadJoyHoldType(HidNpadJoyHoldType_Vertical);"),
    ("glue: no atexit host", "        g_nxp_exit_host = h;\n", "\n"),
    ("glue: rotate word inverted", "nxp_init(&h->core, max_players, !(rot && rot[0] == '0'));", "nxp_init(&h->core, max_players, rot && rot[0] == '0');"),
    ("glue: synth start ignored", "h->synth_start_ms = at ? (uint64_t)strtoul(at, 0, 10) * 1000ull : 0;", "h->synth_start_ms = 0;"),
    ("glue: polls after the stop", "if (!h->started || __atomic_load_n(&h->stopped, __ATOMIC_SEQ_CST)) return none;", "if (!h->started) return none;"),
    ("glue: acts after the stop", "    if (__atomic_load_n(&h->stopped, __ATOMIC_SEQ_CST)) {\n        __atomic_store_n(&h->acting, 0", "    if (0) {\n        __atomic_store_n(&h->acting, 0"),
    ("glue: acting stuck", "    __atomic_store_n(&h->acting, 0, __ATOMIC_SEQ_CST);\n    snprintf(line", "    snprintf(line"),
    ("glue: merge skips dual", "rc = hidSetNpadJoyAssignmentModeDual(nxp_npad_id(act.a));\n", "rc = 0;\n"),
    ("glue: merge on failure", "if (R_SUCCEEDED(rc)) rc = hidMergeSingleJoyAsDualJoy", "rc = hidMergeSingleJoyAsDualJoy"),
    ("glue: handheld id wrong", "return d == NXP_HANDHELD ? HidNpadIdType_Handheld : (HidNpadIdType)d;", "return (HidNpadIdType)d;"),
    ("glue: applet resets on failure", "if (R_SUCCEEDED(rc)) nxp_reset_slots(&h->core);", "nxp_reset_slots(&h->core);"),
    ("glue: applet min 0", "arg.hdr.player_count_min = (s8)(live < h->core.max_players ? live + 1 : h->core.max_players);", "(void)live;"),
    ("glue: applet max default", "arg.hdr.player_count_max = (s8)h->core.max_players;", ""),
    ("glue: stop twice", "if (__atomic_exchange_n(&h->stopped, 1, __ATOMIC_SEQ_CST)) {", "if (0) {"),
    ("glue: stop no wait for act", "i < 200 && __atomic_load_n(&h->acting, __ATOMIC_SEQ_CST); i++)", "i < 0; i++)"),
    ("glue: stop no hold back", "const Result hold_rc = h->hold_saved_ok ? hidSetNpadJoyHoldType(h->hold_saved) : 0;", "const Result hold_rc = 0;"),
    ("glue: stop merges as dual", "? hidMergeSingleJoyAsDualJoy((HidNpadIdType)ops[i].a, (HidNpadIdType)ops[i].b)", "? hidSetNpadJoyAssignmentModeDual((HidNpadIdType)ops[i].a)"),
    ("glue: stop failures not counted", "if (R_FAILED(rc)) failed++;", ""),
    ("glue: stop done never set", "    __atomic_store_n(&h->stop_done, 1, __ATOMIC_SEQ_CST);\n}", "}"),
    ("glue: synth never", "if (h->synth && now - h->start_ms >= h->synth_start_ms)", "if (0)"),
    # USER 12-30 HW: Joy-Cons taken off split by themselves
    ("no auto split", "act.kind = NXP_ACT_SPLIT, act.a = d;\n            snprintf(line, sizeof line, \"[players] P%d: %s, Joy-Cons", "act.kind = NXP_ACT_NONE, act.a = d;\n            snprintf(line, sizeof line, \"[players] P%d: %s, Joy-Cons"),
    ("auto split at once", "nxp_held_ms(s->slot_since[i] + 1, now_ms) < wait_ms", "0"),
    ("auto split every poll", "            s->auto_off[d] = 1;  // asked once", "            (void)0;  // asked once"),
    ("auto split without room", "s->auto_split && free_slot && !quiet", "s->auto_split && !quiet"),
    ("auto split in the quiet", "s->auto_split && free_slot && !quiet", "s->auto_split && free_slot"),
    ("auto split whatever the word", "s->auto_split && free_slot", "free_slot"),
    ("auto split of any style", "dev[d].style != NXP_STYLE_JOYDUAL ||\n", "!dev[d].style ||\n"),
    ("hand merge auto split again", "            s->auto_off[merge_left] = 1;", "            (void)0;"),
    ("applet pairs split", "for (int d = 0; d < NXP_PADS; d++) s->auto_off[d] = 1;", "(void)0;"),
    ("auto split word ignored", "h->core.auto_split = !(autosplit && autosplit[0] == '0');", "h->core.auto_split = 1;"),
    ("auto split off by default", "h->core.auto_split = !(autosplit && autosplit[0] == '0');", "h->core.auto_split = autosplit && autosplit[0] == '1';"),
    ("glue: HW style bits kept", "dev[d].style = padGetStyleSet(p) & NXP_STYLES;", "dev[d].style = padGetStyleSet(p);"),
    ("SL + SR not logged", "\"[players] %s: SL + SR seen (%s)\"", "\"[players] %s: SL+SR (%s)\""),
    ("applet chord not logged", "\"[players] %s: L + R + Minus seen (%s)\"", "\"[players] %s: chord (%s)\""),
    ("glue: call not named", "call = \"hidSetNpadJoyAssignmentModeSingleByDefault\";", "call = \"?\";"),
    # review round 2
    ("grip merge never", "if (grip_left >= 0 && grip_right >= 0 && (merge_left < 0", "if (0 && grip_left >= 0 && grip_right >= 0 && (merge_left < 0"),
    ("grip merge at once", "!quiet && nxp_held_ms(s->grip_since[d], now_ms) >= kNxpMergeMs", "!quiet"),
    ("grip merge repeats", "s->grip_fired[grip_left] = s->grip_fired[grip_right] = 1;", ";"),
    ("grip merge either button", "((x->style & NXP_STYLE_JOYLEFT) && (x->buttons & (NXP_L | NXP_ZL)))", "((x->style & NXP_STYLE_JOYLEFT) && (x->buttons & (NXP_L | NXP_ZL | NXP_R)))"),
    ("applet keeps old absences", "    memset(s->gone_since, 0, sizeof s->gone_since);", ""),
    ("merge leaves held buttons to the game", "            s->swallow[merge_left] = s->swallow[merge_right] = 1;", ""),
    # 12-30 HW: Joy-Cons held back while handheld is there
    ("no hold back", "if (nxp_held_ms(s->held_back[d], now_ms) < kNxpSwapMs) continue;", ";"),
    ("held back for ever", "if (nxp_held_ms(s->held_back[d], now_ms) < kNxpSwapMs) continue;", "continue;"),
    ("hold back without handheld", "            if (handheld_live) {\n                if (!s->held_back[d])", "            {\n                if (!s->held_back[d])"),
    ("hold back with a handheld of this poll", "&& s->slot_since[k2] < now_ms;", ";"),
    ("held back counts as waiting", "s->prev_style[d] != 0 && !was_held, now_ms);", "s->prev_style[d] != 0, now_ms);"),
    ("hold back singles too", "&& dev[d].style == NXP_STYLE_JOYDUAL && !own", "&& (dev[d].style & NXP_JOYS) && !own"),
    ("blip re-arms auto split", "nxp_held_ms(s->gone_since[d], now_ms) >= kNxpGoneMs", "1"),
    ("never re-armed", "if (s->gone_since[d] && nxp_held_ms(s->gone_since[d], now_ms) >= kNxpGoneMs) s->auto_off[d] = 0;", ";"),
    ("single applet with a stick click", " && !(d->buttons & (NXP_STICKL | NXP_STICKR));", ";"),
    ("split into a sleeper's slot", "if (nxp_open(s, i, -1, 1, now_ms)) free_slot = 1;", "if (!s->slot_live[i]) free_slot = 1;"),
    ("held back counts from the bind", "if (d < NXP_PADS && s->held_back[d]) s->slot_since[i] = s->held_back[d] - 1, s->held_back[d] = 0;", "if (d < NXP_PADS) s->held_back[d] = 0;"),
    ("returning held back", "own |= s->slot_dev[k2] == d && !s->slot_live[k2];", ";"),
]


def run(header, test, workdir):
    """the core tests and the glue tests (fake libnx): 'fail' when either fails"""
    exe = os.path.join(workdir, "t")
    glue = os.path.join(os.path.dirname(test), "test_nxplayers_glue.c")
    for source in (test, glue):
        if not os.path.exists(source):
            continue
        r = subprocess.run(["cc", "-std=c99", "-I", os.path.dirname(header), "-I", os.path.join(os.path.dirname(test), "nxfake"),
                            source, "-o", exe, "-lm"], capture_output=True, text=True)
        if r.returncode:
            return "build"
        if subprocess.run([exe], capture_output=True).returncode != 0:
            return "fail"
    return "pass"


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
        shutil.copy(os.path.join(os.path.dirname(test), "test_nxplayers_glue.c"), os.path.join(tmp, "test_nxplayers_glue.c"))
        shutil.copytree(os.path.join(os.path.dirname(test), "nxfake"), os.path.join(tmp, "nxfake"))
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
