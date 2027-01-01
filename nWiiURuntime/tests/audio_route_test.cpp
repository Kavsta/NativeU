// Synthetic tests for the host audio route plan (macyoshi-tvaudio, runtime/audio_route.h) and the Meter's
// settable cushion + underrun line (runtime/audio_out.h). Fake devices only; the CoreAudio probe itself is
// exercised by a smoke call (whatever the build Mac's default output is, it must not crash and must be sane).
#include "runtime/audio_out.h"
#include "runtime/audio_route.h"
#include "test_support.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace {
namespace ar = nwii::runtime::audioroute;
using nwii::runtime::audioout::kBytesPerMs;
using nwii::runtime::audioout::Meter;

ar::DeviceInfo device(ar::Transport t, double rate = 48000, uint32_t io = 512, uint32_t lo = 14, uint32_t hi = 4096) {
    ar::DeviceInfo d;
    d.valid = true;
    d.id = 77;
    d.name = "Fake \"TV\"";
    d.transport = t;
    d.nominal_rate = rate;
    d.io_frames = io;
    d.io_min = lo;
    d.io_max = hi;
    d.latency_frames = 480;
    return d;
}

void test_transport_codes() {
    test::require(ar::transport_from_code(ar::fourcc('h', 'd', 'm', 'i')) == ar::Transport::hdmi, "hdmi");
    test::require(ar::transport_from_code(ar::fourcc('d', 'p', 'r', 't')) == ar::Transport::displayport, "dprt");
    test::require(ar::transport_from_code(ar::fourcc('a', 'i', 'r', 'p')) == ar::Transport::airplay, "airp");
    test::require(ar::transport_from_code(ar::fourcc('b', 'l', 'u', 'e')) == ar::Transport::bluetooth &&
                      ar::transport_from_code(ar::fourcc('b', 'l', 'e', 'a')) == ar::Transport::bluetooth,
                  "blue / blea");
    test::require(ar::transport_from_code(ar::fourcc('b', 'l', 't', 'n')) == ar::Transport::builtin, "bltn");
    test::require(ar::transport_from_code(ar::fourcc('u', 's', 'b', ' ')) == ar::Transport::usb, "usb");
    test::require(ar::transport_from_code(ar::fourcc('v', 'i', 'r', 't')) == ar::Transport::virtual_device, "virt");
    test::require(ar::transport_from_code(ar::fourcc('g', 'r', 'u', 'p')) == ar::Transport::aggregate, "grup");
    test::require(ar::transport_from_code(0) == ar::Transport::unknown, "0 = unknown");
    test::require(ar::transport_from_code(ar::fourcc('z', 'z', 'z', 'z')) == ar::Transport::other, "other");
    for (auto t : {ar::Transport::hdmi, ar::Transport::displayport, ar::Transport::airplay, ar::Transport::bluetooth})
        test::require(ar::external_link(t), std::string("external: ") + ar::transport_name(t));
    for (auto t : {ar::Transport::builtin, ar::Transport::usb, ar::Transport::unknown, ar::Transport::virtual_device,
                   ar::Transport::aggregate, ar::Transport::thunderbolt, ar::Transport::other})
        test::require(!ar::external_link(t), std::string("not external: ") + ar::transport_name(t));
    test::require(std::string(ar::transport_name(ar::Transport::hdmi)) == "hdmi" &&
                      std::string(ar::transport_name(ar::Transport::displayport)) == "displayport",
                  "names");
}

void test_parse() {
    auto c = ar::parse(nullptr, nullptr);
    test::require(c.mode == ar::Mode::off && c.io_frames == 0, "unset = off");
    test::require(ar::parse("", nullptr).mode == ar::Mode::off && ar::parse("0", nullptr).mode == ar::Mode::off &&
                      ar::parse("off", nullptr).mode == ar::Mode::off && ar::parse("12ms", nullptr).mode == ar::Mode::off &&
                      ar::parse("-5", nullptr).mode == ar::Mode::off,
                  "0 / off / junk = off");
    c = ar::parse("auto", nullptr);
    test::require(c.mode == ar::Mode::automatic && c.external_ms == 100, "auto = 100 ms external");
    c = ar::parse("auto:160", nullptr);
    test::require(c.mode == ar::Mode::automatic && c.external_ms == 160, "auto:160");
    test::require(ar::parse("auto:5", nullptr).external_ms == 20 && ar::parse("auto:9000", nullptr).external_ms == 500,
                  "auto:<ms> clamped 20..500");
    test::require(ar::parse("auto:", nullptr).mode == ar::Mode::off && ar::parse("auto:x", nullptr).mode == ar::Mode::off,
                  "malformed auto = off");
    c = ar::parse("80", nullptr);
    test::require(c.mode == ar::Mode::fixed && c.fixed_ms == 80, "fixed 80");
    test::require(ar::parse("9000", nullptr).fixed_ms == 500, "fixed capped at 500");
    test::require(ar::parse(nullptr, "2048").io_frames == 2048 && ar::parse(nullptr, "64").io_frames == 64 &&
                      ar::parse(nullptr, "4096").io_frames == 4096,
                  "io frames 64..4096");
    test::require(ar::parse(nullptr, "63").io_frames == 0 && ar::parse(nullptr, "4097").io_frames == 0 &&
                      ar::parse(nullptr, "1k").io_frames == 0,
                  "io frames out of range / junk = not given");
}

