// SPDX-License-Identifier: MPL-2.0
// nxplayers: Switch controllers -> up to 4 players, automatically (no set-up screen). ONE file, kept identical in
// swhd-base (runtime/src/platform/nxplayers.h: Wii U titles, VPAD P1 + KPAD P2-4) and NativeU
// (backends/wii/platform/switch/src/nxplayers.h: Wii titles, WPAD P1-4); only the guest adapters differ.
//
// The rules (USER 12-30: "automatic, then it just works"):
//  - players in connection order with stable slots: attached Joy-Cons taken off (handheld -> a Joy-Con style) keep
//    handheld's slot and the other way round (also when both show in the same poll or within 1 s); a controller that
//    leaves keeps its slot, and the same npad id with the same kind of controller coming back takes it again; player 1
//    is never left empty for a newcomer; otherwise the lowest slot never used, then the lowest free one. After the
//    controller applet the system re-numbers the npad ids, so the slots are rebuilt in its new order.
//  - every style is read for what it is: handheld / Pro Controller / a Joy-Con pair = a full controller; a single
//    Joy-Con = held sideways (hold type horizontal): its buttons and stick turned into the player's frame.
//  - (USER 12-30 playtest) Joy-Cons held apart are two players: a Joy-Con pair (taken off the console, or already off
//    at the start) splits by itself into two single Joy-Cons held sideways, 0.3 s after it shows, when a player slot is
//    free (auto_split, NX_JOY_AUTOSPLIT, default on). Put back on the console they are player 1's handheld again.
//    By hand: SL + SR of a pair held 0.5 s splits it; a left and a right single Joy-Con both holding SL + SR 1.5 s merge
//    back into one pair, which then stays a pair (no auto split) until it is gone 1 s; in a grip (SL / SR covered) the
//    left one's L or ZL and the right one's R or ZR held together 1.5 s merge as well; 1.5 s of quiet after either.
//  - the system's controller applet (pairing a new Pro Controller, re-ordering) only as a fallback, on a chord:
//    L + R + Minus held 1 s without Plus (handheld too; a single Joy-Con: SL + SR + its Plus / Minus). Plus held too is
//    the runtimes' exit chord (L + R + Plus + Minus), never the applet. After the applet every button still held (the
//    one that closed it, the chord) is swallowed until let go, and no gesture fires before a new hold.
//  - at the exit (nxp_host_stop: the program's own exit path, atexit, the crash paths that reach it) the console gets
//    its Joy-Cons back in their default form: after a split or the applet, single Joy-Cons are merged back into pairs
//    and every other single goes back to dual assignment (nxp_restore_plan; singles the console had before the start
//    are merged too once the applet was used: the system's own default); the hold type is put back as at the start.
//  - motion: only player 1's controller is read (the platform's own gyro code); players 2-4 read flat and still (Yoshi's
//    players 2-4 are Wii U Pro Controllers, which have no sensors; Kirby's are remotes held still).
//
// The sideways single Joy-Con mapping (the face buttons, SL/SR and the stick turned a quarter) follows SDL2's Switch
// joystick backend (devkitPro/SDL, branch switch-sdl-2.28, src/joystick/switch/SDL_sysjoystick.c,
// pad_mapping_left_joy / pad_mapping_right_joy; zlib licence, Copyright (C) 1997-2018 Sam Lantinga): libnx / HID
// report a single Joy-Con's buttons and stick in the Joy-Con's own (vertical) frame, so the turn is ours. Altered:
// the analog stick is turned too (SDL drops it for single Joy-Cons), and Minus / Plus are the pause button.
//
// Words (read by the platform glue, not here): NX_PLAYERS (1..4, default 1 = the old single-controller path),
// NX_JOY_ROTATE (default 1), NX_JOY_AUTOSPLIT (default 1), NX_P2_SYNTH=1 (benchmarks: a scripted second player, nxp_synth), NX_P2_SYNTH_START_S.
//
// Pure C99, also valid C++ (no libnx in the core: tests feed it NxpDevice samples). The libnx glue at the end is
// compiled only on the Switch. One translation unit defines NXPLAYERS_IMPLEMENTATION before including this.
#ifndef NXPLAYERS_H
#define NXPLAYERS_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NXP_MAX_PLAYERS 4
#define NXP_PADS 8         // npad ids No1..No8 = device 0..7
#define NXP_HANDHELD 8     // device 8: the attached Joy-Cons (HidNpadIdType_Handheld)
#define NXP_SYNTH 9        // device 9: the scripted benchmark player (NX_P2_SYNTH)
#define NXP_DEVICES 10

// styles: the values of libnx's HidNpadStyleTag
enum {
    NXP_STYLE_FULLKEY = 1u << 0, NXP_STYLE_HANDHELD = 1u << 1, NXP_STYLE_JOYDUAL = 1u << 2,
    NXP_STYLE_JOYLEFT = 1u << 3, NXP_STYLE_JOYRIGHT = 1u << 4,
    NXP_STYLES = 0x1fu,  // (HW 12-30) the five above; the glue drops the rest (libnx's NpadSystemExt / NpadSystem, bits 29-30)
};
// buttons: the values of libnx's HidNpadButton (A = right face button, B = bottom, X = top, Y = left)
#define NXP_A (1ull << 0)
#define NXP_B (1ull << 1)
#define NXP_X (1ull << 2)
#define NXP_Y (1ull << 3)
#define NXP_STICKL (1ull << 4)
#define NXP_STICKR (1ull << 5)
#define NXP_L (1ull << 6)
#define NXP_R (1ull << 7)
#define NXP_ZL (1ull << 8)
#define NXP_ZR (1ull << 9)
#define NXP_PLUS (1ull << 10)
#define NXP_MINUS (1ull << 11)
#define NXP_LEFT (1ull << 12)
#define NXP_UP (1ull << 13)
#define NXP_RIGHT (1ull << 14)
#define NXP_DOWN (1ull << 15)
#define NXP_LEFT_SL (1ull << 24)
#define NXP_LEFT_SR (1ull << 25)
#define NXP_RIGHT_SL (1ull << 26)
#define NXP_RIGHT_SR (1ull << 27)
#define NXP_FULL_BUTTONS 0xFFFFull  // A..Down: what a player's buttons may hold
#define NXP_STICK_MAX 32767

