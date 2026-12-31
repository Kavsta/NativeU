// SPDX-License-Identifier: MPL-2.0
// What nx_pads.c needs of libnx beyond the shared fake (../../nxfake/switch.h, which must not change): the rest of the
// buttons, a default pad over two npad ids (No1 + handheld), padIsHandheld and the six-axis sensor. The shared
// padUpdate (one id a pad) is renamed and replaced here by one that merges every id in the pad's mask.
#ifndef NXPADS_FAKE_SWITCH_H
#define NXPADS_FAKE_SWITCH_H
#define padUpdate nxfake_one_id_padUpdate
#include "../../nxfake/switch.h"
#undef padUpdate

#define HidNpadButton_B (1ull << 1)
#define HidNpadButton_X (1ull << 2)
#define HidNpadButton_Y (1ull << 3)
#define HidNpadButton_StickL (1ull << 4)
#define HidNpadButton_StickR (1ull << 5)
#define HidNpadButton_L (1ull << 6)
#define HidNpadButton_R (1ull << 7)
#define HidNpadButton_ZL (1ull << 8)
#define HidNpadButton_ZR (1ull << 9)
#define HidNpadButton_Plus (1ull << 10)
#define HidNpadButton_Minus (1ull << 11)
#define HidNpadButton_Left (1ull << 12)
#define HidNpadButton_Up (1ull << 13)
#define HidNpadButton_Right (1ull << 14)
#define HidNpadButton_LeftSL (1ull << 24)
#define HidNpadButton_LeftSR (1ull << 25)
#define HidNpadButton_RightSL (1ull << 26)

static inline void padUpdate(PadState* pad) {  // every id in the mask: styles and buttons together, handheld's sticks first
    nxfake_call("padUpdate(0x%llx)", (unsigned long long)pad->mask);
    pad->style = 0, pad->buttons = 0, pad->connected = 0;
    memset(pad->sticks, 0, sizeof pad->sticks);
    int taken = 0;
    for (int k = 0; k < NXFAKE_IDS; k++) {
        const int i = k == 0 ? 8 : k - 1;
        const int bit = i == 8 ? (int)HidNpadIdType_Handheld : i;
        const NxfakeNpad* n = &nxfake.npad[i];
        if (!(pad->mask & (1ull << bit)) || !n->style) continue;
        pad->style |= n->style, pad->buttons |= n->buttons, pad->connected = 1;
        if (!taken) pad->sticks[0] = n->sticks[0], pad->sticks[1] = n->sticks[1], taken = 1;
    }
}
static inline void padInitializeDefault(PadState* pad) {
    nxfake_call("padInitializeDefault");
    padInitialize(pad, HidNpadIdType_No1, HidNpadIdType_Handheld);
}
static inline int padIsHandheld(const PadState* pad) { return (pad->style & HidNpadStyleTag_NpadHandheld) != 0; }

static inline u64 armGetSystemTickFreq(void) { return 1000000000ull; }
static inline u64 armNsToTicks(u64 ns) { return ns; }

typedef struct {
    u32 value;
} HidSixAxisSensorHandle;
typedef struct {
    float x, y, z;
} NxfakeVector;
typedef struct {
    NxfakeVector acceleration, angular_velocity;
    u32 attributes;
} HidSixAxisSensorState;
#define HidSixAxisSensorAttribute_IsConnected (1u << 0)
static HidSixAxisSensorState nxfake_sixaxis;  // what every started sensor reads

static inline Result hidGetSixAxisSensorHandles(HidSixAxisSensorHandle* out, s32 count, HidNpadIdType id, HidNpadStyleTag style) {
    nxfake_call("hidGetSixAxisSensorHandles(%d,%d,0x%x)", count, (int)id, (unsigned)style);
    for (int i = 0; i < count; i++) out[i].value = (u32)id * 1000u + (u32)style * 10u + (u32)i;
    return nxfake_rc("hidGetSixAxisSensorHandles");
}
static inline Result hidStartSixAxisSensor(HidSixAxisSensorHandle h) {
    nxfake_call("hidStartSixAxisSensor(%u)", h.value);
    return nxfake_rc("hidStartSixAxisSensor");
}
static inline Result hidStopSixAxisSensor(HidSixAxisSensorHandle h) {
    nxfake_call("hidStopSixAxisSensor(%u)", h.value);
    return 0;
}
static inline size_t hidGetSixAxisSensorStates(HidSixAxisSensorHandle h, HidSixAxisSensorState* states, size_t count) {
    nxfake_call("hidGetSixAxisSensorStates(%u)", h.value);
    if (!count) return 0;
    states[0] = nxfake_sixaxis;
    return 1;
}
#endif
