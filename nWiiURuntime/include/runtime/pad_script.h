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
//
// nxspeed2 progress markers (route = game state, not host speed): a line "@<kind>:<text>" starts a segment;
// the swaps of the lines after it count from the swap at which that marker fired (the first pad read after the
// event). Markers fire in order: segment k is armed only once segment k-1 has fired, and a segment's lines stop
// once the next marker has fired (so "A every 60" can wait for the next screen). Kinds: "file" = the game
// opened a file whose path contains <text> (FSOpenFile, pad_script_marker). Lines before the first marker are
// absolute. "<swap> CAPTURE <id>" asks the frame dumpers (Switch NWIIU_NX_CAPTURE path, Mac NWIIU_FRAME_DUMP with
// NWIIU_FRAME_DUMP_SCRIPT=1) for a frame at that (relative) swap, logged as PAD-CAPTURE id=<id> swap=<abs>, so
// builds/hosts with different load times dump the same game moment. ROT lines stay absolute (segment 0 only).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nwii::runtime {

// nxslow: NWIIU_PAD_SCRIPT_ONLY is a flag: unset, empty or "0" = the host pad still reaches the game (merged with
// the script); anything else = script only. (It used to be a presence test, so =0 also ignored the real pad.)
inline bool pad_script_only_value(const char* v) {
    return v != nullptr && v[0] != '\0' && !(v[0] == '0' && v[1] == '\0');
}

// nxspeed2: defined in cafe_runtime.cpp on the process's NWIIU_PAD_SCRIPT. marker: game event (kind "file":
// path opened); capture_at: frame dump requested by a CAPTURE line at this swap (-1 none, else its id).
void pad_script_marker(const char* kind, const char* text);
int pad_script_capture_at(uint32_t swap);

class PadScript {
public:
    static constexpr uint32_t kStickBits = 0xFFFF0000u;
    static constexpr uint32_t kLSU = 0x10000, kLSD = 0x20000, kLSL = 0x40000, kLSR = 0x80000;
    static constexpr uint32_t kRSU = 0x100000, kRSD = 0x200000, kRSL = 0x400000, kRSR = 0x800000;