// One npad as the host reads it: style 0 = not connected. Sticks raw, -32767..32767, +y up.
typedef struct {
    uint32_t style;
    uint64_t buttons;
    int32_t lx, ly, rx, ry;
} NxpDevice;

// One player as the game should see it: a full controller in the player's own frame.
typedef struct {
    int connected;
    int device;      // NXP device index, -1: none
    uint32_t style;  // the device's style
    int single;      // a single Joy-Con held sideways
    uint64_t buttons;  // NXP_A..NXP_DOWN only
    float lx, ly, rx, ry;  // -1..1, +y up
} NxpPlayer;

enum { NXP_ACT_NONE = 0, NXP_ACT_SPLIT, NXP_ACT_MERGE, NXP_ACT_APPLET };
typedef struct {
    int kind;
    int a, b;  // devices (SPLIT: a; MERGE: a = the left Joy-Con, b = the right)
} NxpAction;

typedef void (*NxpLog)(void* user, const char* line);

typedef struct {
    int max_players, rotate_single;
    int slot_dev[NXP_MAX_PLAYERS];       // the device bound to the slot, -1: never used
    int slot_live[NXP_MAX_PLAYERS];      // that device is connected now
    uint32_t slot_style[NXP_MAX_PLAYERS];  // its style when last seen
    uint64_t slot_since[NXP_MAX_PLAYERS];  // when it was bound (ms)
    uint64_t slot_left[NXP_MAX_PLAYERS];   // when its device went (ms)
    int slot_new[NXP_MAX_PLAYERS];         // bound as a newcomer (not back in its own / its Joy-Cons' slot)
    uint64_t quiet_until;                  // no gesture before this (after a split / merge)
    uint32_t prev_style[NXP_DEVICES];
    uint64_t hold_since[NXP_DEVICES];   // gesture timers (ms + 1; 0 = not held)
    int hold_fired[NXP_DEVICES];
    uint64_t applet_since[NXP_DEVICES];
    int applet_fired[NXP_DEVICES];
    NxpPlayer players[NXP_MAX_PLAYERS];
    int assign_touched;  // a split or the applet changed the Joy-Cons' assignment: put back at the exit
    int swallow[NXP_DEVICES];  // after the applet: the device's buttons read as nothing until all are let go
    uint32_t split_ids;        // npad ids (bits 0..7) a split was asked for: dual again at the exit
    int reordered;             // the applet re-numbered the ids: the next binding follows No1..No8 first
    int auto_split;            // a Joy-Con pair splits by itself (nxp_init: 0; the glue sets NX_JOY_AUTOSPLIT, default 1)
    int auto_off[NXP_PADS];    // this id's pair stays a pair (asked once, merged by hand, the applet's): until it goes
    uint64_t gone_since[NXP_PADS];   // (review 2) ms + 1 since the id showed nothing (auto_off re-armed after 1 s of it)
    uint64_t grip_since[NXP_PADS];   // (review 2) ms + 1 since a single held its grip merge button (left L/ZL, right R/ZR)
    int grip_fired[NXP_PADS];
    uint64_t held_back[NXP_PADS];    // (12-30 HW) ms + 1 since Joy-Cons showed while handheld is still there, unbound
} Nxp;

// What the exit does to give the console its Joy-Cons back (nxp_restore_plan): NXP_OP_DUAL a = an npad id (0..7) to
// dual assignment; NXP_OP_MERGE a + b = the left and the right single Joy-Con merged into one pair (both set dual first).
enum { NXP_OP_DUAL = 1, NXP_OP_MERGE };
typedef struct {
    int kind, a, b;
} NxpOp;
#define NXP_MAX_OPS (3 * NXP_PADS)

void nxp_init(Nxp* s, int max_players, int rotate_single);
// One poll: binds slots, fills s->players, and returns the action the host should take (at most one a poll).
NxpAction nxp_update(Nxp* s, const NxpDevice dev[NXP_DEVICES], uint64_t now_ms, NxpLog log, void* user);
// A device read as a player (exposed for tests).
void nxp_normalize(const NxpDevice* d, int rotate_single, NxpPlayer* out);
// Forget every slot (after the controller applet re-numbered the npad ids): the next poll binds them again.
void nxp_reset_slots(Nxp* s);
// The benchmark's second player at `ms` since it joined: a Pro Controller that walks right 1.8 s, left 1.8 s, and
// presses A for 150 ms every second (jump / join / confirm).
void nxp_synth(uint64_t ms, NxpDevice* out);
const char* nxp_style_name(uint32_t style);
// The exit's assignment fix (nothing unless a split or the applet touched it): every left single Joy-Con on No1..No8
// paired with the next right one by id (DUAL left, DUAL right, MERGE left right), the rest DUAL alone, then DUAL for
// every id a split was asked for that is not done yet (its Joy-Cons attached, asleep or off now). Returns the op count
// (<= NXP_MAX_OPS, and <= max_ops).
int nxp_restore_plan(const Nxp* s, const NxpDevice dev[NXP_DEVICES], NxpOp* ops, int max_ops);
// "NX_PLAYERS"-style word value -> 1..4 (anything else: 1)
int nxp_players_word(const char* value);

#ifdef __cplusplus
}
#endif

#ifdef NXPLAYERS_IMPLEMENTATION
#include <stdio.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NXP_JOYS (NXP_STYLE_JOYDUAL | NXP_STYLE_JOYLEFT | NXP_STYLE_JOYRIGHT)
static const uint64_t kNxpGoneMs = 1000, kNxpAutoSplitMs = 300, kNxpSplitMs = 500, kNxpMergeMs = 1500, kNxpAppletMs = 1000, kNxpQuietMs = 1500, kNxpSwapMs = 1000,
                      kNxpGraceMs = 5000;  // a controller that waited for a slot takes one freed only after this

