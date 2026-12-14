#pragma once
// Scripted GamePad (test/automation aid, NWIIU_PAD_SCRIPT=file).
// Lines "<swap> <buttons> <frames>"; buttons = hex/decimal mask or names joined by '+':
// A B X Y L R ZL ZR PLUS START MINUS HOME UP DOWN LEFT RIGHT, plus left-stick deflection
// LSU LSD LSL LSR and right-stick RSU RSD RSL RSR (full deflection, +-1.0).
// Analog left stick: "<swap> LS:<x>:<y> <frames>" holds lStick at (x, y) in [-1,1]
// (overrides the digital LS* bits; last matching line wins).
// Held from swap <swap> for <frames> swaps. '#' starts a comment line.
// GamePad touch (wwhd3): "<swap> TOUCH:<x>:<y> <frames>" holds a touch at (x, y), fractions of
// the GamePad screen from its top-left corner (0..1); released after the last frame.
// ROT:pitch:yaw:roll interpolates to absolute degrees over <frames> swaps.
// The last pose holds. Use increasing, non-overlapping intervals for rotation.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace nwii::runtime {

class PadScript {
public:
    static constexpr uint32_t kStickBits = 0xFFFF0000u;
    static constexpr uint32_t kLSU = 0x10000, kLSD = 0x20000, kLSL = 0x40000, kLSR = 0x80000;
    static constexpr uint32_t kRSU = 0x100000, kRSD = 0x200000, kRSL = 0x400000, kRSR = 0x800000;

