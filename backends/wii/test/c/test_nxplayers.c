// SPDX-License-Identifier: MPL-2.0
// Host unit tests of nxplayers.h (the shared Switch player assignment), synthetic samples only (a fake HID layer:
// NxpDevice arrays). Kept identical in swhd-base (tools/swhdbase/test_nxplayers.c) and NativeU
// (backends/wii/test/c/test_nxplayers.c). Built as C and as C++:
//   cc  -std=c99   -I<dir of nxplayers.h> test_nxplayers.c -o t && ./t
//   c++ -x c++ -std=c++17 -I<dir> test_nxplayers.c -o t && ./t
#define NXPLAYERS_IMPLEMENTATION
#include "nxplayers.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int g_fail, g_checks;
static void check(int ok, const char* what) {
    g_checks++;
    if (!ok) g_fail++, printf("FAIL: %s\n", what);
}
static int near(float a, float b) { return fabsf(a - b) < 1e-4f; }

static char g_log[1024][160];
static int g_lines;
static void logger(void* user, const char* line) {
    (void)user;
    if (g_lines < 1024) snprintf(g_log[g_lines++], sizeof g_log[0], "%s", line);
}
static int logged(const char* part) {
    for (int i = 0; i < g_lines; i++)
        if (strstr(g_log[i], part)) return 1;
    return 0;
}

static NxpDevice dev[NXP_DEVICES];
static void clear(void) { memset(dev, 0, sizeof dev); }
static NxpAction poll_at(Nxp* s, uint64_t ms) { return nxp_update(s, dev, ms, logger, 0); }

static void test_words(void) {
    check(nxp_players_word(0) == 1, "word: unset = 1");
    check(nxp_players_word("") == 1, "word: empty = 1");
    check(nxp_players_word("2") == 2, "word: 2");
    check(nxp_players_word("4") == 4, "word: 4");
    check(nxp_players_word("5") == 1, "word: 5 refused");
    check(nxp_players_word("0") == 1, "word: 0 refused");
    check(nxp_players_word("22") == 1, "word: long refused");
    Nxp s;
    nxp_init(&s, 9, 1);
    check(s.max_players == NXP_MAX_PLAYERS, "init clamps players high");
    nxp_init(&s, 0, 1);
    check(s.max_players == 1, "init clamps players low");
    check(s.slot_dev[0] == -1 && s.players[0].device == -1, "init: no slot bound");
}

static void test_full_styles(void) {
    NxpPlayer p;
    NxpDevice d;
    memset(&d, 0, sizeof d);
    nxp_normalize(&d, 1, &p);
    check(!p.connected && p.device == -1, "no style = not connected");
    const uint32_t styles[] = {NXP_STYLE_FULLKEY, NXP_STYLE_HANDHELD, NXP_STYLE_JOYDUAL,
                               NXP_STYLE_JOYDUAL | NXP_STYLE_JOYLEFT | NXP_STYLE_JOYRIGHT};
    for (int i = 0; i < 4; i++) {
        d.style = styles[i];
        d.buttons = NXP_A | NXP_ZR | NXP_DOWN | NXP_LEFT_SL | (1ull << 16);  // + an SL and a stick pseudo-button
        d.lx = NXP_STICK_MAX, d.ly = -NXP_STICK_MAX / 2, d.rx = -NXP_STICK_MAX, d.ry = NXP_STICK_MAX;
        nxp_normalize(&d, 1, &p);
        check(p.connected && !p.single, "full style: not single");
        check(p.buttons == (NXP_A | NXP_ZR | NXP_DOWN), "full style: buttons as they are, SL / pseudo-buttons dropped");
        check(near(p.lx, 1) && near(p.ly, -0.5f) && near(p.rx, -1) && near(p.ry, 1), "full style: sticks as they are");
    }
    d.style = NXP_STYLE_FULLKEY;
    d.lx = -40000;
    nxp_normalize(&d, 1, &p);
    check(near(p.lx, -1), "stick clamped");
}

static void test_single_left(void) {
    NxpDevice d;
    NxpPlayer p;
    memset(&d, 0, sizeof d);
    d.style = NXP_STYLE_JOYLEFT;
    const struct { uint64_t in, out; const char* what; } cases[] = {
        {NXP_DOWN, NXP_A, "left: Down = A"},     {NXP_LEFT, NXP_B, "left: Left = B"},
        {NXP_RIGHT, NXP_X, "left: Right = X"},   {NXP_UP, NXP_Y, "left: Up = Y"},
        {NXP_LEFT_SL, NXP_L, "left: SL = L"},    {NXP_LEFT_SR, NXP_R, "left: SR = R"},
        {NXP_MINUS, NXP_PLUS, "left: Minus = Plus"}, {NXP_STICKL, NXP_MINUS, "left: stick click = Minus"},
        {NXP_L | NXP_ZL, 0, "left: L / ZL (rail side, not held) = nothing"},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        d.buttons = cases[i].in;
        nxp_normalize(&d, 1, &p);
        check(p.single && p.buttons == cases[i].out, cases[i].what);
    }
    d.buttons = 0;
    d.lx = NXP_STICK_MAX, d.ly = 0;  // pushed toward the rail = away from the player
    nxp_normalize(&d, 1, &p);
    check(near(p.lx, 0) && near(p.ly, 1), "left: stick toward the rail = up");
    d.lx = 0, d.ly = NXP_STICK_MAX;  // the Joy-Con's own up = the player's left
    nxp_normalize(&d, 1, &p);
    check(near(p.lx, -1) && near(p.ly, 0), "left: stick Joy-Con-up = left");
    d.rx = NXP_STICK_MAX, d.lx = d.ly = 0;
    nxp_normalize(&d, 1, &p);
    check(near(p.lx, 0) && near(p.ly, 0) && near(p.rx, 0), "left: the right stick is ignored");
}

static void test_single_right(void) {
    NxpDevice d;
    NxpPlayer p;
    memset(&d, 0, sizeof d);
    d.style = NXP_STYLE_JOYRIGHT;
    const struct { uint64_t in, out; const char* what; } cases[] = {
        {NXP_X, NXP_A, "right: X = A"},          {NXP_A, NXP_B, "right: A = B"},
        {NXP_Y, NXP_X, "right: Y = X"},          {NXP_B, NXP_Y, "right: B = Y"},
        {NXP_RIGHT_SL, NXP_L, "right: SL = L"},  {NXP_RIGHT_SR, NXP_R, "right: SR = R"},
        {NXP_PLUS, NXP_PLUS, "right: Plus = Plus"}, {NXP_STICKR, NXP_MINUS, "right: stick click = Minus"},
        {NXP_R | NXP_ZR, 0, "right: R / ZR = nothing"},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        d.buttons = cases[i].in;
        nxp_normalize(&d, 1, &p);
        check(p.single && p.buttons == cases[i].out, cases[i].what);
    }
    d.buttons = 0;
    d.rx = -NXP_STICK_MAX, d.ry = 0;  // toward the rail (the Joy-Con's left) = away from the player
    nxp_normalize(&d, 1, &p);
    check(near(p.lx, 0) && near(p.ly, 1), "right: stick toward the rail = up");
    d.rx = 0, d.ry = NXP_STICK_MAX;  // the Joy-Con's own up = the player's right
    nxp_normalize(&d, 1, &p);
    check(near(p.lx, 1) && near(p.ly, 0), "right: stick Joy-Con-up = right");
    check(near(p.rx, 0) && near(p.ry, 0), "right: lands on the left stick");
}

static void test_no_rotate(void) {
    NxpDevice d;
    NxpPlayer p;
    memset(&d, 0, sizeof d);
    d.style = NXP_STYLE_JOYLEFT;
    d.buttons = NXP_DOWN | NXP_LEFT_SL;
    d.lx = NXP_STICK_MAX;
    nxp_normalize(&d, 0, &p);
    check(p.buttons == (NXP_DOWN | NXP_L), "rotate off: buttons raw, SL = L");
    check(near(p.lx, 1) && near(p.ly, 0), "rotate off: stick raw");
    d.style = NXP_STYLE_JOYRIGHT;
    d.buttons = NXP_X | NXP_RIGHT_SR;
    d.rx = NXP_STICK_MAX, d.lx = 0;
    nxp_normalize(&d, 0, &p);
    check(p.buttons == (NXP_X | NXP_R), "rotate off right: raw, SR = R");
    check(near(p.lx, 1), "rotate off right: its stick on the left one");
}

// the USER's 12-30 cases
static void test_slots(void) {
    Nxp s;
    nxp_init(&s, 4, 1);
    g_lines = 0;
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    dev[0].style = NXP_STYLE_FULLKEY;  // a Pro Controller the system put on No1 while handheld is player 1
    poll_at(&s, 10);
    check(s.players[0].device == NXP_HANDHELD, "handheld + Pro: handheld is P1");
    check(s.players[1].device == 0 && s.players[1].connected, "handheld + Pro: the Pro Controller is P2 (not merged)");
    check(logged("P2: No1, Pro Controller"), "the log names P2's style");

    // detach the Joy-Cons: handheld leaves, a pair on No2 arrives -> still P1
    dev[NXP_HANDHELD].style = 0;
    dev[1].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 20);
    check(s.players[0].device == 1 && s.players[0].connected, "detached pair keeps P1");
    check(s.players[1].device == 0, "Pro stays P2");
    // split: the pair's No2 turns into the left one, the right one comes on No3
    dev[1].style = NXP_STYLE_JOYLEFT;
    dev[2].style = NXP_STYLE_JOYRIGHT;
    poll_at(&s, 30);
    check(s.players[0].device == 1 && s.players[0].single, "split: P1 keeps the left Joy-Con, sideways");
    check(s.players[2].device == 2 && s.players[2].single, "split: the right Joy-Con is P3");
    check(logged("now single Joy-Con (L)"), "style change logged");
    // the Pro Controller leaves and comes back: same slot, even with a slot free below
    dev[0].style = 0;
    poll_at(&s, 40);
    check(!s.players[1].connected && s.slot_dev[1] == 0, "Pro gone: P2 empty, kept");
    check(logged("disconnected"), "disconnect logged");
    dev[3].style = NXP_STYLE_FULLKEY;  // another controller arrives meanwhile: a never-used slot
    poll_at(&s, 50);
    check(s.players[3].device == 3, "a new controller takes the never-used P4, not P2");
    dev[0].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 60);
    check(s.players[1].device == 0 && s.players[1].connected, "Pro back: P2 again");
    // all full: a fifth controller waits
    dev[4].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 70);
    check(logged("all 4 players are taken"), "fifth controller: logged, not bound");
    for (int i = 0; i < 4; i++) check(s.players[i].device != 4, "fifth controller: no slot");
    // P4 leaves: the waiting controller takes the free slot
    dev[3].style = 0;
    poll_at(&s, 80);
    check(!s.players[3].connected, "a waiting controller does not take a slot freed just now (its owner may be back)");
    poll_at(&s, 5079);
    check(!s.players[3].connected, "...not before 5 s");
    poll_at(&s, 5080);
    check(s.players[3].device == 4, "a waiting controller takes a slot free for 5 s");
}

static void test_reattach(void) {
    Nxp s;
    nxp_init(&s, 3, 1);
    clear();
    dev[0].style = NXP_STYLE_JOYDUAL;  // TV: Joy-Cons in the grip
    dev[1].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 1);
    check(s.players[0].device == 0 && s.players[1].device == 1, "pair P1, Pro P2");
    dev[0].style = 0;  // put back on the console
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 2);
    check(s.players[0].device == NXP_HANDHELD, "reattached Joy-Cons: handheld keeps P1");
    check(s.players[1].device == 1, "Pro keeps P2");
    check(!s.players[2].connected, "P3 still free");
    // two leave, the later one's controller comes back first: its own slot, not the lowest free one
    dev[2].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 3);
    check(s.players[2].device == 2, "third controller P3");
    dev[1].style = dev[2].style = 0;
    poll_at(&s, 4);
    dev[2].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 5);
    check(s.players[2].device == 2 && s.players[2].connected && !s.players[1].connected, "returns to its own slot P3");
    // single player build: one slot only
    nxp_init(&s, 1, 1);
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    dev[0].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 1);
    check(s.players[0].device == NXP_HANDHELD, "1 player: handheld");
}

