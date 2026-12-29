// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp F) YEXP_DRAW_TABLE=1: at every `shot` of the route, one frame's draws in order, runs of equal output
// state (alpha test, alpha to mask, depth, blend, targets) on one line, logged at the frame's end. Render thread.
// The route's `blame <at>` finds which draws make a wrong picture: it lists one frame's pixel shaders, then hides one of
// them at a time (8 frames each) and writes a picture of each such frame.
#include <atomic>
#include <cstdio>
#include <vector>

#include "gx2_cmd.h"
#include "gx2_regs.h"
#include "runtime.h"
#ifdef __SWITCH__
#include "gfx/switch_renderer.h"
#endif

using namespace Latte;

std::atomic<bool> g_yexp_draw_table_request{false};
std::atomic<bool> g_yexp_blame_request{false};
namespace gx2 {
bool g_yexp_draw_table_on = false;  // render thread
bool g_yexp_blame_on = false;       // render thread

namespace {
struct Key {
    uint32 cb, fmt, db, mask, depth, alpha, ref, shader, blend, cc, a2m;
    bool operator==(const Key&) const = default;
};
struct Run {
    Key k;
    uint32 draws, verts, ps_first, ps_last;
};
std::vector<Run> g_runs;  // consecutive draws with one state, in draw order

enum { kBlameOff, kBlameList, kBlameHide };
int g_blame = kBlameOff;
std::vector<uint32> g_blamePs;  // the listed frame's pixel shaders, in draw order
size_t g_blameAt = 0;
uint32 g_blameFrames = 0, g_blameHidden = 0;
}  // namespace

// true: this draw is hidden (blame)
bool yexp_blame_draw(const uint32* r) {
    const uint32 ps = r[REGADDR::SQ_PGM_START_PS] << 8;
    if (g_blame == kBlameList) {
        for (uint32 have : g_blamePs)
            if (have == ps) return false;
        g_blamePs.push_back(ps);
        return false;
    }
    return g_blameHidden && ps == g_blameHidden;
}

static void blame_swap() {
    if (g_blame == kBlameOff) {
        if (!g_yexp_blame_request.exchange(false)) return;
        g_blamePs.clear();
        g_blame = kBlameList;
    } else if (g_blame == kBlameList) {
        LOG("[yexp-blame] %zu pixel shaders", g_blamePs.size());
        g_blame = kBlameHide;
        g_blameAt = 0;
        g_blameFrames = 0;
    }
    if (g_blame == kBlameHide && g_blameFrames++ % 8 == 0) {
        if (g_blameAt > g_blamePs.size()) {
            g_blame = kBlameOff;
            g_blameHidden = 0;
        } else {  // the first picture has everything
            g_blameHidden = g_blameAt ? g_blamePs[g_blameAt - 1] : 0;
            uint64_t frame = 0;
#ifdef __SWITCH__
            frame = gfxsw::request_pictures();
#endif
            LOG("[yexp-blame] %zu ps %08X frame %llu", g_blameAt, g_blameHidden, (unsigned long long)frame);
            g_blameAt++;
        }
    }
    g_yexp_blame_on = g_blame != kBlameOff;
}

void yexp_draw_table_add(const uint32* r, uint32 count) {
    const uint32 at = r[REGADDR::SX_ALPHA_TEST_CONTROL];
    const Key k{r[mmCB_COLOR0_BASE], (r[mmCB_COLOR0_INFO] >> 2) & 0x3F, r[mmDB_DEPTH_BASE], r[REGADDR::CB_TARGET_MASK],
                r[REGADDR::DB_DEPTH_CONTROL], at, at & 8 ? r[REGADDR::SX_ALPHA_REF] : 0, r[mmDB_SHADER_CONTROL],
                r[REGADDR::CB_BLEND0_CONTROL], r[REGADDR::CB_COLOR_CONTROL], r[mmDB_ALPHA_TO_MASK]};
    const uint32 ps = r[REGADDR::SQ_PGM_START_PS] << 8;
    if (g_runs.empty() || !(g_runs.back().k == k)) g_runs.push_back({k, 0, 0, ps, ps});
    if (g_runs.back().draws == 0) {  // the run's first draw: its first textures (dimension / width, format, swizzle)
        char buf[512];
        int n = 0;
        for (uint32 u = 0; u < 9; u++) {
            const uint32* t = r + REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS + 7 * u;
            n += snprintf(buf + n, sizeof buf - size_t(n), " %u:%02X/%X/%03X", u, (t[1] >> 26) & 0x3F, (t[4] >> 8) & 0xFF, (t[4] >> 16) & 0xFFF);
        }
        LOG("[yexp-draws]   ps %08X tex (unit:format/number format bits/swizzle)%s", ps, buf);
    }
    Run& e = g_runs.back();
    e.draws++;
    e.verts += count;
    e.ps_last = ps;
}

void yexp_draw_table_swap() {
    if (g_yexp_draw_table_on) {
        for (const Run& e : g_runs)
            LOG("[yexp-draws] cb %08X fmt %02X db %08X mask %08X depth %08X alphatest %02X ref %08X shctl %X blend %08X cc %08X a2m %X: "
                "%u draws %u verts ps %08X..%08X",
                e.k.cb, e.k.fmt, e.k.db, e.k.mask, e.k.depth, e.k.alpha, e.k.ref, e.k.shader, e.k.blend, e.k.cc, e.k.a2m, e.draws,
                e.verts, e.ps_first, e.ps_last);
        g_runs.clear();
    }
    blame_swap();
    g_yexp_draw_table_on = g_yexp_draw_table_request.exchange(false);
}
}  // namespace gx2
