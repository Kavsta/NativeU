// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp art) YEXP_SO_DIAG: which draws read vertices from a stream-out buffer. The fork skips stream-out draws
// (gx2_core.cpp yexp_skip_draw), so a later draw that reads their output reads bytes no stream-out ever wrote (the
// yarn strands, the shape-animated head). Pure rules here (host test runtime/tools/yexp_so_diag_test.cpp); the
// render-thread glue is yexp_so_diag.cpp.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace yexp::sodiag {

// guest byte ranges [lo, hi) that a stream-out draw was set up to write; kept across frames (the buffers are
// long-lived). Overlapping or touching ranges are merged; when full, the new range replaces the oldest.
struct Ranges {
    static constexpr int kMax = 64;
    uint32_t lo[kMax] = {}, hi[kMax] = {};
    uint32_t age[kMax] = {};
    int n = 0;
    uint32_t clock = 0;
    // true: a new range (not inside a known one)
    bool add(uint32_t base, uint32_t bytes) {
        if (!base || !bytes) return false;
        const uint64_t end64 = uint64_t(base) + bytes;
        const uint32_t end = end64 > 0xFFFFFFFFull ? 0xFFFFFFFFu : uint32_t(end64);
        clock++;
        for (int i = 0; i < n; i++)
            if (base >= lo[i] && end <= hi[i]) {
                age[i] = clock;
                return false;
            }
        // merge every range that overlaps or touches [base, end)
        uint32_t a = base, b = end;
        for (int i = 0; i < n;) {
            if (lo[i] <= b && a <= hi[i]) {
                a = std::min(a, lo[i]);
                b = std::max(b, hi[i]);
                lo[i] = lo[n - 1], hi[i] = hi[n - 1], age[i] = age[n - 1];
                n--;
            } else
                i++;
        }
        int slot = n;
        if (n == kMax) {
            slot = 0;
            for (int i = 1; i < n; i++)
                if (age[i] < age[slot]) slot = i;
        } else
            n++;
        lo[slot] = a, hi[slot] = b, age[slot] = clock;
        return true;
    }
    // index of a range that [addr, addr + bytes) overlaps, or -1
    int hit(uint32_t addr, uint32_t bytes) const {
        if (!bytes) return -1;
        const uint64_t end = uint64_t(addr) + bytes;
        for (int i = 0; i < n; i++)
            if (addr < hi[i] && end > lo[i]) return i;
        return -1;
    }
};

// the bytes stream-out buffer i of a stream-out draw is set up for. Registers as GX2SetStreamOutBuffer writes them:
// VGT_STRMOUT_BUFFER_BASE_i = address >> 8, VGT_STRMOUT_BUFFER_SIZE_i = bytes >> 2; enabled by bit i of
// VGT_STRMOUT_BUFFER_EN.
inline bool buffer_range(uint32_t enMask, uint32_t baseReg, uint32_t sizeReg, int i, uint32_t& base, uint32_t& bytes) {
    if (!((enMask >> i) & 1) || !baseReg || !sizeReg) return false;
    base = baseReg << 8;
    bytes = sizeReg << 2;
    return true;
}

// the diagnostic's mode, from YEXP_SO_DIAG: unset/0 off, 1 count + log, hide = count + log + the consumer draws are
// not drawn in frames from..to (YEXP_SO_DIAG_HIDE=<from>:<to>, renderer frames; unset = every frame)
struct Mode {
    bool on = false, hide = false;
    uint64_t hideFrom = 0, hideTo = ~0ull;
};
inline Mode parse_mode(const char* diag, const char* window) {
    Mode m;
    if (!diag || !*diag || !strcmp(diag, "0")) return m;
    m.on = true;
    m.hide = !strcmp(diag, "hide");
    if (m.hide && window && *window) {
        char* end = nullptr;
        const unsigned long long a = strtoull(window, &end, 10);
        if (end && *end == ':') {
            const unsigned long long b = strtoull(end + 1, nullptr, 10);
            if (b >= a) m.hideFrom = a, m.hideTo = b;
        }
    }
    return m;
}
inline bool hide_now(const Mode& m, uint64_t frame) { return m.hide && frame >= m.hideFrom && frame <= m.hideTo; }

}  // namespace yexp::sodiag

// glue (yexp_so_diag.cpp), render thread
extern int g_yexp_so_diag;  // -1 not read yet, 0 off, 1 on
bool yexp_so_diag_init();
inline bool yexp_so_diag_on() {
    const int v = g_yexp_so_diag;
    return __builtin_expect(v < 0, 0) ? yexp_so_diag_init() : v != 0;
}
void yexp_so_diag_note(const uint32_t* r, uint32_t baseReg0, uint32_t sizeReg0, uint32_t enReg, uint32_t vsReg);
bool yexp_so_diag_draw(const uint32_t* r, uint64_t frame, int n, const uint32_t* vb, const uint32_t* addr,
                       const uint32_t* bytes, const uint32_t* stride, uint32_t count, uint32_t vsReg, uint32_t psReg);
