// Host audio route: which output device the default playback stream is on, and latency that suits it.
//
// macyoshi-tvaudio (12-30, USER: "when we routed audio through the TV it started crackling; it plays fine on the
// laptop"). The stream is SDL3's default playback device (SDL migrates it when macOS changes the default output),
// opened at 48 kHz stereo; the wp12 cushion (audio_out.h, NWIIU_AUDIO_CUSHION_MS) keeps ~60 ms queued in it.
// HDMI / DisplayPort / AirPlay / Bluetooth outputs differ from the built-in speakers in three ways that turn small
// timing slips into audible crackle:
//   * their own sample clock (HDMI audio follows the display link, not the Mac's audio clock), so the 48 kHz the game
//     makes on wall time drifts against what the device plays;
//   * a small HAL IO buffer (typically 512 frames) on a path that also carries a 4K picture (GPU-heavy scenes);
//   * often a nominal rate other than 48 kHz (44.1 kHz), so CoreAudio resamples.
//
// NWIIU_AUDIO_LATENCY_MS (default off = unchanged):
//   auto       on an external link (HDMI, DisplayPort, AirPlay, Bluetooth): cushion >= 100 ms and the HAL IO buffer
//              raised to >= 1024 frames for this process; built-in / USB / unknown devices keep the profile's cushion
//              and IO buffer. Followed live: a default-output change (TV plugged in or picked in the menu bar)
//              re-applies the plan to the new device.
//   auto:<ms>  as auto, with <ms> (20..500) as the external cushion.
//   <ms>       that cushion (1..500) on every device; IO buffer only via NWIIU_AUDIO_IO_FRAMES.
// NWIIU_AUDIO_IO_FRAMES=<64..4096>: HAL IO buffer frames to ask for (clamped to the device's range); with auto it
//   replaces the 1024 default on external links, with <ms> it applies to every device.
// SDL's own buffer (3 AudioQueue buffers) stays SDL's default; SDL_AUDIO_DEVICE_SAMPLE_FRAMES=2048 (SDL env hint)
//   doubles it if a device still crackles (+~64 ms latency).
//
// Always logged (Apple): one "AUDIO-ROUTE open|change ..." line per device (name, transport, rate, IO buffer before /
// after, device latency, cushion), plus a note when the device does not run at 48 kHz. The cushion meter (audio_out.h)
// logs "AUDIO-UNDERRUN total=N (+d) ..." at most every 10 s while the device starves.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace nwii::runtime::audioroute {

enum class Transport : uint8_t {
    unknown, builtin, usb, hdmi, displayport, airplay, bluetooth, thunderbolt, pci, virtual_device, aggregate, other
};

constexpr uint32_t fourcc(char a, char b, char c, char d) {
    return (static_cast<uint32_t>(static_cast<uint8_t>(a)) << 24) | (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 8) | static_cast<uint32_t>(static_cast<uint8_t>(d));
}

// kAudioDeviceTransportType* (AudioHardwareBase.h) without the CoreAudio headers.
inline Transport transport_from_code(uint32_t code) {
    switch (code) {
    case 0: return Transport::unknown;
    case fourcc('b', 'l', 't', 'n'): return Transport::builtin;
    case fourcc('u', 's', 'b', ' '): return Transport::usb;
    case fourcc('h', 'd', 'm', 'i'): return Transport::hdmi;
    case fourcc('d', 'p', 'r', 't'): return Transport::displayport;
    case fourcc('a', 'i', 'r', 'p'): return Transport::airplay;
    case fourcc('b', 'l', 'u', 'e'):
    case fourcc('b', 'l', 'e', 'a'): return Transport::bluetooth;
    case fourcc('t', 'h', 'u', 'n'): return Transport::thunderbolt;
    case fourcc('p', 'c', 'i', ' '): return Transport::pci;
    case fourcc('v', 'i', 'r', 't'): return Transport::virtual_device;
    case fourcc('g', 'r', 'u', 'p'):
    case fourcc('f', 'g', 'r', 'p'): return Transport::aggregate;  // auto aggregate
    default: return Transport::other;
    }
}