static void test_gestures(void) {
    Nxp s;
    nxp_init(&s, 4, 1);
    clear();
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 1000);
    dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    NxpAction a = poll_at(&s, 1100);
    check(a.kind == NXP_ACT_NONE, "split: not at once");
    a = poll_at(&s, 1500);
    check(a.kind == NXP_ACT_NONE, "split: not before 0.5 s");
    a = poll_at(&s, 1600);
    check(a.kind == NXP_ACT_SPLIT && a.a == 0, "split after 0.5 s of SL + SR");
    a = poll_at(&s, 3300);
    check(a.kind == NXP_ACT_NONE, "split: once a hold, also after the quiet");
    dev[0].buttons = 0;
    poll_at(&s, 3350);
    dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    poll_at(&s, 3400);
    a = poll_at(&s, 3950);
    check(a.kind == NXP_ACT_SPLIT, "a new hold after the quiet splits again");
    dev[0].buttons = 0;
    poll_at(&s, 4000);
    dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    poll_at(&s, 4100);
    a = poll_at(&s, 4700);
    check(a.kind == NXP_ACT_NONE, "no split within 1.5 s of the last");
    dev[0].buttons = NXP_RIGHT_SL;  // let go, then the right one's
    poll_at(&s, 5600);
    dev[0].buttons = NXP_RIGHT_SL | NXP_RIGHT_SR;
    poll_at(&s, 5700);
    a = poll_at(&s, 6300);
    check(a.kind == NXP_ACT_SPLIT, "split from the right Joy-Con's SL + SR");
    dev[0].buttons = 0;
    poll_at(&s, 7900);
    dev[0].buttons = NXP_LEFT_SL | NXP_RIGHT_SR;  // one of each: not the gesture
    poll_at(&s, 8000);
    a = poll_at(&s, 9000);
    check(a.kind == NXP_ACT_NONE, "SL of one + SR of the other: nothing");
    // full controllers never split
    clear();
    nxp_init(&s, 4, 1);
    dev[0].style = NXP_STYLE_FULLKEY;
    dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    poll_at(&s, 1);
    a = poll_at(&s, 900);
    check(a.kind == NXP_ACT_NONE, "Pro: no split");
    // 1 player: no gestures
    clear();
    nxp_init(&s, 1, 1);
    dev[0].style = NXP_STYLE_JOYDUAL;
    dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    poll_at(&s, 1);
    a = poll_at(&s, 900);
    check(a.kind == NXP_ACT_NONE, "1 player: no split");
    dev[0].style = NXP_STYLE_FULLKEY, dev[0].buttons = NXP_L | NXP_R | NXP_MINUS;
    poll_at(&s, 1000);
    a = poll_at(&s, 2500);
    check(a.kind == NXP_ACT_NONE, "1 player: no applet");
    // merge: a left and a right single, both SL + SR
    clear();
    nxp_init(&s, 4, 1);
    dev[0].style = NXP_STYLE_JOYLEFT;
    dev[1].style = NXP_STYLE_JOYRIGHT;
    dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    poll_at(&s, 10);
    a = poll_at(&s, 700);
    check(a.kind == NXP_ACT_NONE, "merge needs both");
    dev[1].buttons = NXP_RIGHT_SL | NXP_RIGHT_SR;
    poll_at(&s, 800);
    a = poll_at(&s, 1400);
    check(a.kind == NXP_ACT_NONE, "merge: not after 0.6 s (two shoulders held in a game)");
    a = poll_at(&s, 1600);
    check(a.kind == NXP_ACT_NONE, "merge: not while only one has held 1.5 s");
    a = poll_at(&s, 2400);
    check(a.kind == NXP_ACT_MERGE && a.a == 0 && a.b == 1, "merge: left + right after 1.5 s");
    // quiet after a merge: the pair that comes back with SL + SR still held does not split at once
    dev[1].style = 0, dev[1].buttons = 0;
    dev[0].style = NXP_STYLE_JOYDUAL, dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    poll_at(&s, 2450);
    a = poll_at(&s, 3200);
    check(a.kind == NXP_ACT_NONE, "no split within the quiet after a merge");
    // applet: L + R + Minus 1 s on a full controller
    clear();
    nxp_init(&s, 4, 1);
    dev[0].style = NXP_STYLE_FULLKEY;
    dev[0].buttons = NXP_L | NXP_R | NXP_MINUS;
    poll_at(&s, 100);
    a = poll_at(&s, 1000);
    check(a.kind == NXP_ACT_NONE, "applet: not before 1 s");
    a = poll_at(&s, 1100);
    check(a.kind == NXP_ACT_APPLET && a.a == 0, "applet after 1 s of L + R + Minus");
    a = poll_at(&s, 3000);
    check(a.kind == NXP_ACT_NONE, "applet once a hold");
    dev[0].buttons = 0;
    poll_at(&s, 3050);
    dev[0].buttons = NXP_L | NXP_R;
    poll_at(&s, 3100);
    a = poll_at(&s, 5000);
    check(a.kind == NXP_ACT_NONE, "L + R alone: no applet");
    // applet on a single Joy-Con: SL + SR + Minus, never a merge
    clear();
    nxp_init(&s, 4, 1);
    dev[0].style = NXP_STYLE_JOYLEFT;
    dev[1].style = NXP_STYLE_JOYRIGHT;
    dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR | NXP_MINUS;
    dev[1].buttons = NXP_RIGHT_SL | NXP_RIGHT_SR;
    poll_at(&s, 100);
    a = poll_at(&s, 1200);
    check(a.kind == NXP_ACT_APPLET && a.a == 0, "single Joy-Con applet chord");
    // applet from the attached Joy-Cons (handheld)
    clear();
    nxp_init(&s, 4, 1);
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    dev[NXP_HANDHELD].buttons = NXP_L | NXP_R | NXP_MINUS;
    poll_at(&s, 100);
    a = poll_at(&s, 1200);
    check(a.kind == NXP_ACT_APPLET && a.a == NXP_HANDHELD, "handheld applet chord");
    // no split when every slot is taken
    clear();
    nxp_init(&s, 2, 1);
    dev[0].style = NXP_STYLE_JOYDUAL;
    dev[1].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 10);
    dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    poll_at(&s, 20);
    a = poll_at(&s, 700);
    check(a.kind == NXP_ACT_NONE && logged("no split"), "no split without a free slot");
    // reset after the applet: slots rebuilt in the system's new order
    nxp_reset_slots(&s);
    check(s.slot_dev[0] == -1 && !s.players[0].connected, "reset clears the slots");
    dev[0].buttons = 0;
    dev[1].style = NXP_STYLE_FULLKEY, dev[0].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 800);
    check(s.players[0].device == 0 && s.players[1].device == 1, "after a reset: No1 P1, No2 P2");
}

// review 12-30: P1 is never left empty; the same id with another kind of controller; the detach race
static void test_p1_kept(void) {
    Nxp s;
    nxp_init(&s, 2, 1);
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 1);
    dev[NXP_HANDHELD].style = 0;  // docked, Joy-Cons stay on the console; a Pro Controller picked up
    dev[0].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 2);
    check(s.players[0].device == 0 && s.players[0].connected, "docked + Pro: the Pro is P1 (not the never-used P2)");
    // P1 handheld, P2 a Pro on No1; the Pro powers off, then the Joy-Cons come off onto No1
    nxp_init(&s, 4, 1);
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    dev[0].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 1);
    dev[0].style = 0;
    poll_at(&s, 2);
    dev[NXP_HANDHELD].style = 0;
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 3);
    check(s.players[0].device == 0 && s.players[0].connected, "Joy-Cons on the Pro's old id stay P1");
    check(!s.players[1].connected, "P2 waits for its Pro");
    // the race: the pair shows on No1 one poll before handheld goes
    nxp_init(&s, 4, 1);
    g_lines = 0;
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 1000);
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 1100);
    check(!s.players[1].connected, "race: the pair is held back while handheld is there (no P2 that comes and goes)");
    dev[NXP_HANDHELD].style = 0;
    poll_at(&s, 1200);
    check(s.players[0].device == 0 && s.players[0].connected && !s.players[1].connected, "race: the pair is P1 straight away");
    check(logged("P1: No1, Joy-Con pair") && !logged("moves back"), "race: logged, never a P2");
    // a real second controller arriving just before handheld goes is NOT moved (not a Joy-Con style)
    nxp_init(&s, 4, 1);
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 1000);
    dev[0].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 1100);
    dev[NXP_HANDHELD].style = 0;
    poll_at(&s, 1200);
    check(s.players[1].device == 0 && s.players[1].connected, "race: a Pro stays P2");
    // an old pair (bound long ago) is not moved when handheld goes
    nxp_init(&s, 4, 1);
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 1000);
    dev[NXP_HANDHELD].style = 0;
    poll_at(&s, 5000);
    check(s.players[1].device == 0, "an old pair is not moved");
    // detach continuity off slot 1: P1 a Pro, P2 handheld; the Pro leaves, then P2 takes the Joy-Cons off
    nxp_init(&s, 4, 1);
    clear();
    dev[0].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 1);
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 2);
    check(s.players[1].device == NXP_HANDHELD, "handheld P2");
    dev[0].style = 0;
    poll_at(&s, 3);
    dev[NXP_HANDHELD].style = 0;
    dev[1].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 5000);
    check(s.players[1].device == 1 && s.players[1].connected && !s.players[0].connected, "P2's Joy-Cons stay P2");
    // and put back: handheld is P2 again (P1 still free)
    dev[1].style = 0;
    poll_at(&s, 6000);
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 9000);
    check(s.players[1].device == NXP_HANDHELD && !s.players[0].connected, "P2's Joy-Cons put back stay P2");
    // the same id with another kind of controller: not its old slot
    nxp_init(&s, 4, 1);
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    dev[0].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 1);
    dev[0].style = 0;
    poll_at(&s, 2);
    dev[0].style = NXP_STYLE_JOYRIGHT;  // someone else's single Joy-Con lands on No1
    poll_at(&s, 3);

    check(s.players[2].device == 0 && !s.players[1].connected, "another kind on the same id: a new slot, P2 waits");
}

static void test_synth(void) {
    NxpDevice d;
    nxp_synth(0, &d);
    check(d.style == NXP_STYLE_FULLKEY && (d.buttons & NXP_A) && d.lx == NXP_STICK_MAX, "synth: t0 right + A");
    nxp_synth(500, &d);
    check(!(d.buttons & NXP_A) && d.lx == NXP_STICK_MAX, "synth: 0.5 s right, no A");
    nxp_synth(1900, &d);
    check(d.lx == 0, "synth: pause");
    nxp_synth(2500, &d);
    check(d.lx == -NXP_STICK_MAX, "synth: left");
    nxp_synth(3050, &d);
    check(d.buttons & NXP_A, "synth: A every second");
    Nxp s;
    nxp_init(&s, 2, 1);
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 1);
    nxp_synth(0, &dev[NXP_SYNTH]);
    poll_at(&s, 2);
    check(s.players[0].device == NXP_HANDHELD && s.players[1].device == NXP_SYNTH && s.players[1].connected,
          "synth joins as P2");
    check(s.players[1].buttons & NXP_A, "synth P2's A reaches the player");
}

// ---- 12-30 test expansion (nxinput-tests-1230)
static int live_dev(const Nxp* s, int slot) { return s->slot_live[slot] ? s->slot_dev[slot] : -1; }

