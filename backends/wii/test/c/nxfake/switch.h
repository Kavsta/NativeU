// SPDX-License-Identifier: MPL-2.0
// A fake libnx (the few HID / pad / applet calls nxplayers.h's glue makes) for host tests: a scripted console whose
// npads the test sets, and a log of every call in order. Values and signatures are libnx's (services/hid.h,
// runtime/pad.h, applets/hid_la.h). Header-only, one test program at a time. Kept identical in swhd-base
// (tools/swhdbase/nxfake/switch.h) and NativeU (backends/wii/test/c/nxfake/switch.h).
#ifndef NXFAKE_SWITCH_H
#define NXFAKE_SWITCH_H
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef u32 Result;
#define R_SUCCEEDED(res) ((res) == 0)
#define R_FAILED(res) ((res) != 0)
#define JOYSTICK_MAX 0x7FFF

typedef enum {
    HidNpadIdType_No1 = 0, HidNpadIdType_No2 = 1, HidNpadIdType_No3 = 2, HidNpadIdType_No4 = 3,
    HidNpadIdType_No5 = 4, HidNpadIdType_No6 = 5, HidNpadIdType_No7 = 6, HidNpadIdType_No8 = 7,
    HidNpadIdType_Other = 0x10, HidNpadIdType_Handheld = 0x20,
} HidNpadIdType;
typedef enum {
    HidNpadStyleTag_NpadFullKey = 1u << 0, HidNpadStyleTag_NpadHandheld = 1u << 1, HidNpadStyleTag_NpadJoyDual = 1u << 2,
    HidNpadStyleTag_NpadJoyLeft = 1u << 3, HidNpadStyleTag_NpadJoyRight = 1u << 4,
} HidNpadStyleTag;
#define HidNpadStyleSet_NpadStandard 0x1Fu
typedef enum { HidNpadJoyHoldType_Vertical = 0, HidNpadJoyHoldType_Horizontal = 1 } HidNpadJoyHoldType;
#define HidNpadButton_A (1ull << 0)
#define HidNpadButton_Down (1ull << 15)
#define HidNpadButton_RightSR (1ull << 27)

typedef struct {
    s32 x, y;
} HidAnalogStickState;
typedef struct {
    u64 mask;
    u32 style;
    u64 buttons;
    HidAnalogStickState sticks[2];
    int connected;
} PadState;
typedef struct {
    struct {
        s8 player_count_min, player_count_max;
        u8 enable_take_over_connection, enable_left_right_single, enable_permit_joy_dual, enable_single_mode,
            enable_identification_color;
    } hdr;
} HidLaControllerSupportArg;
typedef struct {
    s8 player_count;
    u32 selected_id;
} HidLaControllerSupportResultInfo;

// ---- the scripted console
#define NXFAKE_IDS 9  // No1..No8, then Handheld
typedef struct {
    u32 style;
    u64 buttons;
    HidAnalogStickState sticks[2];
} NxfakeNpad;
typedef struct {
    NxfakeNpad npad[NXFAKE_IDS];
    u64 now_ns;
    int hold, hold_get_fails;
    Result fail_rc;      // returned by the next call named fail_call, then cleared
    char fail_call[48];
    int applet_shown;
    void (*applet)(void);  // what the player does in the controller applet (null: nothing; fail_call fails it)
    void (*on_sleep)(void);  // another thread's progress while this one sleeps (null: nothing)
    int sleeps;
    int applet_min;  // the last applet's player_count_min
    char log[256][96];
    int calls;
} Nxfake;
static Nxfake nxfake;

static inline int nxfake_index(HidNpadIdType id) { return id == HidNpadIdType_Handheld ? 8 : (int)id; }
static inline void nxfake_call(const char* fmt, ...) {
    if (nxfake.calls >= 256) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(nxfake.log[nxfake.calls++], sizeof nxfake.log[0], fmt, ap);
    va_end(ap);
}
static inline Result nxfake_rc(const char* name) {
    if (!nxfake.fail_call[0] || strcmp(nxfake.fail_call, name)) return 0;
    nxfake.fail_call[0] = 0;
    return nxfake.fail_rc;
}
static inline void nxfake_reset(void) {
    memset(&nxfake, 0, sizeof nxfake);
    nxfake.now_ns = 1000000000ull;
}
// the call log as one string: "a;b;c"
static inline const char* nxfake_calls(void) {
    static char all[256 * 96];
    all[0] = 0;
    for (int i = 0; i < nxfake.calls; i++) {
        if (i) strcat(all, ";");
        strcat(all, nxfake.log[i]);
    }
    return all;
}
static inline int nxfake_free_id(void) {
    for (int i = 0; i < 8; i++)
        if (!nxfake.npad[i].style) return i;
    return -1;
}

// ---- libnx
static inline u64 armGetSystemTick(void) { return nxfake.now_ns; }  // one tick = one ns here
static inline u64 armTicksToNs(u64 tick) { return tick; }
static inline void svcSleepThread(s64 ns) {
    nxfake.sleeps++;
    nxfake.now_ns += (u64)ns;
    if (nxfake.on_sleep) nxfake.on_sleep();
}