inline const char* transport_name(Transport t) {
    switch (t) {
    case Transport::unknown: return "unknown";
    case Transport::builtin: return "builtin";
    case Transport::usb: return "usb";
    case Transport::hdmi: return "hdmi";
    case Transport::displayport: return "displayport";
    case Transport::airplay: return "airplay";
    case Transport::bluetooth: return "bluetooth";
    case Transport::thunderbolt: return "thunderbolt";
    case Transport::pci: return "pci";
    case Transport::virtual_device: return "virtual";
    case Transport::aggregate: return "aggregate";
    case Transport::other: return "other";
    }
    return "unknown";
}

// Links with their own clock / a display or radio path in between: the auto plan's target.
inline bool external_link(Transport t) {
    return t == Transport::hdmi || t == Transport::displayport || t == Transport::airplay || t == Transport::bluetooth;
}

struct DeviceInfo {
    bool valid = false;
    uint32_t id = 0;
    std::string name;
    Transport transport = Transport::unknown;
    double nominal_rate = 0;     // Hz, 0 = unknown
    uint32_t io_frames = 0;      // HAL IO buffer (this process), 0 = unknown
    uint32_t io_min = 0, io_max = 0;
    uint32_t latency_frames = 0; // device + safety offset + stream latency, output scope
};

enum class Mode : uint8_t { off, automatic, fixed };

struct Config {
    Mode mode = Mode::off;
    uint32_t external_ms = 100;  // auto: cushion on an external link
    uint32_t fixed_ms = 0;       // fixed: cushion on every device
    uint32_t io_frames = 0;      // NWIIU_AUDIO_IO_FRAMES, 0 = not given
};

constexpr uint32_t kAutoExternalMs = 100;
constexpr uint32_t kAutoIoFrames = 1024;

namespace detail {
inline bool parse_u32(const char* s, uint32_t& out) {
    if (s == nullptr || *s < '0' || *s > '9') return false;
    char* end = nullptr;
    const unsigned long v = std::strtoul(s, &end, 10);
    if (end == s || *end != 0) return false;
    out = static_cast<uint32_t>(std::min<unsigned long>(v, 1'000'000ul));
    return true;
}
}  // namespace detail

inline Config parse(const char* latency, const char* io_frames) {
    Config c;
    uint32_t io = 0;
    if (detail::parse_u32(io_frames, io) && io >= 64 && io <= 4096) c.io_frames = io;
    if (latency == nullptr || *latency == 0) return c;
    if (std::strcmp(latency, "auto") == 0) {
        c.mode = Mode::automatic;
        c.external_ms = kAutoExternalMs;
        return c;
    }
    if (std::strncmp(latency, "auto:", 5) == 0) {
        uint32_t ms = 0;
        if (!detail::parse_u32(latency + 5, ms)) return c;  // malformed: off
        c.mode = Mode::automatic;
        c.external_ms = std::clamp<uint32_t>(ms, 20, 500);
        return c;
    }
    uint32_t ms = 0;
    if (!detail::parse_u32(latency, ms) || ms == 0) return c;  // "0", "off", junk: off
    c.mode = Mode::fixed;
    c.fixed_ms = std::min<uint32_t>(ms, 500);
    return c;
}

inline const char* mode_name(Mode m) {
    return m == Mode::automatic ? "auto" : m == Mode::fixed ? "fixed" : "off";
}

struct Plan {
    uint32_t cushion_ms = 0;
    uint32_t io_frames = 0;    // 0 = leave the device's IO buffer alone
    bool rate_note = false;    // the device does not run at 48 kHz (CoreAudio resamples)
};

