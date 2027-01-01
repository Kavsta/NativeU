// SPDX-License-Identifier: MPL-2.0
// Host tests of nxplayers.h's libnx glue (nxp_host_start / poll / act / stop) against a fake libnx (nxfake/switch.h):
// the HID calls and their order, the words, the gestures' system calls, the applet and its return, and the exit's
// put-back (assignment modes, hold type). Kept identical in swhd-base (tools/swhdbase/test_nxplayers_glue.c) and NativeU
// (backends/wii/test/c/test_nxplayers_glue.c). Built as C and as C++:
//   cc -std=c99 -I<dir of nxplayers.h> -I<dir>/nxfake test_nxplayers_glue.c -o t && ./t
#define _POSIX_C_SOURCE 200112L
#define __SWITCH__ 1
#define NXPLAYERS_IMPLEMENTATION
#include "nxplayers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail, g_checks;
static void check(int ok, const char* what) {
    g_checks++;
    if (!ok) g_fail++, printf("FAIL: %s\n", what);
}
static char g_log[64][160];
static int g_lines;
static void logger(void* user, const char* line) {
    (void)user;
    if (g_lines < 64) snprintf(g_log[g_lines++], sizeof g_log[0], "%s", line);
}
static int logged(const char* part) {
    for (int i = 0; i < g_lines; i++)
        if (strstr(g_log[i], part)) return 1;
    return 0;
}
static int called(const char* part) { return strstr(nxfake_calls(), part) != 0; }
static void at_ms(uint64_t ms) { nxfake.now_ns = ms * 1000000ull; }
static void fresh(void) {
    nxfake_reset();
    g_lines = 0;
    unsetenv("NX_JOY_ROTATE"), unsetenv("NX_JOY_AUTOSPLIT"), unsetenv("NX_P2_SYNTH"), unsetenv("NX_P2_SYNTH_START_S");
}
static void npad(int id, uint32_t style, uint64_t buttons) {
    NxfakeNpad* n = &nxfake.npad[id == NXP_HANDHELD ? 8 : id];
    n->style = style, n->buttons = buttons;
}

static void test_start(void) {
    NxpHost h;
    memset(&h, 0, sizeof h);
    fresh();
    nxfake.hold = HidNpadJoyHoldType_Vertical;
    nxp_host_start(&h, 3);
    check(!strncmp(nxfake_calls(), "padConfigureInput(3,0x1f);hidGetNpadJoyHoldType;hidSetNpadJoyHoldType(1)", 72),
          "start: players + styles configured, the old hold type read, then horizontal");
    check(nxfake.hold == HidNpadJoyHoldType_Horizontal && h.hold_saved_ok && h.hold_saved == HidNpadJoyHoldType_Vertical,
          "start: the old hold type kept for the exit");
    check(h.started && !h.stopped && h.core.max_players == 3 && h.core.rotate_single && !h.synth, "start: defaults");
    for (int i = 0; i < NXP_PADS; i++) check(h.pads[i].mask == (1ull << i), "start: one PadState per npad id");
    check(h.pads[NXP_HANDHELD].mask == (1ull << HidNpadIdType_Handheld), "start: the handheld PadState");
    check(g_nxp_exit_host == &h, "start: the exit's host registered (atexit)");
    NxpHost h2;
    memset(&h2, 0, sizeof h2);
    nxp_host_start(&h2, 2);
    check(g_nxp_exit_host == &h, "a second start: atexit keeps the first host (registered once)");
    // the words
    fresh();
    setenv("NX_JOY_ROTATE", "0", 1), setenv("NX_P2_SYNTH", "1", 1), setenv("NX_P2_SYNTH_START_S", "30", 1);
    nxfake.hold_get_fails = 1;
    nxp_host_start(&h2, 9);
    check(!h2.core.rotate_single && h2.synth && h2.synth_start_ms == 30000, "words: rotate off, synth from 30 s");
    check(h2.core.max_players == 4 && called("padConfigureInput(4,"), "start: players clamped to 4 before HID hears it");
    check(!h2.hold_saved_ok, "start: an unreadable hold type is not kept");
    fresh();
    setenv("NX_JOY_ROTATE", "1", 1), setenv("NX_P2_SYNTH", "0", 1);
    nxp_host_start(&h2, 2);
    check(h2.core.rotate_single && !h2.synth && h2.synth_start_ms == 0, "words: rotate 1, synth 0");
}