int nxp_players_word(const char* v) {
    if (!v || !v[0] || v[1]) return 1;
    return v[0] >= '1' && v[0] <= '4' ? v[0] - '0' : 1;
}

const char* nxp_style_name(uint32_t style) {
    if (!style) return "none";
    if (style & NXP_STYLE_HANDHELD) return "handheld (Joy-Cons attached)";
    if (style & NXP_STYLE_FULLKEY) return "Pro Controller";
    if (style & NXP_STYLE_JOYDUAL) return "Joy-Con pair";
    if (style & NXP_STYLE_JOYLEFT) return "single Joy-Con (L), sideways";
    if (style & NXP_STYLE_JOYRIGHT) return "single Joy-Con (R), sideways";
    return "other";
}

static float nxp_axis(int32_t v) {
    float f = (float)v / (float)NXP_STICK_MAX;
    return f < -1.0f ? -1.0f : f > 1.0f ? 1.0f : f;
}

static int nxp_single(uint32_t style) {
    return !(style & (NXP_STYLE_JOYDUAL | NXP_STYLE_HANDHELD | NXP_STYLE_FULLKEY)) &&
           (style & (NXP_STYLE_JOYLEFT | NXP_STYLE_JOYRIGHT)) != 0;
}

typedef struct { uint64_t from, to; } NxpPair;
static uint64_t nxp_map(uint64_t b, const NxpPair* p, int n) {
    uint64_t out = 0;
    for (int i = 0; i < n; i++)
        if (b & p[i].from) out |= p[i].to;
    return out;
}

void nxp_normalize(const NxpDevice* d, int rotate, NxpPlayer* out) {
    // held sideways, rail up: the left Joy-Con turned a quarter anticlockwise, the right one clockwise (SDL2's tables)
    static const NxpPair kLeft[] = {
        {NXP_DOWN, NXP_A}, {NXP_LEFT, NXP_B}, {NXP_RIGHT, NXP_X}, {NXP_UP, NXP_Y},
        {NXP_LEFT_SL, NXP_L}, {NXP_LEFT_SR, NXP_R}, {NXP_MINUS, NXP_PLUS}, {NXP_STICKL, NXP_MINUS},
    };
    static const NxpPair kRight[] = {
        {NXP_X, NXP_A}, {NXP_A, NXP_B}, {NXP_Y, NXP_X}, {NXP_B, NXP_Y},
        {NXP_RIGHT_SL, NXP_L}, {NXP_RIGHT_SR, NXP_R}, {NXP_PLUS, NXP_PLUS}, {NXP_STICKR, NXP_MINUS},
    };
    static const NxpPair kUnturned[] = {
        {NXP_LEFT_SL | NXP_RIGHT_SL, NXP_L}, {NXP_LEFT_SR | NXP_RIGHT_SR, NXP_R},
    };
    memset(out, 0, sizeof *out);
    out->device = -1;
    if (!d || !d->style) return;
    out->connected = 1;
    out->style = d->style;
    out->single = nxp_single(d->style);
    if (!out->single) {
        out->buttons = d->buttons & NXP_FULL_BUTTONS;
        out->lx = nxp_axis(d->lx), out->ly = nxp_axis(d->ly);
        out->rx = nxp_axis(d->rx), out->ry = nxp_axis(d->ry);
        return;
    }
    const int left = (d->style & NXP_STYLE_JOYLEFT) != 0;
    if (!rotate) {  // NX_JOY_ROTATE=0: as HID gives it, SL / SR as the shoulders
        out->buttons = (d->buttons & NXP_FULL_BUTTONS) | nxp_map(d->buttons, kUnturned, 2);
        out->lx = nxp_axis(left ? d->lx : d->rx), out->ly = nxp_axis(left ? d->ly : d->ry);
        return;
    }
    if (left) {
        out->buttons = nxp_map(d->buttons, kLeft, (int)(sizeof kLeft / sizeof *kLeft));
        out->lx = nxp_axis(-d->ly), out->ly = nxp_axis(d->lx);  // the Joy-Con's right (rail side) is up
    } else {
        out->buttons = nxp_map(d->buttons, kRight, (int)(sizeof kRight / sizeof *kRight));
        out->lx = nxp_axis(d->ry), out->ly = nxp_axis(-d->rx);  // the Joy-Con's left (rail side) is up
    }
}

void nxp_synth(uint64_t ms, NxpDevice* out) {
    memset(out, 0, sizeof *out);
    out->style = NXP_STYLE_FULLKEY;
    const uint64_t phase = ms % 4000;
    if (phase < 1800) out->lx = NXP_STICK_MAX;
    else if (phase >= 2000 && phase < 3800) out->lx = -NXP_STICK_MAX;
    if (ms % 1000 < 150) out->buttons |= NXP_A;
}

void nxp_reset_slots(Nxp* s) {
    for (int i = 0; i < NXP_MAX_PLAYERS; i++) {
        s->slot_dev[i] = -1, s->slot_live[i] = 0, s->slot_style[i] = 0, s->slot_since[i] = 0, s->slot_left[i] = 0;
        s->slot_new[i] = 0;
        memset(&s->players[i], 0, sizeof s->players[i]);
        s->players[i].device = -1;
    }
    memset(s->prev_style, 0, sizeof s->prev_style);
    // what is still held from the applet (the chord, the button that closed it) is no press and no new gesture
    for (int d = 0; d < NXP_DEVICES; d++) s->swallow[d] = 1, s->hold_fired[d] = 1, s->applet_fired[d] = 1;
    for (int d = 0; d < NXP_PADS; d++) s->grip_fired[d] = 1;
    memset(s->gone_since, 0, sizeof s->gone_since);  // (review 3) an old absence does not re-arm the applet's pairs
    for (int d = 0; d < NXP_PADS; d++) s->auto_off[d] = 1;  // the pairs the player left in the applet stay pairs
    s->reordered = 1;
}