// every style transition the console makes, one after the other, with P2 and P3 present throughout
static void test_transitions(void) {
    Nxp s;
    nxp_init(&s, 4, 1);
    clear();
    g_lines = 0;
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    dev[1].style = NXP_STYLE_FULLKEY;
    dev[2].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 1000);
    check(live_dev(&s, 0) == NXP_HANDHELD && live_dev(&s, 1) == 1 && live_dev(&s, 2) == 2, "start: handheld P1, Pro P2, pair P3");
    for (int round = 0; round < 3; round++) {  // detach / attach again and again: P1 stays P1, nobody else moves
        const uint64_t t = 2000 + (uint64_t)round * 4000;
        dev[NXP_HANDHELD].style = 0, dev[0].style = NXP_STYLE_JOYDUAL;
        poll_at(&s, t);
        check(live_dev(&s, 0) == 0 && live_dev(&s, 1) == 1 && live_dev(&s, 2) == 2, "detach: the pair keeps P1");
        dev[0].style = 0, dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
        poll_at(&s, t + 2000);
        check(live_dev(&s, 0) == NXP_HANDHELD && live_dev(&s, 1) == 1 && live_dev(&s, 2) == 2, "attach: handheld P1 again");
    }
    // the system splits P3's pair: its id keeps the left one, the right one comes on No1 (free): P3 left, the right P4
    dev[2].style = NXP_STYLE_JOYLEFT, dev[0].style = NXP_STYLE_JOYRIGHT;
    poll_at(&s, 20000);
    check(live_dev(&s, 2) == 2 && s.players[2].single && live_dev(&s, 3) == 0 && s.players[3].single,
          "split: P3 keeps the left Joy-Con, the right one is P4");
    // re-joined: the left id is a pair again, the right id goes: P4 waits for it, P3 a pair again
    dev[2].style = NXP_STYLE_JOYDUAL, dev[0].style = 0;
    poll_at(&s, 21000);
    check(live_dev(&s, 2) == 2 && !s.players[2].single && !s.players[3].connected && s.slot_dev[3] == 0,
          "re-joined: P3 a pair, P4 empty and kept");
    // a Pro Controller paired mid-game while P4 waits: its own id is new, the waiting slot is the only one left
    dev[5].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 22000);
    check(live_dev(&s, 3) == 5, "a Pro paired mid-game takes the free P4");
    // everybody leaves and comes back in another order: each its own slot
    dev[NXP_HANDHELD].style = dev[1].style = dev[2].style = dev[5].style = 0;
    poll_at(&s, 30000);
    for (int i = 0; i < 4; i++) check(!s.players[i].connected, "all gone: every slot empty");
    dev[5].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 31000);
    dev[2].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 31100);
    dev[1].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 31200);
    check(live_dev(&s, 3) == 5 && live_dev(&s, 2) == 2 && live_dev(&s, 1) == 1 && !s.players[0].connected,
          "back in another order: each its own slot (not newcomers: P1 waits for its own)");
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 31300);
    check(live_dev(&s, 0) == NXP_HANDHELD, "the old P1 (handheld) back: P1");
    dev[NXP_HANDHELD].style = 0;
    poll_at(&s, 40000);
    dev[7].style = NXP_STYLE_FULLKEY;  // a newcomer while P1 is empty: P1 (never left empty for a newcomer)
    poll_at(&s, 45000);
    check(live_dev(&s, 0) == 7, "a newcomer while P1 waits: P1");
    for (int i = 0; i < 4; i++)
        for (int j = i + 1; j < 4; j++) check(live_dev(&s, i) != live_dev(&s, j), "no device in two slots");
}

// handheld <-> docked, a pair reconnecting much later must not steal P1's handheld slot (fix 12-30)
static void test_dock(void) {
    Nxp s;
    nxp_init(&s, 4, 1);
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    dev[1].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 1000);
    dev[NXP_HANDHELD].style = 0;  // docked: the Joy-Cons on the console are gone (not a detach)
    poll_at(&s, 5000);
    check(!s.players[0].connected && live_dev(&s, 1) == 1, "docked: P1 waits, P2 stays");
    dev[1].style = 0;  // P2's pair drops (battery) and comes back a minute later on its id
    poll_at(&s, 60000);
    dev[1].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 70000);
    check(live_dev(&s, 1) == 1 && !s.players[0].connected, "P2's pair back: P2 again, not P1's old handheld slot");
    // P1 picks up its Joy-Cons from the dock much later: they show as a pair on a new id: P1 (the old continuity)
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 90000);
    check(live_dev(&s, 0) == 0, "P1's Joy-Cons picked up later: P1");
    // undocked: handheld back while the pair is P1: the pair leaves at once, handheld is P1
    dev[0].style = 0, dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 95000);
    check(live_dev(&s, 0) == NXP_HANDHELD && live_dev(&s, 1) == 1, "undocked: handheld P1, P2 unchanged");
    // docked, a Pro picked up: P1; undocked again: handheld becomes another player, the Pro keeps P1
    dev[NXP_HANDHELD].style = 0;
    poll_at(&s, 100000);
    dev[3].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 103000);
    check(live_dev(&s, 0) == 3, "docked + a Pro: the Pro is P1");
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 110000);
    check(live_dev(&s, 0) == 3 && live_dev(&s, 2) == NXP_HANDHELD, "undocked with the Pro on: handheld the next never-used");
    // a recent swap still wins over an own slot of the same id (the detach that lands on an id P2 once had)
    nxp_init(&s, 4, 1);
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 1000);
    dev[0].style = 0;  // P2's pair (No1) leaves
    poll_at(&s, 20000);
    dev[NXP_HANDHELD].style = 0;  // P1 detaches; the system puts the pair on No1
    poll_at(&s, 30000);
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 30400);
    check(live_dev(&s, 0) == 0 && !s.players[1].connected, "detach onto P2's old id within 1 s: still P1");
}

// four players, eight controllers: the rest wait, each logged once, and fill slots as they free
static void test_crowd(void) {
    Nxp s;
    nxp_init(&s, 4, 1);
    clear();
    g_lines = 0;
    for (int i = 0; i < 8; i++) dev[i].style = NXP_STYLE_FULLKEY;
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 10);
    check(live_dev(&s, 0) == NXP_HANDHELD && live_dev(&s, 1) == 0 && live_dev(&s, 2) == 1 && live_dev(&s, 3) == 2,
          "crowd: handheld, No1, No2, No3");
    int waits = 0;
    for (int i = 0; i < g_lines; i++)
        if (strstr(g_log[i], "all 4 players are taken")) waits++;
    check(waits == 5, "crowd: each of the 5 waiting controllers logged once");
    poll_at(&s, 20);
    poll_at(&s, 30);
    int again = 0;
    for (int i = 0; i < g_lines; i++)
        if (strstr(g_log[i], "all 4 players are taken")) again++;
    check(again == waits, "crowd: not logged again on later polls");
    dev[1].style = 0;  // P3 asleep a moment: nobody waiting takes its slot, it comes back to it
    poll_at(&s, 40);
    check(!s.players[2].connected, "crowd: P3's slot kept a moment for it");
    dev[1].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 50);
    check(live_dev(&s, 2) == 1, "crowd: P3 back in its slot");
    dev[1].style = 0;  // P3 gone for good: the first waiting one (No4) takes its slot after 5 s
    poll_at(&s, 100);
    poll_at(&s, 5100);
    check(live_dev(&s, 2) == 3, "crowd: No4 takes the slot free for 5 s");
    dev[1].style = NXP_STYLE_FULLKEY;  // No2 back now: no slot
    poll_at(&s, 5200);
    for (int i = 0; i < 4; i++) check(live_dev(&s, i) != 1, "crowd: No2 back late finds every slot taken");
    for (int n = 2; n <= 3; n++) {
        nxp_init(&s, n, 1);
        poll_at(&s, 60);
        int bound = 0;
        for (int i = 0; i < NXP_MAX_PLAYERS; i++) bound += s.players[i].connected;
        check(bound == n && !s.players[n].connected, "max players honoured");
    }
}

// the sideways mapping, exhaustively: every input bit of each single Joy-Con, combinations, the other Joy-Con's bits
static void test_sideways_all_bits(void) {
    NxpDevice d;
    NxpPlayer p;
    memset(&d, 0, sizeof d);
    uint64_t kLeftOut[64] = {0}, kRightOut[64] = {0};
    kLeftOut[12] = NXP_B, kLeftOut[13] = NXP_Y, kLeftOut[14] = NXP_X, kLeftOut[15] = NXP_A;
    kLeftOut[24] = NXP_L, kLeftOut[25] = NXP_R, kLeftOut[11] = NXP_PLUS, kLeftOut[4] = NXP_MINUS;
    kRightOut[2] = NXP_A, kRightOut[0] = NXP_B, kRightOut[3] = NXP_X, kRightOut[1] = NXP_Y;
    kRightOut[26] = NXP_L, kRightOut[27] = NXP_R, kRightOut[10] = NXP_PLUS, kRightOut[5] = NXP_MINUS;
    uint64_t all = 0;
    int ok_l = 1, ok_r = 1;
    for (int b = 0; b < 64; b++) {
        d.style = NXP_STYLE_JOYLEFT, d.buttons = 1ull << b;
        nxp_normalize(&d, 1, &p);
        ok_l &= p.buttons == kLeftOut[b];
        d.style = NXP_STYLE_JOYRIGHT;
        nxp_normalize(&d, 1, &p);
        ok_r &= p.buttons == kRightOut[b];
        all |= kLeftOut[b];
    }
    check(ok_l, "left single: each of the 64 input bits maps as SDL2's table (or to nothing)");
    check(ok_r, "right single: each of the 64 input bits maps as SDL2's table (or to nothing)");
    d.style = NXP_STYLE_JOYLEFT, d.buttons = ~0ull;
    nxp_normalize(&d, 1, &p);
    check(p.buttons == all && (p.buttons & ~NXP_FULL_BUTTONS) == 0, "left: everything held = the union, full bits only");
    d.buttons = NXP_DOWN | NXP_UP | NXP_LEFT_SR;
    nxp_normalize(&d, 1, &p);
    check(p.buttons == (NXP_A | NXP_Y | NXP_R), "left: a chord maps bit by bit");
    d.style = NXP_STYLE_JOYRIGHT, d.buttons = NXP_LEFT_SL | NXP_LEFT_SR | NXP_MINUS;
    nxp_normalize(&d, 1, &p);
    check(p.buttons == 0, "right: the left Joy-Con's SL / SR / Minus bits mean nothing");
    d.style = NXP_STYLE_JOYLEFT, d.buttons = NXP_RIGHT_SL | NXP_RIGHT_SR | NXP_PLUS;
    nxp_normalize(&d, 1, &p);
    check(p.buttons == 0, "left: the right Joy-Con's SL / SR / Plus bits mean nothing");
    d.buttons = NXP_RIGHT_SL | NXP_LEFT_SR | NXP_A;
    nxp_normalize(&d, 0, &p);
    check(p.buttons == (NXP_L | NXP_R | NXP_A), "unturned: SL = L, SR = R from either bit, A as is");
    d.style = NXP_STYLE_JOYLEFT | NXP_STYLE_JOYRIGHT, d.buttons = NXP_DOWN;
    nxp_normalize(&d, 1, &p);
    check(p.single && p.buttons == NXP_A, "both single bits: read as the left one");
    d.style = NXP_STYLE_HANDHELD | NXP_STYLE_JOYLEFT, d.buttons = NXP_DOWN;
    nxp_normalize(&d, 1, &p);
    check(!p.single && p.buttons == NXP_DOWN, "handheld + a single bit: a full controller");
    check(!strcmp(nxp_style_name(1u << 7), "other") && !strcmp(nxp_style_name(0), "none"), "style names: other / none");
    check(!strcmp(nxp_style_name(NXP_STYLE_HANDHELD | NXP_STYLE_FULLKEY), "handheld (Joy-Cons attached)"),
          "style names: handheld first");
}