void test_plan_off() {
    const auto c = ar::parse(nullptr, "2048");
    const auto p = ar::plan(c, 60, device(ar::Transport::hdmi, 44100));
    test::require(p.cushion_ms == 60 && p.io_frames == 0, "off: profile cushion, IO untouched even with IO_FRAMES");
    test::require(p.rate_note, "off still notes a 44.1 kHz device");
}

void test_plan_auto() {
    const auto c = ar::parse("auto", nullptr);
    auto p = ar::plan(c, 60, device(ar::Transport::hdmi));
    test::require(p.cushion_ms == 100 && p.io_frames == 1024 && !p.rate_note, "auto hdmi: 100 ms, IO 1024");
    for (auto t : {ar::Transport::displayport, ar::Transport::airplay, ar::Transport::bluetooth}) {
        p = ar::plan(c, 60, device(t));
        test::require(p.cushion_ms == 100 && p.io_frames == 1024, std::string("auto external: ") + ar::transport_name(t));
    }
    p = ar::plan(c, 60, device(ar::Transport::builtin));
    test::require(p.cushion_ms == 60 && p.io_frames == 0, "auto builtin: unchanged");
    p = ar::plan(c, 60, device(ar::Transport::usb));
    test::require(p.cushion_ms == 60 && p.io_frames == 0, "auto usb: unchanged");
    p = ar::plan(c, 150, device(ar::Transport::hdmi));
    test::require(p.cushion_ms == 150, "auto never lowers a larger profile cushion");
    p = ar::plan(c, 60, device(ar::Transport::hdmi, 48000, 2048));
    test::require(p.io_frames == 0, "auto never lowers a larger IO buffer");
    p = ar::plan(c, 60, device(ar::Transport::hdmi, 48000, 1024));
    test::require(p.io_frames == 0, "already 1024: nothing to set");
    p = ar::plan(c, 60, device(ar::Transport::hdmi, 48000, 512, 14, 768));
    test::require(p.io_frames == 768, "IO clamped to the device range");
    ar::DeviceInfo bad = device(ar::Transport::hdmi);
    bad.valid = false;
    p = ar::plan(c, 60, bad);
    test::require(p.cushion_ms == 60 && p.io_frames == 0 && !p.rate_note, "no device: unchanged");
    p = ar::plan(ar::parse("auto:200", "512"), 60, device(ar::Transport::hdmi, 48000, 256));
    test::require(p.cushion_ms == 200 && p.io_frames == 512, "auto:<ms> + IO_FRAMES on an external link");
    p = ar::plan(ar::parse("auto", "512"), 60, device(ar::Transport::hdmi, 48000, 512));
    test::require(p.io_frames == 0, "IO_FRAMES equal to the device's: nothing to set");
    p = ar::plan(ar::parse("auto", "2048"), 60, device(ar::Transport::builtin));
    test::require(p.io_frames == 0, "auto: IO_FRAMES only on external links");
}

void test_plan_fixed() {
    auto p = ar::plan(ar::parse("120", nullptr), 60, device(ar::Transport::builtin));
    test::require(p.cushion_ms == 120 && p.io_frames == 0, "fixed: cushion on every device, IO untouched");
    p = ar::plan(ar::parse("40", "2048"), 60, device(ar::Transport::builtin));
    test::require(p.cushion_ms == 40 && p.io_frames == 2048, "fixed + IO_FRAMES applies everywhere");
}

void test_rate_note() {
    test::require(ar::plan({}, 0, device(ar::Transport::hdmi, 44100)).rate_note, "44.1 kHz noted");
    test::require(ar::plan({}, 0, device(ar::Transport::hdmi, 32000)).rate_note, "32 kHz noted");
    test::require(ar::plan({}, 0, device(ar::Transport::hdmi, 96000)).rate_note, "96 kHz noted");
    test::require(!ar::plan({}, 0, device(ar::Transport::hdmi, 48000)).rate_note, "48 kHz fine");
    test::require(!ar::plan({}, 0, device(ar::Transport::hdmi, 0)).rate_note, "unknown rate: no note");
}