void nxp_init(Nxp* s, int max_players, int rotate_single) {
    memset(s, 0, sizeof *s);
    s->max_players = max_players < 1 ? 1 : max_players > NXP_MAX_PLAYERS ? NXP_MAX_PLAYERS : max_players;
    s->rotate_single = rotate_single;
    for (int i = 0; i < NXP_MAX_PLAYERS; i++) s->slot_dev[i] = -1, s->players[i].device = -1;
}

static void nxp_say(NxpLog log, void* user, const char* line) {
    if (log) log(user, line);
}
static const char* nxp_dev_name(int d) {
    static const char* const kNames[NXP_DEVICES] = {"No1", "No2", "No3", "No4", "No5", "No6", "No7", "No8",
                                                    "Handheld", "synth"};
    return d >= 0 && d < NXP_DEVICES ? kNames[d] : "?";
}
static int nxp_slot_of(const Nxp* s, int d) {
    for (int i = 0; i < s->max_players; i++)
        if (s->slot_dev[i] == d && s->slot_live[i]) return i;
    return -1;
}
// the kind of controller: 1 handheld, 2 Joy-Con(s) held apart, 3 anything else
static int nxp_kind(uint32_t style) {
    return (style & NXP_STYLE_HANDHELD) ? 1 : (style & NXP_JOYS) ? 2 : 3;
}
// a free slot whose controller was the other form of the same Joy-Cons (attached <-> held apart)
static int nxp_swapped(const Nxp* s, int i, uint32_t style) {
    if (s->slot_dev[i] < 0) return 0;  // (a live slot: nxp_open refuses it)
    return ((style & NXP_JOYS) && (s->slot_style[i] & NXP_STYLE_HANDHELD)) ||
           ((style & NXP_STYLE_HANDHELD) && (s->slot_style[i] & NXP_JOYS));
}
// a free slot a device may take: a controller already waiting (it found no slot when it came) takes another's slot
// only once that has been free for a grace, so the owner asleep for a moment gets it back (review 12-30)
static int nxp_open(const Nxp* s, int i, int d, int waiting, uint64_t now_ms) {
    if (s->slot_live[i]) return 0;
    return !waiting || s->slot_dev[i] < 0 || s->slot_dev[i] == d || now_ms - s->slot_left[i] >= kNxpGraceMs;
}
// the slot a newly connected device takes (-1: all taken)
static int nxp_choose(const Nxp* s, int d, uint32_t style, int waiting, uint64_t now_ms) {
    int i;
    for (i = 0; i < s->max_players; i++)  // Joy-Cons taken off / put back just now: the same player
        if (nxp_swapped(s, i, style) && now_ms - s->slot_left[i] <= kNxpSwapMs && nxp_open(s, i, d, waiting, now_ms)) return i;
    for (i = 0; i < s->max_players; i++)  // its own slot, kept while it was away (the same kind of controller)
        if (s->slot_dev[i] == d && !s->slot_live[i] && nxp_kind(s->slot_style[i]) == nxp_kind(style)) return i;
    for (i = 0; i < s->max_players; i++)  // Joy-Cons taken off / put back a while later (docked, then picked up)
        if (nxp_swapped(s, i, style) && nxp_open(s, i, d, waiting, now_ms)) return i;
    if (nxp_open(s, 0, d, waiting, now_ms)) return 0;  // player 1 is never left empty for a newcomer
    for (i = 0; i < s->max_players; i++)
        if (s->slot_dev[i] < 0) return i;
    for (i = 0; i < s->max_players; i++)
        if (nxp_open(s, i, d, waiting, now_ms)) return i;
    return -1;
}

static int nxp_both(uint64_t b, uint64_t x, uint64_t y) { return (b & x) && (b & y); }
// how long a timer (started at its since - 1) has run at now (0 if the clock went back)
static uint64_t nxp_held_ms(uint64_t since, uint64_t now_ms) { return now_ms + 1 >= since ? now_ms + 1 - since : 0; }
static int nxp_split_held(const NxpDevice* d) {
    return nxp_both(d->buttons, NXP_LEFT_SL, NXP_LEFT_SR) || nxp_both(d->buttons, NXP_RIGHT_SL, NXP_RIGHT_SR);
}
static int nxp_applet_held(const NxpDevice* d) {
    // (review 2) not with a stick click: a sideways single's exit chord (yexp) is SL + SR + Minus / Plus + its stick
    if (nxp_single(d->style))
        return nxp_split_held(d) && (d->buttons & (NXP_PLUS | NXP_MINUS)) && !(d->buttons & (NXP_STICKL | NXP_STICKR));
    return (d->buttons & NXP_L) && (d->buttons & NXP_R) && (d->buttons & NXP_MINUS) && !(d->buttons & NXP_PLUS);
}

