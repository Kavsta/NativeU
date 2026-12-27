// nxm1: no recompiled code linked (yoshi_nx_interp): every block runs through the executor's interpreter.
// Boots the platform layer (RPX load, SD files, guest window, HLE, GX2 swaps) without the 6000-shard build.
#include "runtime/executor.h"

void register_recompiled_blocks(nwii::runtime::Executor&) {}