void test_describe() {
    const auto d = device(ar::Transport::hdmi, 44100);
    const auto p = ar::plan(ar::parse("auto", nullptr), 60, d);
    const std::string line = ar::describe("change", ar::Mode::automatic, d, p, 1024);
    test::require(line.find("AUDIO-ROUTE change device=\"Fake \"TV\"\" transport=hdmi rate=44100 io_frames=512->1024") == 0,
                  "describe: tag, name, transport, rate, IO before -> after: " + line);
    test::require(line.find("mode=auto cushion_ms=100") != std::string::npos, "describe: mode + cushion");
    test::require(line.find("device_latency_ms=10.9") != std::string::npos, "describe: device latency at its rate");
    ar::DeviceInfo none;
    test::require(ar::describe("open", ar::Mode::off, none, ar::Plan{60, 0, false}, 0) ==
                      "AUDIO-ROUTE open device=? mode=off cushion_ms=60",
                  "describe: no device");
}

void test_meter_set_cushion() {
    Meter m(60);
    m.plan_put(3200, 0, 1);  // primed
    auto p = m.plan_put(3200, 60 * kBytesPerMs, 2);
    test::require(p.pad_bytes == 0, "primed at 60");
    m.set_cushion_ms(100);  // HDMI picked
    test::require(m.cushion_bytes() == 100 * kBytesPerMs, "cushion now 100");
    p = m.plan_put(3200, 60 * kBytesPerMs, 3);
    test::require(p.pad_bytes == (100 - 60) * kBytesPerMs - 3200 && p.pad_bytes % 4 == 0,
                  "a larger cushion is padded up to once");
    p = m.plan_put(3200, 100 * kBytesPerMs, 4);
    test::require(p.pad_bytes == 0, "only once");
    m.set_cushion_ms(100);
    p = m.plan_put(3200, 50 * kBytesPerMs, 5);
    test::require(p.pad_bytes == 0, "same cushion again: no re-pad");
    m.set_cushion_ms(60);  // back to the speakers: no pad, drain the surplus down to 60
    p = m.plan_put(3200, 100 * kBytesPerMs, 6);
    test::require(p.pad_bytes == 0 && p.ratio > 1.0f, "smaller cushion: no pad, drain faster");
    p = m.plan_put(3200, 80 * kBytesPerMs, 7);
    test::require(p.ratio > 1.0f, "still above the new cushion: keep draining");
    p = m.plan_put(3200, 40 * kBytesPerMs, 8);
    test::require(p.ratio == 1.0f, "at / below the new cushion: released");
    p = m.plan_put(3200, 130 * kBytesPerMs, 9);
    test::require(p.ratio > 1.0f, "over 2x the new cushion: drain faster");
    m.set_cushion_ms(0);
    test::require(m.cushion_bytes() == 0 && m.ratio() == 1.0f, "cushion 0: ratio back to 1");
    m.set_cushion_ms(9000);
    test::require(m.cushion_bytes() == 500 * kBytesPerMs, "cushion capped at 500 ms");
}