// the stick turned in every quadrant (and the axes, the diagonals), no deadzone of ours (the game's own applies)
static void test_sideways_sticks(void) {
    static const int32_t kV[] = {-NXP_STICK_MAX, -20000, -1200, -1, 0, 1, 1200, 20000, NXP_STICK_MAX};
    const int n = (int)(sizeof kV / sizeof *kV);
    NxpDevice d;
    NxpPlayer p;
    int ok_l = 1, ok_r = 1, ok_full = 1, ok_unturned = 1;
    memset(&d, 0, sizeof d);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++) {
            const float x = kV[i] / (float)NXP_STICK_MAX, y = kV[j] / (float)NXP_STICK_MAX;
            d.style = NXP_STYLE_JOYLEFT, d.lx = kV[i], d.ly = kV[j], d.rx = 999, d.ry = -999;
            nxp_normalize(&d, 1, &p);  // left Joy-Con: (x, y) -> (-y, x)
            ok_l &= near(p.lx, -y) && near(p.ly, x) && near(p.rx, 0) && near(p.ry, 0);
            d.style = NXP_STYLE_JOYRIGHT, d.rx = kV[i], d.ry = kV[j], d.lx = 999, d.ly = -999;
            nxp_normalize(&d, 1, &p);  // right Joy-Con: (x, y) -> (y, -x)
            ok_r &= near(p.lx, y) && near(p.ly, -x) && near(p.rx, 0) && near(p.ry, 0);
            nxp_normalize(&d, 0, &p);
            ok_unturned &= near(p.lx, x) && near(p.ly, y);
            d.style = NXP_STYLE_FULLKEY, d.lx = kV[i], d.ly = kV[j], d.rx = kV[j], d.ry = kV[i];
            nxp_normalize(&d, 1, &p);
            ok_full &= near(p.lx, x) && near(p.ly, y) && near(p.rx, y) && near(p.ry, x);
        }
    check(ok_l, "left Joy-Con stick: (x, y) -> (-y, x) in every quadrant, small values kept (no deadzone here)");
    check(ok_r, "right Joy-Con stick: (x, y) -> (y, -x) in every quadrant");
    check(ok_unturned, "unturned: the Joy-Con's own stick as it is");
    check(ok_full, "full controllers: both sticks as they are");
    d.style = NXP_STYLE_JOYLEFT, d.lx = 23170, d.ly = 23170;
    nxp_normalize(&d, 1, &p);
    check(p.lx < 0 && p.ly > 0 && near(p.lx, -p.ly), "left: up-right on the Joy-Con = up-left for the player");
    d.lx = -32768, d.ly = 0;
    nxp_normalize(&d, 1, &p);
    check(p.ly == -1.0f, "left: -32768 clamped to -1");
}

static NxpAction hold_for(Nxp* s, int d, uint32_t style, uint64_t buttons, uint64_t from, uint64_t to) {
    dev[d].style = style, dev[d].buttons = buttons;
    poll_at(s, from);
    return poll_at(s, to);
}
// the timing edges: 0.49 / 0.5 / 0.51 s, 1.49 / 1.5 / 1.51 s, 0.99 / 1 / 1.01 s, a release mid-gesture, two at once
static void test_gesture_edges(void) {
    Nxp s;
    static const struct { uint64_t ms; int fires; } kSplit[] = {{490, 0}, {499, 0}, {500, 1}, {510, 1}};
    for (unsigned k = 0; k < sizeof kSplit / sizeof *kSplit; k++) {
        nxp_init(&s, 4, 1);
        clear();
        NxpAction a = hold_for(&s, 0, NXP_STYLE_JOYDUAL, NXP_LEFT_SL | NXP_LEFT_SR, 5000, 5000 + kSplit[k].ms);
        check((a.kind == NXP_ACT_SPLIT) == kSplit[k].fires, "split at exactly 0.5 s (0.49 / 0.499 no, 0.5 / 0.51 yes)");
    }
    static const struct { uint64_t ms; int fires; } kApplet[] = {{990, 0}, {999, 0}, {1000, 1}, {1010, 1}};
    for (unsigned k = 0; k < sizeof kApplet / sizeof *kApplet; k++) {
        nxp_init(&s, 4, 1);
        clear();
        NxpAction a = hold_for(&s, NXP_HANDHELD, NXP_STYLE_HANDHELD, NXP_L | NXP_R | NXP_MINUS, 5000, 5000 + kApplet[k].ms);
        check((a.kind == NXP_ACT_APPLET) == kApplet[k].fires, "applet (handheld L + R + Minus) at exactly 1 s");
    }
    static const struct { uint64_t ms; int fires; } kMerge[] = {{1490, 0}, {1499, 0}, {1500, 1}, {1510, 1}};
    for (unsigned k = 0; k < sizeof kMerge / sizeof *kMerge; k++) {
        nxp_init(&s, 4, 1);
        clear();
        dev[1].style = NXP_STYLE_JOYRIGHT, dev[1].buttons = NXP_RIGHT_SL | NXP_RIGHT_SR;
        NxpAction a = hold_for(&s, 0, NXP_STYLE_JOYLEFT, NXP_LEFT_SL | NXP_LEFT_SR, 5000, 5000 + kMerge[k].ms);
        check((a.kind == NXP_ACT_MERGE) == kMerge[k].fires, "merge at exactly 1.5 s of both");
    }
    // a hold from the clock's 0 is timed from 0 (it once fired at once)
    nxp_init(&s, 4, 1);
    clear();
    NxpAction a = hold_for(&s, 0, NXP_STYLE_JOYDUAL, NXP_LEFT_SL | NXP_LEFT_SR, 0, 0);
    check(a.kind == NXP_ACT_NONE, "a hold at time 0: not at once");
    a = poll_at(&s, 499);
    check(a.kind == NXP_ACT_NONE, "a hold from time 0: not at 0.499 s");
    a = poll_at(&s, 500);
    check(a.kind == NXP_ACT_SPLIT, "a hold from time 0: at 0.5 s");
    nxp_init(&s, 4, 1);
    clear();
    a = hold_for(&s, 0, NXP_STYLE_FULLKEY, NXP_L | NXP_R | NXP_MINUS, 0, 0);
    check(a.kind == NXP_ACT_NONE, "applet from time 0: not at once");
    check(poll_at(&s, 999).kind == NXP_ACT_NONE, "applet from time 0: not at 0.999 s");
    check(poll_at(&s, 1000).kind == NXP_ACT_APPLET, "applet from time 0: at 1 s");
    // the clock going back (a bad tick) never fires a gesture
    nxp_init(&s, 4, 1);
    clear();
    hold_for(&s, 0, NXP_STYLE_JOYDUAL, NXP_LEFT_SL | NXP_LEFT_SR, 9000, 9000);
    check(poll_at(&s, 100).kind == NXP_ACT_NONE, "a clock that goes back: no gesture");
    // let go mid-gesture: the timer starts again
    nxp_init(&s, 4, 1);
    clear();
    hold_for(&s, 0, NXP_STYLE_JOYDUAL, NXP_LEFT_SL | NXP_LEFT_SR, 1000, 1400);
    dev[0].buttons = NXP_LEFT_SL;  // SR let go
    poll_at(&s, 1450);
    dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    poll_at(&s, 1460);
    check(poll_at(&s, 1600).kind == NXP_ACT_NONE, "released mid-split: no split at the old time");
    check(poll_at(&s, 1959).kind == NXP_ACT_NONE, "released mid-split: not before 0.5 s of the new hold");
    check(poll_at(&s, 1960).kind == NXP_ACT_SPLIT, "released mid-split: 0.5 s from the new hold");
    nxp_init(&s, 4, 1);
    clear();
    hold_for(&s, 0, NXP_STYLE_FULLKEY, NXP_L | NXP_R | NXP_MINUS, 1000, 1900);
    dev[0].buttons = NXP_L | NXP_R;  // Minus let go
    poll_at(&s, 1950);
    dev[0].buttons = NXP_L | NXP_R | NXP_MINUS;
    poll_at(&s, 2000);
    check(poll_at(&s, 2999).kind == NXP_ACT_NONE, "released mid-applet: not at the old time");
    check(poll_at(&s, 3000).kind == NXP_ACT_APPLET, "released mid-applet: 1 s from the new hold");
    // a merge where one leaves mid-hold: its timer starts again on its return
    nxp_init(&s, 4, 1);
    clear();
    dev[1].style = NXP_STYLE_JOYRIGHT, dev[1].buttons = NXP_RIGHT_SL | NXP_RIGHT_SR;
    hold_for(&s, 0, NXP_STYLE_JOYLEFT, NXP_LEFT_SL | NXP_LEFT_SR, 1000, 2000);
    dev[1].style = 0;
    poll_at(&s, 2200);
    dev[1].style = NXP_STYLE_JOYRIGHT;
    poll_at(&s, 2300);
    check(poll_at(&s, 2600).kind == NXP_ACT_NONE, "merge: the right one left mid-hold: not merged on its return");
    check(poll_at(&s, 3800).kind == NXP_ACT_MERGE, "merge: 1.5 s after it came back holding");
    // a single Joy-Con with Plus held too is the applet chord, never a merge
    nxp_init(&s, 4, 1);
    clear();
    dev[1].style = NXP_STYLE_JOYRIGHT, dev[1].buttons = NXP_RIGHT_SL | NXP_RIGHT_SR | NXP_PLUS;
    a = hold_for(&s, 0, NXP_STYLE_JOYLEFT, NXP_LEFT_SL | NXP_LEFT_SR, 1000, 2000);
    check(a.kind == NXP_ACT_APPLET && a.a == 1, "right single SL + SR + Plus: the applet, at 1 s");
    check(poll_at(&s, 3000).kind == NXP_ACT_NONE, "...and never a merge with Plus held");
    nxp_init(&s, 4, 1);
    clear();
    hold_for(&s, 0, NXP_STYLE_JOYLEFT, NXP_LEFT_SL | NXP_LEFT_SR, 1000, 1000);
    check(poll_at(&s, 4000).kind == NXP_ACT_NONE, "a lone single holding SL + SR: no split, no merge");
    // two gestures at once: one action a poll, the other on the next poll (not lost)
    nxp_init(&s, 4, 1);
    clear();
    dev[0].style = NXP_STYLE_JOYDUAL, dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    dev[1].style = NXP_STYLE_FULLKEY, dev[1].buttons = NXP_L | NXP_R | NXP_MINUS;
    poll_at(&s, 1000);
    a = poll_at(&s, 2000);
    check(a.kind == NXP_ACT_SPLIT && a.a == 0, "two at once: the first device's split");
    a = poll_at(&s, 2010);
    check(a.kind == NXP_ACT_APPLET && a.a == 1, "two at once: the other's applet on the next poll (not in the quiet)");
    check(poll_at(&s, 2020).kind == NXP_ACT_NONE, "two at once: each once");
    nxp_init(&s, 4, 1);
    clear();
    dev[0].style = NXP_STYLE_FULLKEY, dev[0].buttons = NXP_L | NXP_R | NXP_MINUS;
    dev[1].style = NXP_STYLE_JOYDUAL, dev[1].buttons = NXP_RIGHT_SL | NXP_RIGHT_SR;
    poll_at(&s, 1000);
    a = poll_at(&s, 2000);
    check(a.kind == NXP_ACT_APPLET && a.a == 0, "applet first (lower id)");
    a = poll_at(&s, 2010);
    check(a.kind == NXP_ACT_SPLIT && a.a == 1, "the waiting split next poll (the applet sets no quiet)");
    // two pairs splitting at once: the second waits out the quiet
    nxp_init(&s, 4, 1);
    clear();
    dev[0].style = dev[1].style = NXP_STYLE_JOYDUAL;
    dev[0].buttons = dev[1].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    poll_at(&s, 1000);
    a = poll_at(&s, 1500);
    check(a.kind == NXP_ACT_SPLIT && a.a == 0, "two splits: the first");
    check(poll_at(&s, 2000).kind == NXP_ACT_NONE, "two splits: quiet (0.5 s after)");
    check(poll_at(&s, 2999).kind == NXP_ACT_NONE, "two splits: quiet until 1.5 s after");
    a = poll_at(&s, 3000);
    check(a.kind == NXP_ACT_SPLIT && a.a == 1, "two splits: the second right after the quiet (still held)");
    // four singles all holding: one left + one right merge
    nxp_init(&s, 4, 1);
    clear();
    dev[0].style = dev[2].style = NXP_STYLE_JOYLEFT, dev[1].style = dev[3].style = NXP_STYLE_JOYRIGHT;
    dev[0].buttons = dev[2].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    dev[1].buttons = dev[3].buttons = NXP_RIGHT_SL | NXP_RIGHT_SR;
    poll_at(&s, 1000);
    a = poll_at(&s, 2500);
    check(a.kind == NXP_ACT_MERGE && (a.a == 0 || a.a == 2) && (a.b == 1 || a.b == 3), "four singles: one left + one right merge");
    // no gestures from the synth
    nxp_init(&s, 4, 1);
    clear();
    dev[NXP_SYNTH].style = NXP_STYLE_JOYDUAL, dev[NXP_SYNTH].buttons = NXP_LEFT_SL | NXP_LEFT_SR | NXP_L | NXP_R | NXP_MINUS;
    poll_at(&s, 1000);
    check(poll_at(&s, 3000).kind == NXP_ACT_NONE, "the scripted player makes no gesture");
}

