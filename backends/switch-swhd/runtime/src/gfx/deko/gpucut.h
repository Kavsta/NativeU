// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yexpgpucut) Pure helpers of the GPU-cut words, kept free of deko3d so a host test can check them
// (runtime/tools/yexp_gpucut_test.cpp). Every word is off by default; off, the renderer records what it did before.
//
// - YEXP_CENSUS_SPLIT=1: in the GPU pass timing (YEXP_GPU_CENSUS / WWHD_DK_GPU_PASSES) a Full barrier's wait is labelled
//   by its reason ("wait: copies" = the GX2CopySurface / scan copies finishing, "wait: before a copy", "wait: uploads"),
//   and the work after it goes back to the pass it interrupted. Without the word every Full barrier is "full barrier",
//   and everything after it, up to the next mark, "after a full barrier" (draws of the interrupted pass included).
// - YEXP_PRESENT_TRIM=1: the present pass binds no depth buffer (none of its draws tests depth) and does not clear the
//   window when the picture covers all of it (the present shader writes every pixel with alpha 1); it also leaves out
//   the Fragments barrier before the picture is sampled when a Full barrier with an image invalidate was recorded just
//   before it (the Full one already orders everything). Pixel-exact by construction; checked by frame dumps on the rig.
// - YEXP_COPY_DEAD=1: a diagnostic (no change to the commands): for each GPU GX2CopySurface destination, whether it
//   is read (sampled, copied from, presented, written back) before something overwrites it. One `[yexp] copies` line
//   with the per-frame means every YEXP_STATS period. Decides whether a copy skip can gain anything.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

namespace gpucut {

// "1" = on; nullptr, "", "0" or anything else = off
inline bool word_on(const char* v) { return v && !strcmp(v, "1"); }

// ---- YEXP_CENSUS_SPLIT: the label of a Full barrier's wait, by its reason
enum class FullWhy : uint8_t { TransferBefore, TransferAfter, UploadsAfter, Other };
inline const char* wait_label(FullWhy why) {
    switch (why) {
    case FullWhy::TransferAfter: return "wait: copies";
    case FullWhy::TransferBefore: return "wait: before a copy";
    case FullWhy::UploadsAfter: return "wait: uploads";
    default: return "wait: full barrier";
    }
}
// the label the work after the barrier gets: the pass that was running before it (its last mark), or with the word
// off the old "after a full barrier"
inline const char* after_label(bool split, const char* interrupted) {
    return split && interrupted && *interrupted ? interrupted : "after a full barrier";
}

// ---- YEXP_PRESENT_TRIM: the picture's place in the window (backend.cpp draw_picture uses this, word or not)
struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
};
// the picture (guest size width x height) fitted into the window keeping its aspect ratio, centred; corner: a third of
// the window's width, at the bottom right with a margin (the GamePad picture in the corner)
inline Rect picture_rect(uint32_t width, uint32_t height, uint32_t winW, uint32_t winH, bool corner) {
    Rect r;
    if (!width || !height) return r;
    const float a = float(width) / float(height);
    const int areaW = corner ? int(winW) / 3 : int(winW), areaH = int(winH);
    int w = areaW, h = int(float(areaW) / a);
    if (h > areaH) {
        h = areaH;
        w = int(float(areaH) * a);
    }
    const int margin = corner ? int(winH) / 40 : 0;
    r.x = corner ? int(winW) - w - margin : (int(winW) - w) / 2;
    r.y = corner ? int(winH) - h - margin : (int(winH) - h) / 2;
    r.w = w;
    r.h = h;
    return r;
}
// the picture's draw writes every pixel of the window: the window clear before it changes nothing
inline bool covers_window(const Rect& r, uint32_t winW, uint32_t winH) {
    return winW && winH && r.x == 0 && r.y == 0 && r.w == int(winW) && r.h == int(winH);
}

// ---- YEXP_COPY_DEAD: what became of each copy destination (keys: the destination surfaces)
// what overwrote an unread copy (a GX2CopySurface's own destination written by the next copy: Copy)
enum class Writer : uint8_t { Draw, Clear, Transfer, Upload, Copy, Count };
inline const char* writer_name(Writer w) {
    static const char* const n[] = {"draw", "clear", "transfer", "upload", "copy"};
    return w < Writer::Count ? n[size_t(w)] : "?";
}
struct CopyDead {
    struct Totals {
        uint64_t copies = 0;       // GPU GX2CopySurface copies seen
        uint64_t read = 0;         // ... read before anything overwrote them
        uint64_t overwritten = 0;  // ... overwritten (draw, clear, copy, upload) before any read: work for nothing
        uint64_t gone = 0;         // ... whose surface went away unread
        uint64_t by[size_t(Writer::Count)] = {};  // overwritten, by what wrote over them
    } t;
    // per destination: true = written by a copy and not read since
    std::unordered_map<const void*, bool> pending;
    // true: the previous copy into dst was never read (the caller may log it)
    bool copied(const void* dst) {
        if (!dst) return false;
        auto it = pending.find(dst);
        const bool dead = it != pending.end() && it->second;
        if (dead) t.overwritten++, t.by[size_t(Writer::Copy)]++;  // the previous copy into it was never read
        pending[dst] = true;
        t.copies++;
        return dead;
    }
    void read(const void* s) {
        if (!s || pending.empty()) return;
        auto it = pending.find(s);
        if (it == pending.end() || !it->second) return;
        it->second = false;
        t.read++;
    }
    // any other write (a draw into it, a clear, an upload): a copy not read since is overwritten (true: the caller
    // may log it)
    bool written(const void* s, Writer w) {
        if (!s || pending.empty()) return false;
        auto it = pending.find(s);
        if (it == pending.end()) return false;
        const bool dead = it->second;
        if (dead) t.overwritten++, t.by[size_t(w < Writer::Count ? w : Writer::Draw)]++;
        pending.erase(it);
        return dead;
    }
    void destroyed(const void* s) {
        if (!s || pending.empty()) return;
        auto it = pending.find(s);
        if (it == pending.end()) return;
        if (it->second) t.gone++;
        pending.erase(it);
    }
    // copies still unread (they may be read in a later frame)
    uint64_t unread() const {
        uint64_t n = 0;
        for (const auto& [k, v] : pending) n += v;
        return n;
    }
    Totals take() {
        const Totals r = t;
        t = Totals{};
        return r;
    }
};

}  // namespace gpucut
