// SPDX-License-Identifier: MPL-2.0
// nxplayers: Switch controllers -> up to 4 players, automatically (no set-up screen). ONE file, kept identical in
// swhd-base (runtime/src/platform/nxplayers.h: Wii U titles, VPAD P1 + KPAD P2-4) and NativeU
// (backends/wii/platform/switch/src/nxplayers.h: Wii titles, WPAD P1-4); only the guest adapters differ.
//
// The rules (USER 12-30: "automatic, then it just works"):
//  - players in connection order with stable slots: a controller that leaves keeps its slot, and the same npad id
//    coming back takes it again; attached Joy-Cons taken off (handheld -> a Joy-Con style) keep handheld's slot and the
//    other way round; otherwise the lowest slot never used, then the lowest free one.
//  - every style is read for what it is: handheld / Pro Controller / a Joy-Con pair = a full controller; a single
//    Joy-Con = held sideways (hold type horizontal): its buttons and stick turned into the player's frame.
//  - a Joy-Con pair held apart splits into two players when SL + SR of either is held 0.5 s (the system's own gesture);
//    a left and a right single Joy-Con both holding SL + SR 0.5 s merge back into one pair.
//  - the system's controller applet (pairing a new Pro Controller, re-ordering) only as a fallback, on a chord:
//    L + R + Minus held 1 s (a single Joy-Con: SL + SR + its Plus / Minus).
//
// The sideways single Joy-Con mapping (the face buttons, SL/SR and the stick turned a quarter) follows SDL2's Switch
// joystick backend (devkitPro/SDL, branch switch-sdl-2.28, src/joystick/switch/SDL_sysjoystick.c,
// pad_mapping_left_joy / pad_mapping_right_joy; zlib licence, Copyright (C) 1997-2018 Sam Lantinga): libnx / HID
// report a single Joy-Con's buttons and stick in the Joy-Con's own (vertical) frame, so the turn is ours. Altered:
// the analog stick is turned too (SDL drops it for single Joy-Cons), and Minus / Plus are the pause button.
//
// Words (read by the platform glue, not here): NX_PLAYERS (1..4, default 1 = the old single-controller path),
// NX_JOY_ROTATE (default 1), NX_P2_SYNTH=1 (benchmarks: a scripted second player, nxp_synth), NX_P2_SYNTH_START_S.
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
    uint32_t prev_style[NXP_DEVICES];
    uint64_t hold_since[NXP_DEVICES];   // gesture timers (ms; 0 = not held)
    int hold_fired[NXP_DEVICES];
    uint64_t applet_since[NXP_DEVICES];
    int applet_fired[NXP_DEVICES];
    NxpPlayer players[NXP_MAX_PLAYERS];
} Nxp;

void nxp_init(Nxp* s, int max_players, int rotate_single);
// One poll: binds slots, fills s->players, and returns the action the host should take (at most one a poll).
NxpAction nxp_update(Nxp* s, const NxpDevice dev[NXP_DEVICES], uint64_t now_ms, NxpLog log, void* user);
// A device read as a player (exposed for tests).
void nxp_normalize(const NxpDevice* d, int rotate_single, NxpPlayer* out);
// The benchmark's second player at `ms` since it joined: a Pro Controller that walks right 1.8 s, left 1.8 s, and
// presses A for 150 ms every second (jump / join / confirm).
void nxp_synth(uint64_t ms, NxpDevice* out);
const char* nxp_style_name(uint32_t style);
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
static const uint64_t kNxpSplitMs = 500, kNxpAppletMs = 1000;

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
// the slot a newly connected device takes (-1: all taken)
static int nxp_choose(const Nxp* s, int d, uint32_t style) {
    int i;
    for (i = 0; i < s->max_players; i++)  // its own slot, kept while it was away
        if (s->slot_dev[i] == d && !s->slot_live[i]) return i;
    for (i = 0; i < s->max_players; i++) {  // Joy-Cons taken off / put back: the same player
        if (s->slot_live[i] || s->slot_dev[i] < 0) continue;
        if ((style & NXP_JOYS) && (s->slot_style[i] & NXP_STYLE_HANDHELD)) return i;
        if ((style & NXP_STYLE_HANDHELD) && (s->slot_style[i] & NXP_JOYS)) return i;
    }
    for (i = 0; i < s->max_players; i++)
        if (s->slot_dev[i] < 0) return i;
    for (i = 0; i < s->max_players; i++)
        if (!s->slot_live[i]) return i;
    return -1;
}