static void test_poll(void) {
    NxpHost h;
    memset(&h, 0, sizeof h);
    fresh();
    NxpAction a = nxp_host_poll(&h, logger, 0);
    check(a.kind == NXP_ACT_NONE && nxfake.calls == 0, "poll before start: nothing read");
    nxp_host_start(&h, 4);
    npad(NXP_HANDHELD, NXP_STYLE_HANDHELD, NXP_A);
    npad(0, NXP_STYLE_FULLKEY, NXP_B);
    nxfake.npad[0].sticks[0].x = 32767;
    npad(5, NXP_STYLE_JOYRIGHT, NXP_X);
    at_ms(2000);
    a = nxp_host_poll(&h, logger, 0);
    check(a.kind == NXP_ACT_NONE, "poll: nothing asked");
    check(h.core.players[0].device == NXP_HANDHELD && h.core.players[0].buttons == NXP_A, "poll: handheld P1, its A");
    check(h.core.players[1].device == 0 && h.core.players[1].buttons == NXP_B && h.core.players[1].lx > 0.99f,
          "poll: No1's Pro P2, its B and stick");
    check(h.core.players[2].device == 5 && h.core.players[2].single && h.core.players[2].buttons == NXP_A,
          "poll: No6's single right Joy-Con P3, sideways (X = A)");
    check(logged("P3: No6, single Joy-Con (R), sideways"), "poll: the log line");
    // the scripted P2 from its start time on
    fresh();
    setenv("NX_P2_SYNTH", "1", 1), setenv("NX_P2_SYNTH_START_S", "2", 1);
    at_ms(10000);
    nxp_host_start(&h, 2);
    npad(NXP_HANDHELD, NXP_STYLE_HANDHELD, 0);
    at_ms(11500);
    nxp_host_poll(&h, logger, 0);
    check(!h.core.players[1].connected, "synth: not before its start");
    at_ms(12000);
    nxp_host_poll(&h, logger, 0);
    check(h.core.players[1].device == NXP_SYNTH && (h.core.players[1].buttons & NXP_A) && h.core.players[1].lx > 0.99f,
          "synth: P2 at its start, t0 = right + A");
    at_ms(12500);
    nxp_host_poll(&h, logger, 0);
    check(!(h.core.players[1].buttons & NXP_A) && h.core.players[1].lx > 0.99f, "synth: its time from its start (0.5 s)");
}