NxpAction nxp_update(Nxp* s, const NxpDevice dev[NXP_DEVICES], uint64_t now_ms, NxpLog log, void* user) {
    NxpAction act = {NXP_ACT_NONE, -1, -1};
    char line[160];
    int d, i;
    for (d = 0; d < NXP_PADS; d++) {  // a pair that comes again (taken off again) splits again: gone 1 s, not a blip
        if (!dev[d].style && !s->gone_since[d]) s->gone_since[d] = now_ms + 1;
        if (s->gone_since[d] && nxp_held_ms(s->gone_since[d], now_ms) >= kNxpGoneMs) s->auto_off[d] = 0;
        if (dev[d].style) s->gone_since[d] = 0;
    }
    // 1. leaves: the slot stays the player's, for the same controller (or the Joy-Cons) coming back
    for (i = 0; i < s->max_players; i++) {
        if (!s->slot_live[i]) continue;
        d = s->slot_dev[i];
        if (dev[d].style) continue;
        s->slot_live[i] = 0;
        s->slot_left[i] = now_ms;
        snprintf(line, sizeof line, "[players] P%d: %s (%s) disconnected; the slot waits for it", i + 1, nxp_dev_name(d),
                 nxp_style_name(s->slot_style[i]));
        nxp_say(log, user, line);
        // the Joy-Cons were taken off and showed up on their own id a moment before handheld went: they are this player
        for (int j = 0; j < s->max_players; j++) {
            // (bound after this player's controller, within 1 s: not a controller that was there with it from the start)
            // (and bound as a newcomer: a controller back in its own slot stays there)
            if (j == i || !s->slot_live[j] || !s->slot_new[j] || s->slot_since[j] <= s->slot_since[i] ||
                now_ms - s->slot_since[j] > kNxpSwapMs)
                continue;
            const int joys_now = (s->slot_style[j] & NXP_JOYS) && (s->slot_style[i] & NXP_STYLE_HANDHELD);
            const int handheld_now = (s->slot_style[j] & NXP_STYLE_HANDHELD) && (s->slot_style[i] & NXP_JOYS);
            if (!joys_now && !handheld_now) continue;
            s->slot_dev[i] = s->slot_dev[j], s->slot_live[i] = 1, s->slot_style[i] = s->slot_style[j];
            s->slot_since[i] = s->slot_since[j], s->slot_new[i] = 0;
            s->slot_dev[j] = -1, s->slot_live[j] = 0, s->slot_style[j] = 0, s->slot_new[j] = 0;
            snprintf(line, sizeof line, "[players] P%d: %s moves back to P%d (the same controller)", j + 1,
                     nxp_dev_name(s->slot_dev[i]), i + 1);
            nxp_say(log, user, line);
            break;
        }
    }
    // 2. arrivals, handheld first (the console's own controls are player 1 at the start), then No1..No8, synth
    // (after the applet: No1..No8 first, the system's new order, then handheld)
    static const int kOrder[NXP_DEVICES] = {NXP_HANDHELD, 0, 1, 2, 3, 4, 5, 6, 7, NXP_SYNTH};
    static const int kOrderApplet[NXP_DEVICES] = {0, 1, 2, 3, 4, 5, 6, 7, NXP_HANDHELD, NXP_SYNTH};
    const int* order = s->reordered ? kOrderApplet : kOrder;
    s->reordered = 0;
    for (int k = 0; k < NXP_DEVICES; k++) {
        d = order[k];
        if (!dev[d].style || nxp_slot_of(s, d) >= 0) {
            if (d < NXP_PADS) s->held_back[d] = 0;
            continue;
        }
        // (12-30 HW, "3 controllers") a Joy-Con pair that shows while the console's handheld is still there is most likely those
        // Joy-Cons taken off a moment early: held back up to 1 s (no player 2 that joins and leaves again); when handheld
        // goes meanwhile they are player 1 at once (the swap rule); still there after 1 s, they are someone else's
        const int was_held = d < NXP_PADS && s->held_back[d] != 0;
        int own = 0;  // (a controller back in its own kept slot is not held back)
        for (int k2 = 0; k2 < s->max_players; k2++) own |= s->slot_dev[k2] == d && !s->slot_live[k2];
        if (d < NXP_PADS && dev[d].style == NXP_STYLE_JOYDUAL && !own) {
            int handheld_live = 0;  // (bound before this poll: Joy-Cons there with it from the start are someone else's)
            for (int k2 = 0; k2 < s->max_players; k2++)
                handheld_live |= s->slot_live[k2] && (s->slot_style[k2] & NXP_STYLE_HANDHELD) && s->slot_since[k2] < now_ms;
            if (handheld_live) {
                if (!s->held_back[d]) s->held_back[d] = now_ms + 1;
                if (nxp_held_ms(s->held_back[d], now_ms) < kNxpSwapMs) continue;
            }
        }
        // (a held-back controller is no waiting one: it may take handheld's freed slot at once, the swap rule)
        i = nxp_choose(s, d, dev[d].style, s->prev_style[d] != 0 && !was_held, now_ms);
        if (i < 0) {
            if (d < NXP_PADS) s->held_back[d] = 0;
            if (!s->prev_style[d]) {
                snprintf(line, sizeof line, "[players] %s (%s) connected, but all %d players are taken", nxp_dev_name(d),
                         nxp_style_name(dev[d].style), s->max_players);
                nxp_say(log, user, line);
            }
            continue;
        }
        const int returning = s->slot_dev[i] == d || (s->slot_dev[i] >= 0 && nxp_swapped(s, i, dev[d].style));
        s->slot_dev[i] = d, s->slot_live[i] = 1, s->slot_style[i] = dev[d].style, s->slot_since[i] = now_ms;
        if (d < NXP_PADS && s->held_back[d]) s->slot_since[i] = s->held_back[d] - 1, s->held_back[d] = 0;  // there since
        s->slot_new[i] = !returning;
        snprintf(line, sizeof line, "[players] P%d: %s, %s", i + 1, nxp_dev_name(d), nxp_style_name(dev[d].style));
        nxp_say(log, user, line);
    }
    // 3. style changes of a bound device (a pair split or merged on the same id)
    for (i = 0; i < s->max_players; i++) {
        if (!s->slot_live[i]) continue;
        d = s->slot_dev[i];
        if (dev[d].style == s->slot_style[i]) continue;
        snprintf(line, sizeof line, "[players] P%d: %s now %s (was %s)", i + 1, nxp_dev_name(d), nxp_style_name(dev[d].style),
                 nxp_style_name(s->slot_style[i]));
        nxp_say(log, user, line);
        s->slot_style[i] = dev[d].style;
    }
    // 4. the players
    for (d = 0; d < NXP_DEVICES; d++)
        if (!dev[d].buttons) s->swallow[d] = 0;
    for (i = 0; i < s->max_players; i++) {
        if (s->slot_live[i]) {
            nxp_normalize(&dev[s->slot_dev[i]], s->rotate_single, &s->players[i]);
            s->players[i].device = s->slot_dev[i];
            if (s->swallow[s->slot_dev[i]]) s->players[i].buttons = 0;
        } else {
            memset(&s->players[i], 0, sizeof s->players[i]);
            s->players[i].device = -1;
        }
    }
    // 5. gestures (only with room for a second player)
    if (s->max_players > 1) {
        int merge_left = -1, merge_right = -1, free_slot = 0;
        const int quiet = now_ms < s->quiet_until;
        for (i = 0; i < s->max_players; i++)  // (review 2) a slot whose owner just slept is not free for a split yet
            if (nxp_open(s, i, -1, 1, now_ms)) free_slot = 1;
        for (d = 0; d <= NXP_HANDHELD; d++) {
            const NxpDevice* x = &dev[d];
            const int applet = x->style && nxp_applet_held(x);
            if (!applet) s->applet_since[d] = 0, s->applet_fired[d] = 0;
            else if (!s->applet_since[d]) {
                s->applet_since[d] = now_ms + 1;
                snprintf(line, sizeof line, "[players] %s: L + R + Minus seen (%s)", nxp_dev_name(d), nxp_style_name(x->style));
                nxp_say(log, user, line);  // (HW 12-30) every gesture seen is logged, fired or not
            }
            if (applet && !s->applet_fired[d] && nxp_held_ms(s->applet_since[d], now_ms) >= kNxpAppletMs &&
                act.kind == NXP_ACT_NONE) {
                act.kind = NXP_ACT_APPLET, act.a = d;
                s->applet_fired[d] = 1;
                snprintf(line, sizeof line, "[players] %s: the controller applet (pair / re-order controllers)", nxp_dev_name(d));
                nxp_say(log, user, line);
            }
            if (d == NXP_HANDHELD) continue;  // split / merge: Joy-Cons held apart only
            const int held = x->style && nxp_split_held(x);
            if (!held) s->hold_since[d] = 0, s->hold_fired[d] = 0;
            else if (!s->hold_since[d]) {
                s->hold_since[d] = now_ms + 1;
                snprintf(line, sizeof line, "[players] %s: SL + SR seen (%s)", nxp_dev_name(d), nxp_style_name(x->style));
                nxp_say(log, user, line);
            }
            const uint64_t held_ms = held ? nxp_held_ms(s->hold_since[d], now_ms) : 0;
            if (held && !s->hold_fired[d] && !quiet && held_ms >= kNxpSplitMs && (x->style & NXP_STYLE_JOYDUAL) &&
                act.kind == NXP_ACT_NONE) {
                s->hold_fired[d] = 1;
                if (free_slot) {
                    act.kind = NXP_ACT_SPLIT, act.a = d;
                    snprintf(line, sizeof line, "[players] %s: SL + SR held, the Joy-Con pair splits into two players", nxp_dev_name(d));
                } else {
                    snprintf(line, sizeof line, "[players] %s: SL + SR held, but all %d players are taken: no split", nxp_dev_name(d),
                             s->max_players);
                }
                nxp_say(log, user, line);
            }
            if (held && !s->hold_fired[d] && !quiet && held_ms >= kNxpMergeMs && nxp_single(x->style) &&
                !(x->buttons & (NXP_PLUS | NXP_MINUS))) {
                if (x->style & NXP_STYLE_JOYLEFT) merge_left = d;
                else merge_right = d;
            }
        }
        // (review 2/3) a grip covers SL / SR: a left single's L or ZL and a right single's R or ZR held together 1.5 s merge
        // too (buttons a sideways single leaves unmapped: the game sees nothing, no pause)
        {
            int grip_left = -1, grip_right = -1;
            for (d = 0; d < NXP_PADS; d++) {
                const NxpDevice* x = &dev[d];
                const int grip = nxp_single(x->style) && !nxp_split_held(x) &&
                                 (((x->style & NXP_STYLE_JOYLEFT) && (x->buttons & (NXP_L | NXP_ZL))) ||
                                  ((x->style & NXP_STYLE_JOYRIGHT) && (x->buttons & (NXP_R | NXP_ZR))));
                if (!grip) s->grip_since[d] = 0, s->grip_fired[d] = 0;
                else if (!s->grip_since[d]) s->grip_since[d] = now_ms + 1;
                if (grip && !s->grip_fired[d] && !quiet && nxp_held_ms(s->grip_since[d], now_ms) >= kNxpMergeMs) {
                    if (x->style & NXP_STYLE_JOYLEFT) grip_left = d;
                    else grip_right = d;
                }
            }
            if (grip_left >= 0 && grip_right >= 0 && (merge_left < 0 || merge_right < 0)) {
                merge_left = grip_left, merge_right = grip_right;
                s->grip_fired[grip_left] = s->grip_fired[grip_right] = 1;
            }
        }
        if (merge_left >= 0 && merge_right >= 0 && act.kind == NXP_ACT_NONE) {
            act.kind = NXP_ACT_MERGE, act.a = merge_left, act.b = merge_right;
            s->hold_fired[merge_left] = s->hold_fired[merge_right] = 1;
            s->auto_off[merge_left] = 1;  // merged by hand: it stays a pair
            s->swallow[merge_left] = s->swallow[merge_right] = 1;  // (review 3) the held buttons are the gesture's, not the game's
            snprintf(line, sizeof line, "[players] %s + %s: held on both (SL + SR, or L / ZL + R / ZR in a grip), the Joy-Cons join as one pair",
                     nxp_dev_name(merge_left), nxp_dev_name(merge_right));
            nxp_say(log, user, line);
        }
        // Joy-Cons held apart are two players: a pair bound 0.3 s splits by itself (once a showing; a free slot)
        for (i = 0; i < s->max_players && s->auto_split && free_slot && !quiet && act.kind == NXP_ACT_NONE; i++) {
            d = s->slot_dev[i];
            // (a pair that showed while handheld was there was held back 1 s, its since its first showing: step 2)
            const uint64_t wait_ms = kNxpAutoSplitMs;
            if (!s->slot_live[i] || d < 0 || d >= NXP_PADS || s->auto_off[d] || dev[d].style != NXP_STYLE_JOYDUAL ||
                nxp_held_ms(s->slot_since[i] + 1, now_ms) < wait_ms)
                continue;
            s->auto_off[d] = 1;  // asked once (a failed split is not asked again every poll)
            act.kind = NXP_ACT_SPLIT, act.a = d;
            snprintf(line, sizeof line, "[players] P%d: %s, Joy-Cons held apart: two players (each Joy-Con sideways)", i + 1,
                     nxp_dev_name(d));
            nxp_say(log, user, line);
        }
    }
    if (act.kind == NXP_ACT_SPLIT || act.kind == NXP_ACT_MERGE) s->quiet_until = now_ms + kNxpQuietMs;
    if (act.kind == NXP_ACT_SPLIT || act.kind == NXP_ACT_APPLET) s->assign_touched = 1;
    if (act.kind == NXP_ACT_SPLIT && act.a < NXP_PADS) s->split_ids |= 1u << act.a;
    for (d = 0; d < NXP_DEVICES; d++) s->prev_style[d] = dev[d].style;
    return act;
}