    // Returns false for a comment/blank/malformed line.
    bool add_line(const char* line) {
        if (line == nullptr || line[0] == '#') return false;
        if (line[0] == '@') return add_marker(line + 1);
        char names[128];
        unsigned s = 0, frames = 0;
        if (std::sscanf(line, "%u %127s %u", &s, names, &frames) != 3) return false;
        uint32_t mask = 0;
        if (std::strcmp(names, "CAPTURE") == 0) {
            captures_.push_back({seg(), s, frames});
            auto fired = std::make_unique<std::atomic<bool>[]>(captures_.size());
            for (size_t i = 0; i < captures_.size(); ++i) fired[i].store(false);
            state_->fired = std::move(fired);  // load time only
            return true;
        }
        if (std::strncmp(names, "ROT:", 4) == 0) {
            if (seg() != 0) return false;  // rotations are absolute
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
            entries_.push_back({s, 0, frames, sx, sy, true, false, seg()});
            return true;
        }
        if (std::strncmp(names, "TOUCH:", 6) == 0) {
            float tx = 0.f, ty = 0.f;
            if (std::sscanf(names + 6, "%f:%f", &tx, &ty) != 2 || !(tx >= 0.f && tx <= 1.f) ||
                !(ty >= 0.f && ty <= 1.f)) {
                return false;
            }
            entries_.push_back({s, 0, frames, tx, ty, false, true, seg()});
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
        entries_.push_back({s, mask, frames, 0.f, 0.f, false, false, seg()});
        return true;
    }

    // ---- nxspeed2 progress markers
    size_t markers() const { return markers_.size(); }
    // A game event. Fires the next armed marker when kind matches and `text` contains its text; returns its
    // segment (1-based) or 0. The segment's base swap is taken at the next pad read (resolve).
    uint32_t note(std::string_view kind, std::string_view text) const {
        if (markers_.empty()) return 0;
        const uint32_t k = state_->next.load(std::memory_order_acquire);
        if (k > markers_.size()) return 0;
        const Marker& m = markers_[k - 1];
        if (kind != m.kind || text.find(m.text) == std::string_view::npos) return 0;
        uint32_t expect = k;
        if (!state_->next.compare_exchange_strong(expect, k + 1, std::memory_order_acq_rel)) return 0;
        state_->base[k].store(kPending, std::memory_order_release);
        state_->any_pending.store(true, std::memory_order_release);
        return k;
    }
    // Pending markers take `swap` as their base; returns how many did. mask() and friends call it.
    uint32_t resolve(uint32_t swap) const {
        if (markers_.empty() || !state_->any_pending.load(std::memory_order_acquire)) return 0;
        state_->any_pending.store(false, std::memory_order_release);
        uint32_t n = 0;
        for (size_t k = 1; k <= markers_.size(); ++k) {
            int64_t expect = kPending;
            if (state_->base[k].compare_exchange_strong(expect, int64_t{swap}, std::memory_order_acq_rel)) {
                std::fprintf(stderr, "PAD-MARKER-BASE seg=%zu %s:%s swap=%u\n", k, markers_[k - 1].kind.c_str(),
                             markers_[k - 1].text.c_str(), swap);
                ++n;
            }
        }
        return n;
    }
    // Base swap of a segment (segment 0 = 0); false while its marker has not fired + resolved.
    bool segment_base(uint32_t seg, uint32_t& base) const {
        if (seg == 0) {
            base = 0;
            return true;
        }
        if (seg > markers_.size()) return false;
        const int64_t b = state_->base[seg].load(std::memory_order_acquire);
        if (b < 0) return false;
        base = static_cast<uint32_t>(b);
        return true;
    }
    // CAPTURE id due at `swap` (-1 none): each capture fires once, at the first query at or after its swap (a
    // dumper that skips a swap still gets it).
    int capture_at(uint32_t swap) const {
        resolve(swap);
        for (size_t i = 0; i < captures_.size(); ++i) {
            const auto& c = captures_[i];
            uint32_t base = 0;
            if (!segment_base(c.seg, base) || uint64_t{base} + c.swap > swap) continue;
            if (!state_->fired[i].exchange(true, std::memory_order_acq_rel)) return static_cast<int>(c.id);
        }
        return -1;
    }
    size_t captures() const { return captures_.size(); }
    void load_file(const char* path) {
        std::FILE* f = std::fopen(path, "r");
        if (f == nullptr) return;
        char line[256];
        while (std::fgets(line, sizeof line, f)) add_line(line);
        std::fclose(f);
    }
    // All mask bits (buttons + stick bits) held at `swap`.
    uint32_t mask(uint32_t swap) const {
        resolve(swap);
        uint32_t held = 0;
        for (const auto& e : entries_)
            if (!e.stick && !e.touch && active(e, swap)) held |= e.buttons;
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
        resolve(swap);
        for (const auto& e : entries_)
            if (e.stick && active(e, swap)) {
                lx = e.sx;
                ly = e.sy;
                any = true;
            }
        return any;
    }
    // Scripted GamePad touch active at `swap` (screen fractions); false when none.
    bool touch_point(uint32_t swap, float& x, float& y) const {
        bool any = false;
        resolve(swap);
        for (const auto& e : entries_)
            if (e.touch && active(e, swap)) {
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
    struct Entry {
        uint32_t swap, buttons, frames;
        float sx, sy;
        bool stick;
        bool touch = false;
        uint32_t seg = 0;  // nxspeed2: 0 = absolute, k = relative to marker k
    };
    std::vector<Entry> entries_;

    // ---- nxspeed2 progress markers
    static constexpr int64_t kUnset = -1, kPending = -2;
    struct Marker { std::string kind, text; };
    struct Capture { uint32_t seg, swap, id; };
    struct State {
        std::atomic<uint32_t> next{1};  // next marker to arm (1-based)
        std::atomic<bool> any_pending{false};
        std::unique_ptr<std::atomic<int64_t>[]> base;  // [0..markers]
        std::unique_ptr<std::atomic<bool>[]> fired;    // [captures]
    };
    std::vector<Marker> markers_;
    std::vector<Capture> captures_;
    std::shared_ptr<State> state_ = std::make_shared<State>();
    uint32_t seg() const { return static_cast<uint32_t>(markers_.size()); }
    bool add_marker(const char* text) {
        char buf[200];
        if (std::sscanf(text, "%199s", buf) != 1) return false;
        const char* colon = std::strchr(buf, ':');
        if (colon == nullptr || colon == buf || colon[1] == '\0') return false;
        markers_.push_back({std::string(buf, static_cast<size_t>(colon - buf)), std::string(colon + 1)});
        auto base = std::make_unique<std::atomic<int64_t>[]>(markers_.size() + 1);
        for (size_t i = 0; i <= markers_.size(); ++i) base[i].store(kUnset);
        state_->base = std::move(base);  // load time only (before any note/resolve)
        return true;
    }
    // A segment's lines stop once the next marker has fired ("press A every 60 until the next screen loads").
    bool active(const Entry& e, uint32_t swap) const {
        uint32_t base = 0;
        if (!segment_base(e.seg, base)) return false;
        uint32_t next = 0;
        if (e.seg < markers_.size() && segment_base(e.seg + 1, next) && swap >= next) return false;
        const uint64_t at = uint64_t{base} + e.swap;
        return swap >= at && swap < at + e.frames;
    }
};

}  // namespace nwii::runtime