static void test_split_merge(void) {
    NxpHost h;
    memset(&h, 0, sizeof h);
    fresh();
    nxp_host_start(&h, 4);
    npad(0, NXP_STYLE_JOYDUAL, 0);
    at_ms(5000);
    nxp_host_poll(&h, logger, 0);
    npad(0, NXP_STYLE_JOYDUAL, NXP_LEFT_SL | NXP_LEFT_SR);
    nxp_host_poll(&h, logger, 0);
    at_ms(5500);
    NxpAction a = nxp_host_poll(&h, logger, 0);
    check(a.kind == NXP_ACT_SPLIT && a.a == 0, "split asked");
    nxfake.calls = 0;
    nxp_host_act(&h, a, logger, 0);
    check(!strcmp(nxfake_calls(), "hidSetNpadJoyAssignmentModeSingleByDefault(0)"), "split: one call, on its id");
    check(logged("action 1: rc 0x0"), "split: rc logged");
    at_ms(5520);
    nxp_host_poll(&h, logger, 0);
    check(h.core.players[0].device == 0 && h.core.players[0].single && h.core.players[1].device == 1 &&
              h.core.players[1].single,
          "after the split: the left Joy-Con P1, the right one P2");
    // merge back: both SL + SR 1.5 s (after the quiet)
    npad(0, NXP_STYLE_JOYLEFT, NXP_LEFT_SL | NXP_LEFT_SR);
    npad(1, NXP_STYLE_JOYRIGHT, NXP_RIGHT_SL | NXP_RIGHT_SR);
    at_ms(7100);
    nxp_host_poll(&h, logger, 0);
    at_ms(8700);
    a = nxp_host_poll(&h, logger, 0);
    check(a.kind == NXP_ACT_MERGE && a.a == 0 && a.b == 1, "merge asked");
    nxfake.calls = 0;
    nxp_host_act(&h, a, logger, 0);
    check(!strcmp(nxfake_calls(),
                  "hidSetNpadJoyAssignmentModeDual(0);hidSetNpadJoyAssignmentModeDual(1);hidMergeSingleJoyAsDualJoy(0,1)"),
          "merge: both dual, then merged, in that order");
    at_ms(8720);
    nxp_host_poll(&h, logger, 0);
    check(h.core.players[0].device == 0 && !h.core.players[0].single && h.core.players[0].style == NXP_STYLE_JOYDUAL &&
              !h.core.players[1].connected,
          "after the merge: one pair P1 again, P2 waits");
    // a failing step stops the merge there
    nxfake.calls = 0;
    snprintf(nxfake.fail_call, sizeof nxfake.fail_call, "hidSetNpadJoyAssignmentModeDual");
    nxfake.fail_rc = 0xCAFE;
    NxpAction m = {NXP_ACT_MERGE, 2, 3};
    g_lines = 0;
    nxp_host_act(&h, m, logger, 0);
    check(!strcmp(nxfake_calls(), "hidSetNpadJoyAssignmentModeDual(2)"), "merge: stops at the first failure");
    check(logged("action 2: rc 0xcafe"), "merge: the failure logged");
    // the handheld id for HID is 0x20, not 8
    nxfake.calls = 0;
    NxpAction hs = {NXP_ACT_SPLIT, NXP_HANDHELD, -1};
    nxp_host_act(&h, hs, logger, 0);
    check(!strcmp(nxfake_calls(), "hidSetNpadJoyAssignmentModeSingleByDefault(32)"), "device 8 = HidNpadIdType_Handheld");
    nxfake.calls = 0;
    NxpAction none = {NXP_ACT_NONE, -1, -1};
    nxp_host_act(&h, none, logger, 0);
    check(nxfake.calls == 0, "no action: no call");
}

static void applet_swaps(void) {  // the player puts the Pro Controller first in the applet
    NxfakeNpad t = nxfake.npad[0];
    nxfake.npad[0] = nxfake.npad[1], nxfake.npad[1] = t;
}
static void test_applet(void) {
    NxpHost h;
    memset(&h, 0, sizeof h);
    fresh();
    nxp_host_start(&h, 3);
    npad(0, NXP_STYLE_JOYDUAL, 0);
    npad(1, NXP_STYLE_FULLKEY, 0);
    at_ms(3000);
    nxp_host_poll(&h, logger, 0);
    check(h.core.players[0].device == 0 && h.core.players[1].device == 1, "before the applet: pair P1, Pro P2");
    npad(1, NXP_STYLE_FULLKEY, NXP_L | NXP_R | NXP_MINUS);
    nxp_host_poll(&h, logger, 0);
    at_ms(4000);
    NxpAction a = nxp_host_poll(&h, logger, 0);
    check(a.kind == NXP_ACT_APPLET && a.a == 1, "applet asked from the Pro");
    nxfake.applet = applet_swaps;
    nxfake.calls = 0;
    nxp_host_act(&h, a, logger, 0);
    check(!strcmp(nxfake_calls(), "hidLaShowControllerSupport(min 3, max 3)"),
          "applet: shown once, for our player count, asking for one more than the 2 there (libnx: shown only when needed)");
    check(h.core.slot_dev[0] == -1 && h.core.slot_dev[1] == -1 && h.core.assign_touched, "applet: slots forgotten");
    npad(0, NXP_STYLE_FULLKEY, 0);
    at_ms(4100);
    nxp_host_poll(&h, logger, 0);
    check(h.core.players[0].device == 0 && h.core.players[0].style == NXP_STYLE_FULLKEY &&
              h.core.players[1].device == 1 && h.core.players[1].style == NXP_STYLE_JOYDUAL,
          "after the applet: the system's new order (Pro P1, pair P2)");
    // a failed or cancelled applet keeps the slots
    snprintf(nxfake.fail_call, sizeof nxfake.fail_call, "hidLaShowControllerSupport");
    nxfake.fail_rc = 0x2A2;
    NxpAction again = {NXP_ACT_APPLET, 0, -1};
    nxp_host_act(&h, again, logger, 0);
    check(h.core.slot_dev[0] == 0 && h.core.slot_dev[1] == 1, "applet failed: slots kept");
}