inline uint32_t clamp_io(uint32_t frames, const DeviceInfo& d) {
    if (d.io_max != 0 && d.io_max >= d.io_min) frames = std::clamp(frames, std::max<uint32_t>(d.io_min, 1), d.io_max);
    return frames;
}

// `base_cushion_ms` = the profile's NWIIU_AUDIO_CUSHION_MS (already 0 under the device clock).
inline Plan plan(const Config& c, uint32_t base_cushion_ms, const DeviceInfo& d) {
    Plan p;
    p.cushion_ms = base_cushion_ms;
    p.rate_note = d.valid && d.nominal_rate > 0 && (d.nominal_rate < 47999.0 || d.nominal_rate > 48001.0);
    if (c.mode == Mode::off) return p;
    if (c.mode == Mode::fixed) {
        p.cushion_ms = c.fixed_ms;
        if (c.io_frames != 0 && d.valid) p.io_frames = clamp_io(c.io_frames, d);
        return p;
    }
    if (!d.valid || !external_link(d.transport)) return p;
    p.cushion_ms = std::max(base_cushion_ms, c.external_ms);
    if (c.io_frames != 0) {
        p.io_frames = clamp_io(c.io_frames, d);
    } else if (d.io_frames < kAutoIoFrames) {  // only ever raise the default
        p.io_frames = clamp_io(kAutoIoFrames, d);
    }
    if (p.io_frames == d.io_frames) p.io_frames = 0;  // already there
    return p;
}

inline std::string describe(const char* tag, Mode mode, const DeviceInfo& d, const Plan& p, uint32_t io_after) {
    char line[512];
    if (!d.valid) {
        std::snprintf(line, sizeof line, "AUDIO-ROUTE %s device=? mode=%s cushion_ms=%u", tag, mode_name(mode),
                      p.cushion_ms);
        return line;
    }
    const double rate = d.nominal_rate > 0 ? d.nominal_rate : 48000.0;
    std::snprintf(line, sizeof line,
                  "AUDIO-ROUTE %s device=\"%s\" transport=%s rate=%.0f io_frames=%u->%u (range %u..%u) "
                  "device_latency_ms=%.1f mode=%s cushion_ms=%u",
                  tag, d.name.c_str(), transport_name(d.transport), d.nominal_rate, d.io_frames, io_after, d.io_min,
                  d.io_max, d.latency_frames * 1000.0 / rate, mode_name(mode), p.cushion_ms);
    return line;
}

// ---- platform (src/mac_audio_route.cpp on Apple; inert elsewhere) ----
#if defined(__APPLE__)
// The current default output device (output scope); invalid when unavailable.
DeviceInfo probe_default_output();
// Ask for `frames` of HAL IO buffer on `device_id` for this process; returns the value read back (0 = failed).
uint32_t set_io_frames(uint32_t device_id, uint32_t frames);
// Bumped by a CoreAudio listener on every default-output change once watch_default_output() ran (idempotent).
std::atomic<uint32_t>& default_output_generation();
bool watch_default_output();
// macyoshi-tvaudio review: HAL IO overloads (kAudioDeviceProcessorOverload) on the watched device, counted. The
// cushion only sees SDL stream starvation; an overload is the HAL / AudioQueue side missing its IO deadline (what a
// larger IO buffer addresses). watch_overloads moves the listener to `device_id` (0 = none).
std::atomic<uint32_t>& overload_count();
void watch_overloads(uint32_t device_id);
#else
inline DeviceInfo probe_default_output() { return {}; }
inline uint32_t set_io_frames(uint32_t, uint32_t) { return 0; }
inline std::atomic<uint32_t>& default_output_generation() {
    static std::atomic<uint32_t> g{0};
    return g;
}
inline bool watch_default_output() { return false; }
inline std::atomic<uint32_t>& overload_count() {
    static std::atomic<uint32_t> n{0};
    return n;
}
inline void watch_overloads(uint32_t) {}
#endif

}  // namespace nwii::runtime::audioroute