// NX_PLAYERS=1: one slot, handheld first, never an action, whatever is held
static void test_one_player(void) {
    Nxp s;
    nxp_init(&s, 1, 1);
    clear();
    dev[0].style = NXP_STYLE_JOYDUAL, dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR | NXP_L | NXP_R | NXP_MINUS;
    dev[1].style = NXP_STYLE_JOYLEFT, dev[1].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    dev[2].style = NXP_STYLE_JOYRIGHT, dev[2].buttons = NXP_RIGHT_SL | NXP_RIGHT_SR;
    int any = 0;
    for (uint64_t t = 0; t < 10000; t += 100) any |= poll_at(&s, t).kind;
    check(!any, "1 player: no gesture ever");
    check(live_dev(&s, 0) == 0 && !s.players[1].connected && s.players[1].device == -1, "1 player: No1 only, the rest untouched");
    check(!s.assign_touched, "1 player: assignments never touched");
}

// NX_P2_SYNTH: the same answer for the same time, its period and edges
static void test_synth_determinism(void) {
    NxpDevice a, b;
    int same = 1, periodic = 1;
    for (uint64_t ms = 0; ms < 20000; ms += 7) {
        nxp_synth(ms, &a);
        nxp_synth(ms, &b);
        same &= !memcmp(&a, &b, sizeof a);
        nxp_synth(ms + 4000, &b);
        periodic &= !memcmp(&a, &b, sizeof a);
    }
    check(same, "synth: deterministic");
    check(periodic, "synth: a 4 s period");
    static const struct { uint64_t ms; int32_t lx; int a; } kEdges[] = {
        {149, NXP_STICK_MAX, 1}, {150, NXP_STICK_MAX, 0}, {1799, NXP_STICK_MAX, 0}, {1800, 0, 0}, {1999, 0, 0},
        {2000, -NXP_STICK_MAX, 1}, {2150, -NXP_STICK_MAX, 0}, {3799, -NXP_STICK_MAX, 0}, {3800, 0, 0}, {3999, 0, 0},
        {4000, NXP_STICK_MAX, 1}, {1000000000000ull, NXP_STICK_MAX, 1},
    };
    for (unsigned k = 0; k < sizeof kEdges / sizeof *kEdges; k++) {
        nxp_synth(kEdges[k].ms, &a);
        check(a.lx == kEdges[k].lx && !!(a.buttons & NXP_A) == kEdges[k].a && a.ly == 0 && a.rx == 0 && a.ry == 0 &&
                  (a.buttons & ~NXP_A) == 0 && a.style == NXP_STYLE_FULLKEY,
              "synth: the edges of its script");
    }
    Nxp s1, s2;
    nxp_init(&s1, 2, 1), nxp_init(&s2, 2, 1);
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    int equal = 1;
    for (uint64_t t = 0; t < 9000; t += 33) {
        nxp_synth(t, &dev[NXP_SYNTH]);
        nxp_update(&s1, dev, t, 0, 0), nxp_update(&s2, dev, t, 0, 0);
        equal &= !memcmp(&s1.players, &s2.players, sizeof s1.players);
    }
    check(equal, "synth: two runs of the same script, the same players");
}

// the exit's assignment fix
static void test_restore_plan(void) {
    Nxp s;
    NxpOp ops[NXP_MAX_OPS];
    nxp_init(&s, 4, 1);
    clear();
    dev[0].style = NXP_STYLE_JOYLEFT, dev[1].style = NXP_STYLE_JOYRIGHT;
    check(nxp_restore_plan(&s, dev, ops, NXP_MAX_OPS) == 0, "restore: nothing split or re-ordered = nothing done");
    s.assign_touched = 1;
    int n = nxp_restore_plan(&s, dev, ops, NXP_MAX_OPS);
    check(n == 3 && ops[0].kind == NXP_OP_DUAL && ops[0].a == 0 && ops[1].kind == NXP_OP_DUAL && ops[1].a == 1 &&
              ops[2].kind == NXP_OP_MERGE && ops[2].a == 0 && ops[2].b == 1,
          "restore: dual, dual, merge (left first)");
    clear();
    dev[3].style = NXP_STYLE_JOYRIGHT, dev[5].style = NXP_STYLE_JOYLEFT, dev[6].style = NXP_STYLE_JOYLEFT;
    dev[0].style = NXP_STYLE_FULLKEY, dev[1].style = NXP_STYLE_JOYDUAL, dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    dev[NXP_SYNTH].style = NXP_STYLE_JOYLEFT;
    n = nxp_restore_plan(&s, dev, ops, NXP_MAX_OPS);
    check(n == 4 && ops[2].kind == NXP_OP_MERGE && ops[2].a == 5 && ops[2].b == 3 && ops[3].kind == NXP_OP_DUAL && ops[3].a == 6,
          "restore: the lowest left with the lowest right, the lone left dual; full / pair / handheld / synth untouched");
    clear();
    for (int i = 0; i < NXP_PADS; i++) dev[i].style = (i & 1) ? NXP_STYLE_JOYRIGHT : NXP_STYLE_JOYLEFT;
    n = nxp_restore_plan(&s, dev, ops, NXP_MAX_OPS);
    check(n == 12 && ops[11].kind == NXP_OP_MERGE && ops[11].a == 6 && ops[11].b == 7, "restore: 4 pairs = 12 ops");
    n = nxp_restore_plan(&s, dev, ops, 5);
    check(n == 3, "restore: a short op list holds whole merges only");
    check(nxp_restore_plan(&s, dev, ops, 0) == 0, "restore: no room, nothing");
    clear();
    for (int i = 0; i < NXP_PADS; i++) dev[i].style = NXP_STYLE_JOYRIGHT;
    n = nxp_restore_plan(&s, dev, ops, 3);
    check(n == 3 && ops[2].kind == NXP_OP_DUAL && ops[2].a == 2, "restore: lone singles up to the room");
    nxp_init(&s, 4, 1);
    clear();
    dev[0].style = NXP_STYLE_JOYLEFT, dev[1].style = NXP_STYLE_JOYRIGHT;
    dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR, dev[1].buttons = NXP_RIGHT_SL | NXP_RIGHT_SR;
    poll_at(&s, 1000);
    check(poll_at(&s, 2500).kind == NXP_ACT_MERGE && !s.assign_touched, "a merge alone leaves nothing to put back");
    nxp_init(&s, 4, 1);
    clear();
    hold_for(&s, 0, NXP_STYLE_JOYDUAL, NXP_LEFT_SL | NXP_LEFT_SR, 1000, 1500);
    check(s.assign_touched, "a split marks the assignment touched");
    nxp_init(&s, 4, 1);
    clear();
    hold_for(&s, 0, NXP_STYLE_FULLKEY, NXP_L | NXP_R | NXP_MINUS, 1000, 2000);
    check(s.assign_touched, "the applet marks the assignment touched");
    nxp_init(&s, 2, 1);
    clear();
    dev[1].style = NXP_STYLE_FULLKEY;
    hold_for(&s, 0, NXP_STYLE_JOYDUAL, NXP_LEFT_SL | NXP_LEFT_SR, 1000, 1500);
    check(!s.assign_touched, "a split refused (no free slot) touches nothing");
    s.assign_touched = 1;
    nxp_reset_slots(&s);
    check(s.assign_touched, "the applet's slot reset keeps the mark");
}