    // Returns false for a comment/blank/malformed line.
    bool add_line(const char* line) {
        if (line == nullptr || line[0] == '#') return false;
        char names[128];
        unsigned s = 0, frames = 0;
        if (std::sscanf(line, "%u %127s %u", &s, names, &frames) != 3) return false;
        uint32_t mask = 0;
        if (std::strncmp(names, "ROT:", 4) == 0) {
            Rotation next{s, frames, {}};
            auto& a = next.degrees;
            char extra;
            if (std::sscanf(names + 4, "%f:%f:%f%c", &a[0], &a[1], &a[2], &extra) != 3 ||
                frames == 0 || frames > UINT32_MAX - s) return false;
            for (float angle : a)
                if (!std::isfinite(angle) || std::abs(angle) > 36000.f) return false;
            if (!rotations_.empty() && s < rotations_.back().swap + rotations_.back().frames)
                return false;
            rotations_.push_back(next);
            return true;
        }
        if (std::strncmp(names, "LS:", 3) == 0) {
            float sx = 0.f, sy = 0.f;
            if (std::sscanf(names + 3, "%f:%f", &sx, &sy) != 2) return false;
            entries_.push_back({s, 0, frames, sx, sy, true});
            return true;
        }
        if (std::strncmp(names, "TOUCH:", 6) == 0) {
            float tx = 0.f, ty = 0.f;
            if (std::sscanf(names + 6, "%f:%f", &tx, &ty) != 2 || !(tx >= 0.f && tx <= 1.f) ||
                !(ty >= 0.f && ty <= 1.f)) {
                return false;
            }
            entries_.push_back({s, 0, frames, tx, ty, false, true});
            return true;
        }
        if (names[0] >= '0' && names[0] <= '9') {
            mask = static_cast<uint32_t>(std::strtoul(names, nullptr, 0));
        } else {
            static const std::pair<const char*, uint32_t> table[] = {
                {"A", 0x8000}, {"B", 0x4000}, {"X", 0x2000}, {"Y", 0x1000},
                {"L", 0x20}, {"R", 0x10}, {"ZL", 0x80}, {"ZR", 0x40},
                {"PLUS", 0x8}, {"START", 0x8}, {"MINUS", 0x4},
                {"HOME", 0x2}, {"UP", 0x200}, {"DOWN", 0x100},
                {"LEFT", 0x800}, {"RIGHT", 0x400},
                {"LSU", kLSU}, {"LSD", kLSD}, {"LSL", kLSL}, {"LSR", kLSR},
                {"RSU", kRSU}, {"RSD", kRSD}, {"RSL", kRSL}, {"RSR", kRSR}};
            const std::string rest = names;
            size_t at = 0;
            while (at <= rest.size()) {
                size_t plus = rest.find('+', at);
                if (plus == std::string::npos) plus = rest.size();
                const std::string tok = rest.substr(at, plus - at);
                for (const auto& e : table)
                    if (tok == e.first) mask |= e.second;
                at = plus + 1;
            }
        }
        entries_.push_back({s, mask, frames, 0.f, 0.f, false});
        return true;
    }
    void load_file(const char* path) {
        std::FILE* f = std::fopen(path, "r");
        if (f == nullptr) return;
        char line[256];
        while (std::fgets(line, sizeof line, f)) add_line(line);
        std::fclose(f);
    }
    // All mask bits (buttons + stick bits) held at `swap`.
    uint32_t mask(uint32_t swap) const {
        uint32_t held = 0;
        for (const auto& e : entries_)
            if (!e.stick && !e.touch && swap >= e.swap && swap < e.swap + e.frames) held |= e.buttons;
        return held;
    }
    // VPAD button word (stick bits stripped).
    uint32_t buttons(uint32_t swap) const { return mask(swap) & ~kStickBits; }
    // Stick axes in [-1,1] (opposite directions cancel).
    static void sticks(uint32_t mask, float& lx, float& ly, float& rx, float& ry) {
        lx = ((mask & kLSR) ? 1.f : 0.f) - ((mask & kLSL) ? 1.f : 0.f);
        ly = ((mask & kLSU) ? 1.f : 0.f) - ((mask & kLSD) ? 1.f : 0.f);
        rx = ((mask & kRSR) ? 1.f : 0.f) - ((mask & kRSL) ? 1.f : 0.f);
        ry = ((mask & kRSU) ? 1.f : 0.f) - ((mask & kRSD) ? 1.f : 0.f);
    }
    // Analog LS:x:y override active at `swap`; false when none.
    bool left_stick(uint32_t swap, float& lx, float& ly) const {
        bool any = false;
        for (const auto& e : entries_)
            if (e.stick && swap >= e.swap && swap < e.swap + e.frames) {
                lx = e.sx;
                ly = e.sy;
                any = true;
            }
        return any;
    }
    // Scripted GamePad touch active at `swap` (screen fractions); false when none.
    bool touch_point(uint32_t swap, float& x, float& y) const {
        bool any = false;
        for (const auto& e : entries_)
            if (e.touch && swap >= e.swap && swap < e.swap + e.frames) {
                x = e.sx;
                y = e.sy;
                any = true;
            }
        return any;
    }
    // Screen fraction -> raw VPAD touch panel value, the mapping the window's
    // mouse-on-GamePad path uses (x 0..4095 left to right, y 4095..1 top to bottom).
    static void touch_raw(float x, float y, uint16_t& raw_x, uint16_t& raw_y) {
        const auto clamp01 = [](float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); };
        raw_x = static_cast<uint16_t>(clamp01(x) * 4095.0f + 0.5f);
        raw_y = static_cast<uint16_t>((1.0f - clamp01(y)) * 4094.0f + 1.0f + 0.5f);
    }
    struct Motion {
        std::array<float, 3> angle, gyro, gravity;
        std::array<float, 9> axes;
    };

    // A pure function of swap number. Repeated VPAD reads cannot advance time.
    bool motion(uint32_t swap, Motion& sample) const {
        if (rotations_.empty() || swap < rotations_.front().swap) return false;
        const auto it = std::upper_bound(rotations_.begin(), rotations_.end(), swap,
            [](uint32_t n, const Rotation& r) { return n < r.swap; }) - 1;
        const auto from = it == rotations_.begin() ? std::array<float, 3>{} : (it - 1)->degrees;
        const auto elapsed = swap - it->swap;
        const float t = std::min(1.f, float(elapsed) / it->frames);
        float radians[3];
        for (size_t i = 0; i < 3; ++i) {
            const float delta = it->degrees[i] - from[i];
            const float degrees = elapsed >= it->frames ? it->degrees[i] : from[i] + delta * t;
            sample.angle[i] = degrees / 360.f;
            // Simulated 60 Hz samples, independent of host frame pacing.
            sample.gyro[i] = elapsed < it->frames ? delta * 60.f / (360.f * it->frames) : 0.f;
            radians[i] = degrees * 0.01745329252f;
        }
        const float cp = std::cos(radians[0]), sp = std::sin(radians[0]);
        const float cy = std::cos(radians[1]), sy = std::sin(radians[1]);
        const float cr = std::cos(radians[2]), sr = std::sin(radians[2]);
        // Local X/Y/Z axes in world coordinates. Project world up onto each.
        sample.axes = {cy*cr + sy*sp*sr, cp*sr, -sy*cr + cy*sp*sr,
                       -cy*sr + sy*sp*cr, cp*cr, sy*sr + cy*sp*cr,
                       sy*cp, -sp, cy*cp};
        sample.gravity = {sample.axes[1], sample.axes[4], sample.axes[7]};
        return true;
    }
    size_t size() const { return entries_.size() + rotations_.size(); }

private:
    struct Rotation { uint32_t swap, frames; std::array<float, 3> degrees; };
    std::vector<Rotation> rotations_;
    struct Entry { uint32_t swap, buttons, frames; float sx, sy; bool stick; bool touch = false; };
    std::vector<Entry> entries_;
};

}  // namespace nwii::runtime