static int nxp_both(uint64_t b, uint64_t x, uint64_t y) { return (b & x) && (b & y); }
static int nxp_split_held(const NxpDevice* d) {
    return nxp_both(d->buttons, NXP_LEFT_SL, NXP_LEFT_SR) || nxp_both(d->buttons, NXP_RIGHT_SL, NXP_RIGHT_SR);
}
static int nxp_applet_held(const NxpDevice* d) {
    if (nxp_single(d->style)) return nxp_split_held(d) && (d->buttons & (NXP_PLUS | NXP_MINUS));
    return (d->buttons & NXP_L) && (d->buttons & NXP_R) && (d->buttons & NXP_MINUS);
}

NxpAction nxp_update(Nxp* s, const NxpDevice dev[NXP_DEVICES], uint64_t now_ms, NxpLog log, void* user) {
    NxpAction act = {NXP_ACT_NONE, -1, -1};
    char line[160];
    int d, i;
    // 1. leaves: the slot stays the player's, for the same controller (or the Joy-Cons) coming back
    for (i = 0; i < s->max_players; i++) {
        if (!s->slot_live[i]) continue;
        d = s->slot_dev[i];
        if (dev[d].style) continue;
        s->slot_live[i] = 0;
        snprintf(line, sizeof line, "[players] P%d: %s (%s) disconnected; the slot waits for it", i + 1, nxp_dev_name(d),
                 nxp_style_name(s->slot_style[i]));
        nxp_say(log, user, line);
    }
    // 2. arrivals, handheld first (the console's own controls are player 1 at the start), then No1..No8, synth
    static const int kOrder[NXP_DEVICES] = {NXP_HANDHELD, 0, 1, 2, 3, 4, 5, 6, 7, NXP_SYNTH};
    for (int k = 0; k < NXP_DEVICES; k++) {
        d = kOrder[k];
        if (!dev[d].style || nxp_slot_of(s, d) >= 0) continue;
        i = nxp_choose(s, d, dev[d].style);
        if (i < 0) {
            if (!s->prev_style[d]) {
                snprintf(line, sizeof line, "[players] %s (%s) connected, but all %d players are taken", nxp_dev_name(d),
                         nxp_style_name(dev[d].style), s->max_players);
                nxp_say(log, user, line);
            }
            continue;
        }
        s->slot_dev[i] = d, s->slot_live[i] = 1, s->slot_style[i] = dev[d].style;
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
    for (i = 0; i < s->max_players; i++) {
        if (s->slot_live[i]) {
            nxp_normalize(&dev[s->slot_dev[i]], s->rotate_single, &s->players[i]);
            s->players[i].device = s->slot_dev[i];
        } else {
            memset(&s->players[i], 0, sizeof s->players[i]);
            s->players[i].device = -1;
        }
    }
    // 5. gestures (only with room for a second player)
    if (s->max_players > 1) {
        int merge_left = -1, merge_right = -1;
        for (d = 0; d < NXP_PADS; d++) {
            const NxpDevice* x = &dev[d];
            const int held = x->style && nxp_split_held(x);
            if (!held) s->hold_since[d] = 0, s->hold_fired[d] = 0;
            else if (!s->hold_since[d]) s->hold_since[d] = now_ms ? now_ms : 1;
            const int long_enough = held && now_ms - s->hold_since[d] >= kNxpSplitMs && !s->hold_fired[d];
            if (long_enough && (x->style & NXP_STYLE_JOYDUAL) && act.kind == NXP_ACT_NONE) {
                act.kind = NXP_ACT_SPLIT, act.a = d;
                s->hold_fired[d] = 1;
                snprintf(line, sizeof line, "[players] %s: SL + SR held, the Joy-Con pair splits into two players", nxp_dev_name(d));
                nxp_say(log, user, line);
            }
            if (long_enough && nxp_single(x->style) && !(x->buttons & (NXP_PLUS | NXP_MINUS))) {
                if (x->style & NXP_STYLE_JOYLEFT) merge_left = d;
                else merge_right = d;
            }
            const int applet = x->style && nxp_applet_held(x);
            if (!applet) s->applet_since[d] = 0, s->applet_fired[d] = 0;
            else if (!s->applet_since[d]) s->applet_since[d] = now_ms ? now_ms : 1;
            if (applet && !s->applet_fired[d] && now_ms - s->applet_since[d] >= kNxpAppletMs && act.kind == NXP_ACT_NONE) {
                act.kind = NXP_ACT_APPLET, act.a = d;
                s->applet_fired[d] = 1;
                snprintf(line, sizeof line, "[players] %s: the controller applet (pair / re-order controllers)", nxp_dev_name(d));
                nxp_say(log, user, line);
            }
        }
        if (merge_left >= 0 && merge_right >= 0 && act.kind == NXP_ACT_NONE) {
            act.kind = NXP_ACT_MERGE, act.a = merge_left, act.b = merge_right;
            s->hold_fired[merge_left] = s->hold_fired[merge_right] = 1;
            snprintf(line, sizeof line, "[players] %s + %s: SL + SR held on both, the Joy-Cons join as one pair",
                     nxp_dev_name(merge_left), nxp_dev_name(merge_right));
            nxp_say(log, user, line);
        }
    }
    for (d = 0; d < NXP_DEVICES; d++) s->prev_style[d] = dev[d].style;
    return act;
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
    uint64_t synth_start_ms, start_ms;
} NxpHost;

static uint64_t nxp_now_ms(void) { return armTicksToNs(armGetSystemTick()) / 1000000ull; }

// The words, the HID set-up for max_players, one PadState per npad id.
static inline void nxp_host_start(NxpHost* h, int max_players) {
    const char* rot = getenv("NX_JOY_ROTATE");
    nxp_init(&h->core, max_players, !(rot && rot[0] == '0'));
    const char* syn = getenv("NX_P2_SYNTH");
    h->synth = syn && syn[0] == '1';
    const char* at = getenv("NX_P2_SYNTH_START_S");
    h->synth_start_ms = at ? (uint64_t)strtoul(at, 0, 10) * 1000ull : 0;
    padConfigureInput((u32)h->core.max_players, HidNpadStyleSet_NpadStandard);
    hidSetNpadJoyHoldType(HidNpadJoyHoldType_Horizontal);
    for (int i = 0; i < NXP_PADS; i++) padInitialize(&h->pads[i], (HidNpadIdType)i);
    padInitialize(&h->pads[NXP_HANDHELD], HidNpadIdType_Handheld);
    h->start_ms = nxp_now_ms();
    h->started = 1;
}

static inline HidNpadIdType nxp_npad_id(int d) { return d == NXP_HANDHELD ? HidNpadIdType_Handheld : (HidNpadIdType)d; }

// One poll: reads every npad, assigns the players, and does what a gesture asked.
static inline void nxp_host_poll(NxpHost* h, NxpLog log, void* user) {
    if (!h->started) return;
    NxpDevice dev[NXP_DEVICES];
    memset(dev, 0, sizeof dev);
    for (int d = 0; d <= NXP_HANDHELD; d++) {
        PadState* p = &h->pads[d];
        padUpdate(p);
        if (!padIsConnected(p)) continue;
        dev[d].style = padGetStyleSet(p);
        dev[d].buttons = padGetButtons(p);
        const HidAnalogStickState l = padGetStickPos(p, 0), r = padGetStickPos(p, 1);
        dev[d].lx = l.x, dev[d].ly = l.y, dev[d].rx = r.x, dev[d].ry = r.y;
    }
    const uint64_t now = nxp_now_ms();
    if (h->synth && now - h->start_ms >= h->synth_start_ms) nxp_synth(now - h->start_ms - h->synth_start_ms, &dev[NXP_SYNTH]);
    const NxpAction act = nxp_update(&h->core, dev, now, log, user);
    char line[96];
    Result rc = 0;
    if (act.kind == NXP_ACT_SPLIT) {
        rc = hidSetNpadJoyAssignmentModeSingleByDefault(nxp_npad_id(act.a));
    } else if (act.kind == NXP_ACT_MERGE) {
        rc = hidSetNpadJoyAssignmentModeDual(nxp_npad_id(act.a));
        if (R_SUCCEEDED(rc)) rc = hidMergeSingleJoyAsDualJoy(nxp_npad_id(act.a), nxp_npad_id(act.b));
    } else if (act.kind == NXP_ACT_APPLET) {
        HidLaControllerSupportArg arg;
        HidLaControllerSupportResultInfo info;
        hidLaCreateControllerSupportArg(&arg);
        arg.hdr.player_count_max = (s8)h->core.max_players;
        rc = hidLaShowControllerSupport(&info, &arg);
    }
    if (act.kind != NXP_ACT_NONE) {
        snprintf(line, sizeof line, "[players] action %d: rc 0x%x", act.kind, (unsigned)rc);
        if (log) log(user, line);
    }
}

#ifdef __cplusplus
}
#endif
#endif  // __SWITCH__
#endif  // NXPLAYERS_IMPLEMENTATION
#endif  // NXPLAYERS_H
