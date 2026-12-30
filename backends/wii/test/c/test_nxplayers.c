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
    check(s.players[3].device == 4, "a waiting controller takes a freed slot");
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
    clear();
    dev[NXP_HANDHELD].style = NXP_STYLE_HANDHELD;
    poll_at(&s, 1000);
    dev[0].style = NXP_STYLE_JOYDUAL;
    poll_at(&s, 1100);
    check(s.players[1].device == 0, "race: the pair first shows as P2");
    dev[NXP_HANDHELD].style = 0;
    poll_at(&s, 1200);
    check(s.players[0].device == 0 && s.players[0].connected && !s.players[1].connected, "race: the pair moves back to P1");
    check(logged("moves back to P1"), "race: logged");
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
    printf("nxplayers: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
