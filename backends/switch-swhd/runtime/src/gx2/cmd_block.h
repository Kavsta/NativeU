// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yexpgpucut) Pure helpers of YEXP_DL_BLOCK / YEXP_INVAL_COALESCE (gx2_core.cpp), kept free of the GX2 core so a host
// test can check them (runtime/tools/yexp_cmd_block_test.cpp). Commands are our own encoding (gx2_cmd.h): a header word
// op | (payload words << 8), then the payload.
#pragma once

#include <cstdint>
#include <cstring>

namespace gx2block {

// A block that may be staged in one copy: whole commands only (each op below opCount, each payload inside the block),
// none in [stopLo, stopHi] (the commands that hand the stage over). last: the word index of the last command's header;
// cmds: how many commands. false: the caller emits command by command (an empty block too).
inline bool scan(const uint32_t* w, uint32_t count, uint32_t opCount, uint32_t stopLo, uint32_t stopHi, uint32_t& last,
                 uint32_t& cmds) {
    if (!w || !count) return false;
    uint32_t l = 0, c = 0;
    for (uint32_t i = 0; i < count;) {
        const uint32_t op = w[i] & 0xFF, n = w[i] >> 8;
        if (op >= opCount || n > count - i - 1 || (op >= stopLo && op <= stopHi)) return false;
        l = i;
        c++;
        i += 1 + n;
    }
    last = l;
    cmds = c;
    return true;
}

// the staged words end with exactly this command (header at `last`, nothing after it)
inline bool ends_with(const uint32_t* words, uint64_t size, uint64_t last, uint32_t op, const uint32_t* p, uint32_t n) {
    if (!words || last >= size || last + 1 + n != size) return false;
    return words[last] == (op | (n << 8)) && (n == 0 || !memcmp(words + last + 1, p, 4 * size_t(n)));
}

}  // namespace gx2block