void test_underrun_line() {
    Meter m(60);
    test::require(m.underrun_line(1).empty(), "no underrun, no line");
    m.plan_put(3200, 0, 1);
    m.on_pull(4096, 4096);
    std::string line = m.underrun_line(1'000);
    test::require(line == "AUDIO-UNDERRUN total=1 (+1) starved_ms=21.3 (+21.3) cushion_ms=60",
                  "first underrun reported at once: " + line);
    m.on_pull(4096, 4096);
    test::require(m.underrun_line(2'000'000'000).empty(), "rate-limited to one line per 10 s");
    m.on_pull(2048, 4096);
    line = m.underrun_line(10'000'001'000);
    test::require(line == "AUDIO-UNDERRUN total=3 (+2) starved_ms=53.3 (+32.0) cushion_ms=60",
                  "next line after 10 s, with the deltas: " + line);
    test::require(m.underrun_line(30'000'000'000).empty(), "nothing new: no line");
    m.on_pull(40, 4096);  // look-ahead shortfall, not an underrun
    test::require(m.underrun_line(40'000'000'000).empty(), "look-ahead shortfall: no line");
}

// A fake output: the device clock runs `ppm` against the host and pulls `period_frames` at a time (SDL's AudioQueue
// buffer; HDMI paths pull in larger, burstier chunks). The producer is wall-clock (NWIIU_AUDIO_WALL_CLOCK): 800 frames
// per 16.67 ms; every `hitch_every_s` one frame is `hitch_ms` late (a 4K MetalFX frame), then it catches up.
// Returns underruns.
uint64_t fake_device(uint32_t cushion_ms, double ppm, uint32_t period_frames, double hitch_every_s, int64_t hitch_ms,
                     double seconds = 60) {
    Meter m(cushion_ms);
    double queued = 0;
    float ratio = 1.0f;
    const int64_t end = static_cast<int64_t>(seconds * 1e9);
    const double period_ns = period_frames / 48000.0 * 1e9 / (1.0 + ppm * 1e-6);
    const int64_t frame_ns = 16'666'667;
    double next_pull = 0;
    int64_t next_frame = 1'000'000;  // the frame's nominal time
    int64_t next_hitch = static_cast<int64_t>(hitch_every_s * 1e9);
    while (next_pull < end || next_frame < end) {
        const bool hitch = next_frame >= next_hitch;
        const int64_t put_at = hitch ? next_frame + hitch_ms * 1'000'000 : next_frame;
        if (next_pull <= put_at) {
            const double need = period_frames * 4.0 * ratio;
            m.on_pull(static_cast<int>(std::lround(std::max(0.0, need - queued))), static_cast<int>(std::lround(need)));
            queued = std::max(0.0, queued - need);
            next_pull += period_ns;
            continue;
        }
        uint32_t frames = 800;
        if (hitch) {  // wall clock: the late put carries every frame it owes
            frames += static_cast<uint32_t>(hitch_ms * 48);
            next_hitch += static_cast<int64_t>(hitch_every_s * 1e9);
            next_frame = put_at;
        }
        const uint32_t bytes = frames * 4;
        const auto plan = m.plan_put(bytes, static_cast<uint32_t>(queued), put_at);
        ratio = cushion_ms ? plan.ratio : 1.0f;
        queued += plan.pad_bytes + (plan.drop ? 0 : bytes);
        next_frame += frame_ns;
    }
    return m.underruns();
}

void test_fake_device() {
    // A clean external clock 300 ppm off: the +-0.5 % nudge holds both cushions.
    test::require(fake_device(60, 300, 1024, 1e9, 0) == 0 && fake_device(100, 300, 1024, 1e9, 0) == 0 &&
                      fake_device(60, -300, 1024, 1e9, 0) == 0,
                  "+-300 ppm drift alone: no underrun at 60 or 100 ms");
    // The device clock 300 ppm fast (an HDMI link clock against the Mac's) holds the queue near the bottom of the
    // nudge band (cushion / 2), so the same 45 ms late frame starves the 60 ms cushion more often than on a device
    // that runs with the host clock; 100 ms (auto on HDMI) rides out 45 and 70 ms frames either way.
    const uint64_t same45 = fake_device(60, 0, 1024, 2.0, 45);
    const uint64_t fast45 = fake_device(60, 300, 1024, 2.0, 45);
    std::printf("fake device, 45 ms late frame every 2 s, cushion 60: underruns host clock=%llu, +300 ppm=%llu\n",
                static_cast<unsigned long long>(same45), static_cast<unsigned long long>(fast45));
    test::require(fake_device(60, 0, 1024, 2.0, 35) == 0, "host clock: 60 ms rides a 35 ms frame out");
    test::require(fast45 > same45, "a fast device clock sinks the 60 ms cushion: more underruns");
    test::require(fake_device(100, 300, 1024, 2.0, 45) == 0 && fake_device(100, 300, 1024, 2.0, 70) == 0 &&
                      fake_device(100, -300, 1024, 2.0, 70) == 0 && fake_device(100, 300, 2048, 2.0, 70) == 0,
                  "100 ms: no underrun with +-300 ppm, 45 / 70 ms frames, 1024 / 2048-frame pulls");
}

void test_probe_smoke() {
    // Whatever the build Mac's default output is (or none, headless): sane values, no crash.
    const ar::DeviceInfo d = ar::probe_default_output();
    if (d.valid) {
        test::require(d.nominal_rate >= 0 && d.nominal_rate < 1e6, "probe: sane rate");
        test::require(d.io_max == 0 || d.io_min <= d.io_max, "probe: sane IO range");
        std::printf("%s\n", ar::describe("probe", ar::Mode::off, d, ar::plan({}, 0, d), d.io_frames).c_str());
    } else {
        std::printf("probe: no default output device\n");
    }
    ar::watch_default_output();
    test::require(ar::watch_default_output() == ar::watch_default_output(), "watch is idempotent");
    (void)ar::default_output_generation().load();
    ar::watch_overloads(d.valid ? d.id : 0);  // add, re-add (no-op), remove
    ar::watch_overloads(d.valid ? d.id : 0);
    ar::watch_overloads(0);
    (void)ar::overload_count().load();
    test::require(ar::transport_from_code(ar::fourcc('f', 'g', 'r', 'p')) == ar::Transport::aggregate, "fgrp");
}
}  // namespace

int main() {
    test_transport_codes();
    test_parse();
    test_plan_off();
    test_plan_auto();
    test_plan_fixed();
    test_rate_note();
    test_describe();
    test_meter_set_cushion();
    test_underrun_line();
    test_fake_device();
    test_probe_smoke();
    return 0;
}