static int nxp_add_op(NxpOp* ops, int n, int max_ops, int kind, int a, int b) {
    if (n < max_ops) ops[n].kind = kind, ops[n].a = a, ops[n].b = b;
    return n < max_ops ? n + 1 : n;
}

int nxp_restore_plan(const Nxp* s, const NxpDevice dev[NXP_DEVICES], NxpOp* ops, int max_ops) {
    int n = 0, used[NXP_PADS] = {0};
    if (!s->assign_touched || max_ops <= 0) return 0;
    for (int l = 0; l < NXP_PADS; l++) {
        if (!nxp_single(dev[l].style) || !(dev[l].style & NXP_STYLE_JOYLEFT)) continue;
        for (int r = 0; r < NXP_PADS; r++) {
            if (used[r] || !nxp_single(dev[r].style) || !(dev[r].style & NXP_STYLE_JOYRIGHT)) continue;
            if (n + 3 > max_ops) return n;
            used[l] = used[r] = 1;
            n = nxp_add_op(ops, n, max_ops, NXP_OP_DUAL, l, -1);
            n = nxp_add_op(ops, n, max_ops, NXP_OP_DUAL, r, -1);
            n = nxp_add_op(ops, n, max_ops, NXP_OP_MERGE, l, r);
            break;
        }
    }
    for (int d = 0; d < NXP_PADS; d++)
        if (!used[d] && nxp_single(dev[d].style)) used[d] = 1, n = nxp_add_op(ops, n, max_ops, NXP_OP_DUAL, d, -1);
    for (int d = 0; d < NXP_PADS; d++)
        if (!used[d] && (s->split_ids >> d & 1)) n = nxp_add_op(ops, n, max_ops, NXP_OP_DUAL, d, -1);
    return n;
}

