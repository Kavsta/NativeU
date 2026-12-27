#pragma once

// bootimg: the title's own boot picture (Wii U: meta/bootTvTex.tga, 1280x720) shown as the first frame and as the
// background under the compile / loading cards until the game's first real frame, like the console does.
// Header-only and free of SDL so the host tests cover it with synthetic TGAs. The picture is game content: it is
// read from the player's own title at run time, never stored in a repo and never copied anywhere.
//   NWIIU_BOOT_IMAGE  default ON; 0 = off (cards/splash as before). NWIIU_BOOT_IMAGE_FILE=<tga> overrides the path.

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace nwii::runtime::bootimg {

inline bool enabled(const char* env) { return env == nullptr || env[0] == '\0' || env[0] != '0'; }

constexpr uint32_t kMaxDim = 4096;
constexpr uint64_t kMaxFileBytes = 32ull << 20;

struct Image {
    uint32_t w{}, h{};
    std::vector<uint8_t> rgba;  // w*h*4, top-left origin, alpha forced to 255
    bool valid() const { return w != 0 && h != 0 && rgba.size() == size_t{w} * h * 4; }
};

// TGA decoder: types 1/9 (colour-mapped), 2/10 (true colour), 3/11 (grey), raw or RLE; 8/15/16/24/32 bpp;
// either vertical origin. Returns false on any malformed / truncated / oversized file.
inline bool decode_tga(const uint8_t* d, size_t n, Image& out) {
    out = Image{};
    if (d == nullptr || n < 18) return false;
    const uint32_t idlen = d[0], cmtype = d[1], type = d[2];
    const uint32_t cmfirst = d[3] | (d[4] << 8), cmlen = d[5] | (d[6] << 8), cmbits = d[7];
    const uint32_t w = d[12] | (d[13] << 8), h = d[14] | (d[15] << 8), bpp = d[16], desc = d[17];
    const bool rle = type >= 9;
    const uint32_t base = rle ? type - 8 : type;
    if (base != 1 && base != 2 && base != 3) return false;
    if (w == 0 || h == 0 || w > kMaxDim || h > kMaxDim) return false;
    if (base == 1 ? (bpp != 8 || cmtype != 1) : (base == 2 ? !(bpp == 15 || bpp == 16 || bpp == 24 || bpp == 32) : bpp != 8))
        return false;
    size_t pos = 18 + idlen;
    std::vector<uint8_t> pal;  // RGB triples
    if (cmtype == 1) {
        if (!(cmbits == 15 || cmbits == 16 || cmbits == 24 || cmbits == 32)) return false;
        const size_t eb = (cmbits + 7) / 8, bytes = eb * cmlen;
        if (pos + bytes > n) return false;
        pal.assign(size_t{cmfirst + cmlen} * 3, 0);
        for (uint32_t i = 0; i < cmlen; ++i) {
            const uint8_t* e = d + pos + i * eb;
            uint8_t* o = &pal[size_t{cmfirst + i} * 3];
            if (eb == 2) {
                const uint32_t v = e[0] | (e[1] << 8);
                o[0] = uint8_t(((v >> 10) & 31) * 255 / 31); o[1] = uint8_t(((v >> 5) & 31) * 255 / 31); o[2] = uint8_t((v & 31) * 255 / 31);
            } else { o[0] = e[2]; o[1] = e[1]; o[2] = e[0]; }
        }
        pos += bytes;
    } else if (base == 1) {
        return false;
    }
    const size_t px = (bpp + 7) / 8;
    const size_t total = size_t{w} * h;
    std::vector<uint8_t> raw(total * px);
    if (!rle) {
        if (pos + raw.size() > n) return false;
        std::memcpy(raw.data(), d + pos, raw.size());
    } else {
        size_t got = 0;
        while (got < total) {
            if (pos >= n) return false;
            const uint32_t hdr = d[pos++];
            const size_t cnt = (hdr & 127) + 1;
            if (got + cnt > total) return false;
            if (hdr & 128) {
                if (pos + px > n) return false;
                for (size_t i = 0; i < cnt; ++i) std::memcpy(&raw[(got + i) * px], d + pos, px);
                pos += px;
            } else {
                if (pos + cnt * px > n) return false;
                std::memcpy(&raw[got * px], d + pos, cnt * px);
                pos += cnt * px;
            }
            got += cnt;
        }
    }
    out.w = w; out.h = h;
    out.rgba.assign(total * 4, 255);
    const bool top = (desc & 0x20) != 0, right = (desc & 0x10) != 0;
    for (uint32_t y = 0; y < h; ++y) {
        const uint32_t dy = top ? y : h - 1 - y;
        for (uint32_t x = 0; x < w; ++x) {
            const uint32_t dx = right ? w - 1 - x : x;
            const uint8_t* s = &raw[(size_t{y} * w + x) * px];
            uint8_t* o = &out.rgba[(size_t{dy} * w + dx) * 4];
            if (base == 1) {
                const size_t i = size_t{s[0]} * 3;
                if (i + 2 >= pal.size()) { out = Image{}; return false; }
                o[0] = pal[i]; o[1] = pal[i + 1]; o[2] = pal[i + 2];
            } else if (base == 3) {
                o[0] = o[1] = o[2] = s[0];
            } else if (px == 2) {
                const uint32_t v = s[0] | (s[1] << 8);
                o[0] = uint8_t(((v >> 10) & 31) * 255 / 31); o[1] = uint8_t(((v >> 5) & 31) * 255 / 31); o[2] = uint8_t((v & 31) * 255 / 31);
            } else {
                o[0] = s[2]; o[1] = s[1]; o[2] = s[0];
            }
        }
    }
    return true;
}

struct Rect { float x, y, w, h; };
// Largest rect of the source aspect that fits inside dw x dh, centred (letterbox / pillarbox).
inline Rect fit_rect(uint32_t sw, uint32_t sh, float dw, float dh) {
    if (sw == 0 || sh == 0 || dw <= 0 || dh <= 0) return {0, 0, dw, dh};
    const float s = std::min(dw / float(sw), dh / float(sh));
    const float w = float(sw) * s, h = float(sh) * s;
    return {(dw - w) / 2, (dh - h) / 2, w, h};
}

// dw x dh RGBA8, opaque black bars, the picture bilinearly scaled into fit_rect (identity copy when the size matches).
inline std::vector<uint8_t> letterbox_rgba(const Image& im, uint32_t dw, uint32_t dh) {
    std::vector<uint8_t> out(size_t{dw} * dh * 4, 0);
    for (size_t i = 3; i < out.size(); i += 4) out[i] = 255;
    if (!im.valid() || dw == 0 || dh == 0) return out;
    if (im.w == dw && im.h == dh) return im.rgba;
    const Rect r = fit_rect(im.w, im.h, float(dw), float(dh));
    const int x0 = int(r.x + 0.5f), y0 = int(r.y + 0.5f);
    const int rw = std::max(1, int(r.w + 0.5f)), rh = std::max(1, int(r.h + 0.5f));
    for (int y = 0; y < rh && y0 + y < int(dh); ++y) {
        const float fy = std::max(0.0f, (float(y) + 0.5f) * float(im.h) / float(rh) - 0.5f);
        const uint32_t sy0 = std::min<uint32_t>(uint32_t(fy), im.h - 1), sy1 = std::min(sy0 + 1, im.h - 1);
        const float ty = fy - float(sy0);
        for (int x = 0; x < rw && x0 + x < int(dw); ++x) {
            const float fx = std::max(0.0f, (float(x) + 0.5f) * float(im.w) / float(rw) - 0.5f);
            const uint32_t sx0 = std::min<uint32_t>(uint32_t(fx), im.w - 1), sx1 = std::min(sx0 + 1, im.w - 1);
            const float tx = fx - float(sx0);
            uint8_t* o = &out[(size_t{uint32_t(y0 + y)} * dw + uint32_t(x0 + x)) * 4];
            for (int c = 0; c < 3; ++c) {
                const float a = im.rgba[(size_t{sy0} * im.w + sx0) * 4 + c] * (1 - tx) + im.rgba[(size_t{sy0} * im.w + sx1) * 4 + c] * tx;
                const float b = im.rgba[(size_t{sy1} * im.w + sx0) * 4 + c] * (1 - tx) + im.rgba[(size_t{sy1} * im.w + sx1) * 4 + c] * tx;
                o[c] = uint8_t(a * (1 - ty) + b * ty + 0.5f);
            }
        }
    }
    return out;
}

inline std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
// <root>/meta/bootTvTex.tga, case-insensitive on both components; empty when absent.
inline std::filesystem::path find_in_folder(const std::filesystem::path& root, const char* file = "bootTvTex.tga") {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (root.empty()) return {};
    const auto child = [&](const fs::path& dir, const std::string& name) -> fs::path {
        const fs::path direct = dir / name;
        if (fs::exists(direct, ec)) return direct;
        const std::string want = lower(name);
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            if (lower(it->path().filename().string()) == want) return it->path();
        return {};
    };
    const fs::path meta = child(root, "meta");
    return meta.empty() ? fs::path{} : child(meta, file);
}
inline bool read_file(const std::filesystem::path& p, std::vector<uint8_t>& out) {
    std::error_code ec;
    const auto sz = std::filesystem::file_size(p, ec);
    if (ec || sz == 0 || sz > kMaxFileBytes) return false;
    std::FILE* f = std::fopen(p.string().c_str(), "rb");
    if (!f) return false;
    out.resize(size_t(sz));
    const bool ok = std::fread(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok;
}
// Folder title: decode <root>/meta/bootTvTex.tga (NWIIU_BOOT_IMAGE_FILE overrides). false = none / bad file.
inline bool load_from_folder(const std::filesystem::path& root, Image& out, const char* file_override = nullptr) {
    const std::filesystem::path p = file_override != nullptr && file_override[0] != '\0' ? std::filesystem::path(file_override)
                                                                                         : find_in_folder(root);
    std::vector<uint8_t> bytes;
    return !p.empty() && read_file(p, bytes) && decode_tga(bytes.data(), bytes.size(), out);
}


// ---- Switch early boot picture (bounce49b): the picture is decoded and presented in the earliest init step (title
// root known, before the RPX read / Machine / renderer), on a standalone presenter. The renderer-side splash then takes
// over that presenter or replaces it. Pure rules, host-tested.
enum class HandoffAction { Create, Adopt, DestroyThenCreate };
// What the splash device side does when it needs its presenter. `early_alive` = the early presenter still exists,
// `shared` = the presenter must share the SDL_GPU device (a standalone one cannot be reused then).
inline HandoffAction presenter_handoff(bool early_alive, bool shared) {
    if (!early_alive) return HandoffAction::Create;
    return shared ? HandoffAction::DestroyThenCreate : HandoffAction::Adopt;
}
// The early step runs only for a real (non-scripted) splash run with the picture enabled; a scripted rig run never
// shows it. `splash_wanted` = splash::should_start-equivalent decided by the caller.
inline bool early_should_run(bool splash_wanted, const char* env_boot_image, bool already_done) {
    return splash_wanted && !already_done && enabled(env_boot_image);
}
// The late poll (title mounted later) loads only when the early step did not already provide the picture.
inline bool late_poll_should_load(bool early_have_picture, int state) { return !early_have_picture && state == 0; }
// "BOOT-IMAGE shown +Nms" line (ms since process start); empty when never shown.
inline std::string shown_line(long long ms_since_start, const char* how) {
    if (ms_since_start < 0) return std::string();
    return std::string("BOOT-IMAGE shown +") + std::to_string(ms_since_start) + "ms (" + (how ? how : "") + ")";
}

}  // namespace nwii::runtime::bootimg
