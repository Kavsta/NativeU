// nxinput: test-only synthetic HID source for the Switch NRO (NWIIU_NX_FAKE_HID). The shim ORs these bits into the
// libnx pad state right after padGetButtons, so the whole real input path (shim -> SDL gamepad -> pad thread ->
// bindings -> VPADRead -> game) runs exactly as with a physical pad. Ryujinx has no pad, so this is how the real path
// is proven there; on hardware leave it unset. Pure logic (no libnx), unit tested on the Mac (nx_hid_map_test).
//
// Value: comma-separated presses BUTTON:start_ms:period_ms:hold_ms[:until_ms] (ms since the first pad poll; period 0 = once).
//   NWIIU_NX_FAKE_HID=A:20000:1200:120          A held 120 ms every 1.2 s from 20 s on
//   NWIIU_NX_FAKE_HID=A:20000:1200:120,PLUS:90000:0:200
// Buttons: A B X Y L R ZL ZR PLUS MINUS UP DOWN LEFT RIGHT LSTICK RSTICK (case-insensitive). Bad entries are skipped
// and counted in `rejected`.
// Route segments (FakeHidRoute): ';' starts a new segment "@<file substring>|<presses>". The first segment runs from
// the first poll; segment k takes over (its clock restarts) the first time the game opens a file whose path contains
// its substring, after segment k-1 started (segments never skip). Same idea as the pad script's @file: markers, but below SDL.
// Prefix "swap:" = all times are in game swaps (frames) instead of ms, like the pad script (frame-exact routes).
//   A:0:1200:120;@WORLDMAP_000|A:3000:1500:150,UP:15000:0:700,RIGHT:17000:0:300,DOWN:18000:0:200,A:19000:1500:150
#pragma once

#include "nx/hid_map.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace nwii::nx {

struct FakeHidPress {
    uint64_t bits{0};
    uint64_t start_ms{0}, period_ms{0}, hold_ms{0};
    uint64_t until_ms{~uint64_t{0}};  // optional 4th number: the press is off from this time on
};

struct FakeHid {
    static constexpr int kMax = 16;
    FakeHidPress presses[kMax]{};
    int count{0}, rejected{0};

    static uint64_t button_bits(const char* name, size_t len) {
        static constexpr struct { const char* n; uint64_t b; } names[] = {
            {"a", hid_bit::A}, {"b", hid_bit::B}, {"x", hid_bit::X}, {"y", hid_bit::Y},
            {"l", hid_bit::L}, {"r", hid_bit::R}, {"zl", hid_bit::ZL}, {"zr", hid_bit::ZR},
            {"plus", hid_bit::Plus}, {"minus", hid_bit::Minus}, {"up", hid_bit::Up}, {"down", hid_bit::Down},
            {"left", hid_bit::Left}, {"right", hid_bit::Right}, {"lstick", hid_bit::StickL},
            {"rstick", hid_bit::StickR},
        };
        for (const auto& e : names) {
            if (std::strlen(e.n) != len) continue;
            bool eq = true;
            for (size_t i = 0; i < len && eq; ++i) {
                const char c = (name[i] >= 'A' && name[i] <= 'Z') ? char(name[i] - 'A' + 'a') : name[i];
                eq = c == e.n[i];
            }
            if (eq) return e.b;
        }
        return 0;
    }

    // Parses the whole value; returns the number of presses accepted.
    int parse(const char* v) {
        count = rejected = 0;
        if (v == nullptr) return 0;
        while (*v != '\0') {
            const char* end = v;
            while (*end != '\0' && *end != ',') ++end;
            const char* colon = v;
            while (colon < end && *colon != ':') ++colon;
            FakeHidPress p;
            p.bits = button_bits(v, size_t(colon - v));
            uint64_t nums[4]{};
            int got = 0;
            const char* s = colon;
            while (s < end && got < 4 && *s == ':') {
                char* after = nullptr;
                nums[got] = std::strtoull(s + 1, &after, 10);
                if (after == s + 1) break;
                ++got;
                s = after;
            }
            p.start_ms = nums[0];
            p.period_ms = nums[1];
            p.hold_ms = nums[2];
            if (got == 4) p.until_ms = nums[3];
            const bool ok = p.bits != 0 && got >= 3 && s == end && p.hold_ms > 0 &&
                            (p.period_ms == 0 || p.hold_ms < p.period_ms);
            if (ok && count < kMax) presses[count++] = p;
            else if (end != v) ++rejected;
            v = *end == ',' ? end + 1 : end;
        }
        return count;
    }

    // HID button bits held at `ms` (ms since the first pad poll).
    uint64_t buttons_at(uint64_t ms) const {
        uint64_t out = 0;
        for (int i = 0; i < count; ++i) {
            const FakeHidPress& p = presses[i];
            if (ms < p.start_ms || ms >= p.until_ms) continue;
            const uint64_t t = ms - p.start_ms;
            const uint64_t phase = p.period_ms == 0 ? t : t % p.period_ms;
            if (phase < p.hold_ms) out |= p.bits;
        }
        return out;
    }
};

struct FakeHidRoute {
    static constexpr int kMaxSeg = 8;
    FakeHid seg[kMaxSeg]{};
    char marker[kMaxSeg][64]{};
    int segs{0}, active{0}, presses{0}, rejected{0};
    uint64_t t0{0};
    uint64_t seg_t0[kMaxSeg]{};  // clock at which each segment started (nxbench scene anchors)
    bool started{false};
    bool swap_clock{false};  // "swap:" prefix: the clock is the game's swap count, not ms

    int parse(const char* v) {
        segs = active = presses = rejected = 0;
        started = false;
        swap_clock = false;
        for (auto& v2 : seg_t0) v2 = 0;
        if (v == nullptr) return 0;
        if (std::strncmp(v, "swap:", 5) == 0) {
            swap_clock = true;
            v += 5;
        }
        while (*v != '\0' && segs < kMaxSeg) {
            const char* end = std::strchr(v, ';');
            if (end == nullptr) end = v + std::strlen(v);
            const char* body = v;
            marker[segs][0] = '\0';
            if (segs > 0) {
                const char* bar = static_cast<const char*>(std::memchr(v, '|', size_t(end - v)));
                if (*v != '@' || bar == nullptr || bar - v - 1 <= 0 || bar - v - 1 >= 64) {
                    ++rejected;
                    v = *end ? end + 1 : end;
                    continue;
                }
                std::memcpy(marker[segs], v + 1, size_t(bar - v - 1));
                marker[segs][bar - v - 1] = '\0';
                body = bar + 1;
            }
            char buf[512];
            const size_t n = size_t(end - body) < sizeof buf - 1 ? size_t(end - body) : sizeof buf - 1;
            std::memcpy(buf, body, n);
            buf[n] = '\0';
            presses += seg[segs].parse(buf);
            rejected += seg[segs].rejected;
            ++segs;
            v = *end ? end + 1 : end;
        }
        return presses;
    }

    // A game file open; true when it starts the next segment.
    bool on_file(const char* path, uint64_t now_ms) {
        if (path == nullptr) return false;
        const int k = active + 1;  // segments run in order, like the pad script's markers
        if (k >= segs || std::strstr(path, marker[k]) == nullptr) return false;
        active = k;
        t0 = seg_t0[k] = now_ms;
        started = true;
        return true;
    }

    uint64_t buttons_at(uint64_t now_ms) {
        if (segs == 0) return 0;
        if (!started) {
            started = true;
            t0 = seg_t0[0] = now_ms;
        }
        return seg[active].buttons_at(now_ms - t0);
    }
};

}  // namespace nwii::nx