#ifdef __cplusplus
}
#endif

// ---- the libnx glue (Switch only)
#ifdef __SWITCH__
#include <switch.h>
#include <stdlib.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    Nxp core;
    PadState pads[NXP_HANDHELD + 1];
    int started, synth;
    int stopped;  // nxp_host_stop began: polls and actions do nothing more (atomic: it may run on another thread)
    int stop_done;  // its put-back is over (a second caller waits for it, bounded)
    int acting;     // nxp_host_act is talking to HID / the applet (the stop waits for it, bounded)
    uint64_t synth_start_ms, start_ms;
    HidNpadJoyHoldType hold_saved;  // the hold type before ours (put back at the exit)
    int hold_saved_ok;
} NxpHost;

static inline void nxp_host_stop(NxpHost* h, NxpLog log, void* user);
static NxpHost* g_nxp_exit_host;  // the host atexit puts back (one per program)
static void nxp_host_atexit(void) {
    if (g_nxp_exit_host) nxp_host_stop(g_nxp_exit_host, 0, 0);
}

static uint64_t nxp_now_ms(void) { return armTicksToNs(armGetSystemTick()) / 1000000ull; }

// The words, the HID set-up for max_players, one PadState per npad id.
static inline void nxp_host_start(NxpHost* h, int max_players) {
    const char* rot = getenv("NX_JOY_ROTATE");
    nxp_init(&h->core, max_players, !(rot && rot[0] == '0'));
    const char* autosplit = getenv("NX_JOY_AUTOSPLIT");
    h->core.auto_split = !(autosplit && autosplit[0] == '0');
    const char* syn = getenv("NX_P2_SYNTH");
    h->synth = syn && syn[0] == '1';
    const char* at = getenv("NX_P2_SYNTH_START_S");
    h->synth_start_ms = at ? (uint64_t)strtoul(at, 0, 10) * 1000ull : 0;
    padConfigureInput((u32)h->core.max_players, HidNpadStyleSet_NpadStandard);
    h->hold_saved_ok = R_SUCCEEDED(hidGetNpadJoyHoldType(&h->hold_saved));
    hidSetNpadJoyHoldType(HidNpadJoyHoldType_Horizontal);
    for (int i = 0; i < NXP_PADS; i++) padInitialize(&h->pads[i], (HidNpadIdType)i);
    padInitialize(&h->pads[NXP_HANDHELD], HidNpadIdType_Handheld);
    h->start_ms = nxp_now_ms();
    h->stopped = h->stop_done = h->acting = 0;
    h->started = 1;
    if (!g_nxp_exit_host) {
        g_nxp_exit_host = h;
        atexit(nxp_host_atexit);  // exit() and a return from main; the platform's own exit paths call nxp_host_stop
    }
}

static inline HidNpadIdType nxp_npad_id(int d) { return d == NXP_HANDHELD ? HidNpadIdType_Handheld : (HidNpadIdType)d; }

