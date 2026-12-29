// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) coreinit and the small system libraries' calls Yoshi's Woolly World makes that Wind Waker and Blacklist
// did not: memory bounds, the foreground bucket, hardware registers (none here), the GamePad / Wii Remote extras and
// sysapp. Thread suspension is in threads.cpp, MP task queues in yexp_mp.cpp, async FS / SAVE in yexp_fs.cpp.
#include <cstring>

#include "../runtime.h"

bool mem_bound(uint32_t type, uint32_t& base, uint32_t& size);  // coreinit_mem.cpp

// ---- memory
// (type, u32* base, u32* size) -> 0, or -1 for an unknown type. MEM1 = 1, MEM2 = 2.
HLE(coreinit, OSGetMemBound) {
    uint32_t base, size;
    const bool ok = mem_bound(arg(c, 0), base, size);
    if (arg(c, 1)) st32(arg(c, 1), base);
    if (arg(c, 2)) st32(arg(c, 2), size);
    LOG("[mem] OSGetMemBound(%u) -> %08X + %08X", arg(c, 0), base, size);
    ret(c, ok ? 0 : (uint32_t)-1);
}
// (u32* base, u32* size) -> TRUE: the foreground bucket (the runtime maps it; the frame heap of base heap slot 8
// sits on it too, as on the console, where only the foreground application uses either)
HLE(coreinit, OSGetForegroundBucket) {
    if (arg(c, 0)) st32(arg(c, 0), mem::kFgBucket);
    if (arg(c, 1)) st32(arg(c, 1), mem::kFgBucketSize);
    ret(c, 1);
}
HLE(coreinit, OSGetForegroundBucketFreeArea) {
    if (arg(c, 0)) st32(arg(c, 0), mem::kFgBucket);
    if (arg(c, 1)) st32(arg(c, 1), mem::kFgBucketSize);
    ret(c, 1);
}
HLE(coreinit, OSCoherencyBarrier) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
HLE(coreinit, OSEnforceInorderIO) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }

// ---- cores, drivers, hardware
HLE(coreinit, OSIsMainCore) { ret(c, threads::current_core() == 1); }
HLE(coreinit, OSDriver_Register) { ret(c, 0); }
// hardware registers: no hardware behind them. Reads are 0 and writes are dropped; the first few are logged.
static void reg_note(const char* what, Cpu* c) {
    static int n = 0;
    if (n++ < 8) LOG("[hw] %s(%08X, %08X, %08X) ignored (lr %08X)", what, arg(c, 0), arg(c, 1), arg(c, 2), c->lr);
}
HLE(coreinit, OSReadRegister16) { reg_note("OSReadRegister16", c); ret(c, 0); }
HLE(coreinit, OSWriteRegister16) { reg_note("OSWriteRegister16", c); }
HLE(coreinit, __OSReadRegister32Ex) { reg_note("__OSReadRegister32Ex", c); ret(c, 0); }
HLE(coreinit, __OSWriteRegister32Ex) { reg_note("__OSWriteRegister32Ex", c); }
// (u32* version) -> BSP_ERROR_OK: a retail Latte (BSP_HARDWARE_VERSION_LATTE_B1X_CAFE)
HLE(coreinit, bspGetHardwareVersion) {
    if (arg(c, 0)) st32(arg(c, 0), 0x21201000);
    ret(c, 0);
}

// ---- proc_ui
HLE(proc_ui, ProcUISetBucketStorage) {}  // (buffer, size): saved over a trip to the HOME menu, which never comes here

// ---- vpad: the GamePad library's set-up calls (VPADRead is in system_stubs.cpp)
HLE(vpad, VPADInit) {}
HLE(vpad, VPADShutdown) {}
HLE(vpad, VPADSetStickOrigin) {}                  // (chan)
HLE(vpad, VPADSetCrossStickEmulationParamsL) {}   // (chan, rotation, range, radius)

// ---- padscore: no pointer (DPD) and no MotionPlus on any controller
HLE(padscore, KPADDisableDPD) {}
HLE(padscore, KPADDisableMpls) {}
HLE(padscore, WPADRegisterAllocator) {}  // (alloc, free)
// (chan, WPADInfo*, callback) -> WPAD error. No Wii Remote with extension data here: "no controller", the callback is
// not called (the game falls back to KPAD's answers).
HLE(padscore, WPADGetInfoAsync) { ret(c, (uint32_t)-1); }

// ---- sysapp
// (SysArgs block, ...) -> no arguments: started from the HOME menu, not returning from an applet
HLE(sysapp, SYSGetArguments) { ret(c, 0); }
HLE(sysapp, SYSSwitchToEManual) { LOG("[sysapp] SYSSwitchToEManual: no manual here"); }
// (application kind) -> u64 title id of that system application (none installed: 0)
HLE(sysapp, _SYSGetSystemApplicationTitleId) { ret64(c, 0); }