// property test: random console events, the system answering the gestures, invariants after every poll
static uint32_t g_rng;
static uint32_t rnd(uint32_t n) {
    g_rng ^= g_rng << 13, g_rng ^= g_rng >> 17, g_rng ^= g_rng << 5;
    return g_rng % n;
}
static int kind_of(uint32_t style) {
    return (style & NXP_STYLE_HANDHELD) ? 1 : (style & (NXP_STYLE_JOYDUAL | NXP_STYLE_JOYLEFT | NXP_STYLE_JOYRIGHT)) ? 2 : 3;
}
static void test_fuzz(void) {
    static const uint32_t kStyles[] = {NXP_STYLE_FULLKEY, NXP_STYLE_JOYDUAL, NXP_STYLE_JOYLEFT, NXP_STYLE_JOYRIGHT};
    static const uint64_t kHolds[] = {0, NXP_LEFT_SL | NXP_LEFT_SR, NXP_RIGHT_SL | NXP_RIGHT_SR, NXP_L | NXP_R | NXP_MINUS,
                                      NXP_A | NXP_B, NXP_LEFT_SL | NXP_LEFT_SR | NXP_MINUS,
                                      NXP_MINUS, NXP_PLUS, NXP_MINUS | NXP_PLUS, NXP_L, NXP_R | NXP_ZR, NXP_ZL,
                                      NXP_LEFT_SL | NXP_LEFT_SR | NXP_MINUS | NXP_STICKL};
    int bad_unique = 0, bad_p1 = 0, bad_lost = 0, bad_stable = 0, bad_players = 0, bad_range = 0, actions = 0, returns = 0;
    for (int seq = 0; seq < 3000; seq++) {
        Nxp s;
        g_rng = 0x9E3779B9u ^ (uint32_t)(seq * 2654435761u);
        const int maxp = 1 + (int)rnd(4);
        nxp_init(&s, maxp, (int)rnd(2));
        s.auto_split = (int)rnd(2);
        clear();
        uint64_t now = rnd(3) ? 1000 : 0;
        int away_slot[NXP_DEVICES], away_kind[NXP_DEVICES];
        for (int d = 0; d < NXP_DEVICES; d++) away_slot[d] = -1, away_kind[d] = 0;
        for (int step = 0; step < 200; step++) {
            const int d = rnd(10) == 0 ? NXP_HANDHELD : (int)rnd(NXP_PADS);
            switch (rnd(6)) {
                case 0: dev[d].style = d == NXP_HANDHELD ? NXP_STYLE_HANDHELD : kStyles[rnd(4)]; break;
                case 1: dev[d].style = 0, dev[d].buttons = 0; break;
                case 2: dev[d].buttons = kHolds[rnd(6)]; break;
                case 3: dev[d].buttons = 0; break;
                default: break;
            }
            int before[NXP_MAX_PLAYERS];
            for (int i = 0; i < NXP_MAX_PLAYERS; i++) before[i] = live_dev(&s, i);
            now += rnd(5) == 0 ? 0 : rnd(800);
            const NxpAction a = nxp_update(&s, dev, now, 0, 0);
            int seen[NXP_DEVICES] = {0}, bound_live = 0;
            for (int i = 0; i < NXP_MAX_PLAYERS; i++) {
                const int ld = live_dev(&s, i);
                if (i >= maxp && (s.slot_live[i] || s.players[i].connected)) bad_range++;
                if (ld < 0) {
                    if (s.players[i].connected || s.players[i].device != -1) bad_players++;
                    continue;
                }
                if (ld >= NXP_DEVICES || !dev[ld].style) bad_range++;
                if (seen[ld]++) bad_unique++;
                if (!s.players[i].connected || s.players[i].device != ld || s.players[i].style != dev[ld].style) bad_players++;
                if (s.players[i].buttons & ~NXP_FULL_BUTTONS) bad_players++;
                bound_live++;
            }
            int unbound = 0;
            for (int x = 0; x < NXP_DEVICES; x++)  // (Joy-Cons held back up to 1 s while handheld is there: not lost)
                if (dev[x].style && !seen[x] && !(x < NXP_PADS && s.held_back[x] && now + 1 - s.held_back[x] < 1000)) unbound++;
            // a free slot a waiting controller may not take yet: its owner left less than 5 s ago
            int held_free = 0;
            for (int i = 0; i < maxp; i++)
                if (!s.slot_live[i] && s.slot_dev[i] >= 0 && now - s.slot_left[i] < 5000) held_free++;
            if (unbound && !s.slot_live[0] && !(s.slot_dev[0] >= 0 && now - s.slot_left[0] < 5000))
                bad_p1++;                                              // P1 is never left empty while a controller waits
            if (unbound && bound_live + held_free < maxp) bad_lost++;  // waits only when every slot is taken or held
            // stable slot: a device back with the same kind gets the slot it left (when that slot stayed free), unless a
            // fresher attached / detached Joy-Con swap claims another, or P1 is empty (P1 is never left empty)
            for (int x = 0; x < NXP_DEVICES; x++) {
                const int was = away_slot[x];
                if (was < 0 || !dev[x].style || !seen[x]) continue;
                if (kind_of(dev[x].style) == away_kind[x] && before[was] < 0 && s.slot_dev[was] == x) {  // (still its claim)
                    int at = -1;
                    for (int i = 0; i < maxp; i++)
                        if (live_dev(&s, i) == x) at = i;
                    if (at == was) returns++;
                    else if (!(at == 0 && before[0] < 0) && !(at >= 0 && now - s.slot_left[at] <= 1000)) {
                        if (!bad_stable++) printf("fuzz stable: seq %d step %d dev %d was %d at %d kind %d\n", seq, step, x, was, at, away_kind[x]);
                    }
                }
                away_slot[x] = -1;
            }
            for (int i = 0; i < maxp; i++)
                if (before[i] >= 0 && live_dev(&s, i) < 0 && s.slot_dev[i] == before[i])
                    away_slot[before[i]] = i, away_kind[before[i]] = kind_of(s.slot_style[i]);
            if (a.kind != NXP_ACT_NONE) {
                actions++;
                if (maxp == 1) bad_range++;
                if (a.kind == NXP_ACT_SPLIT && dev[a.a].style == NXP_STYLE_JOYDUAL) {  // the system splits it
                    int to = -1;
                    for (int x = 0; x < NXP_PADS && to < 0; x++)
                        if (!dev[x].style) to = x;
                    dev[a.a].style = NXP_STYLE_JOYLEFT, dev[a.a].buttons = 0;
                    if (to >= 0) dev[to].style = NXP_STYLE_JOYRIGHT, dev[to].buttons = 0;
                } else if (a.kind == NXP_ACT_MERGE) {
                    if (!(dev[a.a].style & NXP_STYLE_JOYLEFT) || !(dev[a.b].style & NXP_STYLE_JOYRIGHT)) bad_range++;
                    dev[a.a].style = NXP_STYLE_JOYDUAL, dev[a.a].buttons = 0;
                    dev[a.b].style = 0, dev[a.b].buttons = 0;
                } else if (a.kind == NXP_ACT_APPLET && rnd(2)) {
                    nxp_reset_slots(&s);
                    for (int x = 0; x < NXP_DEVICES; x++) away_slot[x] = -1;
                }
            }
        }
    }
    check(!bad_unique, "fuzz: no device bound to two slots");
    check(!bad_p1, "fuzz: P1 never empty while a controller waits");
    check(!bad_lost, "fuzz: no lost controller (one waits only when every slot is taken)");
    check(!bad_stable, "fuzz: a controller back with the same kind gets its own free slot (or a rule's better one)");
    check(!bad_players, "fuzz: players match their slots (connected, device, style, full buttons only)");
    check(!bad_range, "fuzz: slots within max players, bound devices connected, actions valid");
    check(actions > 500 && returns > 500, "fuzz: the sequences exercise gestures and returns");
    printf("fuzz: 3000 sequences x 200 events, %d actions, %d returns to their own slot\n", actions, returns);
}

// review 12-30: the exit chord (L + R + Plus + Minus) is never the applet; after the applet nothing still held counts
static void test_applet_vs_exit_and_swallow(void) {
    Nxp s;
    nxp_init(&s, 4, 1);
    clear();
    NxpAction a = hold_for(&s, 0, NXP_STYLE_FULLKEY, NXP_L | NXP_R | NXP_MINUS | NXP_PLUS, 1000, 5000);
    check(a.kind == NXP_ACT_NONE, "L + R + Plus + Minus (the exit chord): no applet");
    a = hold_for(&s, NXP_HANDHELD, NXP_STYLE_HANDHELD, NXP_L | NXP_R | NXP_MINUS | NXP_PLUS, 6000, 9000);
    check(a.kind == NXP_ACT_NONE, "handheld exit chord: no applet");
    nxp_init(&s, 4, 1);
    clear();
    hold_for(&s, 0, NXP_STYLE_FULLKEY, NXP_L | NXP_R | NXP_MINUS, 1000, 1800);
    dev[0].buttons |= NXP_PLUS;  // Plus joins at 0.8 s: the exit chord, the applet timer stops
    check(poll_at(&s, 2500).kind == NXP_ACT_NONE, "Plus joining the applet chord: no applet");
    dev[0].buttons &= ~NXP_PLUS;
    poll_at(&s, 2600);
    check(poll_at(&s, 3599).kind == NXP_ACT_NONE && poll_at(&s, 3600).kind == NXP_ACT_APPLET, "Plus let go: 1 s from then");
    // the applet returns with the chord and the closing A still held: swallowed until let go, no second applet
    nxp_reset_slots(&s);
    dev[0].buttons = NXP_L | NXP_R | NXP_MINUS | NXP_A;
    dev[1].style = NXP_STYLE_FULLKEY, dev[1].buttons = NXP_B;
    poll_at(&s, 3700);
    check(s.players[0].connected && s.players[0].buttons == 0 && s.players[1].buttons == 0, "after the applet: held buttons swallowed");
    check(poll_at(&s, 6000).kind == NXP_ACT_NONE, "after the applet: the still-held chord is no new applet");
    dev[0].buttons = NXP_A;  // let go of some: still swallowed until nothing is held
    poll_at(&s, 6100);
    check(s.players[0].buttons == 0, "swallowed until every button is let go");
    dev[0].buttons = 0, dev[1].buttons = 0;
    poll_at(&s, 6200);
    dev[0].buttons = NXP_A, dev[1].buttons = NXP_B;
    poll_at(&s, 6300);
    check(s.players[0].buttons == NXP_A && s.players[1].buttons == NXP_B, "a new press after letting go counts");
    dev[0].buttons = NXP_L | NXP_R | NXP_MINUS;
    poll_at(&s, 6400);
    check(poll_at(&s, 7400).kind == NXP_ACT_APPLET, "a new chord after letting go: the applet again");
    // a device that comes in after the applet holding a button: swallowed too (it was in the applet's hands)
    nxp_reset_slots(&s);
    dev[3].style = NXP_STYLE_FULLKEY, dev[3].buttons = NXP_A;
    poll_at(&s, 8000);
    int p = -1;
    for (int i = 0; i < 4; i++)
        if (live_dev(&s, i) == 3) p = i;
    check(p >= 0 && s.players[p].buttons == 0, "a controller paired in the applet, A still down: swallowed");
    // the swallow does not hold buttons pressed later on another device that was idle at the return
    nxp_reset_slots(&s);
    dev[0].buttons = dev[1].buttons = dev[3].buttons = 0;
    poll_at(&s, 9000);
    dev[1].buttons = NXP_X;
    poll_at(&s, 9100);
    check(s.players[1].buttons == NXP_X || s.players[0].buttons == NXP_X || s.players[2].buttons == NXP_X,
          "idle at the return: the next press counts");
}

// review 12-30 (round 1, correctness): the swap moves only newcomers; split ids put back; the applet's new order
static void test_review1(void) {
    Nxp s;
    nxp_init(&s, 2, 1);
    clear();
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 1000);
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 2000);
    check(live_dev(&s, 0) == 0 && live_dev(&s, 1) == NXP_HANDHELD, "P1 pair No1, P2 handheld");
    dev[0].style = 0;  // P1's pair drops and comes back (its own slot, not a newcomer)
    poll_at(&s, 10000);
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 10500);
    dev[NXP_HANDHELD].style = 0, dev[1].style = NXP_STYLE_JOYDUAL;  // within 1 s P2 detaches
    poll_at(&s, 11000);
    check(live_dev(&s, 0) == 0 && live_dev(&s, 1) == 1, "a returning P1 is not moved by P2's detach; P2's pair is P2");
    // an id passed to the split, its Joy-Cons attached again at the exit: still dual again
    NxpOp ops[NXP_MAX_OPS];
    nxp_init(&s, 4, 1);
    clear();
    hold_for(&s, 2, NXP_STYLE_JOYDUAL, NXP_LEFT_SL | NXP_LEFT_SR, 1000, 1500);
    check(s.split_ids == (1u << 2), "the split's id remembered");
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;  // both halves back on the rails
    int n = nxp_restore_plan(&s, dev, ops, NXP_MAX_OPS);
    check(n == 1 && ops[0].kind == NXP_OP_DUAL && ops[0].a == 2, "exit: the split id dual again though nothing is single now");
    dev[2].style = NXP_STYLE_JOYLEFT, dev[3].style = NXP_STYLE_JOYRIGHT;
    n = nxp_restore_plan(&s, dev, ops, NXP_MAX_OPS);
    check(n == 3, "exit: a split id merged is not set dual twice");
    // the applet's new order: a Pro the player made P1 in the applet stays P1 though the console's Joy-Cons are on
    nxp_init(&s, 4, 1);
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    dev[0].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 1000);
    check(live_dev(&s, 0) == NXP_HANDHELD, "before: handheld P1");
    nxp_reset_slots(&s);
    poll_at(&s, 2000);
    check(live_dev(&s, 0) == 0 && live_dev(&s, 1) == NXP_HANDHELD, "after the applet: No1 first (the system's order)");
    dev[1].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 3000);
    check(live_dev(&s, 2) == 1, "after that poll: the usual order again");
}