// One poll: reads every npad and assigns the players. Returns what a gesture asked: the caller publishes this poll's
// input first (for the applet: nothing held, since it blocks this thread), then calls nxp_host_act.
static inline NxpAction nxp_host_poll(NxpHost* h, NxpLog log, void* user) {
    NxpAction none = {NXP_ACT_NONE, -1, -1};
    if (!h->started || __atomic_load_n(&h->stopped, __ATOMIC_SEQ_CST)) return none;
    NxpDevice dev[NXP_DEVICES];
    memset(dev, 0, sizeof dev);
    for (int d = 0; d <= NXP_HANDHELD; d++) {
        PadState* p = &h->pads[d];
        padUpdate(p);
        if (!padIsConnected(p)) continue;
        dev[d].style = padGetStyleSet(p) & NXP_STYLES;  // only the styles named here: == / != compare them
        dev[d].buttons = padGetButtons(p);
        const HidAnalogStickState l = padGetStickPos(p, 0), r = padGetStickPos(p, 1);
        dev[d].lx = l.x, dev[d].ly = l.y, dev[d].rx = r.x, dev[d].ry = r.y;
    }
    const uint64_t now = nxp_now_ms();
    if (h->synth && now - h->start_ms >= h->synth_start_ms) nxp_synth(now - h->start_ms - h->synth_start_ms, &dev[NXP_SYNTH]);
    return nxp_update(&h->core, dev, now, log, user);
}

// What a gesture asked (nxp_host_poll's answer). The applet blocks this thread until the player closes it.
static inline void nxp_host_act(NxpHost* h, NxpAction act, NxpLog log, void* user) {
    if (act.kind == NXP_ACT_NONE) return;
    // (with the stop's exchange: either the stop sees this action under way and waits, or this sees the stop and skips)
    __atomic_store_n(&h->acting, 1, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&h->stopped, __ATOMIC_SEQ_CST)) {
        __atomic_store_n(&h->acting, 0, __ATOMIC_SEQ_CST);
        return;
    }
    char line[160];
    const char* call = "?";
    Result rc = 0;
    if (act.kind == NXP_ACT_SPLIT) {
        call = "hidSetNpadJoyAssignmentModeSingleByDefault";
        rc = hidSetNpadJoyAssignmentModeSingleByDefault(nxp_npad_id(act.a));
    } else if (act.kind == NXP_ACT_MERGE) {  // both ids back to dual first (libnx: hidMergeSingleJoyAsDualJoy)
        call = "hidSetNpadJoyAssignmentModeDual x2 + hidMergeSingleJoyAsDualJoy";
        rc = hidSetNpadJoyAssignmentModeDual(nxp_npad_id(act.a));
        if (R_SUCCEEDED(rc)) rc = hidSetNpadJoyAssignmentModeDual(nxp_npad_id(act.b));
        if (R_SUCCEEDED(rc)) rc = hidMergeSingleJoyAsDualJoy(nxp_npad_id(act.a), nxp_npad_id(act.b));
    } else if (act.kind == NXP_ACT_APPLET) {
        call = "hidLaShowControllerSupport";
        HidLaControllerSupportArg arg;
        HidLaControllerSupportResultInfo info;
        hidLaCreateControllerSupportArg(&arg);
        arg.hdr.player_count_max = (s8)h->core.max_players;
        // (libnx: the applet shows only when "needed") one more than the players there now, so it asks for a controller
        int live = 0;
        for (int i = 0; i < h->core.max_players; i++) live += h->core.slot_live[i];
        arg.hdr.player_count_min = (s8)(live < h->core.max_players ? live + 1 : h->core.max_players);
        rc = hidLaShowControllerSupport(&info, &arg);
        if (R_SUCCEEDED(rc)) nxp_reset_slots(&h->core);  // the system re-numbered the ids: players follow its order
    }
    __atomic_store_n(&h->acting, 0, __ATOMIC_SEQ_CST);
    snprintf(line, sizeof line, "[players] action %d: rc 0x%x (%s, %s%s%s)", act.kind, (unsigned)rc, call, nxp_dev_name(act.a),
             act.b >= 0 ? " + " : "", act.b >= 0 ? nxp_dev_name(act.b) : "");
    if (log) log(user, line);
}

// The exit: the Joy-Cons' assignment and the hold type as the console had them (nxp_restore_plan). Once; safe from any
// thread and after a crash (hid's own calls only, the styles read from shared memory, no PadState of the input thread).
static inline void nxp_host_stop(NxpHost* h, NxpLog log, void* user) {
    if (!h || !h->started) return;
    if (__atomic_exchange_n(&h->stopped, 1, __ATOMIC_SEQ_CST)) {  // another thread puts back: wait for it (2 s at most)
        for (int i = 0; i < 200 && !__atomic_load_n(&h->stop_done, __ATOMIC_SEQ_CST); i++) svcSleepThread(10000000ll);
        return;
    }
    // a split / merge under way lands first (2 s at most: the applet may hold the input thread much longer)
    for (int i = 0; i < 200 && __atomic_load_n(&h->acting, __ATOMIC_SEQ_CST); i++) svcSleepThread(10000000ll);
    NxpDevice dev[NXP_DEVICES];
    memset(dev, 0, sizeof dev);
    for (int d = 0; d < NXP_PADS; d++) dev[d].style = hidGetNpadStyleSet((HidNpadIdType)d) & NXP_STYLES;
    NxpOp ops[NXP_MAX_OPS];
    const int n = nxp_restore_plan(&h->core, dev, ops, NXP_MAX_OPS);
    int failed = 0;
    for (int i = 0; i < n; i++) {
        const Result rc = ops[i].kind == NXP_OP_MERGE
                              ? hidMergeSingleJoyAsDualJoy((HidNpadIdType)ops[i].a, (HidNpadIdType)ops[i].b)
                              : hidSetNpadJoyAssignmentModeDual((HidNpadIdType)ops[i].a);
        if (R_FAILED(rc)) failed++;
    }
    const Result hold_rc = h->hold_saved_ok ? hidSetNpadJoyHoldType(h->hold_saved) : 0;
    char line[128];
    snprintf(line, sizeof line, "[players] exit: %d assignment change(s) put back (%d failed), hold type %s (rc 0x%x)", n,
             failed, h->hold_saved_ok ? "put back" : "unknown, left", (unsigned)hold_rc);
    if (log) log(user, line);
    __atomic_store_n(&h->stop_done, 1, __ATOMIC_SEQ_CST);
}

#ifdef __cplusplus
}
#endif
#endif  // __SWITCH__
#endif  // NXPLAYERS_IMPLEMENTATION
#endif  // NXPLAYERS_H
