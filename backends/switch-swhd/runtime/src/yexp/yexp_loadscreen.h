// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER.
//
// YEXP_LOADSCREEN (default on; 0 = the old black screen with a grey bar): the Wii U's own loading screen. While the
// console starts a title it shows the title's boot picture, meta/bootTvTex.tga (1280x720 on the TV), until the
// game's first frame. Here the same picture is drawn from the moment the renderer exists: under the shader-pack bar
// (shaders_init's progress), then alone while the game boots, and it goes at the first frame that shows a game
// picture. Nothing runs after that (the picture's memory is freed), so play costs nothing.
//
// The picture is game content: it is read from the player's own game folder at run time (<game dir>/meta/), never
// stored in a repo or copied anywhere. Ported from NativeU's runtime/boot_image.h (bootimg, 2026-12-26, our own
// code): the same TGA reader (types 1/2/3, raw or RLE, 8/15/16/24/32 bpp, both origins, alpha forced opaque).
// YEXP_LOADSCREEN_FILE=<tga> uses another file (tests).
//
// Pure logic here (host unit tests: tools/swhdbase/test_loadscreen.sh); the deko glue is in gfx/deko/backend.cpp.
#pragma once

#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace yexp_loadscreen {

// the word: on unless it is "0" (unset or empty: on)
inline bool enabled(const char* s) { return !(s && s[0] == '0' && s[1] == '\0'); }

constexpr uint32_t kMaxDim = 4096;
constexpr uint64_t kMaxFileBytes = 32ull << 20;

struct Image {
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> rgba;  // w*h*4, row 0 at the top, alpha 255
    bool valid() const { return w && h && rgba.size() == size_t(w) * h * 4; }
};

// 5-bit channel to 8 bits
inline uint8_t five(uint32_t v) { return uint8_t((v & 31) * 255 / 31); }

// TGA: types 1/9 (colour-mapped, 8-bit index), 2/10 (true colour 15/16/24/32), 3/11 (grey 8), raw or RLE, either
// origin. false (and an empty image) for anything malformed, truncated or too big.
inline bool decode_tga(const uint8_t* d, size_t n, Image& out) {
    out = Image{};
    if (!d || n < 18) return false;
    const uint32_t idlen = d[0], cmtype = d[1], type = d[2];
    const uint32_t cmfirst = d[3] | (d[4] << 8), cmlen = d[5] | (d[6] << 8), cmbits = d[7];
    const uint32_t w = d[12] | (d[13] << 8), h = d[14] | (d[15] << 8), bpp = d[16], desc = d[17];
    const bool rle = type >= 9;
    const uint32_t base = rle ? type - 8 : type;
    if (base != 1 && base != 2 && base != 3) return false;
    if (!w || !h || w > kMaxDim || h > kMaxDim) return false;
    if (base == 1 ? (bpp != 8 || cmtype != 1) : base == 2 ? !(bpp == 15 || bpp == 16 || bpp == 24 || bpp == 32) : bpp != 8)
        return false;
    size_t pos = 18 + idlen;
    std::vector<uint8_t> pal;  // RGB triples, indexed from 0
    if (cmtype == 1) {
        if (!(cmbits == 15 || cmbits == 16 || cmbits == 24 || cmbits == 32)) return false;
        const size_t eb = (cmbits + 7) / 8, bytes = eb * cmlen;
        if (pos + bytes > n) return false;
        pal.assign(size_t(cmfirst + cmlen) * 3, 0);
        for (uint32_t i = 0; i < cmlen; ++i) {
            const uint8_t* e = d + pos + i * eb;
            uint8_t* o = &pal[size_t(cmfirst + i) * 3];
            if (eb == 2) {
                const uint32_t v = e[0] | (e[1] << 8);
                o[0] = five(v >> 10), o[1] = five(v >> 5), o[2] = five(v);
            } else {
                o[0] = e[2], o[1] = e[1], o[2] = e[0];
            }
        }
        pos += bytes;
    } else if (base == 1) {
        return false;
    }
    const size_t px = (bpp + 7) / 8, total = size_t(w) * h;
    if (!rle && pos + total * px > n) return false;  // (before allocating: a short file names a big picture)
    std::vector<uint8_t> raw(total * px);
    if (!rle) {
        memcpy(raw.data(), d + pos, raw.size());
    } else {
        size_t got = 0;
        while (got < total) {
            if (pos >= n) return false;
            const uint32_t hdr = d[pos++];
            const size_t cnt = (hdr & 127) + 1;
            if (got + cnt > total) return false;
            if (hdr & 128) {
                if (pos + px > n) return false;
                for (size_t i = 0; i < cnt; ++i) memcpy(&raw[(got + i) * px], d + pos, px);
                pos += px;
            } else {
                if (pos + cnt * px > n) return false;
                memcpy(&raw[got * px], d + pos, cnt * px);
                pos += cnt * px;
            }
            got += cnt;
        }
    }
    out.w = w, out.h = h;
    out.rgba.assign(total * 4, 255);
    const bool top = (desc & 0x20) != 0, right = (desc & 0x10) != 0;
    for (uint32_t y = 0; y < h; ++y) {
        const uint32_t dy = top ? y : h - 1 - y;
        for (uint32_t x = 0; x < w; ++x) {
            const uint32_t dx = right ? w - 1 - x : x;
            const uint8_t* s = &raw[(size_t(y) * w + x) * px];
            uint8_t* o = &out.rgba[(size_t(dy) * w + dx) * 4];
            if (base == 1) {
                const size_t i = size_t(s[0]) * 3;
                if (i + 2 >= pal.size()) {
                    out = Image{};
                    return false;
                }
                o[0] = pal[i], o[1] = pal[i + 1], o[2] = pal[i + 2];
            } else if (base == 3) {
                o[0] = o[1] = o[2] = s[0];
            } else if (px == 2) {
                const uint32_t v = s[0] | (s[1] << 8);
                o[0] = five(v >> 10), o[1] = five(v >> 5), o[2] = five(v);
            } else {
                o[0] = s[2], o[1] = s[1], o[2] = s[0];
            }
        }
    }
    return true;
}