static void test_stop(void) {
    NxpHost h;
    memset(&h, 0, sizeof h);
    fresh();
    nxp_host_stop(&h, logger, 0);
    nxp_host_stop(0, logger, 0);
    check(nxfake.calls == 0 && !h.stopped, "stop before start: nothing");
    // nothing touched: only the hold type goes back
    nxfake.hold = HidNpadJoyHoldType_Vertical;
    nxp_host_start(&h, 4);
    npad(0, NXP_STYLE_JOYLEFT, 0);  // a single the player made before the game: left as it is
    npad(1, NXP_STYLE_JOYRIGHT, 0);
    nxfake.calls = 0;
    nxp_host_stop(&h, logger, 0);
    check(!called("Dual") && !called("Merge"), "stop, nothing split: assignments untouched");
    check(called("hidSetNpadJoyHoldType(0)") && nxfake.hold == HidNpadJoyHoldType_Vertical, "stop: the hold type back");
    check(!called("padUpdate") && called("hidGetNpadStyleSet(0)") && called("hidGetNpadStyleSet(7)") &&
              !called("hidGetNpadStyleSet(32)"),
          "stop: styles from HID's shared memory (No1..No8), not the input thread's PadStates");
    check(logged("exit: 0 assignment change(s) put back (0 failed), hold type put back"), "stop: logged");
    nxfake.calls = 0;
    nxp_host_stop(&h, logger, 0);
    check(nxfake.calls == 0, "stop: once");
    npad(5, NXP_STYLE_FULLKEY, NXP_L | NXP_R | NXP_MINUS);
    NxpAction a = nxp_host_poll(&h, logger, 0);
    at_ms(9000);
    a = nxp_host_poll(&h, logger, 0);
    int bound = 0;
    for (int i = 0; i < 4; i++) bound |= h.core.players[i].device == 5;
    check(a.kind == NXP_ACT_NONE && nxfake.calls == 0 && !bound, "poll after the stop: nothing read, nothing bound or asked");
    NxpAction s = {NXP_ACT_SPLIT, 0, -1};
    nxp_host_act(&h, s, logger, 0);
    check(nxfake.calls == 0, "act after the stop: nothing (no split after the put-back)");
    // after a split: the two singles merged back, a third single on its own back to dual
    memset(&h, 0, sizeof h);
    fresh();
    nxfake.hold = HidNpadJoyHoldType_Vertical;
    nxp_host_start(&h, 4);
    npad(2, NXP_STYLE_JOYDUAL, 0);
    at_ms(1000);
    nxp_host_poll(&h, logger, 0);
    npad(2, NXP_STYLE_JOYDUAL, NXP_RIGHT_SL | NXP_RIGHT_SR);
    nxp_host_poll(&h, logger, 0);
    at_ms(1600);
    a = nxp_host_poll(&h, logger, 0);
    nxp_host_act(&h, a, logger, 0);
    check(nxfake.npad[2].style == NXP_STYLE_JOYLEFT && nxfake.npad[0].style == NXP_STYLE_JOYRIGHT, "split done (fake)");
    npad(4, NXP_STYLE_JOYLEFT, 0);  // someone else's single left Joy-Con
    nxfake.calls = 0;
    g_lines = 0;
    nxp_host_stop(&h, logger, 0);
    const char* c = nxfake_calls();
    const char* merge = strstr(c, "hidSetNpadJoyAssignmentModeDual(2);hidSetNpadJoyAssignmentModeDual(0);"
                                  "hidMergeSingleJoyAsDualJoy(2,0)");
    const char* lone = strstr(c, "hidSetNpadJoyAssignmentModeDual(4)");
    const char* hold = strstr(c, "hidSetNpadJoyHoldType(0)");
    check(merge && lone && hold && merge < lone && lone < hold, "stop after a split: merge, the lone single dual, hold last");
    check(logged("exit: 4 assignment change(s) put back (0 failed)"), "stop after a split: logged");
    // failures are counted, every step still tried; an unknown hold type is left alone
    memset(&h, 0, sizeof h);
    fresh();
    nxfake.hold_get_fails = 1;
    nxp_host_start(&h, 2);
    h.core.assign_touched = 1;
    npad(3, NXP_STYLE_JOYRIGHT, 0);
    snprintf(nxfake.fail_call, sizeof nxfake.fail_call, "hidSetNpadJoyAssignmentModeDual");
    nxfake.fail_rc = 1;
    nxfake.calls = 0;
    nxp_host_stop(&h, logger, 0);
    check(called("hidSetNpadJoyAssignmentModeDual(3)") && !called("hidSetNpadJoyHoldType"),
          "stop: hold type not read at the start = not written");
    check(logged("1 assignment change(s) put back (1 failed), hold type unknown, left"), "stop: failure counted");
    // the atexit entry stops the registered host
    NxpHost* saved = g_nxp_exit_host;
    NxpHost h3;
    memset(&h3, 0, sizeof h3);
    fresh();
    nxp_host_start(&h3, 2);
    g_nxp_exit_host = &h3;
    nxp_host_atexit();
    check(h3.stopped, "atexit: the registered host stopped");
    g_nxp_exit_host = 0;
    nxp_host_atexit();
    check(1, "atexit without a host: nothing");
    g_nxp_exit_host = saved;
}

