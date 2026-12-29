// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) snd_user's AXFX effects (reverb, chorus, delay) without the effects: every Init succeeds, every effect
// asks for a small amount of memory, and every effect callback (the game registers them as aux callbacks, so
// hle/ax.cpp calls them once per audio frame with (channel buffer pointers, effect, AXAuxCBChannelInfo)) produces
// silence: an effect's output is its wet signal only (the dry voices are on the main bus), so a missing effect is
// a silent aux return. YEXP_AXFX_DRY=1 leaves the aux buffers as they came instead (the send played back dry).
// A real reverb is later work.
#include <cstdlib>
#include <cstring>

#include "../runtime.h"

namespace {
uint32_t g_hook_alloc = 0, g_hook_free = 0;    // AXFXSetHooks
uint32_t g_hook2_alloc = 0, g_hook2_free = 0;  // AXFX2SetMemAllocFns
constexpr uint32_t kEffectMem = 0x100;

void effect_output(Cpu* c) {
    static const bool dry = getenv("YEXP_AXFX_DRY") && *getenv("YEXP_AXFX_DRY") == '1';
    if (dry) return;
    const uint32_t ptrs = arg(c, 0), info = arg(c, 2);
    uint32_t channels = info ? ld32(info) : 0, samples = info ? ld32(info + 4) : 0;
    if (channels == 0 || channels > 6 || samples == 0 || samples > 0x200) channels = 3, samples = 96;  // the old 3-bus form
    for (uint32_t ch = 0; ch < channels; ch++)
        if (uint32_t buf = ld32(ptrs + 4 * ch)) memset(mem::ptr(buf), 0, 4 * samples);
}
}  // namespace

HLE(snd_user, AXFXSetHooks) { g_hook_alloc = arg(c, 0); g_hook_free = arg(c, 1); }
HLE(snd_user, AXFXGetHooks) {
    if (arg(c, 0)) st32(arg(c, 0), g_hook_alloc);
    if (arg(c, 1)) st32(arg(c, 1), g_hook_free);
}
HLE(snd_user, AXFX2SetMemAllocFns) { g_hook2_alloc = arg(c, 0); g_hook2_free = arg(c, 1); }
HLE(snd_user, AXFX2GetMemAllocFns) {
    if (arg(c, 0)) st32(arg(c, 0), g_hook2_alloc);
    if (arg(c, 1)) st32(arg(c, 1), g_hook2_free);
}

#define YEXP_AXFX(kind)                                                        \
    HLE(snd_user, AXFX##kind##GetMemSize) { ret(c, kEffectMem); }              \
    HLE(snd_user, AXFX##kind##Init) { ret(c, 1); }                             \
    HLE(snd_user, AXFX##kind##Shutdown) { ret(c, 1); }                         \
    HLE(snd_user, AXFX##kind##Callback) { effect_output(c); }
YEXP_AXFX(ReverbHiExp)
YEXP_AXFX(ReverbStdExp)
YEXP_AXFX(ChorusExp)
YEXP_AXFX(DelayExp)
YEXP_AXFX(MultiChReverb)
YEXP_AXFX(MultiChChorus)
YEXP_AXFX(MultiChDelay)
#undef YEXP_AXFX
HLE(snd_user, AXFXReverbHiExpSettings) { ret(c, 1); }
HLE(snd_user, AXFXReverbHiExpSettingsUpdate) { ret(c, 1); }
// (pmcs-exp) the other effects' settings calls (Color Splash): accepted, nothing to change without the effects
HLE(snd_user, AXFXReverbStdExpSettings) { ret(c, 1); }
HLE(snd_user, AXFXReverbStdExpSettingsUpdate) { ret(c, 1); }
HLE(snd_user, AXFXChorusExpSettings) { ret(c, 1); }
HLE(snd_user, AXFXChorusExpSettingsUpdate) { ret(c, 1); }
HLE(snd_user, AXFXDelayExpSettings) { ret(c, 1); }
HLE(snd_user, AXFXDelayExpSettingsUpdate) { ret(c, 1); }
// (pmcs-exp) the MIX library (a mixer on top of AX voices): the game's own AXSetVoiceDeviceMix calls do the mixing here
HLE(snd_user, MIXInit) {}
HLE(snd_user, MIXQuit) {}
HLE(snd_user, MIXReleaseChannel) {}
HLE(snd_user, MIXUpdateSettings) {}

// ---- snd_core extras
// (AXPBOFFSET*) -> the offsets are usable
HLE(snd_core, AXCheckVoiceOffsets) { ret(c, 1); }
// (device, buffer, samples, AXDeviceFinalOutputInfo*?): the device's final mix is not kept here; the game gets silence
HLE(snd_core, AXGetDeviceFinalOutput) {
    static int n = 0;
    if (n++ < 3) LOG("[ax] AXGetDeviceFinalOutput(%u, %08X, %u): silence", arg(c, 0), arg(c, 1), arg(c, 2));
    if (arg(c, 1) && arg(c, 2) && arg(c, 2) <= 0x10000) memset(mem::ptr(arg(c, 1)), 0, arg(c, 2));
    ret(c, 0);
}