static inline void padConfigureInput(u32 max_players, u32 style_set) {
    nxfake_call("padConfigureInput(%u,0x%x)", max_players, style_set);
}
static inline void padInitializeWithMask(PadState* pad, u64 mask) {
    memset(pad, 0, sizeof *pad);
    pad->mask = mask;
}
#define padInitialize(_pad, ...)                                                       \
    do {                                                                               \
        const HidNpadIdType _pad_ids[] = {__VA_ARGS__};                                \
        u64 _pad_mask = 0;                                                             \
        for (unsigned _i = 0; _i < sizeof(_pad_ids) / sizeof(_pad_ids[0]); ++_i)      \
            _pad_mask |= 1ull << (_pad_ids[_i]);                                       \
        padInitializeWithMask((_pad), _pad_mask);                                      \
    } while (0)
static inline void padUpdate(PadState* pad) {  // one id per pad in these tests (the glue's way)
    for (int b = 0; b < 64; b++) {
        if (!(pad->mask & (1ull << b))) continue;
        const NxfakeNpad* n = &nxfake.npad[nxfake_index((HidNpadIdType)b)];
        pad->style = n->style, pad->buttons = n->style ? n->buttons : 0, pad->connected = n->style != 0;
        pad->sticks[0] = n->sticks[0], pad->sticks[1] = n->sticks[1];
        return;
    }
}
static inline int padIsConnected(const PadState* pad) { return pad->connected; }
static inline u32 padGetStyleSet(const PadState* pad) { return pad->style; }
static inline u64 padGetButtons(const PadState* pad) { return pad->buttons; }
static inline HidAnalogStickState padGetStickPos(const PadState* pad, unsigned i) { return pad->sticks[i & 1]; }

static inline u32 hidGetNpadStyleSet(HidNpadIdType id) {
    nxfake_call("hidGetNpadStyleSet(%d)", (int)id);
    return nxfake.npad[nxfake_index(id)].style;
}
static inline Result hidGetNpadJoyHoldType(HidNpadJoyHoldType* type) {
    nxfake_call("hidGetNpadJoyHoldType");
    if (nxfake.hold_get_fails) return 0x22B;
    *type = (HidNpadJoyHoldType)nxfake.hold;
    return 0;
}
static inline Result hidSetNpadJoyHoldType(HidNpadJoyHoldType type) {
    nxfake_call("hidSetNpadJoyHoldType(%d)", (int)type);
    const Result rc = nxfake_rc("hidSetNpadJoyHoldType");
    if (!rc) nxfake.hold = (int)type;
    return rc;
}
// the system splits a pair: its id keeps the left Joy-Con, the right one takes the lowest free id
static inline Result hidSetNpadJoyAssignmentModeSingleByDefault(HidNpadIdType id) {
    nxfake_call("hidSetNpadJoyAssignmentModeSingleByDefault(%d)", (int)id);
    const Result rc = nxfake_rc("hidSetNpadJoyAssignmentModeSingleByDefault");
    NxfakeNpad* n = &nxfake.npad[nxfake_index(id)];
    if (rc || !(n->style & HidNpadStyleTag_NpadJoyDual)) return rc;
    const int to = nxfake_free_id();
    n->style = HidNpadStyleTag_NpadJoyLeft, n->buttons = 0;
    if (to >= 0) memset(&nxfake.npad[to], 0, sizeof nxfake.npad[to]), nxfake.npad[to].style = HidNpadStyleTag_NpadJoyRight;
    return 0;
}
static inline Result hidSetNpadJoyAssignmentModeDual(HidNpadIdType id) {
    nxfake_call("hidSetNpadJoyAssignmentModeDual(%d)", (int)id);
    return nxfake_rc("hidSetNpadJoyAssignmentModeDual");
}
static inline Result hidMergeSingleJoyAsDualJoy(HidNpadIdType id0, HidNpadIdType id1) {
    nxfake_call("hidMergeSingleJoyAsDualJoy(%d,%d)", (int)id0, (int)id1);
    const Result rc = nxfake_rc("hidMergeSingleJoyAsDualJoy");
    if (rc) return rc;
    NxfakeNpad *a = &nxfake.npad[nxfake_index(id0)], *b = &nxfake.npad[nxfake_index(id1)];
    a->style = HidNpadStyleTag_NpadJoyDual, a->buttons = 0;
    memset(b, 0, sizeof *b);
    return 0;
}
static inline void hidLaCreateControllerSupportArg(HidLaControllerSupportArg* arg) {
    memset(arg, 0, sizeof *arg);
    arg->hdr.player_count_min = 0, arg->hdr.player_count_max = 4;
}
static inline Result hidLaShowControllerSupport(HidLaControllerSupportResultInfo* info, const HidLaControllerSupportArg* arg) {
    nxfake_call("hidLaShowControllerSupport(min %d, max %d)", (int)arg->hdr.player_count_min, (int)arg->hdr.player_count_max);
    nxfake.applet_min = arg->hdr.player_count_min;
    nxfake.applet_shown++;
    const Result rc = nxfake_rc("hidLaShowControllerSupport");
    if (!rc && nxfake.applet) nxfake.applet();
    memset(info, 0, sizeof *info);
    return rc;
}
#endif
