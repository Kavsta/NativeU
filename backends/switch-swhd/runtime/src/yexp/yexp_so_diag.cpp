// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp art) YEXP_SO_DIAG render-thread glue (rules: yexp_so_diag.h). Off unless the word is set: one plain bool
// read per draw then. Lines:
//   [yexp-so] range <n> <lo>-<hi> by VS <program>      a new stream-out target range (first 64)
//   [yexp-so] consumer f<frame> vb<i> <addr>+<bytes> stride <s> in range <lo>-<hi> VS <p> PS <p> count <c>  (first 64)
//   [yexp-so] frames=<n> so_draws_f= consumer_draws_f= hidden_f= ranges=   every 300 renderer frames
#include "yexp_so_diag.h"

#include <cstdint>
#include <cstdlib>

#include "../runtime.h"

namespace {
using namespace yexp::sodiag;
Mode g_mode;
Ranges g_ranges;
uint64_t g_frame = 0, g_windowStart = 0;
uint64_t g_soDraws = 0, g_consumers = 0, g_hidden = 0;
unsigned g_rangeLines = 0, g_consumerLines = 0;

void flush_window(uint64_t frame) {
    if (frame < g_windowStart + 300) return;
    const double n = double(frame - g_windowStart);
    LOG("[yexp-so] frames=%llu so_draws_f=%.2f consumer_draws_f=%.2f hidden_f=%.2f ranges=%d",
        (unsigned long long)(frame - g_windowStart), g_soDraws / n, g_consumers / n, g_hidden / n, g_ranges.n);
    g_windowStart = frame;
    g_soDraws = g_consumers = g_hidden = 0;
}
}  // namespace

// -1 until first asked (the env words are set from env.txt after static initialisation), then 0 / 1
int g_yexp_so_diag = -1;
bool yexp_so_diag_init() {
    g_mode = parse_mode(getenv("YEXP_SO_DIAG"), getenv("YEXP_SO_DIAG_HIDE"));
    if (g_mode.on)
        LOG("[yexp-so] diagnostic on: stream-out target ranges and the draws that read them%s (frames %llu..%llu)",
            g_mode.hide ? ", those draws hidden" : "", (unsigned long long)g_mode.hideFrom,
            (unsigned long long)g_mode.hideTo);
    g_yexp_so_diag = g_mode.on ? 1 : 0;
    return g_mode.on;
}

// gx2_core.cpp yexp_skip_draw, at a skipped stream-out draw (render thread): its target ranges
void yexp_so_diag_note(const uint32_t* r, uint32_t baseReg0, uint32_t sizeReg0, uint32_t enReg, uint32_t vsReg) {
    g_soDraws++;
    const uint32_t en = r[enReg];
    for (int i = 0; i < 4; i++) {
        uint32_t base, bytes;
        if (!buffer_range(en, r[baseReg0 + 4 * i], r[sizeReg0 + 4 * i], i, base, bytes)) continue;
        if (g_ranges.add(base, bytes) && g_rangeLines < 64) {
            g_rangeLines++;
            LOG("[yexp-so] range %d %08X-%08X by VS %08X (buffer %d)", g_ranges.n, base, base + bytes, r[vsReg] << 8, i);
        }
    }
}

// draw.cpp, once per draw with its vertex streams (render thread): true = do not draw it
bool yexp_so_diag_draw(const uint32_t* r, uint64_t frame, int n, const uint32_t* vb, const uint32_t* addr,
                       const uint32_t* bytes, const uint32_t* stride, uint32_t count, uint32_t vsReg, uint32_t psReg) {
    if (frame != g_frame) {
        flush_window(frame);
        g_frame = frame;
    }
    bool consumer = false;
    for (int k = 0; k < n; k++) {
        const int i = g_ranges.hit(addr[k], bytes[k]);
        if (i < 0) continue;
        consumer = true;
        if (g_consumerLines < 64) {
            g_consumerLines++;
            LOG("[yexp-so] consumer f%llu vb%u %08X+%u stride %u in range %08X-%08X VS %08X PS %08X count %u",
                (unsigned long long)frame, vb[k], addr[k], bytes[k], stride[k], g_ranges.lo[i], g_ranges.hi[i],
                r[vsReg] << 8, r[psReg] << 8, count);
        }
    }
    if (!consumer) return false;
    g_consumers++;
    if (!hide_now(g_mode, frame)) return false;
    g_hidden++;
    return true;
}