static NxpHost* g_other;
static void other_thread_finishes_stop(void) { __atomic_store_n(&g_other->stop_done, 1, __ATOMIC_SEQ_CST); }
static void other_thread_finishes_act(void) { __atomic_store_n(&g_other->acting, 0, __ATOMIC_SEQ_CST); }
// review 12-30: two stops at once, a stop while an action is under way, the applet's minimum
static void test_stop_races(void) {
    NxpHost h;
    memset(&h, 0, sizeof h);
    fresh();
    nxp_host_start(&h, 4);
    // a second caller while the first puts back: it waits for the first to finish, makes no HID call itself
    __atomic_store_n(&h.stopped, 1, __ATOMIC_SEQ_CST);  // the first caller is inside
    g_other = &h;
    nxfake.on_sleep = other_thread_finishes_stop;
    nxfake.calls = 0;
    nxp_host_stop(&h, logger, 0);
    check(nxfake.calls == 0 && nxfake.sleeps == 1, "a second stop: waits for the first one's put-back, no HID call");
    nxfake.on_sleep = 0;
    nxfake.sleeps = 0;
    h.stop_done = 0;
    nxp_host_stop(&h, logger, 0);
    check(nxfake.sleeps == 200 && nxfake.calls == 0, "a second stop: gives up after 2 s if the first never ends");
    // a stop while a split is under way: it waits for the action, then puts back what the split did
    memset(&h, 0, sizeof h);
    fresh();
    nxp_host_start(&h, 4);
    h.core.assign_touched = 1;
    __atomic_store_n(&h.acting, 1, __ATOMIC_SEQ_CST);
    nxfake.on_sleep = other_thread_finishes_act;
    npad(0, NXP_STYLE_JOYLEFT, 0), npad(1, NXP_STYLE_JOYRIGHT, 0);
    nxfake.calls = 0;
    nxp_host_stop(&h, logger, 0);
    check(nxfake.sleeps == 1 && called("hidMergeSingleJoyAsDualJoy(0,1)") && h.stop_done, "stop: waits for the action, then the put-back");
    nxfake.on_sleep = 0;
    // an action asked after the stop began: skipped, acting left clear
    nxfake.calls = 0;
    NxpAction s = {NXP_ACT_SPLIT, 2, -1};
    nxp_host_act(&h, s, logger, 0);
    check(nxfake.calls == 0 && !h.acting, "an action after the stop: skipped");
    // an action not stopped clears acting when done
    memset(&h, 0, sizeof h);
    fresh();
    nxp_host_start(&h, 2);
    nxp_host_act(&h, s, logger, 0);
    check(!h.acting && called("SingleByDefault(2)"), "an action: acting clear after it");
    // the applet with every player there asks for all of them (min = max)
    npad(0, NXP_STYLE_FULLKEY, 0), npad(1, NXP_STYLE_FULLKEY, 0);
    at_ms(3000);
    nxp_host_poll(&h, logger, 0);
    NxpAction ap = {NXP_ACT_APPLET, 0, -1};
    nxp_host_act(&h, ap, logger, 0);
    check(nxfake.applet_min == 2, "applet: every slot taken: min = max");
    nxp_host_poll(&h, logger, 0);
    memset(&h, 0, sizeof h);
    fresh();
    nxp_host_start(&h, 4);
    nxp_host_act(&h, ap, logger, 0);
    check(nxfake.applet_min == 1, "applet: nobody there: min 1");
}