// mutation round 12-30: the edges the first mutation run left open
static void test_mutation_edges(void) {
    Nxp s;
    // after the applet's first poll the usual order again (handheld first)
    nxp_init(&s, 4, 1);
    clear();
    nxp_reset_slots(&s);
    poll_at(&s, 1000);
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD, dev[0].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 2000);
    check(live_dev(&s, 0) == NXP_HANDHELD, "the applet's order lasts one poll only");
    // a pair that came 1.5 s before handheld went is someone else's: not moved
    nxp_init(&s, 4, 1);
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 1000);
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 2000);
    poll_at(&s, 3000);  // (held back 1 s, then bound as P2, there since 2000)
    dev[NXP_HANDHELD].style = 0;
    poll_at(&s, 3500);
    check(live_dev(&s, 1) == 0 && !s.players[0].connected, "race: a pair 1.5 s older than the leave is not moved");
    // a merge held into another pair's split: not in the quiet, right after it
    nxp_init(&s, 4, 1);
    clear();
    dev[0].style = NXP_STYLE_JOYLEFT, dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    dev[1].style = NXP_STYLE_JOYRIGHT, dev[1].buttons = NXP_RIGHT_SL | NXP_RIGHT_SR;
    poll_at(&s, 1000);
    dev[2].style = NXP_STYLE_JOYDUAL, dev[2].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    poll_at(&s, 1900);
    check(poll_at(&s, 2400).kind == NXP_ACT_SPLIT, "a split while two singles hold");
    check(poll_at(&s, 2500).kind == NXP_ACT_NONE && poll_at(&s, 3899).kind == NXP_ACT_NONE, "no merge in the split's quiet");
    NxpAction a = poll_at(&s, 3900);
    check(a.kind == NXP_ACT_MERGE, "the merge right after the quiet");
    check(poll_at(&s, 3910).kind == NXP_ACT_NONE && poll_at(&s, 9000).kind == NXP_ACT_NONE, "a merge once a hold");
    // the applet's return while another chord is half held: no applet until it is let go and held again
    nxp_init(&s, 4, 1);
    clear();
    dev[0].style = NXP_STYLE_FULLKEY, dev[0].buttons = NXP_L | NXP_R | NXP_MINUS;
    poll_at(&s, 1000);
    poll_at(&s, 1500);
    nxp_reset_slots(&s);
    check(poll_at(&s, 2100).kind == NXP_ACT_NONE && poll_at(&s, 5000).kind == NXP_ACT_NONE, "a chord half held over the applet: not fired");
    // the plan never writes past its room
    NxpOp ops[NXP_MAX_OPS];
    for (int i = 0; i < NXP_MAX_OPS; i++) ops[i].kind = 99;
    clear();
    s.assign_touched = 1;
    for (int i = 0; i < NXP_PADS; i++) dev[i].style = NXP_STYLE_JOYRIGHT;
    check(nxp_restore_plan(&s, dev, ops, 3) == 3 && ops[3].kind == 99, "restore: nothing written past the room");
}

// USER 12-30 playtest (d63e515 on the Switch): "Still treating 2 controllers as one ... disconnecting after launching
// the game, they show as one controller still." Joy-Cons held apart are two players now, by themselves.
static void sys_split(int id) {  // what the system does with hidSetNpadJoyAssignmentModeSingleByDefault(id)
    int to = -1;
    for (int x = 0; x < NXP_PADS && to < 0; x++)
        if (!dev[x].style) to = x;
    dev[id].style = NXP_STYLE_JOYLEFT, dev[id].buttons = 0;
    if (to >= 0) dev[to].style = NXP_STYLE_JOYRIGHT, dev[to].buttons = 0;
}
// exactly n players connected, no device in two slots, and a press on each device reaches its player alone
static int exactly(Nxp* s, int n, uint64_t at) {
    int live = 0, ok = 1;
    for (int i = 0; i < NXP_MAX_PLAYERS; i++) {
        live += s->players[i].connected;
        for (int j = i + 1; j < NXP_MAX_PLAYERS; j++)
            if (s->players[i].connected && s->players[j].connected && s->players[i].device == s->players[j].device) ok = 0;
    }
    for (int d = 0; d < NXP_DEVICES; d++) {
        if (!dev[d].style) continue;
        const uint64_t saved = dev[d].buttons;
        dev[d].buttons = NXP_DOWN | NXP_X | NXP_A;  // the A of any style (sideways left: Down; sideways right: X)
        nxp_update(s, dev, at, 0, 0);
        int got = 0;
        for (int i = 0; i < NXP_MAX_PLAYERS; i++)
            if (s->players[i].buttons) got++, ok &= s->players[i].device == d;
        ok &= got <= 1;
        dev[d].buttons = saved;
        nxp_update(s, dev, at, 0, 0);
    }
    return ok && live == n;
}
static void test_user_detach(void) {
    Nxp s;
    nxp_init(&s, 4, 1);
    s.auto_split = 1;
    clear();
    g_lines = 0;
    // the USER's sequence: the game started handheld, then both Joy-Cons taken off
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    check(poll_at(&s, 1000).kind == NXP_ACT_NONE && live_dev(&s, 0) == NXP_HANDHELD, "launched handheld: P1");
    check(poll_at(&s, 5000).kind == NXP_ACT_NONE, "handheld: nothing to split");
    dev[NXP_HANDHELD].style = 0, dev[0].style = NXP_STYLE_JOYDUAL;  // taken off: the system's pair on No1
    NxpAction a = poll_at(&s, 20000);
    check(a.kind == NXP_ACT_NONE && live_dev(&s, 0) == 0, "taken off: the pair is P1 for a moment");
    check(poll_at(&s, 20299).kind == NXP_ACT_NONE, "...not split before 0.3 s");
    a = poll_at(&s, 20300);
    check(a.kind == NXP_ACT_SPLIT && a.a == 0, "taken off: split by itself after 0.3 s (no gesture needed)");
    check(logged("Joy-Cons held apart: two players"), "the auto split logged");
    sys_split(0);
    poll_at(&s, 20320);
    check(live_dev(&s, 0) == 0 && s.players[0].single && live_dev(&s, 1) == 1 && s.players[1].single,
          "two players: P1 the left Joy-Con, P2 the right one, both sideways");
    check(exactly(&s, 2, 20330), "two players exactly, each press to one player only");
    check(poll_at(&s, 30000).kind == NXP_ACT_NONE, "singles: nothing more to do");
    // put back on the console: player 1's handheld again, P2 waits
    dev[0].style = dev[1].style = 0, dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 40000);
    check(live_dev(&s, 0) == NXP_HANDHELD && !s.players[1].connected && exactly(&s, 1, 40010), "put back: P1 handheld, P2 waits");
    // taken off again: splits again
    dev[NXP_HANDHELD].style = 0, dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 50000);
    a = poll_at(&s, 50300);
    check(a.kind == NXP_ACT_SPLIT && a.a == 0, "taken off again: split again");
    check(poll_at(&s, 50400).kind == NXP_ACT_NONE && poll_at(&s, 60000).kind == NXP_ACT_NONE, "a split not done: asked once");
    // the HW report's path, auto split off (d63e515's rules): attached -> detached -> SL + SR split -> exactly 2 players
    nxp_init(&s, 4, 1);
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 1000);
    dev[0].style = NXP_STYLE_JOYDUAL;  // the pair shows one poll before handheld goes
    poll_at(&s, 3000);
    dev[NXP_HANDHELD].style = 0;
    poll_at(&s, 3016);
    check(live_dev(&s, 0) == 0 && exactly(&s, 1, 3020), "detached: one player (the pair), no stale handheld entry");
    dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    g_lines = 0;
    poll_at(&s, 4000);
    check(logged("No1: SL + SR seen (Joy-Con pair)"), "SL + SR seen: logged at once");
    a = poll_at(&s, 4500);
    check(a.kind == NXP_ACT_SPLIT, "SL + SR: split");
    sys_split(0);
    poll_at(&s, 4520);
    check(exactly(&s, 2, 4530), "after the split: exactly 2 players (not 3), no input on two slots");
    // one Joy-Con taken off at a time
    nxp_init(&s, 4, 1);
    s.auto_split = 1;
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 1000);
    dev[NXP_HANDHELD].style = 0, dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 2000);
    a = poll_at(&s, 2300);
    check(a.kind == NXP_ACT_SPLIT && a.a == 0, "one off: the half pair split (single)");
    dev[0].style = NXP_STYLE_JOYLEFT;
    poll_at(&s, 2320);
    dev[1].style = NXP_STYLE_JOYRIGHT;
    poll_at(&s, 5300);
    check(live_dev(&s, 0) == 0 && live_dev(&s, 1) == 1 && exactly(&s, 2, 5310), "the second off later: P2, two players");
    // launched with the Joy-Cons already off: singles from the start
    nxp_init(&s, 2, 1);
    s.auto_split = 1;
    clear();
    dev[0].style = NXP_STYLE_JOYDUAL;
    check(poll_at(&s, 100).kind == NXP_ACT_NONE, "launched detached: the pair P1 first");
    a = poll_at(&s, 400);
    check(a.kind == NXP_ACT_SPLIT && a.a == 0, "launched detached: split 0.3 s after the start");
    // no free slot: a pair stays a pair
    nxp_init(&s, 2, 1);
    s.auto_split = 1;
    clear();
    dev[0].style = NXP_STYLE_JOYDUAL, dev[1].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 100);
    check(poll_at(&s, 5000).kind == NXP_ACT_NONE, "every slot taken: no auto split");
    dev[1].style = 0;
    check(poll_at(&s, 6000).kind == NXP_ACT_NONE && poll_at(&s, 10999).kind == NXP_ACT_NONE,
          "the Pro's slot under its 5 s grace: no room yet");
    check(poll_at(&s, 11000).kind == NXP_ACT_SPLIT, "a slot frees (grace over): the pair splits then");
    // merged by hand: it stays a pair, SL + SR splits it again by hand
    nxp_init(&s, 4, 1);
    s.auto_split = 1;
    clear();
    dev[0].style = NXP_STYLE_JOYLEFT, dev[1].style = NXP_STYLE_JOYRIGHT;
    dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR, dev[1].buttons = NXP_RIGHT_SL | NXP_RIGHT_SR;
    poll_at(&s, 1000);
    a = poll_at(&s, 2500);
    check(a.kind == NXP_ACT_MERGE, "merge by hand");
    dev[0].style = NXP_STYLE_JOYDUAL, dev[1].style = 0, dev[0].buttons = dev[1].buttons = 0;
    poll_at(&s, 2600);
    check(poll_at(&s, 5000).kind == NXP_ACT_NONE && poll_at(&s, 9000).kind == NXP_ACT_NONE, "merged by hand: stays a pair");
    dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR;
    poll_at(&s, 9100);
    check(poll_at(&s, 9600).kind == NXP_ACT_SPLIT, "SL + SR: the manual toggle back to singles");
    // the applet's pairs stay pairs; 1 player and auto split off never split
    nxp_init(&s, 4, 1);
    s.auto_split = 1;
    clear();
    dev[2].style = NXP_STYLE_JOYDUAL;
    nxp_reset_slots(&s);
    poll_at(&s, 100);
    check(poll_at(&s, 3000).kind == NXP_ACT_NONE, "after the applet: its pairs stay pairs");
    nxp_init(&s, 1, 1);
    s.auto_split = 1;
    poll_at(&s, 100);
    check(poll_at(&s, 3000).kind == NXP_ACT_NONE, "1 player: never split");
    nxp_init(&s, 4, 1);
    clear();
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 100);
    check(poll_at(&s, 3000).kind == NXP_ACT_NONE, "auto split off: the pair is one player");
    // a pair on another player's slot splits too; the scripted player never
    nxp_init(&s, 4, 1);
    s.auto_split = 1;
    clear();
    dev[3].style = NXP_STYLE_FULLKEY;
    dev[NXP_SYNTH].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 100);
    dev[5].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 200);
    a = poll_at(&s, 500);
    check(a.kind == NXP_ACT_SPLIT && a.a == 5, "P2's pair splits too; the scripted player never");
    // the USER's HW log (d63e515): handheld P1, a Pro on No1 as P2, Joy-Cons taken off -> ONE pair on No2 for P1.
    // Now: the pair on No2 splits by itself; the right one comes on No3: three players, each its own
    nxp_init(&s, 4, 1);
    s.auto_split = 1;
    clear();
    g_lines = 0;
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 1000);
    dev[0].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 2000);
    check(live_dev(&s, 0) == NXP_HANDHELD && live_dev(&s, 1) == 0, "HW log: P1 handheld, P2 the Pro on No1");
    dev[NXP_HANDHELD].style = 0;
    poll_at(&s, 3000);
    dev[1].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 3500);
    check(live_dev(&s, 0) == 1, "HW log: the pair on No2 is P1");
    a = poll_at(&s, 3800);
    check(a.kind == NXP_ACT_SPLIT && a.a == 1, "HW log: the pair on No2 splits by itself");
    dev[1].style = NXP_STYLE_JOYLEFT, dev[2].style = NXP_STYLE_JOYRIGHT;
    poll_at(&s, 3820);
    check(live_dev(&s, 0) == 1 && live_dev(&s, 1) == 0 && live_dev(&s, 2) == 2 && s.players[0].single && s.players[2].single &&
              exactly(&s, 3, 3830), "HW log: P1 left Joy-Con, P2 the Pro, P3 right Joy-Con; nothing on two slots");
    dev[1].style = dev[2].style = 0, dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 9000);
    check(live_dev(&s, 0) == NXP_HANDHELD && live_dev(&s, 1) == 0, "HW log: put back, P1 handheld again, the Pro still P2");
    // gestures are logged when seen, fired or not
    g_lines = 0;
    dev[0].buttons = NXP_L | NXP_R | NXP_MINUS;
    poll_at(&s, 9100);
    check(logged("No1: L + R + Minus seen (Pro Controller)"), "applet chord seen: logged");
    dev[0].buttons = 0;
    // a second pair taken off during a split's quiet waits for the quiet
    nxp_init(&s, 4, 1);
    s.auto_split = 1;
    clear();
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 100);
    check(poll_at(&s, 400).kind == NXP_ACT_SPLIT, "first pair split (quiet 1.5 s)");
    dev[0].style = NXP_STYLE_JOYLEFT, dev[1].style = NXP_STYLE_JOYRIGHT, dev[2].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 500);
    check(poll_at(&s, 1000).kind == NXP_ACT_NONE && poll_at(&s, 1899).kind == NXP_ACT_NONE, "second pair: not in the quiet");
    check(poll_at(&s, 1900).kind == NXP_ACT_SPLIT, "second pair: split after the quiet");
    // (harness 12-30, the HW "3 controllers") the pair shows 0.5 s before handheld goes: no split while it may be
    // handheld's Joy-Cons; it moves to P1, then splits: exactly two players
    nxp_init(&s, 4, 1);
    s.auto_split = 1;
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 1000);
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 2000);
    check(poll_at(&s, 2300).kind == NXP_ACT_NONE && poll_at(&s, 2500).kind == NXP_ACT_NONE, "early pair: no split while handheld is there");
    dev[NXP_HANDHELD].style = 0;
    a = poll_at(&s, 2500 + 16);
    check(live_dev(&s, 0) == 0 && !s.players[1].connected, "early pair: moved to P1");
    if (a.kind != NXP_ACT_SPLIT) a = poll_at(&s, 2600);
    check(a.kind == NXP_ACT_SPLIT && a.a == 0, "early pair: then split");
    sys_split(0);
    poll_at(&s, 2620);
    check(live_dev(&s, 0) == 0 && live_dev(&s, 1) == 1 && exactly(&s, 2, 2630), "early pair: exactly two players (not three)");
    // a second pair while handheld stays (a friend's): split after the 1 s
    nxp_init(&s, 4, 1);
    s.auto_split = 1;
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 1000);
    dev[3].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 2000);
    check(poll_at(&s, 2999).kind == NXP_ACT_NONE, "a friend's pair: waits the 1 s");
    a = poll_at(&s, 3001);
    check(a.kind == NXP_ACT_SPLIT && a.a == 3, "a friend's pair: split after it");
    // a pair back in its own slot while handheld is there is no early handheld pair: the usual 0.3 s
    nxp_init(&s, 4, 1);
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 1000);
    dev[3].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 1100);
    poll_at(&s, 2200);  // held back 1 s, then P2
    dev[3].style = 0;
    poll_at(&s, 3000);
    s.auto_split = 1;
    dev[3].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 3000);
    check(live_dev(&s, 1) == 3, "the pair back in its own slot (P2), not held back");
    a = poll_at(&s, 3300);
    check(a.kind == NXP_ACT_SPLIT && a.a == 3, "back in its own slot: split after 0.3 s");
    // the Joy-Cons put back on the console: handheld shows a poll before the pair goes: handheld moves to P1 (the race move)
    nxp_init(&s, 4, 1);
    clear();
    g_lines = 0;
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 1000);
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 5000);
    dev[0].style = 0;
    poll_at(&s, 5016);
    check(live_dev(&s, 0) == NXP_HANDHELD && !s.players[1].connected && logged("moves back to P1"),
          "put back: handheld shown a poll early moves to P1");
}

