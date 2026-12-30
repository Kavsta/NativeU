// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// The guest window's address in x28 for code from SWHD's translator (build option NX_WII_BASE_REG, Switch only):
// SwitchWakerHD's own Switch default (WWHD_SWITCH_BASE_REG: ppc.h ppc_mem_base_reg, core.cpp GuestBaseScope), here
// for this runtime. Forced in first (-include) into every title file, so the declaration comes before any function
// (GCC refuses a global register variable after a function definition, and cpu.h defines inline functions).
// Every file of the program is compiled -ffixed-x28, so nothing of ours uses x28; the libraries keep it (callee-saved
// in AAPCS64). Each crossing from the runtime into SWHD's code sets it and puts the old value back
// (swhd_glue.h SWHD_ENTER_FROM_RUNTIME): a new host thread, or a library calling back, has anything in x28.
#pragma once
#if !defined(__aarch64__) || !defined(__GNUC__) || defined(__clang__)
#error "swhd_basereg.h: GCC on AArch64 only (a global register variable in x28)"
#endif
#define WII_SWHD_BASE_REG 1
register unsigned char* swhd_base_reg __asm__("x28");
