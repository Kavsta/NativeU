// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// Dev-only measurement (WII_RECOMP_SPLIT_CHECK builds; nothing here is compiled otherwise): which memory each part of
// a title's picture reads and writes, to say whether two parts could run on two host cores. See split_check.c.
#pragma once
#include <stdint.h>

#include "cpu.h"

// Reads the file WII_RECOMP_SPLIT_CHECK names (nothing happens without it) and takes over its anchor function.
// Called once the title's functions are known to dispatch.
void split_check_arm(void);

// One memory access of an instruction, as the registers stand before it runs. Up to 32 for lmw/stmw.
typedef struct { uint32_t address, bytes; } SplitAccess;
// How many accesses the instruction makes, and whether they are writes. 0 for anything that isn't a load or store.
int split_check_accesses(uint32_t word, SplitAccess *list, int *writes);