// USER 12-30 playtest, end to end through HID: started handheld, Joy-Cons taken off -> two players by themselves.
// Real HW style sets carry libnx's NpadSystemExt / NpadSystem bits as well: the same with them.
static void test_user_detach_glue(void) {
    for (int hwbits = 0; hwbits < 2; hwbits++) {
        const uint32_t sys = hwbits ? (1u << 29) | (1u << 30) : 0;
        NxpHost h;
        memset(&h, 0, sizeof h);
        fresh();
        nxp_host_start(&h, 4);
        check(h.core.auto_split, "NX_JOY_AUTOSPLIT unset: on");
        npad(NXP_HANDHELD, NXP_STYLE_HANDHELD | sys, 0);
        at_ms(1000);
        nxp_host_poll(&h, logger, 0);
        check(h.core.players[0].device == NXP_HANDHELD, "launched handheld: P1");
        npad(NXP_HANDHELD, 0, 0), npad(0, NXP_STYLE_JOYDUAL | sys, 0);  // the style set changes on No1, read every poll
        at_ms(9000);
        NxpAction a = nxp_host_poll(&h, logger, 0);
        check(a.kind == NXP_ACT_NONE && h.core.players[0].device == 0, "taken off: the pair seen on No1 at the next poll");
        at_ms(9300);
        a = nxp_host_poll(&h, logger, 0);
        check(a.kind == NXP_ACT_SPLIT && a.a == 0, hwbits ? "auto split with HW's system style bits" : "auto split");
        nxfake.calls = 0;
        nxp_host_act(&h, a, logger, 0);
        check(!strcmp(nxfake_calls(), "hidSetNpadJoyAssignmentModeSingleByDefault(0)"), "taken off: single assignment asked of HID");
        check(logged("action 1: rc 0x0 (hidSetNpadJoyAssignmentModeSingleByDefault, No1)"), "the assignment call logged");
        nxfake.npad[0].style |= sys, nxfake.npad[1].style |= sys;
        at_ms(9320);
        nxp_host_poll(&h, logger, 0);
        int live = 0;
        for (int i = 0; i < 4; i++) live += h.core.players[i].connected;
        check(live == 2 && h.core.players[0].single && h.core.players[1].single && h.core.players[1].device == 1,
              "two players sideways, exactly two");
        npad(0, NXP_STYLE_JOYLEFT | sys, NXP_DOWN);
        at_ms(9340);
        nxp_host_poll(&h, logger, 0);
        check(h.core.players[0].buttons == NXP_A && !h.core.players[1].buttons, "No1's press: P1 alone");
        nxfake.calls = 0;
        nxp_host_stop(&h, logger, 0);
        check(called("hidMergeSingleJoyAsDualJoy(0,1)"), "the exit merges them back");
    }
    NxpHost h;
    memset(&h, 0, sizeof h);
    fresh();
    setenv("NX_JOY_AUTOSPLIT", "0", 1);
    nxp_host_start(&h, 4);
    unsetenv("NX_JOY_AUTOSPLIT");
    check(!h.core.auto_split, "NX_JOY_AUTOSPLIT=0: off");
}

int main(void) {
    test_start();
    test_poll();
    test_split_merge();
    test_applet();
    test_stop();
    test_stop_races();
    test_user_detach_glue();
    g_nxp_exit_host = 0;  // the hosts above were on the stack: the real atexit must not touch them
    printf("nxplayers glue: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