// review round 2 (12-30)
static void test_review2(void) {
    Nxp s;
    NxpAction a;
    // 1. a grip, docked, one person: auto split at the start; L (left) + R (right) 1.5 s undoes it, and it sticks
    nxp_init(&s, 4, 1);
    s.auto_split = 1;
    clear();
    g_lines = 0;
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 100);
    check(poll_at(&s, 400).kind == NXP_ACT_SPLIT, "grip: split at the start");
    sys_split(0);
    poll_at(&s, 420);
    dev[0].buttons = NXP_L, dev[1].buttons = NXP_ZR;
    poll_at(&s, 2000);
    check(!s.players[0].buttons && !s.players[1].buttons, "grip merge hold: nothing reaches the game (no pause)");
    check(poll_at(&s, 3499).kind == NXP_ACT_NONE, "grip merge: not before 1.5 s");
    a = poll_at(&s, 3500);
    check(a.kind == NXP_ACT_MERGE && a.a == 0 && a.b == 1, "grip: left L + right ZR 1.5 s merge");
    check(logged("L / ZL + R / ZR in a grip"), "grip merge logged");
    check(poll_at(&s, 3600).kind == NXP_ACT_NONE && poll_at(&s, 9000).kind == NXP_ACT_NONE, "grip merge: once a hold");
    dev[0].style = NXP_STYLE_JOYDUAL, dev[1].style = 0, dev[0].buttons = NXP_L | NXP_R;  // still held as it merges
    poll_at(&s, 9100);
    check(!s.players[0].buttons, "merged: the still-held gesture buttons are swallowed");
    dev[0].buttons = 0;
    check(poll_at(&s, 12000).kind == NXP_ACT_NONE, "grip merged: stays a pair");
    // only one of the two held: nothing; two lefts: nothing
    nxp_init(&s, 4, 1);
    clear();
    dev[0].style = NXP_STYLE_JOYLEFT, dev[1].style = NXP_STYLE_JOYRIGHT, dev[2].style = NXP_STYLE_JOYLEFT;
    dev[0].buttons = NXP_ZL, dev[2].buttons = NXP_L;
    poll_at(&s, 100);
    check(poll_at(&s, 5000).kind == NXP_ACT_NONE, "grip merge: the right one's R / ZR is needed");
    dev[0].buttons = NXP_R, dev[1].buttons = NXP_L, dev[2].buttons = 0;
    poll_at(&s, 5100);
    check(poll_at(&s, 9000).kind == NXP_ACT_NONE, "grip merge: left L + right R, not the other way");
    dev[0].buttons = NXP_R, dev[1].buttons = NXP_R;
    poll_at(&s, 9050);
    check(poll_at(&s, 10600).kind == NXP_ACT_NONE, "grip merge: the left one's R is not its grip button");
    dev[0].buttons = NXP_PLUS, dev[1].buttons = NXP_PLUS;
    poll_at(&s, 9100);
    check(poll_at(&s, 13000).kind == NXP_ACT_NONE, "grip merge: both Plus (both pausing) is not it");
    // 2. a merged pair blinking out one poll does not split again; gone 1 s it does
    nxp_init(&s, 4, 1);
    s.auto_split = 1;
    clear();
    dev[0].style = NXP_STYLE_FULLKEY, dev[1].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 100);
    check(poll_at(&s, 400).kind == NXP_ACT_SPLIT, "pair split");
    sys_split(1);
    poll_at(&s, 420);
    dev[1].buttons = NXP_LEFT_SL | NXP_LEFT_SR, dev[2].buttons = NXP_RIGHT_SL | NXP_RIGHT_SR;
    poll_at(&s, 2000);
    check(poll_at(&s, 3500).kind == NXP_ACT_MERGE, "merged by hand");
    dev[1].style = 0, dev[2].style = 0, dev[1].buttons = dev[2].buttons = 0;
    poll_at(&s, 3520);  // HID shows No2 empty one poll during the merge
    dev[1].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 3540);
    int any = 0;
    for (uint64_t ms = 3560; ms < 12000; ms += 100) any |= poll_at(&s, ms).kind == NXP_ACT_SPLIT;
    check(!any, "a one-poll blip: the merged pair stays a pair");
    dev[1].style = 0;
    poll_at(&s, 12000);
    poll_at(&s, 13100);
    dev[1].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 13200);
    check(poll_at(&s, 13500).kind == NXP_ACT_SPLIT, "gone 1 s and back: splits again");
    // (review 3) an id empty long before the applet: a pair the player leaves there in the applet stays a pair
    nxp_init(&s, 3, 1);
    s.auto_split = 1;
    clear();
    dev[0].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 100);
    poll_at(&s, 3000);
    nxp_reset_slots(&s);
    dev[1].style = NXP_STYLE_JOYDUAL;
    any = 0;
    for (uint64_t ms = 10000; ms < 14000; ms += 50) any |= poll_at(&s, ms).kind == NXP_ACT_SPLIT;
    check(!any, "after the applet: a pair on a long-empty id stays a pair");
    // 3. a sideways single's exit chord (SL + SR + Minus + stick click) is not the applet
    nxp_init(&s, 4, 1);
    clear();
    dev[0].style = NXP_STYLE_JOYLEFT, dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR | NXP_MINUS | NXP_STICKL;
    poll_at(&s, 100);
    check(poll_at(&s, 3000).kind == NXP_ACT_NONE, "single: exit chord (with the stick click) is not the applet");
    dev[0].buttons = NXP_LEFT_SL | NXP_LEFT_SR | NXP_MINUS;
    poll_at(&s, 3100);
    check(poll_at(&s, 4100).kind == NXP_ACT_APPLET, "single: SL + SR + Minus alone still the applet");
    // 5. a slot whose Pro just slept is no room for an auto split
    nxp_init(&s, 2, 1);
    s.auto_split = 1;
    clear();
    dev[0].style = NXP_STYLE_FULLKEY, dev[1].style = NXP_STYLE_FULLKEY;
    poll_at(&s, 100);
    dev[1].style = 0, dev[2].style = NXP_STYLE_JOYDUAL;  // P2's Pro sleeps; the pair shows on No3 (waiting)
    poll_at(&s, 200);
    dev[0].style = 0;  // P1 leaves too: the pair takes P1's slot after the grace
    for (uint64_t ms = 300; ms < 5100; ms += 100) any = poll_at(&s, ms).kind == NXP_ACT_SPLIT ? 2 : any;
    check(any != 2, "a slot under its grace: no auto split into it");
}

int main(void) {
    test_words();
    test_full_styles();
    test_single_left();
    test_single_right();
    test_no_rotate();
    test_slots();
    test_reattach();
    test_gestures();
    test_p1_kept();
    test_synth();
    test_transitions();
    test_dock();
    test_crowd();
    test_sideways_all_bits();
    test_sideways_sticks();
    test_gesture_edges();
    test_one_player();
    test_synth_determinism();
    test_restore_plan();
    test_applet_vs_exit_and_swallow();
    test_review1();
    test_mutation_edges();
    test_user_detach();
    test_review2();
    test_fuzz();
    printf("nxplayers: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