struct Rect {
    uint32_t x = 0, y = 0, w = 0, h = 0;
};

// the largest rect of the picture's shape inside a dw x dh window, centred (bars on the other axis)
inline Rect fit(uint32_t sw, uint32_t sh, uint32_t dw, uint32_t dh) {
    if (!sw || !sh || !dw || !dh) return {0, 0, dw, dh};
    uint32_t w = dw, h = uint32_t(uint64_t(dw) * sh / sw);
    if (h > dh) {
        h = dh;
        w = uint32_t(uint64_t(dh) * sw / sh);
    }
    w = std::max<uint32_t>(w, 1), h = std::max<uint32_t>(h, 1);
    return {(dw - w) / 2, (dh - h) / 2, w, h};
}

// The shader-pack bar. Without a picture: the old place (1280x720 layout x 240, y 344, 800 x 32, mid-screen). Over
// the picture: low and thin (y 664, 800 x 8), under the title's logo. Scaled with the window.
inline Rect bar_track(uint32_t dw, uint32_t dh, bool overPicture) {
    const uint32_t y = overPicture ? 664 : 344, h = overPicture ? 8 : 32;
    return {240 * dw / 1280, y * dh / 720, std::max<uint32_t>(800 * dw / 1280, 1), std::max<uint32_t>(h * dh / 720, 1)};
}
// the filled part of the track: done of total (total 0 counts as 1), never wider than the track
inline Rect bar_fill(const Rect& track, uint64_t done, uint64_t total) {
    const uint64_t t = std::max<uint64_t>(total, 1);
    Rect r = track;
    r.w = uint32_t(std::min<uint64_t>(uint64_t(track.w) * std::min(done, t) / t, track.w));
    return r;
}

// file names compared as the SD card's FAT does: upper and lower case alike
inline bool same_name(const char* a, const char* b) { return strcasecmp(a, b) == 0; }
// a name in a folder, upper and lower case alike (the dumps differ: meta / META, bootTvTex.tga / boottvtex.tga);
// empty when there is none
inline std::string find_child(const std::string& dir, const char* name) {
    if (dir.empty()) return {};
    struct stat st;
    const std::string direct = dir + "/" + name;
    if (stat(direct.c_str(), &st) == 0) return direct;
    std::string found;
    if (DIR* d = opendir(dir.c_str())) {
        while (const dirent* e = readdir(d))
            if (same_name(e->d_name, name)) {
                found = dir + "/" + e->d_name;
                break;
            }
        closedir(d);
    }
    return found;
}
// <game dir>/meta/bootTvTex.tga (the override instead when it is set); empty when absent
inline std::string boot_picture_path(const std::string& gameDir, const char* override_) {
    if (override_ && *override_) return override_;
    const std::string meta = find_child(gameDir, "meta");
    return meta.empty() ? std::string() : find_child(meta, "bootTvTex.tga");
}
inline bool read_file(const std::string& p, std::vector<uint8_t>& out) {
    out.clear();
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;
    bool ok = fseek(f, 0, SEEK_END) == 0;
    const long size = ok ? ftell(f) : -1;
    ok = ok && size > 0 && uint64_t(size) <= kMaxFileBytes && fseek(f, 0, SEEK_SET) == 0;
    if (ok) {
        out.resize(size_t(size));
        ok = fread(out.data(), 1, out.size(), f) == out.size();
    }
    fclose(f);
    if (!ok) out.clear();
    return ok;
}

// What the screen shows before the game's first picture.
//   Off   the word is 0, or no usable picture: the old behaviour (black, the grey bar mid-screen)
//   Boot  the renderer's start-up (the shader pack's bar): the picture with the bar over it
//   Hold  start-up done, the game booting: the picture alone, on every present without a game picture
//   Done  a present showed a game picture: never shown again
enum class Phase { Off, Boot, Hold, Done };
struct State {
    Phase phase = Phase::Off;
    uint64_t heldFrames = 0;  // presents that drew the picture (Hold, no game picture yet)
    uint64_t doneFrame = 0;   // the frame of the first game picture
    void start(bool on, bool havePicture) { phase = on && havePicture ? Phase::Boot : Phase::Off; }
    // the boot bar's frames: the picture under the bar while Boot
    bool boot_picture() const { return phase == Phase::Boot; }
    void boot_finished() {
        if (phase == Phase::Boot) phase = Phase::Hold;
    }
    // one present: gamePicture = the game's TV (or GamePad) picture was drawn into it. true: draw the boot picture.
    // A game picture ends it for good (also when it came while still in Boot).
    bool present(bool gamePicture, uint64_t frame) {
        if (phase != Phase::Boot && phase != Phase::Hold) return false;
        if (gamePicture) {
            phase = Phase::Done;
            doneFrame = frame;
            return false;
        }
        ++heldFrames;
        return true;
    }
    bool active() const { return phase == Phase::Boot || phase == Phase::Hold; }
};

inline const char* phase_name(Phase p) {
    switch (p) {
    case Phase::Off: return "off";
    case Phase::Boot: return "boot";
    case Phase::Hold: return "hold";
    case Phase::Done: return "done";
    }
    return "?";
}

}  // namespace yexp_loadscreen
