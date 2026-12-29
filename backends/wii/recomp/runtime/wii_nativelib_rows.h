// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// The Wii native-function library's rows, in translate/wii_nativelib.py's ROWS order (the row id in the generated
// code). Append only; test_recomp_wii_nativelib.py checks both lists agree.
#pragma once
#include <stddef.h>

#define WII_NL_MAX_ROWS 64
static const char *const wii_nl_rows[] = {
    "axfx_reverb_kernel",
    "ps_mtx_concat",
    "ps_mtx_copy",
};
#define WII_NL_NUM_ROWS ((int)(sizeof wii_nl_rows / sizeof wii_nl_rows[0]))

int wii_nl_row_id(const char *name, size_t n);
int wii_nl_decide(unsigned char *state, const char *all_word, const char *off_word, const char *(*row_word)(int row));
// WII_NATIVE_COUNT=1: the calls / fallbacks line (atexit, and console_power_off, which ends with _exit).
void wii_nl_report(void);
