#include "runtime/nx_count.h"
#include "runtime/pad_read_stats.h"
#include "runtime/heap_oplog.h"
#include "runtime/gx2_command_handler.h"
#include "runtime/startup_trace.h"
#include <string_view>
#include "runtime/cafe_runtime.h"
#include "runtime/mac_pcore.h"
#include "runtime/ax_trial.h"
#include "runtime/ax_ungated.h"
#include "runtime/import_slots.h"
#include "runtime/audio_cost.h"
#include "runtime/audio_mixdiag.h"
#include "runtime/bench_counters.h"
#include "runtime/cafe_input.h"
#include "runtime/cafe_camera.h"
#include "runtime/cafe_boss_offline.h"
#include "runtime/cafe_snd_user_fx.h"
#include "runtime/cb_ungated.h"
#include "runtime/env_cache.h"
#include "runtime/flightrec.h"
#include "runtime/machine.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <fstream>
#include <chrono>
#include <mutex>
#include <span>
#include <stdexcept>
#include <exception>
#include <string>
#include <vector>
#include <memory>
#include <initializer_list>
#include <utility>
#include <zlib.h>
#include "runtime/pad_script.h"
#include "runtime/extra_panel.h"
#include "runtime/shadow_player.h"
#include "runtime/player_trace.h"
#include "runtime/shadow_bubble.h"
#include "runtime/bump_hearts.h"

#include <optional>
#include "runtime/player_label.h"

namespace nwii::runtime {
void register_lzma920(CafeRuntime& runtime);

namespace {
bool stub_missing_hle() {
    const char* value = std::getenv("NWIIU_STUB_MISSING_HLE");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
}

HleHandler missing_hle_stub(const ImportTarget& target) {
    return [name = target.module + "::" + target.symbol,
            calls = std::make_shared<uint64_t>(0)](CPUContext& cpu,
                                                   GuestMemory&) {
        if ((*calls)++ == 0) {
            std::fprintf(stderr, "STUB-HLE %s first call lr=%08X r3=%08X r4=%08X\n",
                         name.c_str(), cpu.lr, cpu.gpr[3], cpu.gpr[4]);
        }
        cpu.gpr[3] = 0;
        return HleAction::return_to_lr;
    };
}
}  // namespace

// Opt-in local PCM evidence. A capture.start marker begins one bounded capture;
// ordinary playback does no file I/O. Samples precede host mute/device gain.
struct AxCapture {
    std::filesystem::path directory;
    std::map<std::string, std::ofstream> files;
    std::array<std::vector<int32_t>, 96> source;
    std::ofstream metadata;
    uint32_t frame{};
    uint32_t events{};
    uint64_t host_ns{};
    size_t bytes{};
    bool active{}, done{};
    explicit AxCapture(std::filesystem::path path) : directory(std::move(path)) {}
    void begin() {
        if (done) return;
        if (!active) {
            std::error_code error;
            if (!std::filesystem::exists(directory / "capture.start", error)) return;
            std::filesystem::create_directories(directory, error);
            if (error) { done = true; return; }
            metadata.open(directory / "frames.tsv");
            metadata << "frame\thost_ns\tvoice\tdata\toffset\tend\tloop\tratio\tvolume\tformat\n";
            active = true;
            std::fprintf(stderr, "AUDIO-PCM begin directory=%s frames=4000 max_bytes=67108864\n", directory.c_str());
        }
        if (++frame > 4000 || bytes >= 64 * 1024 * 1024) {
            active = false; done = true;
            files.clear(); metadata.close();
            std::fprintf(stderr, "AUDIO-PCM completed frames=%u bytes=%zu\n", frame - 1, bytes);
        }
        host_ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        for (auto& samples : source) samples.clear();
    }
    void write(const std::string& name, std::span<const int32_t> samples,
               uint32_t rate, uint32_t channels) {
        if (!active || samples.empty() || done) return;
        if (bytes + samples.size_bytes() > 64 * 1024 * 1024) {
            active = false; done = true; files.clear(); metadata.close(); return;
        }
        const std::string key = name + "-" + std::to_string(rate) + "-" + std::to_string(channels);
        auto found = files.find(key);
        if (found == files.end()) {
            if (files.size() >= 128) return;
            found = files.try_emplace(key, directory / (key + ".s32le"), std::ios::binary).first;
        }
        if constexpr (std::endian::native == std::endian::little) {
            found->second.write(reinterpret_cast<const char*>(samples.data()), samples.size_bytes());
        } else {
            for (auto sample : samples) {
                const uint32_t value = NWII_BSWAP32(static_cast<uint32_t>(sample));
                found->second.write(reinterpret_cast<const char*>(&value), sizeof(value));
            }
        }
        if (!found->second) { active = false; done = true; files.clear(); metadata.close(); return; }
        bytes += samples.size_bytes();
    }
    void planes(const char* stage, const GuestMemory& memory, uint32_t base,
                uint32_t count, uint32_t rate) {
        if (!active) return;
        std::array<int32_t, 288> stereo{};
        for (uint32_t channel = 0; channel < 2; ++channel)
            for (uint32_t i = 0; i < count; ++i)
                stereo[i * 2 + channel] = static_cast<int32_t>(memory.read32(base + channel * 144 * 4 + i * 4, 0));
        write(stage, std::span<const int32_t>(stereo).first(count * 2), rate, 2);
    }
};

namespace {
// scripted pad: NWIIU_PAD_SCRIPT=file, see runtime/pad_script.h
const PadScript& scripted_pad() {
    static const PadScript script = [] {
        PadScript out;
        const char* path = NWII_CACHED_GETENV("NWIIU_PAD_SCRIPT");
        if (path != nullptr) out.load_file(path);
        return out;
    }();
    return script;
}
uint32_t scripted_pad_buttons(uint32_t swap) { return scripted_pad().buttons(swap); }
// yoshi3p NWIIU_PAD_SCRIPT_P2 / _P3 (dev / smoke): a pad script (pad_script.h
// format, guest swaps) for player 2 / 3. While set, that player's input is the
// script only (a connected controller with nothing pressed between entries).
const PadScript* player_script(int player) {
    static const std::array<std::optional<PadScript>, 2> scripts = [] {
        std::array<std::optional<PadScript>, 2> out;
        const char* names[2] = {"NWIIU_PAD_SCRIPT_P2", "NWIIU_PAD_SCRIPT_P3"};
        for (int i = 0; i < 2; ++i) {
            const char* path = std::getenv(names[i]);  // once (static init)
            if (path == nullptr || *path == '\0') continue;
            out[i].emplace();
            out[i]->load_file(path);
            std::fprintf(stderr, "[players] %s=%s: player %d follows the script\n", names[i], path, i + 2);
        }
        return out;
    }();
    return player >= 1 && player <= 2 && scripts[player - 1] ? &*scripts[player - 1] : nullptr;
}
}  // namespace

// nxspeed2: progress markers / captures of NWIIU_PAD_SCRIPT (runtime/pad_script.h).
void pad_script_marker(const char* kind, const char* text) {
    if (const auto hook = pad_stats::file_event_hook().load(std::memory_order_acquire);
        hook != nullptr && std::strcmp(kind, "file") == 0)
        hook(text);  // nxinput: NX fake HID route segments (test only; null otherwise)
    // NWIIU_PAD_EVENT_LOG=1: every event with the renderer's swap (route authoring; cheap, no memory tracing)
    static const bool log_all = NWII_CACHED_GETENV("NWIIU_PAD_EVENT_LOG") != nullptr;
    if (log_all)
        std::fprintf(stderr, "PAD-EVENT %s:%s rswap=%u\n", kind, text,
                     oplog::swap_counter().load(std::memory_order_relaxed));
    const PadScript& script = scripted_pad();
    if (script.markers() == 0) return;
    if (const uint32_t seg = script.note(kind, text); seg != 0)
        std::fprintf(stderr, "PAD-MARKER seg=%u %s:%s\n", seg, kind, text);
}
int pad_script_capture_at(uint32_t swap) {
    const PadScript& script = scripted_pad();
    if (script.captures() == 0) return -1;
    const int id = script.capture_at(swap);
    if (id >= 0) std::fprintf(stderr, "PAD-CAPTURE id=%d swap=%u\n", id, swap);
    return id;
}

namespace {

constexpr std::array<uint32_t, 2> kAxFinalMixData{0x0101D000, 0x0101E000};
constexpr std::array<uint16_t, 2> kAxChannels{6, 4};
constexpr std::array<uint16_t, 2> kAxDevices{1, 2};
constexpr uint16_t kAxSamples = 144;
constexpr uint32_t kAxSampleStride = kAxSamples * sizeof(uint32_t);
constexpr uint32_t kAxSamplesOffset = 0x100;
constexpr uint32_t kAxVoiceBase = 0x01012000;
constexpr uint32_t kAxVoiceSize = 0x58;
// Separate from the fixed Cafe system page, voices and final-mix buffers.
constexpr uint32_t kAxAuxBase = 0x01020000;
constexpr uint32_t kAxAuxStride = 0x1000;
constexpr uint32_t kAxAuxInfo = 0x20;
constexpr uint32_t ax_slot(uint32_t device, uint32_t id) {
    return device == 0 ? 0 : 1 + id;
}
constexpr uint32_t ax_aux_data(uint32_t device, uint32_t id, uint32_t bus) {
    return kAxAuxBase + (ax_slot(device, id) * 3 + bus) * kAxAuxStride;
}
constexpr bool ax_valid_device(uint32_t device, uint32_t id) {
    return device < kAxDevices.size() && id < kAxDevices[device];
}

using AxPlane = std::array<int32_t, kAxSamples>;
// asa-audio-1231 NWIIU_AUDIO_MIX_TRACE=1 (runtime/audio_mixdiag.h): window energy + per-voice routes, logging only.
bool ax_mix_trace_on() {
    static const bool on = NWII_CACHED_GETENV("NWIIU_AUDIO_MIX_TRACE") != nullptr;
    return on;
}
audiodiag::MixEnergy& ax_mix_energy() {
    static audiodiag::MixEnergy energy;
    return energy;
}
audiodiag::VoiceLog<96>& ax_voice_log() {
    static audiodiag::VoiceLog<96> log;
    return log;
}
// Mix (begin stage) and capture (final stage) may run on different guest workers: the trace state has its own lock.
std::mutex& ax_mix_trace_mutex() {
    static std::mutex m;
    return m;
}
uint32_t ax_relative_offset(uint32_t address, uint32_t offset,
                            uint32_t reference, uint16_t format) {
    const int64_t bytes = static_cast<int64_t>(address) - reference;
    const int64_t units = format == 0 ? bytes * 2 : format == 0x0A ? bytes / 2 : bytes;
    return static_cast<uint32_t>(static_cast<int64_t>(offset) + units);
}
AxPlane read_ax_plane(const GuestMemory& memory, uint32_t address, bool bulk) {
    AxPlane samples{};
    if (bulk) {
        std::array<uint32_t, kAxSamples> raw{};
        memory.read_bytes(address, {reinterpret_cast<uint8_t*>(raw.data()), sizeof(raw)}, 0);
        for (size_t i = 0; i < samples.size(); ++i) samples[i] = static_cast<int32_t>(NWII_BSWAP32(raw[i]));
    } else {
        for (size_t i = 0; i < samples.size(); ++i) samples[i] = static_cast<int32_t>(memory.read32(address + i * 4, 0));
    }
    return samples;
}
void write_ax_plane(GuestMemory& memory, uint32_t address, const AxPlane& samples, bool bulk) {
    if (bulk) {
        std::array<uint32_t, kAxSamples> raw{};
        for (size_t i = 0; i < samples.size(); ++i) raw[i] = NWII_BSWAP32(static_cast<uint32_t>(samples[i]));
        memory.write_bytes(address, {reinterpret_cast<const uint8_t*>(raw.data()), sizeof(raw)}, 0);
    } else {
        for (size_t i = 0; i < samples.size(); ++i) memory.write32(address + i * 4, static_cast<uint32_t>(samples[i]), 0);
    }
}
}

// fable-L2 NWIIU_NX_AUDIO_OFFLOAD: types (the path itself follows finish_audio_device below)
namespace {
// yoshi3p NWIIU_SHADOW_PLAYERS (runtime/shadow_player.h): one shadow body per
// process, driven from the title's GamePad read on its game thread.
struct ShadowRun {
    const void* owner = nullptr;
    std::unique_ptr<shadow::Shadow> shadow;
    bool off = false;
    uint64_t frames = 0;
    uint64_t load_generation = 0;
    uint32_t body = 0;  // the shadow body of the last frame (0 = none)
    uint32_t stage = 0;  // the stage word of the last frame (the bubble request's level)
    uint32_t source = 0;  // the source body of the last frame (its egg / revive acts: no follow)
    uint64_t seen = ~0ull;  // the last "why no body" logged (panelfix: one line per change)
    uint64_t bump_cleared = 0, bump_odd = 0;  // NWIIU_BUMP_HEARTS=off counters
    bool bump_thr_logged = false;
};
ShadowRun& shadow_run(const void* owner) {
    static ShadowRun run;
    if (run.owner != owner) run = ShadowRun{owner};
    return run;
}
void shadow_dump(const GuestMemory& memory, const char* what, uint32_t obj) {
    // NWIIU_SHADOW_PLAYER_DUMP=1: the body's first 0x9B0 bytes as words (layout study)
    if (obj == 0) return;
    std::fprintf(stderr, "SHADOW-DUMP %s %08X", what, obj);
    try {
        for (uint32_t o = 0; o < 0x9B0; o += 4) {
            if ((o & 0x3F) == 0) std::fprintf(stderr, "\nSHADOW-DUMP %s +%03X", what, o);
            std::fprintf(stderr, " %08X", memory.read32(obj + o, 0));
        }
    } catch (const GuestFault&) {
        std::fprintf(stderr, " <unreadable>");
    }
    std::fprintf(stderr, "\n");
}
// yoshi3p lane B NWIIU_SHADOW_BUBBLE_SPEC (runtime/shadow_bubble.h): the shadow
// body goes into the game's own bubble when it stays off screen; the leash
// holds while the body is in the game's bubble / death / revive acts.
struct BubbleRun {
    const void* owner = nullptr;
    std::unique_ptr<sbubble::Bubble> bubble;
    bool off = false;
    uint32_t last_act = 0xFFFFFFFFu;
    sbubble::Screen last_screen = sbubble::Screen::unknown;
};
BubbleRun& bubble_run(const void* owner) {
    static BubbleRun run;
    if (run.owner != owner) run = BubbleRun{owner};
    return run;
}
sbubble::Bubble* bubble_for(BubbleRun& run, const GuestMemory& memory) {
    if (run.off) return nullptr;
    if (!run.bubble) {
        const char* text = NWII_CACHED_GETENV("NWIIU_SHADOW_BUBBLE_SPEC");
        if (text == nullptr || *text == '\0' || !sbubble::enabled_in(NWII_CACHED_GETENV("NWIIU_SHADOW_BUBBLE"))) {
            run.off = true;  // no spec for this title, or switched off: leash only
            return nullptr;
        }
        try {
            run.bubble = std::make_unique<sbubble::Bubble>(sbubble::parse_spec(text));
        } catch (const std::exception& e) {
            std::fprintf(stderr, "SBUBBLE off: %s\n", e.what());
            run.off = true;
            return nullptr;
        }
        const sbubble::Spec& sp = run.bubble->spec();
        std::fprintf(stderr, "SBUBBLE on: the extra body is bubbled after %u frames off screen (the camera's %u clip planes, margin %u), "
                             "leash fallback after %u more\n", sp.out, sp.nplanes, sp.margin, sp.grace);
        (void)memory;
    }
    return run.bubble.get();
}
// NWIIU_SHADOW_STRACE=N (dev): every N frames one line per player body:
// number, position, act, time in act (needs the bubble spec for the act path).
void shadow_trace(const GuestMemory& memory, const shadow::Shadow& sh, const sbubble::Bubble* bub, uint64_t frame) {
    const shadow::Spec& sp = sh.spec();
    auto f32 = [](uint32_t w) { float v; std::memcpy(&v, &w, sizeof v); return v; };
    try {
        const uint32_t mgr = memory.read32(sp.objmgr, 0);
        if (mgr == 0) return;
        const uint32_t list = memory.read32(mgr + sp.list, 0);
        if (list == 0) return;
        const uint32_t sentinel = memory.read32(list + 8, 0);
        if (sentinel == 0) return;
        uint32_t node = memory.read32(sentinel, 0);
        for (int guard = 0; node != sentinel && node != 0 && guard < shadow::Shadow::kMaxNodes; ++guard) {
            const uint32_t obj = memory.read32(node + 8, 0);
            node = memory.read32(node, 0);
            if (obj == 0 || memory.read32(obj + 0xC, 0) != 1) continue;
            uint32_t act = 0xFFFFFFFFu, t = 0;
            int scr = -1;
            if (bub != nullptr) {
                const uint32_t ctrl = bub->act_ctrl(memory, obj);
                if (ctrl != 0) {
                    act = memory.read32(ctrl + bub->spec().act, 0);
                    t = memory.read32(ctrl + bub->spec().act + 0x18, 0);
                }
                const sbubble::Screen s = bub->screen(memory, obj);
                scr = s == sbubble::Screen::on ? 1 : s == sbubble::Screen::off ? 0 : -1;
            }
            std::fprintf(stderr, "STRACE f=%llu obj=%08X n=%u x=%.2f y=%.2f z=%.2f act=%X t=%u on=%d dev=%u\n",
                         static_cast<unsigned long long>(frame), obj, memory.read32(obj + sp.number, 0),
                         f32(memory.read32(obj + sp.pos, 0)), f32(memory.read32(obj + sp.pos + 4, 0)),
                         f32(memory.read32(obj + sp.pos + 8, 0)), act, t, scr, memory.read32(obj + sp.device, 0));
        }
        if (bub != nullptr && frame % 300 == 0) {  // the camera's clip planes (layout check)
            const sbubble::Spec& bs = bub->spec();
            const uint32_t stage = memory.read32(bs.view, 0);
            const uint32_t holder = stage != 0 ? memory.read32(stage + bs.view1, 0) : 0;
            const uint32_t camera = holder != 0 ? memory.read32(holder + bs.view2, 0) : 0;
            if (camera != 0) {
                std::fprintf(stderr, "STRACE-PLANES f=%llu camera=%08X", static_cast<unsigned long long>(frame), camera);
                for (uint32_t o = 0; o < 16 * bs.nplanes; o += 4)
                    std::fprintf(stderr, " %g", f32(memory.read32(camera + bs.planes + o, 0)));
                std::fprintf(stderr, "\n");
            }
        }
    } catch (const GuestFault&) {
    }
}
// yoshi3p-ui NWIIU_EXTRA_PANEL_SPEC (runtime/extra_panel.h): the third panel
// of the title's two-panel controller screen, same thread and call pattern.
struct PanelRun {
    const void* owner = nullptr;
    std::unique_ptr<xpanel::Panel> panel;
    bool off = false;
    uint64_t frames = 0;
    uint64_t load_generation = 0;
    uint64_t refused = 0;      // the last refusal logged (panelfix)
    uint32_t last_screen = 0;  // the screen of the last frame (panelfix: found / gone lines)
};
PanelRun& panel_run(const void* owner) {
    static PanelRun run;
    if (run.owner != owner) run = PanelRun{owner};
    return run;
}
// The player turned the third panel down on the last controller screen.
bool panel_declined(const void* owner) {
    const PanelRun& run = panel_run(owner);
    return run.panel && run.panel->decision() == xpanel::Decision::declined;
}
bool panel_joined_gamepad(const void* owner) {
    const PanelRun& run = panel_run(owner);
    return run.panel && run.panel->joined_gamepad();
}
uint32_t panel_joined_device(const void* owner) {
    const PanelRun& run = panel_run(owner);
    return run.panel ? run.panel->joined_device() : 0;
}
// Once per GamePad read (channel 0). true = a guest call was set up.
bool panel_frame(CPUContext& cpu, GuestMemory& memory, Machine& machine, CafePadscore& padscore,
                 const void* owner, uint32_t gamepad_held) {
    PanelRun& run = panel_run(owner);
    if (run.off) return false;
    if (shadow_run(owner).off) return false;  // no third body (spec, game version): no third panel on offer
    if (!run.panel) {
        const char* text = NWII_CACHED_GETENV("NWIIU_EXTRA_PANEL_SPEC");
        if (text == nullptr || *text == '\0' || !xpanel::enabled_in(NWII_CACHED_GETENV("NWIIU_EXTRA_PANEL"))) {
            run.off = true;  // no spec for this title, or switched off: the game's own screen
            return false;
        }
        try {
            run.panel = std::make_unique<xpanel::Panel>(xpanel::parse_spec(text));
        } catch (const std::exception& e) {
            std::fprintf(stderr, "PANEL3 off: %s\n", e.what());
            run.off = true;
            return false;
        }
        if (!run.panel->check_version(memory)) {
            std::fprintf(stderr, "PANEL3 off: the guest word at %08X is not expect=%08X (other game version?)\n",
                         run.panel->spec().ctor + run.panel->spec().expect_at, run.panel->spec().expect);
            run.panel.reset();
            run.off = true;
            return false;
        }
        std::fprintf(stderr, "PANEL3 on: a third panel on the %s screen while two extra controllers are connected\n",
                     run.panel->spec().screen.c_str());
    }
    xpanel::Panel& panel = *run.panel;
    if (padscore.load_generation() != run.load_generation) {  // a savestate load: another guest world
        run.load_generation = padscore.load_generation();
        panel.reset();
    }
    uint32_t connected = 0;
    for (uint32_t c = 0; c < 4; ++c) {
        if (padscore.player_connected(c)) connected |= 1u << c;
    }
    const xpanel::Decision before = panel.decision();
    panel.gamepad_buttons(gamepad_held, vpad_button::a);
    const xpanel::Panel::Frame f = panel.on_frame(memory, connected);
    {   // yoshi3p-panelfix: the screen is up and no third panel is on offer: why, once per change (no LOG needed)
        const bool refused = *f.why != '\0';  // a guest fault is reported without a screen too
        const uint64_t key = refused ? (uint64_t(reinterpret_cast<uintptr_t>(f.why)) ^ (uint64_t(f.mode) << 48) ^
                                        (uint64_t(f.state) << 40) ^ (uint64_t(connected) << 36) ^ f.screen)
                                     : 0;
        if (key != run.refused) {
            run.refused = key;
            if (refused)
                std::fprintf(stderr, "PANEL3 refused: %s (screen=%08X mode=%X state=%X panels=%08X,%08X third=%08X kpad=%X creates=%llu)\n",
                             f.why, f.screen, f.mode, f.state, f.p0, f.p1, f.third, connected,
                             static_cast<unsigned long long>(panel.creates()));
        }
        if (f.screen != run.last_screen) {
            run.last_screen = f.screen;
            std::fprintf(stderr, "PANEL3 screen %s: %08X kpad=%X\n", f.screen != 0 ? "found" : "gone", f.screen, connected);
        }
    }
    const bool log = NWII_CACHED_GETENV("NWIIU_EXTRA_PANEL_LOG") != nullptr;
    ++run.frames;
    if (panel.decision() != before)
        std::fprintf(stderr, "PANEL3 closed: player 3 %s\n",
                     panel.decision() == xpanel::Decision::joined     ? "joined"
                     : panel.decision() == xpanel::Decision::declined ? "declined"
                                                                      : "was not asked");
    if (log && f.screen != 0 && run.frames % 60 == 0)
        std::fprintf(stderr, "PANEL3 frame=%llu screen=%08X mode=%X state=%X panels=%08X,%08X third=%08X kpad=%X claim=%X/%X/%X dev=%u/%u/%u creates=%llu destroys=%llu claims=%llu tints=%llu fits=%llu\n",
                     static_cast<unsigned long long>(run.frames), f.screen, f.mode, f.state, f.p0, f.p1, f.third, connected,
                     f.claims[0], f.claims[1], f.claims[2], f.devs[0], f.devs[1], f.devs[2],
                     static_cast<unsigned long long>(panel.creates()), static_cast<unsigned long long>(panel.destroys()),
                     static_cast<unsigned long long>(panel.claims()), static_cast<unsigned long long>(panel.tints()),
                     static_cast<unsigned long long>(panel.fits()));
    if (f.fn == 0) return false;
    const bool quiet = std::strcmp(f.what, "press") == 0;  // every frame while the panel is free
    if (log || !quiet)
        std::fprintf(stderr, "PANEL3 %s: %08X(%08X, %08X, %08X, %08X)\n", f.what, f.fn, f.a0, f.a1, f.a2, f.a3);
    try {
        machine.call_guest_function(
            cpu, f.fn, f.a0, f.a1,
            [&memory, owner, log, quiet](CPUContext&, uint32_t result) {
                PanelRun& r = panel_run(owner);
                if (!r.panel) return;
                r.panel->after_call(memory, result);
                if (log || !quiet) std::fprintf(stderr, "PANEL3 -> %08X (third=%08X)\n", result, r.panel->third());
            },
            f.a2);
    } catch (const GuestFault&) {
        panel.call_failed();
        std::fprintf(stderr, "PANEL3 %s: %08X is not guest code, no call\n", f.what, f.fn);
        return false;
    }
    cpu.gpr[6] = f.a3;
    return true;
}
// laneC: the shadow's intro steps as one chain of guest calls in this game
// frame (each call's completion starts the next). true = a call was set up.
bool shadow_intro_chain(CPUContext& cpu, GuestMemory& memory, Machine& machine, const void* owner, uint32_t ret) {
    ShadowRun& r = shadow_run(owner);
    if (!r.shadow) return false;
    const shadow::Shadow::Call c = r.shadow->intro_next(memory, ret);
    const bool log = NWII_CACHED_GETENV("NWIIU_SHADOW_PLAYER_LOG") != nullptr;
    if (c.fn == 0) {
        std::fprintf(stderr, "SHADOW intro done: intros=%llu faults=%llu\n",
                     static_cast<unsigned long long>(r.shadow->intros()),
                     static_cast<unsigned long long>(r.shadow->intro_faults()));
        return false;
    }
    if (log) std::fprintf(stderr, "SHADOW intro step %u: %08X(%08X, %08X) ret=%08X\n", c.step, c.fn, c.a0, c.a1, ret);
    try {
        machine.call_guest_function(cpu, c.fn, c.a0, c.a1, [&memory, &machine, owner](CPUContext& cpu2, uint32_t res) {
            shadow_intro_chain(cpu2, memory, machine, owner, res);
        });
    } catch (const GuestFault&) {
        r.shadow->intro_failed();
        std::fprintf(stderr, "SHADOW intro step %u: %08X is not guest code, steps dropped\n", c.step, c.fn);
        return false;
    }
    return true;
}
// Once per GamePad read (channel 0). true = a guest SpawnPlayer call was set
// up on this thread: the handler returns reschedule and the read's own result
// (r3, the status buffer) is restored when the call returns.
bool shadow_frame(CPUContext& cpu, GuestMemory& memory, Machine& machine, CafePadscore& padscore,
                  const void* owner, uint32_t swap_now, uint32_t gamepad_held) {
    ShadowRun& run = shadow_run(owner);
    if (run.off) return false;
    if (!run.shadow) {
        const char* text = NWII_CACHED_GETENV("NWIIU_SHADOW_PLAYER_SPEC");
        try {
            if (text == nullptr || *text == '\0') throw std::runtime_error("NWIIU_SHADOW_PLAYER_SPEC is not set (title profile)");
            run.shadow = std::make_unique<shadow::Shadow>(shadow::parse_spec(text));
        } catch (const std::exception& e) {
            std::fprintf(stderr, "SHADOW off: %s\n", e.what());
            if (bhearts::suppress_in(NWII_CACHED_GETENV("NWIIU_BUMP_HEARTS"))) std::fprintf(stderr, "BUMP-HEARTS ignored: shadow off\n");
            run.off = true;
            return false;
        }
        if (!run.shadow->check_version(memory)) {
            std::fprintf(stderr, "SHADOW off: the guest word at %08X is not expect=%08X (other game version?)\n",
                         run.shadow->spec().spawn + run.shadow->spec().expect_at, run.shadow->spec().expect);
            if (bhearts::suppress_in(NWII_CACHED_GETENV("NWIIU_BUMP_HEARTS"))) std::fprintf(stderr, "BUMP-HEARTS ignored: shadow off\n");
            run.off = true;
            return false;
        }
        const auto& sp = run.shadow->spec();
        std::fprintf(stderr, "SHADOW on: an extra body with number %u, KPAD channel %u (controller id %u), spawn %08X%s\n",
                     sp.source, sp.channel, sp.channel + 1, sp.spawn, sp.partner != 0 ? ", partner = player 1" : "");
    }
    shadow::Shadow& sh = *run.shadow;
    if (padscore.load_generation() != run.load_generation) {  // a savestate load: another guest world
        run.load_generation = padscore.load_generation();
        sh.reset();
        run.body = 0;  // the old world's body: the bubble step must not read it
        run.source = 0;
        if (auto& b = bubble_run(owner).bubble) b->reset();
    }
    uint32_t connected = 0;
    for (uint32_t c = 0; c < 4; ++c) {
        if (padscore.player_connected(c)) connected |= 1u << c;
    }
    if (panel_declined(owner)) connected = 0;  // player 3 said no on the controller screen: no body
    sh.set_preferred(panel_joined_device(owner));  // the controller that confirmed the third panel
    BubbleRun& br = bubble_run(owner);
    sbubble::Bubble* bub = bubble_for(br, memory);
    sbubble::Bubble::Frame bf;
    const uint32_t prev_body = run.body;
    const uint32_t prev_stage = run.stage;
    if (bub != nullptr) {
        bf = bub->step(memory, prev_body, sh.settling());  // the shadow body of the last frame
        sh.set_hold_leash(bf.hold_leash);
        sh.set_in_egg(bub->calm_act(bf.act));
        // reviewfix 01-01: a respawn is no door (needs the bubble spec for the act path; bubble off = not covered)
        sh.set_source_in_egg(bub->calm_body(memory, run.source));
        if (run.body != 0 && (bf.act != br.last_act || bf.screen != br.last_screen)) {
            if (NWII_CACHED_GETENV("NWIIU_SHADOW_PLAYER_LOG") != nullptr || bf.act != br.last_act)
                std::fprintf(stderr, "SBUBBLE frame=%llu body=%08X act=%X screen=%s count=%u hold=%d\n",
                             static_cast<unsigned long long>(run.frames), run.body, bf.act,
                             bf.screen == sbubble::Screen::on ? "on" : bf.screen == sbubble::Screen::off ? "off" : "?",
                             bf.count, bf.hold_leash ? 1 : 0);
            br.last_act = bf.act;
            br.last_screen = bf.screen;
        }
    }
    sh.gamepad_buttons(gamepad_held & 0xFFFFu);  // (buttons only: no stick-emulation bits) reviewfix 01-01: an idle GamePad is no player 3 (spec gamepad=1)
    if (panel_joined_gamepad(owner)) sh.gamepad_joined();
    const shadow::Shadow::Frame f = sh.on_frame(memory, connected);
    run.body = f.bodies.shadow;
    run.source = f.bodies.source;
    {   // yoshi3p-panelfix: why there is no third body, once per change (the USER log has no SHADOW_PLAYER_LOG)
        uint32_t p1dev = 0xFF, p2dev = f.bodies.source != 0 ? f.bodies.source_device & 0xFF : 0xFF;
        try {
            if (f.bodies.first != 0) p1dev = sh.body_device(memory, f.bodies.first) & 0xFF;
        } catch (const GuestFault&) {
        }
        const uint64_t seen = (uint64_t(f.bodies.shadow != 0) << 40) | (uint64_t(f.device & 0x1FF) << 24) |
                              (uint64_t(p1dev) << 16) | (uint64_t(p2dev) << 8) | (connected & 0xF) |
                              (uint64_t(panel_declined(owner)) << 4);
        if (seen != run.seen && (f.bodies.first != 0 || f.bodies.shadow != 0)) {
            run.seen = seen;
            std::fprintf(stderr, "SHADOW state: players=%u p1 id=%d p2 id=%d shadow=%s controller=%s kpad=%X%s\n",
                         f.bodies.players, p1dev == 0xFF ? -1 : int(p1dev), p2dev == 0xFF ? -1 : int(p2dev),
                         f.bodies.shadow != 0 ? "in play" : "none",
                         f.device == 0 ? "none free" : f.device == shadow::Shadow::kGamePad ? "GamePad" : std::to_string(f.device).c_str(),
                         connected, panel_declined(owner) ? " (declined on the controller screen)" : "");
        }
    }
    // (reviewfix 01-01: its own word; NWIIU_SHADOW_PLAYER_TRACE is the PTRACE word below)
    if (static const uint32_t every = ptrace::interval_in(NWII_CACHED_GETENV("NWIIU_SHADOW_STRACE"));
        every != 0 && run.frames % every == 0)
        shadow_trace(memory, sh, bub, run.frames);
    uint32_t stage_now = 0;
    try {
        stage_now = memory.read32(sh.spec().stage, 0);
    } catch (const GuestFault&) {
    }
    // the request was made for last frame's body: issue it only when this
    // frame's scan still has that body in the same level and the shadow
    // module has no call of its own; otherwise ask again next frame
    run.stage = stage_now;
    const bool same_body = shadow::same_shadow_body(prev_body, prev_stage, f.bodies.shadow, stage_now);
    const bool bubble_ok = shadow::bubble_may_call(f, same_body, sh.held());
    if (bf.call_fn != 0 && !bubble_ok) bub->not_taken();
    if (bubble_ok && bf.call_fn != 0 && bf.call_a0 != 0) {
        std::fprintf(stderr, "SBUBBLE bubble: %08X(%08X, %u) body=%08X after %u frames off screen (bubble #%llu)\n",
                     bf.call_fn, bf.call_a0, bf.call_a1, run.body, bf.count,
                     static_cast<unsigned long long>(bub->bubbles()));
        ++run.frames;
        try {
            machine.call_guest_function(cpu, bf.call_fn, bf.call_a0, bf.call_a1, [](CPUContext&, uint32_t) {});
        } catch (const GuestFault&) {
            std::fprintf(stderr, "SBUBBLE bubble: %08X is not guest code, no call\n", bf.call_fn);
            return false;
        }
        return true;
    }
    const bool log = NWII_CACHED_GETENV("NWIIU_SHADOW_PLAYER_LOG") != nullptr;
    const bool dump = NWII_CACHED_GETENV("NWIIU_SHADOW_PLAYER_DUMP") != nullptr;
    ++run.frames;
    if (log && run.frames % 300 == 0) {
        std::fprintf(stderr, "SHADOW frame=%llu players=%u p1=%08X source=%08X (dev %u) shadow=%08X (dev %u) kpad=%X spawns=%llu "
                             "device_fixes=%llu partner_sets=%llu\n",
                     static_cast<unsigned long long>(run.frames), f.bodies.players, f.bodies.first, f.bodies.source,
                     f.bodies.source_device, f.bodies.shadow, shadow::Shadow::device_id(f.device), connected,
                     static_cast<unsigned long long>(sh.spawns()), static_cast<unsigned long long>(sh.device_fixes()),
                     static_cast<unsigned long long>(sh.partner_sets()));
    }
    // yoshi3p-laneA NWIIU_BUMP_HEARTS=off (runtime/bump_hearts.h): no idle/bump heart ring; damage rings unchanged
    if (static const bool bump_off = bhearts::suppress_in(NWII_CACHED_GETENV("NWIIU_BUMP_HEARTS")); bump_off) {
        static const std::optional<bhearts::Spec> bspec = []() -> std::optional<bhearts::Spec> {
            try {
                const char* t = NWII_CACHED_GETENV("NWIIU_BUMP_HEARTS_SPEC");
                if (t == nullptr || *t == '\0') throw std::runtime_error("NWIIU_BUMP_HEARTS_SPEC is not set (title launcher)");
                const bhearts::Spec sp = bhearts::parse_spec(t);
                std::fprintf(stderr, "BUMP-HEARTS off: idle counter display+%X (display = body+%X) cleared every frame\n",
                             sp.counter, sp.ctrl);
                return sp;
            } catch (const std::exception& e) {
                std::fprintf(stderr, "BUMP-HEARTS stock: %s\n", e.what());
                return std::nullopt;
            }
        }();
        if (bspec) {
            const uint32_t bodies[3] = {f.bodies.first, f.bodies.source, f.bodies.shadow};
            const bhearts::Result r = bhearts::clear_idle(memory, bodies, *bspec);
            run.bump_cleared += r.cleared;
            run.bump_odd += r.odd;
            if (!run.bump_thr_logged && !bspec->thresholds.empty() && f.bodies.first != 0 && run.bump_cleared != 0) {
                run.bump_thr_logged = true;  // the thresholds are set at run time: log them once players exist
                std::fprintf(stderr, "BUMP-HEARTS thresholds %s\n", bhearts::thresholds_text(memory, *bspec).c_str());
            }
            if (log && run.frames % 300 == 0)
                std::fprintf(stderr, "BUMP-HEARTS frame=%llu cleared=%llu odd=%llu\n", static_cast<unsigned long long>(run.frames),
                             static_cast<unsigned long long>(run.bump_cleared), static_cast<unsigned long long>(run.bump_odd));
        }
    }
    // yoshi3p-laneA NWIIU_SHADOW_PLAYER_TRACE (runtime/player_trace.h): each player's fields every N frames
    if (static const uint32_t every = ptrace::interval_in(NWII_CACHED_GETENV("NWIIU_SHADOW_PLAYER_TRACE"));
        every != 0 && run.frames % every == 0) {
        static const std::vector<ptrace::Path> paths = [] {
            try {
                const char* w = NWII_CACHED_GETENV("NWIIU_SHADOW_PLAYER_TRACE_WORDS");
                auto v = ptrace::parse_paths(w != nullptr ? w : "");
                if (v.empty()) std::fprintf(stderr, "PTRACE off: no paths\n");
                return v;
            } catch (const std::exception& e) {
                std::fprintf(stderr, "PTRACE off: %s\n", e.what());
                return std::vector<ptrace::Path>{};
            }
        }();
        if (!paths.empty()) {
            const uint32_t bodies[3] = {f.bodies.first, f.bodies.source, f.bodies.shadow};
            std::fprintf(stderr, "PTRACE frame=%llu swap=%u %s\n", static_cast<unsigned long long>(run.frames),
                         swap_now, ptrace::format_bodies(memory, bodies, paths).c_str());
        }
    }
    if (dump && run.frames % 600 == 0 && f.bodies.shadow != 0) {
        shadow_dump(memory, "first", f.bodies.first);
        shadow_dump(memory, "source", f.bodies.source);
        shadow_dump(memory, "shadow", f.bodies.shadow);
    }
    // laneC NWIIU_SHADOW_PLAYER_POS=N: every N game frames each body's x, y (player positions over time)
    if (const char* pv = NWII_CACHED_GETENV("NWIIU_SHADOW_PLAYER_POS"); pv != nullptr && f.bodies.source != 0) {
        const long every = std::strtol(pv, nullptr, 10);
        if (every > 0 && run.frames % static_cast<uint64_t>(every) == 0) {
            const uint32_t pos = sh.spec().pos;
            auto xy = [&](uint32_t b, float& x, float& y) {
                x = y = 0.0f;
                if (b == 0) return;
                try {
                    const uint32_t wx = memory.read32(b + pos, 0), wy = memory.read32(b + pos + 4, 0);
                    std::memcpy(&x, &wx, 4);
                    std::memcpy(&y, &wy, 4);
                } catch (const GuestFault&) {
                }
            };
            float x1, y1, x2, y2, x3, y3;
            unsigned held = 0;  // the source's held byte (spec lock), 0 = none
            try {
                if (sh.spec().lock != 0) held = memory.read8(f.bodies.source + sh.spec().lock, 0);
            } catch (const GuestFault&) {
            }
            xy(f.bodies.first, x1, y1);
            xy(f.bodies.source, x2, y2);
            xy(f.bodies.shadow, x3, y3);
            std::fprintf(stderr, "SHADOW-POS frame=%llu p1=%.2f,%.2f p2=%.2f,%.2f p3=%.2f,%.2f players=%u fresh=%llu intros=%llu fallbacks=%llu follows=%llu held=%u locks=%llu mirrors=%llu\n",
                         static_cast<unsigned long long>(run.frames), x1, y1, x2, y2, x3, y3, f.bodies.players,
                         static_cast<unsigned long long>(sh.fresh_starts()), static_cast<unsigned long long>(sh.intros()),
                         static_cast<unsigned long long>(sh.fallbacks()), static_cast<unsigned long long>(sh.follows()),
                         held,
                         static_cast<unsigned long long>(sh.lock_syncs()), static_cast<unsigned long long>(sh.mirrors()));
        }
    }
    if (f.intro) {
        std::fprintf(stderr, "SHADOW level start: intro steps on the kept shadow %08X (starts=%llu)\n", f.bodies.shadow,
                     static_cast<unsigned long long>(sh.fresh_starts()));
        return shadow_intro_chain(cpu, memory, machine, owner, 0);
    }
    if (f.call_fn != 0) {
        const bool mirror = std::strcmp(f.call_what, "mirror") == 0;  // each frame of a held demo: the first one only
        if (log || (mirror ? sh.mirrors() == 1 : (std::strcmp(f.call_what, "place") != 0 || sh.teleports() == 0)))
            std::fprintf(stderr, "SHADOW %s: %08X(%08X, %08X) teleports=%llu\n", f.call_what, f.call_fn, f.call_a0,
                         f.call_a1, static_cast<unsigned long long>(sh.teleports()));
        try {
            machine.call_guest_function(cpu, f.call_fn, f.call_a0, f.call_a1, [](CPUContext&, uint32_t) {});
        } catch (const GuestFault&) {
            std::fprintf(stderr, "SHADOW %s: %08X is not guest code, no call\n", f.call_what, f.call_fn);
            return false;
        }
        return true;
    }
    if (!f.spawn) return false;
    const uint32_t stage = f.stage;
    if (sh.spec().join != 0) {
        if (!sh.prepare_join(memory, stage, f.bodies)) {
            std::fprintf(stderr, "SHADOW join: guest state unreadable, no call\n");
            return false;
        }
        std::fprintf(stderr, "SHADOW join: join(stage=%08X, controller id %u) next to %08X\n", stage, shadow::Shadow::device_id(f.device),
                     f.bodies.source);
        try {
        machine.call_guest_function(cpu, sh.spec().join, stage, shadow::Shadow::device_id(f.device),
            [&memory, owner, dump, source = f.bodies.source](CPUContext&, uint32_t) {
                ShadowRun& r = shadow_run(owner);
                if (!r.shadow) return;
                const uint32_t body = r.shadow->finish_join(memory);
                std::fprintf(stderr, "SHADOW joined body=%08X %s (spawn #%llu)\n", body, body != 0 ? "ok" : "FAILED",
                             static_cast<unsigned long long>(r.shadow->spawns()));
                if (dump && body != 0) {
                    shadow_dump(memory, "source@spawn", source);
                    shadow_dump(memory, "shadow@spawn", body);
                }
            },
            0u);
        } catch (const GuestFault&) {
            sh.call_failed(memory);  // puts the number, count and slot back
            std::fprintf(stderr, "SHADOW join: %08X is not guest code, no call\n", sh.spec().join);
            return false;
        }
        cpu.gpr[6] = 0;
        cpu.gpr[7] = 0;
        return true;
    }
    std::fprintf(stderr, "SHADOW spawn: SpawnPlayer(stage=%08X, %u) next to %08X, controller id %u\n", stage,
                 sh.spec().source, f.bodies.source, shadow::Shadow::device_id(f.device));
    try {
    machine.call_guest_function(cpu, sh.spec().spawn, stage, sh.spec().source,
        [&memory, &machine, owner, stage, dump, source = f.bodies.source](CPUContext& cpu2, uint32_t player) {
            ShadowRun& r = shadow_run(owner);
            if (!r.shadow) return;
            const bool ok = r.shadow->after_spawn(memory, stage, player);
            std::fprintf(stderr, "SHADOW spawned body=%08X %s (spawn #%llu)%s\n", player, ok ? "ok" : "FAILED",
                         static_cast<unsigned long long>(r.shadow->spawns()),
                         ok && r.shadow->intro_pending() ? " at the level start: intro steps" : "");
            if (dump && ok) {
                shadow_dump(memory, "source@spawn", source);
                shadow_dump(memory, "shadow@spawn", player);
            }
            if (ok && r.shadow->intro_pending()) shadow_intro_chain(cpu2, memory, machine, owner, 0);
        });
    } catch (const GuestFault&) {
        sh.call_failed(memory);
        std::fprintf(stderr, "SHADOW spawn: %08X is not guest code, no call\n", sh.spec().spawn);
        return false;
    }
    return true;
}
// yoshi3p-p3label NWIIU_PLAYER_LABEL_SPEC (runtime/player_label.h): the extra player's "P3" marker and
// cursor tag, built from the game's "P2" shape at run time. Same thread and call pattern as the panel.
struct LabelRun {
    const void* owner = nullptr;
    std::unique_ptr<plabel::Label> label;
    bool off = false;
    uint64_t frames = 0;
    uint64_t load_generation = 0;
};
LabelRun& label_run(const void* owner) {
    static LabelRun run;
    if (run.owner != owner) run = LabelRun{owner};
    return run;
}
bool label_frame(CPUContext& cpu, GuestMemory& memory, Machine& machine, CafePadscore& padscore,
                 const void* owner) {
    LabelRun& run = label_run(owner);
    if (run.off) return false;
    ShadowRun& sr = shadow_run(owner);
    if (sr.off || !sr.shadow) return false;
    if (!run.label) {
        const char* text = NWII_CACHED_GETENV("NWIIU_PLAYER_LABEL_SPEC");
        if (text == nullptr || *text == '\0' || !plabel::enabled_in(NWII_CACHED_GETENV("NWIIU_PLAYER_LABEL"))) {
            run.off = true;  // no spec for this title, or switched off: the game's own labels
            return false;
        }
        try {
            run.label = std::make_unique<plabel::Label>(plabel::parse_spec(text));
        } catch (const std::exception& e) {
            std::fprintf(stderr, "LABEL3 off: %s\n", e.what());
            run.off = true;
            return false;
        }
        const plabel::Spec& sp = run.label->spec();
        if (!run.label->check_version(memory)) {
            std::fprintf(stderr, "LABEL3 off: the guest word at %08X is not expect=%08X (other game version?)\n",
                         sp.rebuild + sp.expect_at, sp.expect);
            run.label.reset();
            run.off = true;
            return false;
        }
        try {
            memory.validate_range(sp.region, sp.region_size, 0, MemoryAccess::write);
        } catch (const GuestFault&) {
            try {
                memory.map(sp.region, sp.region_size, {true, true, false});
            } catch (const std::exception& e) {
                std::fprintf(stderr, "LABEL3 off: region %08X+%X: %s\n", sp.region, sp.region_size, e.what());
                run.label.reset();
                run.off = true;
                return false;
            }
        }
        std::fprintf(stderr, "LABEL3 on: the extra player's number shape built in %08X+%X\n", sp.region, sp.region_size);
    }
    plabel::Label& label = *run.label;
    if (padscore.load_generation() != run.load_generation) {  // a savestate load: another guest world
        run.load_generation = padscore.load_generation();
        run.label = std::make_unique<plabel::Label>(label.spec());
        return false;
    }
    const PanelRun& pr = panel_run(owner);
    const uint32_t body = sr.body;
    const uint32_t third = pr.panel ? pr.panel->third() : 0;
    std::vector<uint32_t> models;
    try {
        models.push_back(label.label_model(memory, body));
        models.push_back(third != 0 ? label.tag_model(memory, memory.read32(third + pr.panel->spec().p_cursor, 0)) : 0);
    } catch (const GuestFault&) {
        return false;
    }
    const plabel::Label::Frame f = label.on_frame(memory, models);
    const bool log = NWII_CACHED_GETENV("NWIIU_PLAYER_LABEL_LOG") != nullptr;
    ++run.frames;
    if (log && run.frames % 300 == 0)
        std::fprintf(stderr, "LABEL3 frame=%llu body=%08X model=%08X third=%08X tag=%08X built=%u swaps=%llu rebuilds=%llu faults=%llu\n",
                     static_cast<unsigned long long>(run.frames), body, models[0], third, models[1], label.built_count(),
                     static_cast<unsigned long long>(label.swaps()), static_cast<unsigned long long>(label.rebuilds()),
                     static_cast<unsigned long long>(label.faults()));
    if (f.call_fn == 0) return false;
    std::fprintf(stderr, "LABEL3 %s: %08X(%08X, %08X) shape=%08X\n", f.what, f.call_fn, f.call_a0, f.call_a1, f.shape);
    try {
        machine.call_guest_function(cpu, f.call_fn, f.call_a0, f.call_a1, [](CPUContext&, uint32_t) {});
    } catch (const GuestFault&) {
        std::fprintf(stderr, "LABEL3 %s: %08X is not guest code, no call\n", f.what, f.call_fn);
        run.off = true;
        return false;
    }
    return true;
}
} // namespace

namespace {
constexpr uint32_t kAxPlanes = 56;  // TV 4 buses x 6 channels, DRC 2 x 4 buses x 4 channels
constexpr uint32_t ax_plane_id(uint32_t slot, uint32_t bus, uint32_t channel) {
    return slot == 0 ? bus * 6 + channel : 24 + (slot - 1) * 16 + bus * 4 + channel;
}
constexpr uint32_t ax_plane_address(uint32_t device, uint32_t id, uint32_t bus, uint32_t channel) {
    return bus == 0 ? kAxFinalMixData[device] + kAxSamplesOffset +
                          (id * kAxChannels[device] + channel) * kAxSampleStride
                    : ax_aux_data(device, id, bus - 1) + kAxSamplesOffset + channel * kAxSampleStride;
}
using AxRaw = std::array<uint32_t, kAxSamples>;  // big-endian words, as stored in guest memory
constexpr AxRaw kAxZeroRaw{};
std::span<const uint8_t> ax_raw_bytes(const AxRaw& raw) {
    return {reinterpret_cast<const uint8_t*>(raw.data()), sizeof(raw)};
}
uint64_t ax_now_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
}  // namespace

struct CafeRuntime::AxMixJob {
    struct Entry {
        uint8_t index{};
        bool reset{};  // take the ADPCM history / predictor from `voice`, not from the mixer's chain
        AxVoice voice;
    };
    uint16_t renderer_samples{};
    uint32_t count{};
    std::array<Entry, 96> voices;
    uint64_t nonzero{};                // out: bit per plane
    std::array<AxRaw, kAxPlanes> raw;  // out: valid where `nonzero`
    std::exception_ptr error;          // out: a guest fault raised by a sample read
};

struct CafeRuntime::AxOffloadState {
    axoff::Mode mode{axoff::Mode::off};
    uint32_t delay{axoff::kDefaultDelay};
    bool verify{};
    CafeRuntime* owner{};
    // mixer side (worker thread; guest thread in mode lean)
    struct Decode {
        std::array<int16_t, 2> previous{};
        uint16_t pred_scale{};
    };
    std::array<Decode, 96> chain{};
    std::array<std::array<int64_t, kAxSamples>, kAxPlanes> accumulator;
    std::atomic<uint64_t> mix_ns{0};
    // guest side
    axoff::Pipeline<AxMixJob, axoff::kRing> pipe;
    uint64_t next_seq{};
    uint64_t valid_from{};          // jobs before this were posted for an earlier AXInit / savestate
    const AxMixJob* current{};      // the mix this AX frame carries (null = silence)
    uint64_t known_zero{};          // bit per plane: guest memory holds zeros there
    std::array<AxPlane, 2> final_planes{};  // TV channels 0/1 as finish left them
    uint32_t final_count{kAxSamples};
    bool guest_final{true};         // the TV buffer may differ from final_planes (guest final-mix callback / no finish yet)
    std::atomic<uint64_t> frames{0}, waits{0}, wait_ns{0}, planes_written{0}, planes_skipped{0}, fast_voices{0},
        slow_voices{0}, verify_failures{0}, syncs{0};
    uint32_t report_every{};        // AX frames between `nxaudio6: offload` lines (0 = none; set from the env word)
    uint64_t report_voices{};
    AxOffloadStats report_last{};

    static void run(void* context, AxMixJob& job) {
        auto& state = *static_cast<AxOffloadState*>(context);
        const uint64_t t0 = ax_now_ns();
        try {
            ax_run_mix_job(state.owner->image_.memory, job, state);
        } catch (...) {
            job.error = std::current_exception();
        }
        state.mix_ns.fetch_add(ax_now_ns() - t0, std::memory_order_relaxed);
    }
};

CafeRuntime::~CafeRuntime() = default;

void CafeRuntime::set_vpad_input(VpadInput input) {
    std::lock_guard lock(vpad_input_mutex_);
    vpad_input_ = input;
    vpad_latch_.publish(vpad_input_);
}

void CafeRuntime::set_player_inputs(const std::array<std::optional<VpadInput>, 3>& players) {
    std::lock_guard lock(player_inputs_mutex_);
    player_inputs_ = players;
}

void CafeRuntime::set_vpad_buttons(uint32_t buttons) {
    std::lock_guard lock(vpad_input_mutex_);
    vpad_input_.buttons = buttons;
    vpad_latch_.publish(vpad_input_);
}

VpadInput CafeRuntime::host_pad_sample() const {
    VpadInput host = vpad_latch_.load();
    if (fast_pad_ != nullptr) host = merge_pad_samples(host, fast_pad_->load());
    return host;
}

// nu-pad: the console fills the stick-emulation hold bits from the stick; the
// title may read them instead of the analog value. Also the opt-in GamePad
// d-pad mirror (NWIIU_STICK_DPAD=gamepad). Called once per VPADRead (guest thread).
namespace {
// asa-look NWIIU_PAD_POPUP + input-lib2 NWIIU_PAD_POINTER / NWIIU_PAD_HOTSPOTS / NWIIU_PAD_TOUCH_MARK, read once
// (padkit::parse_words: each word is off when not understood; the pointer needs the pop-up word).
struct PadPopupWord {
    padkit::Words words;
    char name[16]{};
};
const PadPopupWord& pad_popup_word() {
    static const PadPopupWord word = [] {
        PadPopupWord w;
        const char* v = NWII_CACHED_GETENV("NWIIU_PAD_POPUP");
        const char* p = NWII_CACHED_GETENV("NWIIU_PAD_POINTER");
        const unsigned bad = padkit::parse_words(v, p, w.words, NWII_CACHED_GETENV("NWIIU_PAD_HOTSPOTS"),
                                                 NWII_CACHED_GETENV("NWIIU_PAD_TOUCH_MARK"));
        if (w.words.popup.mask) {
            for (size_t n = 0; v[n] && v[n] != ':' && n + 1 < sizeof w.name; ++n) w.name[n] = v[n];
            std::fprintf(stderr, "PAD-POPUP hold %s %llu ms toggles the GamePad panel\n", w.name,
                         static_cast<unsigned long long>(w.words.popup.hold_ns / 1000000ull));
        } else if (bad & 1) {
            std::fprintf(stderr, "PAD-POPUP word \"%s\" not understood (<button>[:<300..10000 ms>]): off\n", v);
        }
        if (bad & ~1u) {
            std::fprintf(stderr, "PAD-POINTER words: bad value(s), mask %u (2 pointer, 4 hotspots, 8 the pop-up's own "
                                 "button): the pointer is off where it says so\n", bad & ~1u);
        }
        if (w.words.pointer.enabled) {
            std::fprintf(stderr, "PAD-POINTER on: stick / D-pad / mouse%s, A = touch, B = back, %d hotspot(s)\n",
                         w.words.pointer.policy == padkit::screen::Policy::off ? "" : " / gyro on a big screen",
                         w.words.hotspot_count);
        }
        return w;
    }();
    return word;
}
uint64_t steady_now_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
} // namespace

uint64_t CafeRuntime::pad_popup_hold_ms() const { return pad_popup_word().words.popup.hold_ns / 1000000ull; }

const char* CafeRuntime::pad_popup_button() const {
    const auto& w = pad_popup_word();
    return w.words.popup.mask ? w.name : nullptr;
}

bool CafeRuntime::pad_pointer_enabled() const { return pad_popup_word().words.pointer.enabled; }

uint32_t CafeRuntime::apply_pad_popup(uint32_t held, uint64_t now_ns) {
    const auto& w = pad_popup_word();
    if (!w.words.popup.mask) return held;
    std::lock_guard lock(pad_popup_mutex_);
    // 0 = now, read under the lock (several guest cores call VPADRead: a clock read before the lock could be older
    // than the hold's start; pad_popup.h also refuses that); tests pass their own times
    if (now_ns == 0) now_ns = steady_now_ns();
    if (pad_session_.words.popup.mask != w.words.popup.mask) pad_session_.words = w.words;
    bool toggled = false;
    float progress = 0;
    // (input-lib2) padkit's hold: with a panel and no menu it is padpopup::Hold exactly (padkit_test session 2)
    const uint32_t out = pad_session_.hold_button(now_ns, held, true, false, toggled, progress);
    if (toggled) {
        pad_popup_toggles_.fetch_add(1, std::memory_order_release);
        std::fprintf(stderr, "PAD-POPUP toggle swap=%llu\n",
                     static_cast<unsigned long long>(gx2_.state().swap_count));
    }
    pad_popup_progress_.store(progress, std::memory_order_relaxed);
    return out;
}

void CafeRuntime::apply_pad_pointer(PadPointerIo& io, uint64_t now_ns) {
    const auto& w = pad_popup_word();
    if (!w.words.pointer.enabled) {
        io.buttons = apply_pad_popup(io.buttons, now_ns);
        return;
    }
    std::lock_guard lock(pad_popup_mutex_);
    if (now_ns == 0) now_ns = steady_now_ns();
    if (pad_session_.words.popup.mask != w.words.popup.mask) pad_session_.words = w.words;
    padkit::In in;
    in.now = now_ns;
    in.buttons = io.buttons;
    in.sx = io.rx, in.sy = io.ry;
    in.host.mouse = true;  // the Mac: a window, a mouse / trackpad, no touch screen
    in.host.fullscreen = pad_fullscreen_.load(std::memory_order_relaxed);
    in.popped = pad_popped_.load(std::memory_order_acquire);
    in.panel = io.panel;
    in.gyro = pointer_gyro_live_.load(std::memory_order_acquire);
    in.yaw = pointer_gyro_yaw_.load(std::memory_order_relaxed);
    in.pitch = pointer_gyro_pitch_.load(std::memory_order_relaxed);
    padkit::pointer::from_vpad_raw(io.touch_x, io.touch_y, in.direct.u, in.direct.v);
    in.direct.down = io.touch_down;
    const padkit::Out o = pad_session_.poll(in);
    io.buttons = o.buttons;
    if (o.stick_taken) io.rx = io.ry = 0.0f;
    // the touch the guest gets: the mouse's own raw values while the touch is the mouse's (no rounding); the cursor's
    // click at the cursor; when the click lets go, up at the place the guest last saw it; a mouse press the arbiter
    // drops (the cursor holds the panel) is no touch
    if (o.touch.down && o.from_cursor) {
        padkit::pointer::to_vpad_raw(o.touch.u, o.touch.v, io.touch_x, io.touch_y);
        pad_cursor_x_ = io.touch_x, pad_cursor_y_ = io.touch_y;
    } else if (!o.touch.down && pad_cursor_was_down_) {
        io.touch_x = pad_cursor_x_, io.touch_y = pad_cursor_y_;
    }
    io.touch_down = o.touch.down;
    pad_cursor_was_down_ = o.touch.down && o.from_cursor;
    if (o.toggled) {
        pad_popup_toggles_.fetch_add(1, std::memory_order_release);
        std::fprintf(stderr, "PAD-POPUP toggle swap=%llu%s\n",
                     static_cast<unsigned long long>(gx2_.state().swap_count), o.progress > 0 ? "" : " (pointer)");
    }
    pad_popup_progress_.store(o.progress, std::memory_order_relaxed);
    pad_view_cursor_.store(o.cursor, std::memory_order_relaxed);
    pad_view_[0].store(o.cu, std::memory_order_relaxed), pad_view_[1].store(o.cv, std::memory_order_relaxed);
    pad_view_[2].store(o.mark_alpha, std::memory_order_relaxed);
    pad_view_[3].store(o.mark_u, std::memory_order_relaxed), pad_view_[4].store(o.mark_v, std::memory_order_relaxed);
    if (o.touch_edge && w.words.touch_mark) {
        char line[160];
        padkit::marker::touch_log(line, sizeof line, pad_session_.mark.downs, o.from_cursor ? "pointer" : "mouse", -1.0f,
                                  -1.0f, 0, 0, o.touch.u, o.touch.v);
        std::fprintf(stderr, "%s swap=%llu\n", line, static_cast<unsigned long long>(gx2_.state().swap_count));
    }
}

CafeRuntime::PadPointerView CafeRuntime::pad_pointer_view() const {
    PadPointerView v;
    v.cursor = pad_view_cursor_.load(std::memory_order_relaxed);
    v.u = pad_view_[0].load(std::memory_order_relaxed), v.v = pad_view_[1].load(std::memory_order_relaxed);
    v.mark_alpha = pad_view_[2].load(std::memory_order_relaxed);
    v.mark_u = pad_view_[3].load(std::memory_order_relaxed), v.mark_v = pad_view_[4].load(std::memory_order_relaxed);
    return v;
}

uint32_t CafeRuntime::stick_hold_bits(float lx, float ly, float rx, float ry) {
    uint32_t bits = 0;
    if (stick_emulation_) {
        bits |= stick_dpad::vpad_emulation_bits(stick_dpad::update(stick_state_.left_stick, lx, ly), false);
        bits |= stick_dpad::vpad_emulation_bits(stick_dpad::update(stick_state_.right_stick, rx, ry), true);
    }
    if (stick_modes_.gamepad) {
        bits |= stick_dpad::vpad_dpad_bits(stick_dpad::update(stick_state_.dpad, lx, ly));
    }
    return bits;
}

void CafeRuntime::set_vpad_sticks(float lx, float ly, float rx, float ry) {
    std::array sticks{lx, ly, rx, ry};
    normalize_vpad_sticks(sticks);
    std::lock_guard lock(vpad_input_mutex_);
    vpad_input_.sticks = sticks;
    vpad_latch_.publish(vpad_input_);
}

void CafeRuntime::queue_vpad_touch(uint16_t x, uint16_t y, bool down,
                                   bool motion, uint64_t arrival_us) {
    const VpadTouch touch{x, y, down, motion, arrival_us};
    std::lock_guard lock(vpad_touch_mutex_);
    if (motion && vpad_touch_count_ != 0) {
        VpadTouch& back =
            vpad_touch_ring_[(vpad_touch_head_ + vpad_touch_count_ - 1) % kVpadTouchRing];
        if (back.motion) {
            back = touch;
            return;
        }
    }
    // Cap the backlog if a title stops polling. Resume with the newest event.
    if (vpad_touch_count_ == kVpadTouchRing) {
        vpad_touch_count_ = 0;
    }
    vpad_touch_ring_[(vpad_touch_head_ + vpad_touch_count_) % kVpadTouchRing] = touch;
    ++vpad_touch_count_;
    vpad_touch_pending_.store(true, std::memory_order_release);
}

void CafeRuntime::cancel_vpad_touch() {
    std::lock_guard lock(vpad_touch_mutex_);
    vpad_touch_count_ = 0;
    vpad_touch_cancel_ = true;  // applied to the consumer-owned sample on its next read
    vpad_touch_pending_.store(true, std::memory_order_release);
}

bool CafeRuntime::next_vpad_touch() {
    if (!vpad_touch_pending_.load(std::memory_order_acquire)) {
        return false;
    }
    std::lock_guard lock(vpad_touch_mutex_);
    if (vpad_touch_cancel_) {
        vpad_touch_.down = false;
        vpad_touch_cancel_ = false;
    }
    bool taken = false;
    if (vpad_touch_count_ != 0) {
        vpad_touch_ = vpad_touch_ring_[vpad_touch_head_];
        vpad_touch_head_ = (vpad_touch_head_ + 1) % kVpadTouchRing;
        --vpad_touch_count_;
        taken = true;
    }
    vpad_touch_pending_.store(vpad_touch_count_ != 0, std::memory_order_release);
    return taken;
}

// tphdgfx NWIIU_KPAD_PRO: the Pro Controller reads the same host pad and pad
// script as the GamePad (VPADRead): buttons ORed, script sticks override the
// host sticks while held, an analog LS:x:y line wins for the left stick.
kpad_pro::Input CafeRuntime::kpad_pro_input() {
    const bool script_only = pad_script_only_value(NWII_CACHED_GETENV("NWIIU_PAD_SCRIPT_ONLY"));
    VpadInput host;
    if (!script_only) host = host_pad_sample();
    const uint32_t swap = gx2_.state().swap_count;
    kpad_pro::Input input;
    input.vpad_buttons = host.buttons | scripted_pad_buttons(swap);
    float lx = host.sticks[0], ly = host.sticks[1], rx = host.sticks[2], ry = host.sticks[3];
    const uint32_t mask = scripted_pad().mask(swap);
    float slx, sly, srx, sry;
    PadScript::sticks(mask, slx, sly, srx, sry);
    if (mask & (PadScript::kLSU | PadScript::kLSD | PadScript::kLSL | PadScript::kLSR)) {
        lx = slx;
        ly = sly;
    }
    if (mask & (PadScript::kRSU | PadScript::kRSD | PadScript::kRSL | PadScript::kRSR)) {
        rx = srx;
        ry = sry;
    }
    scripted_pad().left_stick(swap, lx, ly);
    // nu-pad NWIIU_STICK_DPAD=pro: the left stick also presses the Pro d-pad.
    if (stick_modes_.pro) {
        input.vpad_buttons |= stick_dpad::vpad_dpad_bits(
            stick_dpad::update(kpad_pro_dpad_state_, lx, ly));
    }
    input.lx = lx;
    input.ly = ly;
    input.rx = rx;
    input.ry = ry;
    return input;
}

CafeRuntime::CafeRuntime(ExecutionImage& image)
    : image_(image), proc_ui_(image), gx2_(image) {
    // macyoshi2p NWIIU_PCORE: P-core QoS for the game-critical threads; this (SDL main / present) thread now (before the AX offload thread starts).
    if (macpcore::install_from_env()) macpcore::apply_self(threadrole::Role::render);
    // nu-pad: NWIIU_STICK_DPAD (opt-in d-pad from the stick per controller
    // type), NWIIU_STICK_EMU=0 (turn the stick-emulation hold bits off).
    stick_modes_ = stick_dpad::parse_modes(NWII_CACHED_GETENV("NWIIU_STICK_DPAD"));
    if (const char* emu = NWII_CACHED_GETENV("NWIIU_STICK_EMU"); emu != nullptr && emu[0] == '0') {
        stick_emulation_ = false;
    }
    if (const char* path = NWII_CACHED_GETENV("NWIIU_AUDIO_CAPTURE_DIR"); path && *path)
        audio_capture_ = std::make_shared<AxCapture>(path);
    // fable-L2 NWIIU_NX_AUDIO_OFFLOAD (runtime/ax_offload.h); the capture diagnostics need the stock mix.
    if (const axoff::Mode mode = axoff::parse_mode(NWII_CACHED_GETENV("NWIIU_NX_AUDIO_OFFLOAD"));
        mode != axoff::Mode::off) {
        if (audio_capture_) {
            std::fprintf(stderr, "nxaudio6: offload refused (NWIIU_AUDIO_CAPTURE_DIR set)\n");
        } else {
            const char* verify = NWII_CACHED_GETENV("NWIIU_NX_AUDIO_OFFLOAD_VERIFY");
            set_ax_offload(mode, axoff::parse_delay(NWII_CACHED_GETENV("NWIIU_NX_AUDIO_OFFLOAD_DELAY")),
                           verify != nullptr && verify[0] == '1');
            std::fprintf(stderr, "nxaudio6: offload mode=%s delay=%u verify=%u\n", axoff::mode_name(mode),
                         mode == axoff::Mode::thread ? ax_off_delay() : 0u, ax_off_verify() ? 1u : 0u);
            ax_off_->report_every = 2000;
        }
    }
    // nxcbgate NWIIU_CB_UNGATED (runtime/cb_ungated.h): the AX lock guards the AX host state next to the gate.
    if (const cbungated::Mode cb = cbungated::mode(); cb != cbungated::Mode::off) {
        ax_lock_on_ = true;
        std::fprintf(stderr, "nxcbgate: cb_ungated=%s (AX stage work after the gate is dropped, under the AX lock)\n",
                     cbungated::mode_name(cb));
    }
    // nximports NWIIU_NX_AX_UNGATED (runtime/ax_ungated.h): voice calls run without the gate, so the AX lock is on.
    if (axungated::enabled()) {
        if (!axungated::no_lock_for_test().load(std::memory_order_relaxed)) ax_lock_on_ = true;
        std::fprintf(stderr, "nxaxfree: ax_ungated=1 (reviewed voice calls under the AX lock, without the gate)\n");
    }
    if (const auto slots = importslots::mode(); slots != importslots::Mode::off)
        std::fprintf(stderr, "nximport-slots: %s\n", slots == importslots::Mode::verify ? "verify" : "on");
    image_.memory.map(kAxAuxBase, 9 * kAxAuxStride, {true, true, false});
    proc_ui_.register_handlers(*this);
    padscore_.register_handlers(*this);
    // tphdgfx NWIIU_KPAD_PRO: input, connect callback and guest time for the
    // Pro Controller path (inert while the gate is off).
    padscore_.set_kpad_pro_hooks(KpadProHooks{
        [this] { return kpad_pro_input(); },
        [this](uint32_t function, uint32_t channel, uint32_t reason) {
            if (machine_ != nullptr) {
                // r3 = channel, r4 = reason (WPAD_ERR_NONE / _NO_CONTROLLER)
                machine_->queue_callback_args(function, channel, reason);
            }
        },
        [this] { return machine_ != nullptr ? machine_->current_time_ticks() : uint64_t{0}; },
        // macyoshi2p NWIIU_PLAYERS: player p (1..3) from the host's per-frame sample.
        [this](int player, kpad_pro::Input& out) {
            std::lock_guard lock(player_inputs_mutex_);
            if (player < 1 || player > 3 || !player_inputs_[player - 1]) return false;
            const VpadInput& in = *player_inputs_[player - 1];
            out.vpad_buttons = in.buttons;
            out.lx = in.sticks[0];
            out.ly = in.sticks[1];
            out.rx = in.sticks[2];
            out.ry = in.sticks[3];
            if (const PadScript* script = player_script(player)) {
                const uint32_t mask = script->mask(gx2_.state().swap_count);
                out.vpad_buttons = mask & ~PadScript::kStickBits;
                PadScript::sticks(mask, out.lx, out.ly, out.rx, out.ry);
            }
            return true;
        }});
    act_.register_handlers(*this);
    gx2_.register_handlers(*this);
    register_offline_camera(*this);
    register_handler(
        "vpad", "VPADControlMotor",
        [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    register_handler(
        "vpad", "VPADStopMotor",
        [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    register_handler(
        "mic", "MICInit",
        [](CPUContext& cpu, GuestMemory& memory) {
            if (cpu.gpr[6] != 0) {
                memory.write32(cpu.gpr[6], static_cast<uint32_t>(-5),
                               cpu.pc);
            }
            cpu.gpr[3] = static_cast<uint32_t>(-1);
            return HleAction::return_to_lr;
        });
    for (const char* symbol : {"MICOpen", "MICGetStatus", "MICClose",
                               "MICSetDataConsumed", "MICUninit",
                               "MICGetState", "MICSetState"}) {
        register_handler(
            "mic", symbol,
            [](CPUContext& cpu, GuestMemory&) {
                cpu.gpr[3] = static_cast<uint32_t>(-2);
                return HleAction::return_to_lr;
            });
    }
    register_handler(
        "zlib125", "crc32",
        [](CPUContext& cpu, GuestMemory& memory) {
            uLong checksum = cpu.gpr[3];
            const uint32_t address = cpu.gpr[4];
            memory.validate_range(address, cpu.gpr[5], cpu.pc,
                                  MemoryAccess::read);
            for (uint32_t offset = 0; offset < cpu.gpr[5]; ++offset) {
                const Bytef byte = memory.read8(address + offset, cpu.pc);
                checksum = ::crc32(checksum, &byte, 1);
            }
            cpu.gpr[3] = static_cast<uint32_t>(checksum);
            return HleAction::return_to_lr;
        });
    const auto init_audio = [this](CPUContext&, GuestMemory&) {
        ax_voices_.fill({});
        ax_offload_restart();
        exceed_callback_ = 0;
        audio_initialized_ = true;
        remix_matrices_.clear();
        audio_renderer_samples_ = 96; // AXInit defaults to the 32 kHz renderer.
        device_upsample_stages_.clear();
        aux_callbacks_.clear();
        device_volume_.fill(0x8000);
        for (auto& volumes : aux_return_volume_) volumes.fill(0x8000);
        ++audio_generation_;
        audio_sample_phase_ = 0;
        audio_host_ns_ = audio_host_fraction_ = 0;
        audio_read_ = audio_write_ = audio_count_ = 0;
        return HleAction::return_to_lr;
    };
    device_volume_.fill(0x8000);
    for (auto& volumes : aux_return_volume_) volumes.fill(0x8000);
    // A movie player can initialise AX while the game's mixer still owns
    // voices. Only a cold start or an explicit AXQuit releases those handles.
    const auto ensure_audio = [this, init_audio](CPUContext& cpu, GuestMemory& memory) {
        return audio_initialized_ ? HleAction::return_to_lr : init_audio(cpu, memory);
    };
    register_handler("snd_core", "AXInit", ensure_audio);
    register_handler("snd_core", "AXInitProfile", ensure_audio);
    register_handler(
        "snd_core", "AXInitWithParams",
        [this, init_audio](CPUContext& cpu, GuestMemory& memory) {
            constexpr int32_t kInitInvalidRenderer = -2;
            constexpr int32_t kInitInvalidFrameSize = -3;
            constexpr int32_t kInitInvalidPipeline = -4;
            if (cpu.gpr[3] == 0) {
                cpu.gpr[3] = static_cast<uint32_t>(kInitInvalidRenderer);
                return HleAction::return_to_lr;
            }
            memory.validate_range(cpu.gpr[3], 12, cpu.pc,
                                 MemoryAccess::read);
            const uint32_t renderer = memory.read32(cpu.gpr[3], cpu.pc);
            const uint32_t frame_size =
                memory.read32(cpu.gpr[3] + 4, cpu.pc);
            const uint32_t pipeline =
                memory.read32(cpu.gpr[3] + 8, cpu.pc);
            if (renderer > 1) {
                cpu.gpr[3] = static_cast<uint32_t>(kInitInvalidRenderer);
            } else if (frame_size != 0) {
                cpu.gpr[3] = static_cast<uint32_t>(kInitInvalidFrameSize);
            } else if (pipeline > 1) {
                cpu.gpr[3] = static_cast<uint32_t>(kInitInvalidPipeline);
            } else {
                init_audio(cpu, memory);
                audio_renderer_samples_ = renderer == 0 ? 96 : 144;
                if (NWII_CACHED_GETENV("NWIIU_AUDIO_TRACE") != nullptr) {
                    std::fprintf(stderr, "AUDIO_INIT renderer=%u hz=%u samples=%u\n",
                        renderer, audio_renderer_samples_ * 1000 / 3, audio_renderer_samples_);
                }
                cpu.gpr[3] = 0;
            }
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXQuit",
        [this](CPUContext&, GuestMemory&) {
            audio_initialized_ = false;
            remix_matrices_.clear();
            ax_voices_.fill({});
            ax_offload_restart();
            exceed_callback_ = 0;
            aux_callbacks_.clear();
            device_volume_.fill(0x8000);
            ++audio_generation_;
            audio_read_ = audio_write_ = audio_count_ = 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXAcquireVoiceEx",
        [this](CPUContext& cpu, GuestMemory& memory) {
            for (uint32_t index = 0; index < ax_voices_.size(); ++index) {
                auto& state = ax_voices_[index];
                if (state.acquired) {
                    continue;
                }
                state = {};
                ax_decode_reset_[index] = true;
                state.acquired = true;
                const uint32_t voice = kAxVoiceBase + index * kAxVoiceSize;
                for (uint32_t offset = 0; offset < kAxVoiceSize; ++offset) {
                    memory.write8(voice + offset, 0, cpu.pc);
                }
                memory.write32(voice, index, cpu.pc);
                memory.write32(voice + 0x1C, cpu.gpr[3], cpu.pc);
                memory.write32(voice + 0x24, cpu.gpr[5], cpu.pc);
                memory.write32(voice + 0x48, cpu.gpr[4], cpu.pc);
                if (NWII_CACHED_GETENV("NWIIU_AUDIO_TRACE") != nullptr &&
                    index < 8) {
                    std::fprintf(stderr,
                                 "AUDIO_HLE acquire_ex voice=%08X "
                                 "priority=%08X callback=%08X\n",
                                 voice, cpu.gpr[3], cpu.gpr[5]);
                }
                cpu.gpr[3] = voice;
                return HleAction::return_to_lr;
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXAcquireVoice",
        [this](CPUContext& cpu, GuestMemory& memory) {
            for (uint32_t index = 0; index < ax_voices_.size(); ++index) {
                auto& state = ax_voices_[index];
                if (state.acquired) {
                    continue;
                }
                state = {};
                ax_decode_reset_[index] = true;
                state.acquired = true;
                const uint32_t voice = kAxVoiceBase + index * kAxVoiceSize;
                for (uint32_t offset = 0; offset < kAxVoiceSize; ++offset) {
                    memory.write8(voice + offset, 0, cpu.pc);
                }
                memory.write32(voice, index, cpu.pc);
                memory.write32(voice + 0x1C, cpu.gpr[3], cpu.pc);
                memory.write32(voice + 0x24, cpu.gpr[5], cpu.pc);
                memory.write32(voice + 0x48, cpu.gpr[4], cpu.pc);
                if (NWII_CACHED_GETENV("NWIIU_AUDIO_TRACE") != nullptr &&
                    index < 8) {
                    std::fprintf(stderr,
                                 "AUDIO_HLE acquire voice=%08X "
                                 "priority=%08X callback=%08X\n",
                                 voice, cpu.gpr[3], cpu.gpr[5]);
                }
                cpu.gpr[3] = voice;
                return HleAction::return_to_lr;
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXFreeVoice",
        [this](CPUContext& cpu, GuestMemory& memory) {
            auto& voice = ax_voice(cpu.gpr[3]);
            voice = {};
            ax_decode_reset_[static_cast<size_t>(&voice - ax_voices_.data())] = true;
            memory.write32(cpu.gpr[3] + 4, 0, cpu.pc);
            return HleAction::return_to_lr;
        });
    // The original sound library uses snd_user. As with snduser2, the
    // software mixer has no device pan or volume stage on a muted host.
    for (const char* name : {"MIXInit", "MIXQuit", "MIXSetDeviceSoundMode",
                             "MIXUpdateSettings", "MIXInitDeviceControl",
                             "MIXInitInputControl", "MIXSetDeviceFader",
                             "MIXSetDevicePan", "MIXSetDeviceSPan", "MIXSetInput"}) {
        register_handler("snd_user", name, [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    }
    register_snd_user_fx(*this);
    // snduser2 (MIX / AXFX effects) accepted as no-ops. There is no
    // mixer yet; the guest only needs the calls to succeed. GetMemSize reports
    // a small buffer so the guest allocates something non-null.
    for (const char* name :
         {"MIXInit", "MIXQuit", "MIXReleaseChannel", "MIXUpdateSettings",
          "AXFXSetHooks", "AXFXGetHooks"}) {
        register_handler("snduser2", name,
                         [name](CPUContext& cpu, GuestMemory&) {
                             if (NWII_CACHED_GETENV("NWIIU_AUDIO_TRACE") !=
                                 nullptr) {
                                 static std::atomic<uint64_t> calls{};
                                 const uint64_t sequence =
                                     calls.fetch_add(
                                         1, std::memory_order_relaxed) + 1;
                                 if (sequence <= 128) {
                                     std::fprintf(
                                         stderr,
                                         "AUDIO_HLE snduser2_stub seq=%llu "
                                         "symbol=%s args=%08X/%08X/%08X\n",
                                         static_cast<unsigned long long>(
                                             sequence),
                                         name, cpu.gpr[3], cpu.gpr[4],
                                         cpu.gpr[5]);
                                 }
                             }
                             cpu.gpr[3] = 0;
                             return HleAction::return_to_lr;
                         });
    }
    for (const char* fx : {"ChorusExp", "DelayExp", "ReverbHiExp",
                           "ReverbStdExp"}) {
        const std::string base = std::string("AXFX") + fx;
        for (const char* suffix : {"Init", "Shutdown", "Settings",
                                   "SettingsUpdate", "Callback"}) {
            register_handler("snduser2", base + suffix,
                             [](CPUContext& cpu, GuestMemory&) {
                                 cpu.gpr[3] = 1;
                                 return HleAction::return_to_lr;
                             });
        }
        register_handler("snduser2", base + "GetMemSize",
                         [](CPUContext& cpu, GuestMemory&) {
                             cpu.gpr[3] = 0x100;
                             return HleAction::return_to_lr;
                         });
    }
    register_handler(
        "snd_core", "AXVoiceBegin",
        [this](CPUContext& cpu, GuestMemory&) {
            ax_voice(cpu.gpr[3]).protected_state = true;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXVoiceEnd",
        [this](CPUContext& cpu, GuestMemory&) {
            ax_voice(cpu.gpr[3]).protected_state = false;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXVoiceIsProtected",
        [this](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = ax_voice(cpu.gpr[3]).protected_state;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceOffsets",
        [this](CPUContext& cpu, GuestMemory& memory) {
            auto& voice = ax_voice(cpu.gpr[3]);
            trace_audio_voice("offsets", cpu, voice);
            const uint32_t offsets = cpu.gpr[4];
            memory.validate_range(offsets, 0x14, cpu.pc, MemoryAccess::read);
            voice.format = memory.read16(offsets, cpu.pc);
            voice.looping = memory.read16(offsets + 2, cpu.pc) != 0;
            voice.loop_offset = memory.read32(offsets + 4, cpu.pc);
            voice.end_offset = memory.read32(offsets + 8, cpu.pc);
            voice.current_offset = memory.read32(offsets + 0xC, cpu.pc);
            voice.data = memory.read32(offsets + 0x10, cpu.pc);
            voice.sample_data = voice.loop_data = voice.end_data = voice.data;
            if (NWII_CACHED_GETENV("NWIIU_AUDIO_TRACE") != nullptr) {
                static std::atomic<uint64_t> calls{};
                const uint64_t sequence =
                    calls.fetch_add(1, std::memory_order_relaxed) + 1;
                if (sequence <= 32) {
                    std::fprintf(stderr,
                                 "AUDIO_HLE offsets seq=%llu voice=%08X "
                                 "format=%04X loop=%u start=%08X "
                                 "end=%08X data=%08X\n",
                                 static_cast<unsigned long long>(sequence),
                                 cpu.gpr[3], voice.format, voice.looping,
                                 voice.current_offset, voice.end_offset,
                                 voice.data);
                }
            }
            for (uint32_t offset = 0; offset < 0x14; offset += 2) {
                memory.write16(cpu.gpr[3] + 0x34 + offset,
                               memory.read16(offsets + offset, cpu.pc), cpu.pc);
            }
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXGetVoiceOffsets",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const auto& voice = ax_voice(cpu.gpr[3]);
            const uint32_t offsets = cpu.gpr[4];
            memory.write16(offsets, voice.format, cpu.pc);
            memory.write16(offsets + 2, voice.looping, cpu.pc);
            memory.write32(offsets + 4, ax_relative_offset(voice.loop_data, voice.loop_offset, voice.data, voice.format), cpu.pc);
            memory.write32(offsets + 8, ax_relative_offset(voice.end_data, voice.end_offset, voice.data, voice.format), cpu.pc);
            memory.write32(offsets + 0xC, ax_relative_offset(voice.sample_data, voice.current_offset, voice.data, voice.format), cpu.pc);
            memory.write32(offsets + 0x10, voice.data, cpu.pc);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXIsInit",
        [this](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = audio_initialized_;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetDeviceRemixMatrix",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const auto device = cpu.gpr[3], inputs = cpu.gpr[4], outputs = cpu.gpr[5];
            if (device >= kAxChannels.size() || !inputs || !outputs ||
                inputs > kAxChannels[device] || outputs > kAxChannels[device]) {
                cpu.gpr[3] = UINT32_MAX;
                return HleAction::return_to_lr;
            }
            const auto key = std::make_tuple(device, inputs, outputs);
            if (cpu.gpr[6]) {
                memory.validate_range(cpu.gpr[6], inputs * outputs * 4, cpu.pc, MemoryAccess::read);
                remix_matrices_[key] = cpu.gpr[6];
            } else {
                remix_matrices_.erase(key);
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXCheckVoiceOffsets",
        [](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t offsets = cpu.gpr[3];
            memory.validate_range(offsets, 0x14, cpu.pc, MemoryAccess::read);
            const uint16_t format = memory.read16(offsets, cpu.pc);
            const uint64_t base = memory.read32(offsets + 16, cpu.pc);
            // AX addresses samples within a single 512 MiB region. ADPCM
            // offsets are nibbles, PCM16 offsets count two-byte samples.
            const auto region = [&](uint32_t field) {
                const uint64_t n = memory.read32(offsets + field, cpu.pc);
                return (base + (format == 0 ? n / 2 : format == 10 ? n * 2 : n)) >> 29;
            };
            const auto current = region(12);
            cpu.gpr[3] = current < 8 && current == region(8) &&
                (!memory.read16(offsets + 2, cpu.pc) || current == region(4));
            return HleAction::return_to_lr;
        });
    // asa (Unity's FMOD-less AX path): running query, seek, voice cap (Cemu ax_voice).
    register_handler(
        "snd_core", "AXIsVoiceRunning",
        [this](CPUContext& cpu, GuestMemory&) {
            // A freed (unacquired) voice in the pool is simply not running (Cemu reads its state).
            const uint32_t address = cpu.gpr[3];
            const bool in_pool = address >= kAxVoiceBase &&
                                 address < kAxVoiceBase + ax_voices_.size() * kAxVoiceSize &&
                                 (address - kAxVoiceBase) % kAxVoiceSize == 0;
            if (in_pool && !ax_voices_[(address - kAxVoiceBase) / kAxVoiceSize].acquired) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            }
            cpu.gpr[3] = ax_voice(address).playing ? 1 : 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceCurrentOffset",
        [this](CPUContext& cpu, GuestMemory& memory) {
            auto& voice = ax_voice(cpu.gpr[3]);
            trace_audio_voice("current", cpu, voice);
            voice.current_offset = cpu.gpr[4];
            voice.sample_data = voice.data;
            memory.write32(cpu.gpr[3] + 0x40, cpu.gpr[4], cpu.pc);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetMaxVoices",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;  // the voice pool is fixed; any cap the title asks for fits it
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXGetVoiceCurrentOffsetEx",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto& voice = ax_voice(cpu.gpr[3]);
            cpu.gpr[3] = ax_relative_offset(voice.sample_data, voice.current_offset, cpu.gpr[4], voice.format);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXGetVoiceLoopCount",
        [this](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = ax_voice(cpu.gpr[3]).loop_count;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceEndOffsetEx",
        [this](CPUContext& cpu, GuestMemory& memory) {
            auto& voice = ax_voice(cpu.gpr[3]);
            trace_audio_voice("end-ex", cpu, voice);
            voice.end_offset = cpu.gpr[4];
            voice.end_data = cpu.gpr[5];
            memory.write32(cpu.gpr[3] + 0x3C, ax_relative_offset(voice.end_data, voice.end_offset, voice.data, voice.format), cpu.pc);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceEndOffset",
        [this](CPUContext& cpu, GuestMemory& memory) {
            trace_audio_voice("end", cpu, ax_voice(cpu.gpr[3]));
            auto& voice = ax_voice(cpu.gpr[3]);
            voice.end_offset = cpu.gpr[4];
            voice.end_data = voice.data;
            memory.write32(cpu.gpr[3] + 0x3C, cpu.gpr[4], cpu.pc);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceLoopOffsetEx",
        [this](CPUContext& cpu, GuestMemory& memory) {
            auto& voice = ax_voice(cpu.gpr[3]);
            trace_audio_voice("loop-ex", cpu, voice);
            voice.loop_offset = cpu.gpr[4];
            // The next block must not replace samples still playing now.
            voice.loop_data = cpu.gpr[5];
            memory.write32(cpu.gpr[3] + 0x38, ax_relative_offset(voice.loop_data, voice.loop_offset, voice.data, voice.format), cpu.pc);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceLoopOffset",
        [this](CPUContext& cpu, GuestMemory& memory) {
            trace_audio_voice("loop", cpu, ax_voice(cpu.gpr[3]));
            auto& voice = ax_voice(cpu.gpr[3]);
            voice.loop_offset = cpu.gpr[4];
            voice.loop_data = voice.data;
            memory.write32(cpu.gpr[3] + 0x38, cpu.gpr[4], cpu.pc);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceSamplesAddr",
        [this](CPUContext& cpu, GuestMemory& memory) {
            trace_audio_voice("samples", cpu, ax_voice(cpu.gpr[3]));
            auto& voice = ax_voice(cpu.gpr[3]);
            voice.data = cpu.gpr[4];
            memory.write32(cpu.gpr[3] + 0x38, ax_relative_offset(voice.loop_data, voice.loop_offset, voice.data, voice.format), cpu.pc);
            memory.write32(cpu.gpr[3] + 0x3C, ax_relative_offset(voice.end_data, voice.end_offset, voice.data, voice.format), cpu.pc);
            memory.write32(cpu.gpr[3] + 0x40, ax_relative_offset(voice.sample_data, voice.current_offset, voice.data, voice.format), cpu.pc);
            memory.write32(cpu.gpr[3] + 0x44, cpu.gpr[4], cpu.pc);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceVeDelta",
        [this](CPUContext& cpu, GuestMemory& memory) {
            ax_voice(cpu.gpr[3]).volume_delta =
                static_cast<int16_t>(cpu.gpr[4]);
            memory.write16(cpu.gpr[3] + 0x0A,
                           static_cast<uint16_t>(cpu.gpr[4]), cpu.pc);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceLoop",
        [this](CPUContext& cpu, GuestMemory& memory) {
            auto& voice = ax_voice(cpu.gpr[3]);
            voice.looping = cpu.gpr[4] != 0;
            memory.write16(cpu.gpr[3] + 0x36, voice.looping, cpu.pc);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceState",
        [this](CPUContext& cpu, GuestMemory& memory) {
            auto& voice = ax_voice(cpu.gpr[3]);
            if (NWII_CACHED_GETENV("NWIIU_AUDIO_TRACE") != nullptr &&
                cpu.gpr[4] != 0) {
                static std::atomic<uint64_t> calls{};
                const uint64_t sequence =
                    calls.fetch_add(1, std::memory_order_relaxed) + 1;
                if (sequence <= 64 || sequence % 120 == 0) {
                    std::fprintf(stderr,
                                 "AUDIO_HLE play seq=%llu voice=%08X "
                                 "format=%04X data=%08X offset=%08X "
                                 "end=%08X volume=%u mix=%04X/%04X\n",
                                 static_cast<unsigned long long>(sequence),
                                 cpu.gpr[3], voice.format, voice.data,
                                 voice.current_offset, voice.end_offset,
                                 voice.volume, voice.mix[0][0][0].volume[0], voice.mix[0][0][1].volume[0]);
                }
            }
            voice.playing = cpu.gpr[4] != 0;
            memory.write32(cpu.gpr[3] + 4, voice.playing, cpu.pc);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceType",
        [this](CPUContext& cpu, GuestMemory&) {
            ax_voice(cpu.gpr[3]).streaming = cpu.gpr[4] != 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoicePriority",
        [this](CPUContext& cpu, GuestMemory& memory) {
            ax_voice(cpu.gpr[3]);
            memory.write32(cpu.gpr[3] + 0x1C, cpu.gpr[4], cpu.pc);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceMixerSelect",
        [this](CPUContext& cpu, GuestMemory& memory) {
            ax_voice(cpu.gpr[3]);
            const uint32_t previous = memory.read32(cpu.gpr[3] + 0xC, cpu.pc);
            memory.write32(cpu.gpr[3] + 0xC, cpu.gpr[4], cpu.pc);
            cpu.gpr[3] = previous;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceDeviceMix",
        [this](CPUContext& cpu, GuestMemory& memory) {
            auto& voice = ax_voice(cpu.gpr[3]);
            const uint32_t device = cpu.gpr[4], id = cpu.gpr[5];
            const bool apply_mix = ax_valid_device(device, id) && cpu.gpr[6] != 0;
            if (apply_mix) {
                memory.validate_range(cpu.gpr[6], kAxChannels[device] * 16,
                                      cpu.pc, MemoryAccess::read);
                for (uint32_t channel = 0; channel < kAxChannels[device]; ++channel) {
                    auto& mix = voice.mix[device][id][channel];
                    for (uint32_t bus = 0; bus < 4; ++bus) {
                        const uint32_t at = cpu.gpr[6] + channel * 16 + bus * 4;
                        mix.volume[bus] = memory.read16(at, cpu.pc);
                        mix.delta[bus] = static_cast<int16_t>(memory.read16(at + 2, cpu.pc));
                    }
                }
            }
            if (NWII_CACHED_GETENV("NWIIU_AUDIO_TRACE") != nullptr) {
                static std::atomic<uint64_t> calls{};
                const uint64_t sequence =
                    calls.fetch_add(1, std::memory_order_relaxed) + 1;
                if (sequence <= 64) {
                    std::fprintf(stderr,
                                 "AUDIO_HLE device_mix seq=%llu voice=%08X "
                                 "device=%08X bus=%08X ptr=%08X applied=%u "
                                 "mix=%04X/%04X\n",
                                 static_cast<unsigned long long>(sequence),
                                 cpu.gpr[3], cpu.gpr[4], cpu.gpr[5], cpu.gpr[6],
                                 apply_mix ? 1u : 0u, voice.mix[0][0][0].volume[0], voice.mix[0][0][1].volume[0]);
                    if (NWII_CACHED_GETENV("NWIIU_MUSIC_TRACE") != nullptr &&
                        cpu.gpr[6] != 0) {
                        std::fprintf(stderr, "MUSIC-ROUTE voice=%08X lr=%08X words=",
                                     cpu.gpr[3], cpu.lr);
                        const uint32_t channels = cpu.gpr[4] == 0 ? 6u :
                                                  cpu.gpr[4] == 1 ? 4u : 1u;
                        for (uint32_t word = 0; word < std::min(channels, 3u) * 8; ++word) {
                            std::fprintf(stderr, "%s%04X", word == 0 ? "" : "/",
                                         memory.read16(cpu.gpr[6] + word * 2, cpu.pc));
                        }
                        std::fprintf(stderr, "\n");
                    }
                }
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceVe",
        [this](CPUContext& cpu, GuestMemory& memory) {
            auto& voice = ax_voice(cpu.gpr[3]);
            voice.volume = memory.read16(cpu.gpr[4], cpu.pc);
            voice.volume_delta =
                static_cast<int16_t>(memory.read16(cpu.gpr[4] + 2, cpu.pc));
            memory.write32(cpu.gpr[3] + 8, voice.volume, cpu.pc);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceSrc",
        [this](CPUContext& cpu, GuestMemory& memory) {
            ax_voice(cpu.gpr[3]).ratio = memory.read32(cpu.gpr[4], cpu.pc);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceSrcRatio",
        [this](CPUContext& cpu, GuestMemory&) {
            const double ratio = std::bit_cast<double>(cpu.fpr[1][0]);
            if (ratio < 0.0) {
                cpu.gpr[3] = static_cast<uint32_t>(-1);
                return HleAction::return_to_lr;
            }
            ax_voice(cpu.gpr[3]).ratio = static_cast<uint32_t>(
                std::min<double>(ratio * 65536.0, UINT32_MAX));
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceAdpcm",
        [this](CPUContext& cpu, GuestMemory& memory) {
            auto& voice = ax_voice(cpu.gpr[3]);
            for (uint32_t index = 0; index < voice.coefficients.size();
                 ++index) {
                voice.coefficients[index] = static_cast<int16_t>(
                    memory.read16(cpu.gpr[4] + index * 2, cpu.pc));
            }
            voice.pred_scale = memory.read16(cpu.gpr[4] + 0x22, cpu.pc);
            voice.previous[0] = static_cast<int16_t>(
                memory.read16(cpu.gpr[4] + 0x24, cpu.pc));
            voice.previous[1] = static_cast<int16_t>(
                memory.read16(cpu.gpr[4] + 0x26, cpu.pc));
            ax_decode_reset_[static_cast<size_t>(&voice - ax_voices_.data())] = true;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetVoiceAdpcmLoop",
        [this](CPUContext& cpu, GuestMemory& memory) {
            auto& voice = ax_voice(cpu.gpr[3]);
            voice.loop_pred_scale = memory.read16(cpu.gpr[4], cpu.pc);
            voice.loop_previous[0] = static_cast<int16_t>(
                memory.read16(cpu.gpr[4] + 2, cpu.pc));
            voice.loop_previous[1] = static_cast<int16_t>(
                memory.read16(cpu.gpr[4] + 4, cpu.pc));
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXRegisterDeviceFinalMixCallback",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t device = cpu.gpr[3];
            const uint32_t callback = cpu.gpr[4];
            if (device >= final_mix_callbacks_.size()) {
                throw GuestFault("invalid AX device", device, 4, cpu.pc,
                                 MemoryAccess::read);
            }
            if (callback != 0) {
                if ((callback & 3) != 0) {
                    throw GuestFault("invalid AX callback", callback, 4,
                                     cpu.pc, MemoryAccess::execute);
                }
                memory.validate(callback, 4, cpu.pc, MemoryAccess::execute);
            }
            const uint32_t data = kAxFinalMixData[device];
            const uint16_t channels = kAxChannels[device];
            const uint16_t devices = kAxDevices[device];
            memory.write32(data, data + 0x10, cpu.pc);
            memory.write16(data + 4, channels, cpu.pc);
            memory.write16(data + 6, kAxSamples, cpu.pc);
            memory.write16(data + 8, devices, cpu.pc);
            memory.write16(data + 10, channels, cpu.pc);
            for (uint32_t slot = 0; slot < channels * devices; ++slot) {
                const uint32_t samples =
                    data + kAxSamplesOffset + slot * kAxSampleStride;
                memory.write32(data + 0x10 + slot * 4, samples, cpu.pc);
                for (uint32_t index = 0; index < kAxSamples; ++index) {
                    memory.write32(samples + index * 4, 0, cpu.pc);
                }
            }
            final_mix_callbacks_[device] = callback;
            if (machine_ != nullptr) {
                machine_->queue_callback(callback, data);
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXRegisterAppFrameCallback",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t callback = cpu.gpr[3];
            if (callback == 0) {
                cpu.gpr[3] = static_cast<uint32_t>(-17);
                return HleAction::return_to_lr;
            }
            if ((callback & 3) != 0) {
                throw GuestFault("invalid AX callback", callback, 4,
                                 cpu.pc, MemoryAccess::execute);
            }
            memory.validate(callback, 4, cpu.pc, MemoryAccess::execute);
            const auto free = std::find(app_frame_callbacks_.begin(),
                                        app_frame_callbacks_.end(), 0);
            if (free == app_frame_callbacks_.end()) {
                cpu.gpr[3] = static_cast<uint32_t>(-15);
                return HleAction::return_to_lr;
            }
            // Cemu ax_ist.cpp keeps 64 independent app registrations. A movie
            // callback must not replace the sound engine's existing callback.
            app_frame_cores_[free - app_frame_callbacks_.begin()] =
                machine_ ? machine_->frame_registration_core() : 3;
            *free = callback;
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    // The host mixer has no emulated DSP cycle budget. Guest DSP overload
    // and load-shedding events are distinct from host output underruns.
    register_handler(
        "snd_core", "AXRegisterExceedCallback",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t callback = cpu.gpr[3];
            if (callback & 3u)
                throw GuestFault("unaligned AX exceed callback", callback, 4,
                                 cpu.pc, MemoryAccess::execute);
            if (callback) memory.validate(callback, 4, cpu.pc, MemoryAccess::execute);
            exceed_callback_ = callback;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXGetDroppedVoiceCount",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXGetDspLoad",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.fpr[1][0] = 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXGetNumVoices",
        [this](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = static_cast<uint32_t>(std::count_if(
                ax_voices_.begin(), ax_voices_.end(),
                [](const auto& voice) { return voice.acquired && voice.playing; }));
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXRegisterFrameCallback",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t callback = cpu.gpr[3];
            if (callback != 0) {
                if ((callback & 3) != 0) {
                    throw GuestFault("invalid AX frame callback", callback,
                                     4, cpu.pc, MemoryAccess::execute);
                }
                memory.validate(callback, 4, cpu.pc,
                                MemoryAccess::execute);
            }
            frame_core_ = machine_ ? machine_->frame_registration_core() : 3;
            cpu.gpr[3] = std::exchange(frame_callback_, callback);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXRegisterAuxCallback",
        [this](CPUContext& cpu, GuestMemory& memory) {
            if (!ax_valid_device(cpu.gpr[3], cpu.gpr[4]) || cpu.gpr[5] >= 3) {
                cpu.gpr[3] = static_cast<uint32_t>(-1);
                return HleAction::return_to_lr;
            }
            if (cpu.gpr[6] != 0) {
                memory.validate(cpu.gpr[6], 4, cpu.pc, MemoryAccess::execute);
            }
            const auto key =
                std::make_tuple(cpu.gpr[3], cpu.gpr[4], cpu.gpr[5]);
            if (cpu.gpr[6] == 0) {
                aux_callbacks_.erase(key);
            } else {
                aux_callbacks_[key] = {cpu.gpr[6], cpu.gpr[7]};
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetAuxReturnVolume",
        [this](CPUContext& cpu, GuestMemory&) {
            if (!ax_valid_device(cpu.gpr[3], cpu.gpr[4]) || cpu.gpr[5] >= 3) {
                cpu.gpr[3] = static_cast<uint32_t>(-1);
            } else {
                aux_return_volume_[ax_slot(cpu.gpr[3], cpu.gpr[4])][cpu.gpr[5]] =
                    static_cast<uint16_t>(cpu.gpr[6]);
                cpu.gpr[3] = 0;
            }
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXGetAuxCallback",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const auto callback = aux_callbacks_.find(
                std::make_tuple(cpu.gpr[3], cpu.gpr[4], cpu.gpr[5]));
            if (cpu.gpr[6] != 0) {
                memory.write32(cpu.gpr[6],
                               callback == aux_callbacks_.end()
                                   ? 0
                                   : callback->second.first,
                               cpu.pc);
            }
            if (cpu.gpr[7] != 0) {
                memory.write32(cpu.gpr[7],
                               callback == aux_callbacks_.end()
                                   ? 0
                                   : callback->second.second,
                               cpu.pc);
            }
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXUserBegin",
        [this](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = static_cast<uint32_t>(audio_protect_depth_++);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXUserEnd",
        [this](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = static_cast<uint32_t>(audio_protect_depth_--);
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXUserIsProtected",
        [this](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = audio_protect_depth_ > 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXGetDeviceFinalMixCallback",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t device = cpu.gpr[3];
            if (device >= final_mix_callbacks_.size()) {
                throw GuestFault("invalid AX device", device, 4, cpu.pc,
                                 MemoryAccess::read);
            }
            if (cpu.gpr[4] != 0) {
                memory.write32(cpu.gpr[4], final_mix_callbacks_[device],
                               cpu.pc);
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXDeregisterAppFrameCallback",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t callback = cpu.gpr[3];
            if (callback == 0) {
                cpu.gpr[3] = static_cast<uint32_t>(-17);
                return HleAction::return_to_lr;
            }
            const auto registered = std::find(app_frame_callbacks_.begin(),
                                              app_frame_callbacks_.end(), callback);
            if (registered == app_frame_callbacks_.end()) {
                cpu.gpr[3] = static_cast<uint32_t>(-16);
                return HleAction::return_to_lr;
            }
            *registered = 0;
            if (machine_ != nullptr &&
                std::find(app_frame_callbacks_.begin(), app_frame_callbacks_.end(),
                          callback) == app_frame_callbacks_.end() &&
                frame_callback_ != callback) {
                machine_->cancel_pending_callbacks(callback);
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetDRCVSMode",
        [this](CPUContext& cpu, GuestMemory&) {
            drcvs_mode_ = cpu.gpr[3];
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXGetDRCVSMode",
        [this](CPUContext& cpu, GuestMemory& memory) {
            if (cpu.gpr[3] != 0) {
                memory.write32(cpu.gpr[3], drcvs_mode_, cpu.pc);
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    const char* const audio_success[] = {
        "AXSetDefaultMixerSelect", "AXSetDeviceLinearUpsampler",
        "AXSetDeviceCompressor",
        "AXSetDRCVSLC",
        "AXSetDRCVSDownmixBalance", "AXSetDRCVSLimiter",
        "AXSetDRCVSLimiterThreshold", "AXSetDRCVSOutputGain",
        "AXSetDRCVSSpeakerPosition", "AXSetDRCVSSurroundDepth",
        "AXSetDRCVSSurroundLevelGain", "AXGetSwapProfile",
        "DRCVS_Process", "DRCVS_SetOutputMode"};
    for (const char* symbol : audio_success) {
        register_handler("snd_core", symbol,
                         [](CPUContext& cpu, GuestMemory&) {
                             cpu.gpr[3] = 0;
                             return HleAction::return_to_lr;
                         });
    }
    register_handler(
        "snd_core", "AXSetDeviceVolume",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto type = cpu.gpr[3], id = cpu.gpr[4];
            const auto volume = static_cast<uint16_t>(cpu.gpr[5]);
            if (!ax_valid_device(type, id) || volume > 0x8000) {
                cpu.gpr[3] = UINT32_MAX;
            } else {
                device_volume_[ax_slot(type, id)] = volume;
                cpu.gpr[3] = 0;
            }
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXSetDeviceUpsampleStage",
        [this](CPUContext& cpu, GuestMemory&) {
            device_upsample_stages_[cpu.gpr[3]] = cpu.gpr[4];
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler(
        "snd_core", "AXGetDeviceUpsampleStage",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t device = cpu.gpr[3];
            if (cpu.gpr[4] != 0) {
                const auto stage = device_upsample_stages_.find(device);
                memory.write32(cpu.gpr[4],
                               stage == device_upsample_stages_.end()
                                   ? 0
                                   : stage->second,
                               cpu.pc);
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    const char* const audio_void[] = {
        "AXComputeLpfCoefs", "AXDecodeAdpcmData", "AXRmtAdvancePtr",
        "AXSetVoiceBiquad", "AXSetVoiceBiquadCoefs", "AXSetVoiceLpf",
        "AXSetVoiceLpfCoefs", "AXSetVoiceRmtIIR",
        "AXSetVoiceRmtIIRCoefs", "AXSetVoiceRmtOn",
        "AXSetVoiceSrcType"};
    for (const char* symbol : audio_void) {
        register_handler(
            "snd_core", symbol,
            [](CPUContext&, GuestMemory&) {
                return HleAction::return_to_lr;
            });
    }
    for (const char* symbol :
         {"AXRmtGetSamples", "AXRmtGetSamplesLeft"}) {
        register_handler(
            "snd_core", symbol,
            [](CPUContext& cpu, GuestMemory&) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            });
    }
    const char* const audio_zero_output[] = {"AXGetDeviceMode"};
    for (const char* symbol : audio_zero_output) {
        register_handler(
            "snd_core", symbol,
            [](CPUContext& cpu, GuestMemory& memory) {
                if (cpu.gpr[4] != 0) {
                    memory.write32(cpu.gpr[4], 0, cpu.pc);
                }
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            });
    }
    register_handler(
        "vpad", "VPADRead",
        [this](CPUContext& cpu, GuestMemory& memory) {
            constexpr uint32_t kVpadStatusSize = 0xAC;
            const uint32_t channel = cpu.gpr[3];
            const bool script_only =
                pad_script_only_value(NWII_CACHED_GETENV("NWIIU_PAD_SCRIPT_ONLY"));
            VpadInput host;
            if (channel == 0 && !script_only && cpu.gpr[5] != 0) {
                host = host_pad_sample();  // lock-free: main sample + fast pad thread
            }
            uint32_t samples = 0;
            uint32_t error = 0xFFFFFFFF;
            if (cpu.gpr[5] != 0) {
                if (cpu.gpr[3] < 2) {
                    memory.validate_range(cpu.gpr[4], kVpadStatusSize, cpu.pc,
                                          MemoryAccess::write);
                    for (uint32_t offset = 0; offset < kVpadStatusSize;
                         ++offset) {
                        memory.write8(cpu.gpr[4] + offset, 0, cpu.pc);
                    }
                    if (cpu.gpr[3] == 0) {
                        // pad 0 is always connected (Cemu VPADRead);
                        // NWIIU_PAD_SCRIPT adds scripted presses by swap.
                        const uint32_t input_swap = gx2_.state().swap_count;
                        padscore_.kpad_pro_tick();  // NWIIU_KPAD_PRO reconnect on a button
                        padscore_.players_tick();  // macyoshi2p NWIIU_PLAYERS connect callbacks
                        // tphdgfx NWIIU_KPAD_PRO=1: the host pad and the pad
                        // script drive the Pro Controller (KPAD channel 0); once
                        // the game reads it (it polls KPAD only from its
                        // Controller Selection on) the GamePad stays connected
                        // with no buttons / sticks. Before that both get the input
                        // (title screen START).
                        const bool pro_only = kpad_pro_mode() == kpad_pro::Mode::pro &&
                                              padscore_.state().kpad_pro_samples != 0;
                        const uint32_t scripted = pro_only ? 0u : scripted_pad_buttons(input_swap);
                        // nxinput: NWIIU_PAD_MIN_READS=n: every host press is held for >= n reads
                        // (taps shorter than a frame are caught by the pad thread's edge accumulator).
                        static const unsigned min_reads = [] {
                            const char* v = NWII_CACHED_GETENV("NWIIU_PAD_MIN_READS");
                            const unsigned n = v ? static_cast<unsigned>(std::strtoul(v, nullptr, 10)) : 0u;
                            if (n != 0) std::fprintf(stderr, "PAD-MIN-READS n=%u (press stretch on)\n", n);
                            return n;
                        }();
                        const uint32_t downs = (min_reads != 0 && fast_pad_downs_ != nullptr && !script_only)
                            ? fast_pad_downs_->exchange(0, std::memory_order_acquire) : 0u;
                        // nxlatch: NWIIU_PAD_LATCH_FRAMES=n: every press edge is a queued press held for >= n
                        // whole game frames (swap count) then released for one; replaces the read-counting stretch.
                        static const unsigned latch_frames = [] {
                            const char* v = NWII_CACHED_GETENV("NWIIU_PAD_LATCH_FRAMES");
                            const unsigned n = v ? static_cast<unsigned>(std::strtoul(v, nullptr, 10)) : 0u;
                            if (n != 0) std::fprintf(stderr, "PAD-LATCH-FRAMES n=%u (frame press latch on)\n", n);
                            return n;
                        }();
                        uint32_t host_buttons;
                        if (latch_frames != 0 && !pro_only) {
                            uint8_t counts[32];
                            const bool have_counts = fast_pad_down_counts_ != nullptr && !script_only;
                            if (have_counts) {
                                for (int i = 0; i < 32; ++i)
                                    counts[i] = fast_pad_down_counts_[i].exchange(0, std::memory_order_acquire);
                            }
                            host_buttons = script_only ? 0u
                                : frame_latch_.apply(host.buttons, have_counts ? counts : nullptr, input_swap,
                                                     latch_frames);
                        } else {
                            host_buttons =
                                pro_only ? 0u : press_stretch_.apply(host.buttons, downs, min_reads);
                        }
                        uint32_t held = host_buttons | scripted;
                        // asa-look: the GamePad panel pop-up's held button (NWIIU_PAD_POPUP; off: unchanged). With the
                        // pointer word (input-lib2) the hold and the pointer run together below, once the sticks
                        // and the touch are known.
                        const bool pointer_word = pad_pointer_enabled();
                        if (!pointer_word) held = apply_pad_popup(held, 0);  // 0: the clock read under the lock
                        // (input-lib2: the touch is chosen before the sticks, so the pointer sees it; unchanged)
                        const bool pointer_sample = !script_only && next_vpad_touch();
                        if (pointer_sample) {
                            if (vpad_touch_.arrival_us != 0) {
                                const auto read_us = std::chrono::duration_cast<
                                    std::chrono::microseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch()).count();
                                std::fprintf(stderr, "DRC-TOUCH-READ swap=%u down=%u motion=%u "
                                                     "raw=%u,%u arrival_us=%llu read_us=%lld\n",
                                             input_swap, unsigned(vpad_touch_.down),
                                             unsigned(vpad_touch_.motion), unsigned(vpad_touch_.x),
                                             unsigned(vpad_touch_.y),
                                             static_cast<unsigned long long>(vpad_touch_.arrival_us),
                                             static_cast<long long>(read_us));
                            }
                        }
                        // Preserve every captured mouse press, motion and release.
                        // Use hardware touch when the pointer is idle.
                        VpadTouch touch;
                        if (!script_only) {
                            if (pointer_sample || vpad_touch_.down) {
                                touch = vpad_touch_;
                                vpad_dsu_touch_ = {};
                            } else if (host.touch.down) {
                                vpad_dsu_touch_ = host.touch;
                                touch = {host.touch.x, host.touch.y, true};
                            } else if (vpad_dsu_touch_.down) {
                                // Release at the last hardware position, including on disconnect.
                                touch = {vpad_dsu_touch_.x, vpad_dsu_touch_.y, false};
                                vpad_dsu_touch_ = {};
                            } else {
                                touch = vpad_touch_;
                            }
                        }
                        // wwhd3: scripted GamePad touch (pad script TOUCH:x:y) wins
                        // while held (also under NWIIU_PAD_SCRIPT_ONLY); released
                        // (down=0) once its frames end.
                        if (float tx = 0.f, ty = 0.f;
                            scripted_pad().touch_point(input_swap, tx, ty)) {
                            uint16_t rx = 0, ry = 0;
                            PadScript::touch_raw(tx, ty, rx, ry);
                            touch = VpadTouch{rx, ry, true, false, 0};
                        }
                        {
                            // VPADStatus lStick +0x0C/+0x10, rStick +0x14/+0x18 (floats)
                            float lx = host.sticks[0];
                            float ly = host.sticks[1];
                            float rx = host.sticks[2];
                            float ry = host.sticks[3];
                            const uint32_t mask = scripted_pad().mask(gx2_.state().swap_count);
                            float slx, sly, srx, sry;
                            PadScript::sticks(mask, slx, sly, srx, sry);
                            if (mask & (PadScript::kLSU | PadScript::kLSD |
                                        PadScript::kLSL | PadScript::kLSR)) {
                                lx = slx; ly = sly;
                            }
                            if (mask & (PadScript::kRSU | PadScript::kRSD |
                                        PadScript::kRSL | PadScript::kRSR)) {
                                rx = srx; ry = sry;
                            }
                            scripted_pad().left_stick(gx2_.state().swap_count, lx, ly);
                            if (pro_only) {
                                lx = ly = rx = ry = 0.0f;
                            }
                            if (pointer_word) {
                                // input-lib2: the pop-up's hold + the pointer (cursor, A = touch, B = back) in one
                                // poll; the touch the guest gets comes back in `touch`
                                PadPointerIo io;
                                io.buttons = held, io.rx = rx, io.ry = ry, io.panel = !pro_only;
                                io.touch_x = touch.x, io.touch_y = touch.y, io.touch_down = touch.down;
                                apply_pad_pointer(io, 0);
                                held = io.buttons, rx = io.rx, ry = io.ry;
                                touch.x = io.touch_x, touch.y = io.touch_y, touch.down = io.touch_down;
                            }
                            // nu-pad: stick-emulation hold bits (+ opt-in d-pad) from the
                            // final stick values (host pad, fast pad, script, keyboard).
                            held |= stick_hold_bits(lx, ly, rx, ry);
                            const float axes[4] = {lx, ly, rx, ry};
                            if (NWII_CACHED_GETENV("NWIIU_PAD_EVENT_TRACE") != nullptr) {
                                static std::array<float, 4> previous_axes{};
                                static uint32_t previous_buttons{}, events{};
                                if (held != previous_buttons ||
                                    !std::equal(std::begin(axes), std::end(axes),
                                                previous_axes.begin())) {
                                    if (events++ < 512) {
                                        std::fprintf(stderr,
                                            "PAD-EVENT swap=%llu thread=%08X lr=%08X "
                                            "held=%08X lx=%.2f ly=%.2f rx=%.2f ry=%.2f\n",
                                            static_cast<unsigned long long>(gx2_.state().swap_count),
                                            machine_ == nullptr ? 0 : machine_->current_thread_address(),
                                            cpu.lr, held, lx, ly, rx, ry);
                                    }
                                    previous_buttons = held;
                                    std::copy(std::begin(axes), std::end(axes), previous_axes.begin());
                                }
                            }
                            for (uint32_t i = 0; i < 4; ++i) {
                                uint32_t bits;
                                std::memcpy(&bits, &axes[i], 4);
                                memory.write32(cpu.gpr[4] + 0x0C + 4 * i, bits, cpu.pc);
                            }
                        }
                        uint32_t reported = held;
                        const auto [delay, pulse] = padscore_.vpad_repeat(channel);
                        if (held && pulse > 0 && std::isfinite(pulse) && std::isfinite(delay)) {
                            const double now = std::chrono::duration<double>(
                                std::chrono::steady_clock::now().time_since_epoch()).count();
                            if (held != vpad_last_buttons_ || !vpad_repeat_at_) {
                                vpad_repeat_at_ = now + std::max(0.f, delay);
                            } else if (now >= vpad_repeat_at_) {
                                reported |= 0x80000000u; // repeat is hold-only
                                vpad_repeat_at_ = now + pulse;
                            }
                        } else {
                            vpad_repeat_at_ = 0;
                        }
                        memory.write32(cpu.gpr[4], reported, cpu.pc);
                        pad_stats::on_vpad(held, held & ~vpad_last_buttons_);  // nxinput
                        pad_stats::set_swap(input_swap);
                        memory.write32(cpu.gpr[4] + 4,
                                       held & ~vpad_last_buttons_, cpu.pc);
                        memory.write32(cpu.gpr[4] + 8,
                                       vpad_last_buttons_ & ~held, cpu.pc);
                        auto direction = padscore_.vpad_direction_for_read(channel);
                        PadScript::Motion motion;
                        if (script_only && !pro_only && scripted_pad().motion(input_swap, motion)) {
                            host.acceleration = motion.gravity;
                            host.gyro = motion.gyro;
                            memory.write32(cpu.gpr[4] + 0x28, std::bit_cast<uint32_t>(1.f), cpu.pc);
                            for (uint32_t i = 0; i < 3; ++i) {
                                memory.write32(cpu.gpr[4] + 0x44 + 4 * i,
                                               std::bit_cast<uint32_t>(motion.angle[i]), cpu.pc);
                                direction.axes[i] = {motion.axes[3*i], motion.axes[3*i + 1],
                                                     motion.axes[3*i + 2]};
                            }
                        }
                        for (uint32_t i = 0; i < 3; ++i) {
                            uint32_t acceleration, gyro;
                            std::memcpy(&acceleration, &host.acceleration[i], sizeof(acceleration));
                            std::memcpy(&gyro, &host.gyro[i], sizeof(gyro));
                            memory.write32(cpu.gpr[4] + 0x1C + 4 * i, acceleration, cpu.pc);
                            memory.write32(cpu.gpr[4] + 0x38 + 4 * i, gyro, cpu.pc);
                        }
                        // The normal and two filtered slots share one sample.
                        for (const uint32_t offset : {0x52u, 0x5Au, 0x62u}) {
                            if (touch.x != 0 || touch.y != 0 || touch.down) {
                                memory.write16(cpu.gpr[4] + offset, touch.x, cpu.pc);
                                memory.write16(cpu.gpr[4] + offset + 2, touch.y, cpu.pc);
                                memory.write16(cpu.gpr[4] + offset + 4, touch.down ? 1 : 0, cpu.pc);
                            }
                            memory.write16(cpu.gpr[4] + offset + 6, touch.down ? 0 : 3, cpu.pc);
                        }
                        cafe_input::write_direction(
                            memory, cpu.gpr[4] + 0x6C,
                            direction, cpu.pc);
                        memory.write8(cpu.gpr[4] + 0xA1, 0xC0, cpu.pc);
                        if (NWII_CACHED_GETENV("NWIIU_PAD_TRACE") != nullptr) {
                            static uint32_t last_swap = ~0u, calls = 0;
                            const uint32_t sw = gx2_.state().swap_count;
                            if (sw != last_swap) {
                                if (last_swap != ~0u && (last_swap % 20) == 0)
                                    std::fprintf(stderr, "PADCALLS swap=%u calls=%u count=%u\n",
                                                 last_swap, calls, cpu.gpr[5]);
                                last_swap = sw; calls = 0;
                            }
                            ++calls;
                        }
                        if (NWII_CACHED_GETENV("NWIIU_PAD_TRACE") != nullptr) {
                            static uint32_t previous_host = ~0u;
                            static uint32_t previous_script = ~0u;
                            if (host_buttons != previous_host ||
                                scripted != previous_script) {
                                std::fprintf(stderr,
                                             "PAD state=%08X host=%08X "
                                             "script=%08X swap=%u lr=%08X\n",
                                             held, host_buttons, scripted,
                                             input_swap, cpu.lr);
                                previous_host = host_buttons;
                                previous_script = scripted;
                            }
                        }
                        vpad_last_buttons_ = held;
                        samples = 1;
                        error = 0;
                    } else {
                        error = 0xFFFFFFFE;
                    }
                } else {
                    error = 0xFFFFFFFE;
                }
            }
            if (cpu.gpr[6] != 0) {
                memory.write32(cpu.gpr[6], error, cpu.pc);
            }
            cpu.gpr[3] = samples;
            static uint32_t vpad_trace_count = 0;
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
                vpad_trace_count++ < 32) {
                std::fprintf(stderr,
                             "VPAD_READ caller=%08X channel=%u buttons=%08X "
                             "connected=%u samples=%u error=%08X\n",
                             cpu.lr, channel, host.buttons,
                             unsigned(channel == 0), samples, error);
            }
            if (channel == 0 && machine_ != nullptr && shadow::enabled_in(NWII_CACHED_GETENV("NWIIU_SHADOW_PLAYERS"))) {
                if (panel_frame(cpu, memory, *machine_, padscore_, this, vpad_last_buttons_)) return HleAction::reschedule;
                if (shadow_frame(cpu, memory, *machine_, padscore_, this, gx2_.state().swap_count, vpad_last_buttons_)) return HleAction::reschedule;
                if (label_frame(cpu, memory, *machine_, padscore_, this)) return HleAction::reschedule;
            }
            return HleAction::return_to_lr;
        });
    // No network clock is synchronized in this offline runtime. Report an
    // invalid sample rather than presenting the guest uptime as network time.
    register_handler(
        "nn_acp", "ACPGetNetworkTime",
        [](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t out = cpu.gpr[3], valid = cpu.gpr[4];
            memory.validate_range(out, 8, cpu.pc, MemoryAccess::write);
            memory.validate_range(valid, 4, cpu.pc, MemoryAccess::write);
            memory.write64(out, 0, cpu.pc);
            memory.write32(valid, 0, cpu.pc);
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    // The offline host owns no guest UDS library globals. Its static
    // initializer has no work, and actual wireless APIs remain independent.
    register_handler("nn_uds", "__sti___11_uds_Api_cpp_f5d9abb2",
        [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    for (const char* symbol : {"Initialize__Q2_2nn2acFv",
                               "Connect__Q2_2nn2acFv",
                               "Finalize__Q2_2nn2acFv",
                               "Close__Q2_2nn2acFv"}) {
        register_handler(
            "nn_ac", symbol,
            [](CPUContext& cpu, GuestMemory&) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            });
    }
    register_handler(
        "nn_ac", "GetLastErrorCode__Q2_2nn2acFPUi",
        [](CPUContext& cpu, GuestMemory& memory) {
            if (cpu.gpr[3] != 0) {
                memory.write32(cpu.gpr[3], UINT32_MAX, cpu.pc);
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    // Initializing the friends library is independent of a network login.
    // The local profile has no cached friends and receives no notifications.
    struct FriendsState {
        bool initialized{};
        uint32_t mask{}, callback{}, context{};
    };
    const auto friends = std::make_shared<FriendsState>();
    constexpr uint32_t not_initialized = 0xC0C00580u;
    constexpr uint32_t invalid_argument = 0xC0C00680u;
    // The offline profile has no synchronized network clock. Reject the
    // request synchronously, without queueing a completion for a failed call.
    register_handler("nn_fp", "LoginAsync__Q2_2nn2fpFPFQ2_2nn6ResultPv_vPv",
        [friends](CPUContext& cpu, GuestMemory&) {
            constexpr uint32_t network_clock_invalid = 0xC0C00780u;
            cpu.gpr[3] = friends->initialized ? network_clock_invalid : not_initialized;
            return HleAction::return_to_lr;
        });
    register_handler("nn_fp", "Initialize__Q2_2nn2fpFv",
        [friends](CPUContext& cpu, GuestMemory&) {
            friends->initialized = true;
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler("nn_fp", "Finalize__Q2_2nn2fpFv",
        [friends](CPUContext& cpu, GuestMemory&) {
            *friends = {};
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler("nn_fp", "IsInitialized__Q2_2nn2fpFv",
        [friends](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = friends->initialized;
            return HleAction::return_to_lr;
        });
    register_handler("nn_fp", "IsOnline__Q2_2nn2fpFv",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler("nn_fp", "GetFriendList__Q2_2nn2fpFPUiT1UiT3",
        [friends](CPUContext& cpu, GuestMemory& memory) {
            if (!friends->initialized) cpu.gpr[3] = not_initialized;
            else if (!cpu.gpr[4]) cpu.gpr[3] = invalid_argument;
            else {
                memory.write32(cpu.gpr[4], 0, cpu.pc);
                cpu.gpr[3] = 0;
            }
            return HleAction::return_to_lr;
        });
    register_handler("nn_fp",
        "SetNotificationHandler__Q2_2nn2fpFUiPFQ3_2nn2fp16NotificationTypeUiPv_vPv",
        [friends](CPUContext& cpu, GuestMemory& memory) {
            if (!friends->initialized) cpu.gpr[3] = not_initialized;
            else {
                if (cpu.gpr[4]) memory.validate(cpu.gpr[4], 4, cpu.pc, MemoryAccess::execute);
                friends->mask = cpu.gpr[3];
                friends->callback = cpu.gpr[4];
                friends->context = cpu.gpr[5];
                cpu.gpr[3] = 0;
            }
            return HleAction::return_to_lr;
        });
    // Keep the guest's resolver hooks local. The offline runtime does not
    // perform name lookups, so it never needs to allocate resolver work RAM.
    register_handler(
        "nsysnet", "set_resolver_allocator",
        [hooks = std::array<uint32_t, 2>{}](CPUContext& cpu, GuestMemory& memory) mutable {
            const std::array<uint32_t, 2> pair{cpu.gpr[3], cpu.gpr[4]};
            for (const uint32_t fn : pair) {
                if (!fn || (fn & 3u)) {
                    cpu.gpr[3] = UINT32_MAX;
                    return HleAction::return_to_lr;
                }
                memory.validate(fn, 4, cpu.pc, MemoryAccess::execute);
            }
            hooks = pair;
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    for (const char* symbol : {"socket_lib_init", "socket_lib_finish",
                               "NSSLInit", "NSSLFinish"}) {
        register_handler(
            "nsysnet", symbol,
            [](CPUContext& cpu, GuestMemory&) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            });
    }
    for (const char* symbol : {"curl_global_init_mem",
                               "curl_global_cleanup"}) {
        register_handler(
            "nlibcurl", symbol,
            [](CPUContext& cpu, GuestMemory&) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            });
    }
    // asa: VPADGetTPCalibratedPointEx(chan, resolution, out, in): as VPADGetTPCalibratedPoint, scaled to
    // the requested resolution (0 = 1920x1080, 1 = 1280x720, 2 = 854x480; others 1280x720) with the
    // same raw-space convention as the GamePad display (raw 0..4095, y up).
    register_handler(
        "vpad", "VPADGetTPCalibratedPointEx",
        [](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t output = cpu.gpr[5];
            const uint32_t input = cpu.gpr[6];
            const auto [width, height] = cpu.gpr[4] == 0 ? std::pair{1920.0f, 1080.0f}
                                       : cpu.gpr[4] == 2 ? std::pair{854.0f, 480.0f}
                                                         : std::pair{1280.0f, 720.0f};
            memory.validate_range(output, 8, cpu.pc, MemoryAccess::write);
            memory.validate_range(input, 8, cpu.pc, MemoryAccess::read);
            const uint16_t x = memory.read16(input, cpu.pc);
            const uint16_t y = memory.read16(input + 2, cpu.pc);
            const uint16_t touched = memory.read16(input + 4, cpu.pc);
            const uint16_t validity = memory.read16(input + 6, cpu.pc);
            const auto clamp = [](float v, float dim) {
                return static_cast<uint16_t>(std::clamp(v, 0.0f, dim - 1.0f));
            };
            memory.write16(output, clamp(static_cast<float>(x) * (width / 4096.0f), width), cpu.pc);
            memory.write16(output + 2, clamp((4096.0f - y) * (height / 4096.0f), height), cpu.pc);
            memory.write16(output + 4, touched, cpu.pc);
            memory.write16(output + 6, validity, cpu.pc);
            return HleAction::return_to_lr;
        });
    register_handler(
        "vpad", "VPADGetTPCalibratedPoint",
        [](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t output = cpu.gpr[4];
            const uint32_t input = cpu.gpr[5];
            memory.validate_range(output, 8, cpu.pc, MemoryAccess::write);
            memory.validate_range(input, 8, cpu.pc, MemoryAccess::read);
            const uint16_t x = memory.read16(input, cpu.pc);
            const uint16_t y = memory.read16(input + 2, cpu.pc);
            const uint16_t touched = memory.read16(input + 4, cpu.pc);
            const uint16_t validity = memory.read16(input + 6, cpu.pc);
            memory.write16(output,
                           static_cast<uint16_t>(static_cast<float>(x) *
                                                 (1280.0f / 4096.0f)),
                           cpu.pc);
            memory.write16(output + 2,
                           static_cast<uint16_t>((4096.0f - y) *
                                                 (720.0f / 4096.0f)),
                           cpu.pc);
            memory.write16(output + 4, touched, cpu.pc);
            memory.write16(output + 6, validity, cpu.pc);
            return HleAction::return_to_lr;
        });
    for (const char* symbol :
         {"Initialize__Q2_2nn4bossFv", "Finalize__Q2_2nn4bossFv",
          "Initialize__Q3_2nn4boss17PlayReportSettingFPvUi",
          "Set__Q3_2nn4boss17PlayReportSettingFPCcUi",
          "Initialize__Q3_2nn4boss4TaskFPCcUi",
          "Initialize__Q3_2nn4boss4TaskFPCc",
          "Register__Q3_2nn4boss4TaskFRQ3_2nn4boss11TaskSetting",
          "Set__Q3_2nn4boss17PlayReportSettingFUiT1",
          "StartScheduling__Q3_2nn4boss4TaskFb",
          "Unregister__Q3_2nn4boss4TaskFv"}) {
        register_handler(
            "nn_boss", symbol,
            [](CPUContext& cpu, GuestMemory&) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            });
    }
    // SpotPass tasks never exist (offline; WWHD fails nn_boss init), so
    // every task query reports zero / no result and clears its out-parameter.
    for (const char* symbol :
         {"GetContentLength__Q3_2nn4boss4TaskCFPUi",
          "GetHttpStatusCode__Q3_2nn4boss4TaskCFPUi",
          "GetProcessedLength__Q3_2nn4boss4TaskCFPUi",
          "GetResult__Q3_2nn4boss4TaskCFPUi",
          "GetTurnState__Q3_2nn4boss4TaskCFPUi"}) {
        register_handler(
            "nn_boss", symbol,
            [](CPUContext& cpu, GuestMemory& memory) {
                if (cpu.gpr[4] != 0) {
                    memory.write32(cpu.gpr[4], 0, cpu.pc);
                }
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            });
    }
    // Browser launch is unavailable on this runtime.
    register_handler(
        "sysapp", "SYSSwitchToBrowserForViewer",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_lzma920(*this);
    register_handler(
        "nn_boss", "IsInitialized__Q2_2nn4bossFv",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    register_offline_task_results(*this);
    register_handler(
        "nn_boss", "IsRegistered__Q3_2nn4boss4TaskCFv",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    for (const char* symbol :
         {"__ct__Q3_2nn4boss17PlayReportSettingFv",
          "__ct__Q3_2nn4boss4TaskFv",
          "__dt__Q3_2nn4boss17PlayReportSettingFv",
          "__dt__Q3_2nn4boss4TaskFv"}) {
        register_handler(
            "nn_boss", symbol,
            [](CPUContext&, GuestMemory&) {
                return HleAction::return_to_lr;
            });
    }
    // Offline stubs for system services Wind Waker HD reaches during boot but
    // which have no local meaning (no network, no Miiverse, no account UI).
    // Each returns the "nothing here / not available" answer and never
    // touches guest memory beyond the documented out-parameter.
    for (const char* symbol :
         {"VPADBASEGetHeadphoneStatus",
          "SYSLaunchAccount", "SYSLaunchSettings",
          "GetPrincipalId__Q2_2nn3actFv"}) {
        const char* module =
            std::string_view(symbol) == "VPADBASEGetHeadphoneStatus"
                ? "vpadbase"
            : std::string_view(symbol).starts_with("SYSLaunch") ? "sysapp"
                                                                : "nn_act";
        register_handler(module, symbol,
                         [](CPUContext& cpu, GuestMemory&) {
                             cpu.gpr[3] = 0;
                             return HleAction::return_to_lr;
                         });
    }
    // WPADGetBatteryLevel(chan): 0 (empty) as before, 4 (full) for a connected
    // NWIIU_PLAYERS player 2-4 (macyoshi2p review).
    register_handler("padscore", "WPADGetBatteryLevel",
                     [this](CPUContext& cpu, GuestMemory&) {
                         cpu.gpr[3] = padscore_.player_connected(cpu.gpr[3]) ? 4u : 0u;
                         return HleAction::return_to_lr;
                     });
    register_handler("padscore", "WPADControlMotor",
                     [](CPUContext&, GuestMemory&) {
                         return HleAction::return_to_lr;
                     });
    // WPADProbe(chan, type*): no Wii remote is ever attached (-1), except the
    // Pro Controller of NWIIU_KPAD_PRO on channel 0 (type 31 = URCC, Cemu)
    // while the game has not disconnected it.
    register_handler(
        "padscore", "WPADProbe",
        [this](CPUContext& cpu, GuestMemory& memory) {
            if ((cpu.gpr[3] == 0 && kpad_pro_mode() != kpad_pro::Mode::off &&
                 !padscore_.state().kpad_pro_disconnected) ||
                padscore_.player_connected(cpu.gpr[3])) {  // macyoshi2p players 2-4
                if (cpu.gpr[4] != 0) {
                    memory.write32(cpu.gpr[4], kpad_pro::kDeviceUrcc, cpu.pc);
                }
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            }
            if (cpu.gpr[4] != 0) {
                memory.write32(cpu.gpr[4], 0xFFu, cpu.pc);
            }
            cpu.gpr[3] = 0xFFFFFFFFu;
            return HleAction::return_to_lr;
        });
    // VPADSetCrossStickEmulationParamsL(chan, rotation, range, radius): the
    // title's own stick-emulation shape. Recorded and traced (Cemu also only
    // stores it); the emulation bits use the shared defaults of stick_dpad.h
    // (the SDK's value semantics are not public, so a title's numbers are not
    // applied blind; read them from the PAD trace first).
    register_handler("vpad", "VPADSetCrossStickEmulationParamsL",
        [this](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[3] == 0) {
                cross_stick_l_ = {cafe_input::fpr_f32(cpu, 1), cafe_input::fpr_f32(cpu, 2),
                                  cafe_input::fpr_f32(cpu, 3), true};
                if (NWII_CACHED_GETENV("NWIIU_PAD_TRACE") != nullptr) {
                    std::fprintf(stderr, "VPAD-CROSS-STICK-L rot=%.2f range=%.2f radius=%.2f\n",
                                 cross_stick_l_.rotation, cross_stick_l_.range, cross_stick_l_.radius);
                }
            }
            return HleAction::return_to_lr;
        });
    // The standalone runtime mounts the base and update only. The empty
    // add-on catalogue needs one count and no per-title scratch space.
    for (const char* name : {"AOC_Initialize", "AOC_Finalize"})
        register_handler("nn_aoc", name, [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    register_handler("nn_aoc", "AOC_CalculateWorkBufferSize", [](CPUContext& cpu, GuestMemory&) {
        cpu.gpr[3] = 0x40; // one aligned scratch block for the empty provider
        return HleAction::return_to_lr;
    });
    register_handler("nn_aoc", "AOC_ListTitle", [](CPUContext& cpu, GuestMemory& memory) {
        memory.write32(cpu.gpr[3], 0, cpu.pc);
        cpu.gpr[3] = 0;
        return HleAction::return_to_lr;
    });
    // No guest USB keyboard is attached. Host keyboard mappings feed VPAD,
    // so never synthesize an attach callback or a second stream of key events.
    register_handler("nsyskbd", "KBDInit", [this](CPUContext& cpu, GuestMemory&) {
        cpu.gpr[3] = keyboard_initialized_ ? 3 : 0;
        keyboard_initialized_ = true;
        return HleAction::return_to_lr;
    });
    register_handler("nsyskbd", "KBDExit", [this](CPUContext& cpu, GuestMemory&) {
        cpu.gpr[3] = keyboard_initialized_ ? 0 : 2;
        keyboard_initialized_ = false;
        return HleAction::return_to_lr;
    });
    for (const char* region : {"KBDInitRegionUS", "KBDInitRegionEU", "KBDInitRegionJP"})
        register_handler("nsyskbd", region, [](CPUContext&, GuestMemory&) {
            return HleAction::return_to_lr;
        });
    for (const std::string name : {"KBDGetKey", "KBDGetModState", "KBDSetLedsRetry"})
        register_handler("nsyskbd", name, [this, name](CPUContext& cpu, GuestMemory& memory) {
            if (!keyboard_initialized_) cpu.gpr[3] = 2;
            else if (cpu.gpr[3] >= 4) cpu.gpr[3] = 4;
            else if (name == "KBDGetKey") cpu.gpr[3] = 5; // disconnected
            else {
                if (name == "KBDGetModState") memory.write32(cpu.gpr[4], 0, cpu.pc);
                cpu.gpr[3] = 0;
            }
            return HleAction::return_to_lr;
        });
    // Setup, query and offline calls a title can make during boot that have
    // no other handler (Cemu semantics where it has one; offline answers for
    // network services). Generic: none depends on a title.
    for (const auto& [module, symbol] :
         std::initializer_list<std::pair<const char*, const char*>>{
             {"vpad", "VPADInit"}, {"vpad", "VPADShutdown"},
             {"vpad", "VPADSetStickOrigin"},
             {"padscore", "KPADReset"}, {"padscore", "WPADRegisterAllocator"},
             {"proc_ui", "ProcUISetBucketStorage"},
             {"gx2", "GX2LogSetMisc"}, {"gx2", "GX2SetDebugMode"}}) {
        register_handler(module, symbol, [](CPUContext&, GuestMemory&) {
            return HleAction::return_to_lr;
        });
    }
    // OSGetForegroundBucket(area*, size*) / ...FreeArea: the foreground
    // bucket is the mapped FG range (the title is always in the foreground).
    for (const char* symbol :
         {"OSGetForegroundBucket", "OSGetForegroundBucketFreeArea"}) {
        register_handler(
            "coreinit", symbol, [](CPUContext& cpu, GuestMemory& memory) {
                if (cpu.gpr[3] != 0) memory.write32(cpu.gpr[3], abi::kFgHeap, cpu.pc);
                if (cpu.gpr[4] != 0) {
                    memory.write32(cpu.gpr[4], abi::kFgEnd - abi::kFgHeap, cpu.pc);
                }
                cpu.gpr[3] = 1;
                return HleAction::return_to_lr;
            });
    }
    register_handler(
        "coreinit", "OSIsThreadSuspended",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t thread = cpu.gpr[3];
            const bool suspended = static_cast<int32_t>(memory.read32(
                             thread + abi::kOsThreadSuspendOffset, cpu.pc)) > 0;
            cpu.gpr[3] = suspended;
            // nxpark NWIIU_SUSPEND_WAIT: a spin on an unchanged answer parks the caller until the target's
            // suspend state changes (or a short timeout); the answer above is returned either way.
            if (machine_ != nullptr && machine_->coreinit().suspend_wait_poll(cpu, thread, suspended)) {
                return HleAction::reschedule;
            }
            return HleAction::return_to_lr;
        });
    // errno lives at one shared address here (see __gh_set_errno).
    register_handler("coreinit", "__gh_errno_ptr",
                     [](CPUContext& cpu, GuestMemory&) {
                         cpu.gpr[3] = abi::kGhsErrno;
                         return HleAction::return_to_lr;
                     });
    // WPADGetInfoAsync(chan, info*, callback): no Wii remote; the
    // NWIIU_KPAD_PRO controller on channel 0 reports a full battery.
    register_handler(
        "padscore", "WPADGetInfoAsync",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t channel = cpu.gpr[3];
            const bool player = padscore_.player_connected(channel);  // macyoshi2p players 2-4
            if (!player && (channel != 0 || kpad_pro_mode() == kpad_pro::Mode::off ||
                            padscore_.state().kpad_pro_disconnected)) {
                cpu.gpr[3] = 0xFFFFFFFFu;  // WPAD_ERR_NO_CONTROLLER
                return HleAction::return_to_lr;
            }
            if (cpu.gpr[4] != 0) {
                memory.validate_range(cpu.gpr[4], 0x18, cpu.pc, MemoryAccess::write);
                for (uint32_t offset = 0; offset < 0x18; offset += 4) {
                    memory.write32(cpu.gpr[4] + offset, 0, cpu.pc);
                }
                // WPADInfo: 5 BOOLs (0x00-0x13), batteryLevel at 0x14 (review 12-30: was 0x0D = lowBattery)
                memory.write8(cpu.gpr[4] + 0x14, 4, cpu.pc);  // batteryLevel FULL
            }
            if (cpu.gpr[5] != 0 && machine_ != nullptr) {
                machine_->queue_callback_args(cpu.gpr[5], channel, 0);
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    // AXGetDeviceFinalOutput(device, buffer, bytes, info*): the host owns the
    // final mix; report one silent stereo frame.
    register_handler(
        "snd_core", "AXGetDeviceFinalOutput",
        [this](CPUContext& cpu, GuestMemory& memory) {
            if (cpu.gpr[3] > 1) {
                cpu.gpr[3] = 0xFFFFFFFFu;
                return HleAction::return_to_lr;
            }
            const uint32_t bytes = 2u * audio_renderer_samples_ * 2u;
            if (cpu.gpr[5] < bytes) {
                cpu.gpr[3] = static_cast<uint32_t>(-11);
                return HleAction::return_to_lr;
            }
            for (uint32_t offset = 0; offset < bytes; offset += 4) {
                memory.write32(cpu.gpr[4] + offset, 0, cpu.pc);
            }
            if (cpu.gpr[6] != 0) {
                memory.write32(cpu.gpr[6], 2, cpu.pc);
                memory.write32(cpu.gpr[6] + 0x10, bytes, cpu.pc);
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    // nn_ac offline: the connect request succeeds as a call, but the
    // application is never connected and the status reports a failure.
    register_handler("nn_ac", "ConnectAsync__Q2_2nn2acFv",
                     [](CPUContext& cpu, GuestMemory&) {
                         cpu.gpr[3] = 0;
                         return HleAction::return_to_lr;
                     });
    register_handler("nn_ac", "IsApplicationConnected__Q2_2nn2acFPb",
                     [](CPUContext& cpu, GuestMemory& memory) {
                         if (cpu.gpr[3] != 0) memory.write8(cpu.gpr[3], 0, cpu.pc);
                         cpu.gpr[3] = 0;
                         return HleAction::return_to_lr;
                     });
    register_handler("nn_ac", "GetStatus__Q2_2nn2acFPQ3_2nn2ac6Status",
                     [](CPUContext& cpu, GuestMemory& memory) {
                         if (cpu.gpr[3] != 0) memory.write32(cpu.gpr[3], 0xFFFFFFFFu, cpu.pc);
                         cpu.gpr[3] = 0;
                         return HleAction::return_to_lr;
                     });
    // GX2RCreateSurfaceUserMemory(surface, image, mip, flags) (Cemu
    // GX2_Resource.cpp): flags without LOCKED/ALLOCATED_BY_GX2R, sizes from
    // GX2CalcSurfaceSizeAndAlignment, then the caller's pointers.
    register_handler(
        "gx2", "GX2RCreateSurfaceUserMemory",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t surface = cpu.gpr[3];
            const uint32_t image = cpu.gpr[4];
            const uint32_t mip = cpu.gpr[5];
            memory.validate_range(surface, 0x74, cpu.pc, MemoryAccess::write);
            memory.write32(surface + 0x1C, cpu.gpr[6] & ~((1u << 29) | (1u << 30)), cpu.pc);
            const auto& calc = handlers_.at("gx2").at("GX2CalcSurfaceSizeAndAlignment");
            const uint32_t lr = cpu.lr;
            calc(cpu, memory);
            cpu.lr = lr;
            memory.write32(surface + 0x24, image, cpu.pc);
            memory.write32(surface + 0x2C, mip, cpu.pc);
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    // GX2ResolveAAColorBuffer(colorBuffer, dst, dstMip, dstSlice) (Cemu
    // GX2_Surface_Copy.cpp): a surface copy from the colour buffer's view
    // (viewMip +0x74, viewFirstSlice +0x78). Delegates to GX2CopySurface,
    // display-list recording included.
    register_handler(
        "gx2", "GX2ResolveAAColorBuffer",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t color = cpu.gpr[3];
            const uint32_t dst = cpu.gpr[4];
            const uint32_t dst_mip = cpu.gpr[5];
            const uint32_t dst_slice = cpu.gpr[6];
            cpu.gpr[4] = memory.read32(color + 0x74, cpu.pc);
            cpu.gpr[5] = memory.read32(color + 0x78, cpu.pc);
            cpu.gpr[6] = dst;
            cpu.gpr[7] = dst_mip;
            cpu.gpr[8] = dst_slice;
            return handlers_.at("gx2").at("GX2CopySurface")(cpu, memory);
        });
    register_handler("coreinit", "OSDynLoad_Release",
                     [this](CPUContext& cpu, GuestMemory&) {
                         return machine_ ? machine_->coreinit().release_cafe_library(cpu)
                                         : HleAction::return_to_lr;
                     });
    // ENVGetEnvironmentVariable(name, buffer, size): the environment is empty.
    register_handler(
        "coreinit", "ENVGetEnvironmentVariable",
        [](CPUContext& cpu, GuestMemory& memory) {
            if (cpu.gpr[4] != 0 && cpu.gpr[5] != 0) {
                memory.write8(cpu.gpr[4], 0, cpu.pc);
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    // Miiverse (nn_olv): offline. Parameter setters, accessors and
    // constructors are inert; operations that would talk to the server fail.
    for (const char* symbol : {
          "GetAppData__Q3_2nn3olv18DownloadedDataBaseCFPUcPUiUi",
          "GetBodyMemo__Q3_2nn3olv18DownloadedDataBaseCFPUcPUiUi",
          "GetBodyText__Q3_2nn3olv18DownloadedDataBaseCFPwUi",
          "GetCommentCount__Q3_2nn3olv18DownloadedPostDataCFv",
          "GetEmpathyCount__Q3_2nn3olv18DownloadedPostDataCFv",
          "GetErrorCode__Q2_2nn3olvFRCQ2_2nn6Result",
          "GetExternalImageDataSize__Q3_2nn3olv18DownloadedDataBaseCFv",
          "GetMiiNickname__Q3_2nn3olv18DownloadedDataBaseCFv",
          "GetPostDate__Q3_2nn3olv18DownloadedDataBaseCFv",
          "GetPostId__Q3_2nn3olv18DownloadedDataBaseCFv",
          "GetResultByPostApp__Q2_2nn3olvFv",
          "GetTopicTag__Q3_2nn3olv18DownloadedDataBaseCFv",
          "GetUserPid__Q3_2nn3olv18DownloadedDataBaseCFv",
          "SetAppData__Q3_2nn3olv15UploadParamBaseFPCUcUi",
          "SetBodyTextMaxLength__Q3_2nn3olv28UploadPostDataByPostAppParamFUi",
          "SetExternalImageData__Q3_2nn3olv15UploadParamBaseFPCUcUi",
          "SetFlags__Q3_2nn3olv25DownloadPostDataListParamFUi",
          "SetFlags__Q3_2nn3olv28UploadPostDataByPostAppParamFUi",
          "SetPostDataMaxNum__Q3_2nn3olv25DownloadPostDataListParamFUi",
          "SetPostId__Q3_2nn3olv19StartPortalAppParamFPCc",
          "SetPostId__Q3_2nn3olv28UploadEmpathyToPostDataParamFPCc",
          "SetSearchKey__Q3_2nn3olv15UploadParamBaseFPCwUc",
          "SetSearchKey__Q3_2nn3olv25DownloadPostDataListParamFPCwUc",
          "SetTopicTag__Q3_2nn3olv15UploadParamBaseFPCw",
          "SetUserPid__Q3_2nn3olv19StartPortalAppParamFUi",
          "TestFlags__Q3_2nn3olv18DownloadedDataBaseCFUi",
          "__ct__Q3_2nn3olv19StartPortalAppParamFv",
          "__ct__Q3_2nn3olv28UploadEmpathyToPostDataParamFv",
          "__ct__Q3_2nn3olv28UploadPostDataByPostAppParamFv",
          "__dt__Q3_2nn3olv15UploadParamBaseFv",
          "__dt__Q3_2nn3olv18DownloadedDataBaseFv"}) {
        register_handler("nn_olv", symbol,
                         [](CPUContext& cpu, GuestMemory&) {
                             cpu.gpr[3] = 0;
                             return HleAction::return_to_lr;
                         });
    }
    for (const char* symbol : {
          "Cancel__Q2_2nn3olvFv",
          "DownloadExternalImageData__Q3_2nn3olv18DownloadedDataBaseCFPvPUiUi",
          "DownloadPostDataList__Q2_2nn3olvFPQ3_2nn3olv19DownloadedTopicDataPQ3_2nn3olv18DownloadedPostDataPUiUiPCQ3_2nn3olv25DownloadPostDataListParam",
          "StartPortalApp__Q2_2nn3olvFPCQ3_2nn3olv19StartPortalAppParam",
          "UploadEmpathyToPostData__Q2_2nn3olvFPCQ3_2nn3olv28UploadEmpathyToPostDataParam",
          "UploadPostDataByPostApp__Q2_2nn3olvFPCQ3_2nn3olv28UploadPostDataByPostAppParam"}) {
        register_handler("nn_olv", symbol,
                         [](CPUContext& cpu, GuestMemory&) {
                             cpu.gpr[3] = 0xA1103000u;  // failure result
                             return HleAction::return_to_lr;
                         });
    }
    register_offline_social_extras();
}

// pushmo 12-31: the rest of the offline SpotPass (nn_boss), Miiverse (nn_olv)
// and account / network surface Pushmo World imports. Same rules as above:
// constructors and destructors leave r3 (= this) alone; setters and accessors
// answer 0 / nothing; anything that would talk to a server fails, after
// clearing its documented count out-parameter; no data ever exists.
void CafeRuntime::register_offline_social_extras() {
    const auto zero = [](CPUContext& cpu, GuestMemory&) {
        cpu.gpr[3] = 0;
        return HleAction::return_to_lr;
    };
    const auto keep_this = [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; };
    for (const char* symbol :
         {"__ct__Q3_2nn4boss15NbdlTaskSettingFv", "__dt__Q3_2nn4boss15NbdlTaskSettingFv",
          "__ct__Q3_2nn4boss5TitleFUiQ3_2nn4boss7TitleID", "__dt__Q3_2nn4boss5TitleFv",
          "__ct__Q3_2nn4boss6NsDataFRCQ3_2nn4boss7StoragePCc", "__dt__Q3_2nn4boss6NsDataFv",
          "__ct__Q3_2nn4boss7StorageFv", "__dt__Q3_2nn4boss7StorageFv",
          "__opPCc__Q3_2nn4boss8DataNameCFv"}) {
        register_handler("nn_boss", symbol, keep_this);
    }
    // DataName is a 32-byte string and operator const char* returns this: an
    // untouched object would be read as an unterminated string.
    register_handler("nn_boss", "__ct__Q3_2nn4boss8DataNameFv",
                     [](CPUContext& cpu, GuestMemory& memory) {
                         for (uint32_t i = 0; i < 32; i += 4) memory.write32(cpu.gpr[3] + i, 0, cpu.pc);
                         return HleAction::return_to_lr;
                     });
    // TitleID(u64): this in r3, the id in the r5:r6 pair; kept in the object.
    register_handler("nn_boss", "__ct__Q3_2nn4boss7TitleIDFUL",
                     [](CPUContext& cpu, GuestMemory& memory) {
                         memory.write32(cpu.gpr[3], cpu.gpr[5], cpu.pc);
                         memory.write32(cpu.gpr[3] + 4, cpu.gpr[6], cpu.pc);
                         return HleAction::return_to_lr;
                     });
    for (const char* symbol :
         {"Cancel__Q3_2nn4boss4TaskFQ3_2nn4boss10CancelMode",
          "ErrorCode__Q3_2nn4boss10TaskResultCFv", "Finalize__Q3_2nn4boss4TaskFv",
          "Finalize__Q3_2nn4boss6NsDataFv", "GetErrorCode__Q2_2nn4bossFQ2_2nn6Result",
          "GetReadFlag__Q3_2nn4boss6NsDataCFv",
          "Initialize__Q3_2nn4boss15NbdlTaskSettingFPCcLT1",
          "Initialize__Q3_2nn4boss7StorageFPCcUiQ3_2nn4boss11StorageKind",
          "RestoreLifeTime__Q3_2nn4boss4TaskFv",
          "SetHttpTimeout__Q3_2nn4boss14NetTaskSettingFUi",
          "SetReadFlag__Q3_2nn4boss6NsDataFb"}) {
        register_handler("nn_boss", symbol, zero);
    }
    // Task::Wait(timeout, state): nothing runs, so the wait is over at once (TRUE).
    register_handler("nn_boss", "Wait__Q3_2nn4boss4TaskFUiQ3_2nn4boss13TaskWaitState",
                     [](CPUContext& cpu, GuestMemory&) {
                         cpu.gpr[3] = 1;
                         return HleAction::return_to_lr;
                     });
    // Storage::Get(Unread)DataList(this, DataName*, max, u32* count, offset): no data.
    for (const char* symbol :
         {"GetDataList__Q3_2nn4boss7StorageCFPQ3_2nn4boss8DataNameUiPUiT2",
          "GetUnreadDataList__Q3_2nn4boss7StorageCFPQ3_2nn4boss8DataNameUiPUiT2"}) {
        register_handler("nn_boss", symbol, [](CPUContext& cpu, GuestMemory& memory) {
            if (cpu.gpr[6] != 0) memory.write32(cpu.gpr[6], 0, cpu.pc);
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    }
    // NsData::Read(this, s64* read, void* buffer, size): nothing to read.
    register_handler("nn_boss", "Read__Q3_2nn4boss6NsDataFPLPvUi",
                     [](CPUContext& cpu, GuestMemory& memory) {
                         if (cpu.gpr[4] != 0) {
                             memory.write32(cpu.gpr[4], 0, cpu.pc);
                             memory.write32(cpu.gpr[4] + 4, 0, cpu.pc);
                         }
                         cpu.gpr[3] = 0xA0A0F400u;  // any failed nn::Result (top bit): no such data
                         return HleAction::return_to_lr;
                     });

    for (const char* symbol :
         {"__ct__Q3_2nn3olv21DownloadedCommentDataFv",
          "__ct__Q3_2nn3olv23DownloadedCommunityDataFv",
          "__ct__Q3_2nn3olv28DownloadCommentDataListParamFv",
          "__ct__Q3_2nn3olv30DownloadCommunityDataListParamFv",
          "__ct__Q3_2nn3olv31UploadCommentDataByPostAppParamFv",
          "__ct__Q3_2nn3olv19UploadPostDataParamFv",
          "__ct__Q3_2nn3olv22UploadCommentDataParamFv",
          "__ct__Q3_2nn3olv19UploadedCommentDataFv"}) {
        register_handler("nn_olv", symbol, keep_this);
    }
    for (const char* symbol :
         {"AddStampData__Q3_2nn3olv28UploadPostDataByPostAppParamFPCUcUi",
          "GetCommentId__Q3_2nn3olv21DownloadedCommentDataCFv",
          "GetCommunityId__Q3_2nn3olv23DownloadedCommunityDataCFv",
          "GetFeeling__Q3_2nn3olv18DownloadedDataBaseCFv",
          "GetPostId__Q3_2nn3olv18DownloadedPostDataCFv",
          "SetBodyMemo__Q3_2nn3olv15UploadParamBaseFPCUcUi",
          "SetBodyTextMaxLength__Q3_2nn3olv31UploadCommentDataByPostAppParamFUi",
          "SetBodyText__Q3_2nn3olv15UploadParamBaseFPCw",
          "SetCommentDataMaxNum__Q3_2nn3olv28DownloadCommentDataListParamFUi",
          "SetCommentId__Q3_2nn3olv28DownloadCommentDataListParamFPCc",
          "SetCommunityDataMaxNum__Q3_2nn3olv30DownloadCommunityDataListParamFUi",
          "SetCommunityId__Q3_2nn3olv19StartPortalAppParamFUi",
          "SetCommunityId__Q3_2nn3olv19UploadPostDataParamFUi",
          "SetCommunityId__Q3_2nn3olv25DownloadPostDataListParamFUi",
          "SetCommunityId__Q3_2nn3olv30DownloadCommunityDataListParamFUi",
          "SetFeeling__Q3_2nn3olv15UploadParamBaseFQ3_2nn3olv7Feeling",
          "SetFlags__Q3_2nn3olv19UploadPostDataParamFUi",
          "SetFlags__Q3_2nn3olv22UploadCommentDataParamFUi",
          "SetFlags__Q3_2nn3olv28DownloadCommentDataListParamFUi",
          "SetFlags__Q3_2nn3olv28UploadEmpathyToPostDataParamFUi",
          "SetFlags__Q3_2nn3olv30DownloadCommunityDataListParamFUi",
          "SetFlags__Q3_2nn3olv31UploadCommentDataByPostAppParamFUi",
          "SetLanguageId__Q3_2nn3olv28DownloadCommentDataListParamFUc",
          "SetPostDate__Q3_2nn3olv25DownloadPostDataListParamFL",
          "SetPostDate__Q3_2nn3olv28DownloadCommentDataListParamFL",
          "SetPostId__Q3_2nn3olv22UploadCommentDataParamFPCc",
          "SetPostId__Q3_2nn3olv25DownloadPostDataListParamFPCcUi",
          "SetPostId__Q3_2nn3olv28DownloadCommentDataListParamFPCc",
          "SetSearchPid__Q3_2nn3olv25DownloadPostDataListParamFUi",
          "SetTopicTag__Q3_2nn3olv19StartPortalAppParamFPCw",
          "SetFlags__Q3_2nn3olv19StartPortalAppParamFUi"}) {
        register_handler("nn_olv", symbol, zero);
    }
    // Accessors with out-parameters: empty them, then fail.
    // GetAppData(this, u8* buffer, u32* size, max); GetTitleText(this, wchar* out, length).
    register_handler("nn_olv", "GetAppData__Q3_2nn3olv23DownloadedCommunityDataCFPUcPUiUi",
                     [](CPUContext& cpu, GuestMemory& memory) {
                         if (cpu.gpr[5] != 0) memory.write32(cpu.gpr[5], 0, cpu.pc);
                         cpu.gpr[3] = 0xA1103000u;
                         return HleAction::return_to_lr;
                     });
    register_handler("nn_olv", "GetTitleText__Q3_2nn3olv23DownloadedCommunityDataCFPwUi",
                     [](CPUContext& cpu, GuestMemory& memory) {
                         if (cpu.gpr[4] != 0 && cpu.gpr[5] != 0) memory.write16(cpu.gpr[4], 0, cpu.pc);
                         cpu.gpr[3] = 0xA1103000u;
                         return HleAction::return_to_lr;
                     });
    // Server lists: (data*, u32* count, max, param*): zero entries, then fail.
    for (const char* symbol :
         {"DownloadCommentDataList__Q2_2nn3olvFPQ3_2nn3olv21DownloadedCommentDataPUiUiPCQ3_2nn3olv28DownloadCommentDataListParam",
          "DownloadCommunityDataList__Q2_2nn3olvFPQ3_2nn3olv23DownloadedCommunityDataPUiUiPCQ3_2nn3olv30DownloadCommunityDataListParam"}) {
        register_handler("nn_olv", symbol, [](CPUContext& cpu, GuestMemory& memory) {
            if (cpu.gpr[4] != 0) memory.write32(cpu.gpr[4], 0, cpu.pc);
            cpu.gpr[3] = 0xA1103000u;
            return HleAction::return_to_lr;
        });
    }
    for (const char* symbol :
         {"UploadCommentDataByPostApp__Q2_2nn3olvFPCQ3_2nn3olv31UploadCommentDataByPostAppParam",
          "UploadCommentData__Q2_2nn3olvFPQ3_2nn3olv19UploadedCommentDataPCQ3_2nn3olv22UploadCommentDataParam",
          "UploadPostData__Q2_2nn3olvFPQ3_2nn3olv16UploadedPostDataPCQ3_2nn3olv19UploadPostDataParam"}) {
        register_handler("nn_olv", symbol, [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0xA1103000u;
            return HleAction::return_to_lr;
        });
    }
    // nn_act::GetDeviceHash(u64*): no console identity here (0); GetErrorCode -> 0.
    register_handler("nn_act", "GetDeviceHash__Q2_2nn3actFPUL",
                     [](CPUContext& cpu, GuestMemory& memory) {
                         if (cpu.gpr[3] != 0) {
                             memory.write32(cpu.gpr[3], 0, cpu.pc);
                             memory.write32(cpu.gpr[3] + 4, 0, cpu.pc);
                         }
                         cpu.gpr[3] = 0;
                         return HleAction::return_to_lr;
                     });
    register_handler("nn_act", "GetErrorCode__Q2_2nn3actFRCQ2_2nn6Result", zero);
    // nn_ac::GetAssignedAddress(u32*): offline, no address (0) and a failure result.
    register_handler("nn_ac", "GetAssignedAddress__Q2_2nn2acFPUl",
                     [](CPUContext& cpu, GuestMemory& memory) {
                         if (cpu.gpr[3] != 0) memory.write32(cpu.gpr[3], 0, cpu.pc);
                         cpu.gpr[3] = 0xA0A0F400u;
                         return HleAction::return_to_lr;
                     });
}

CafeRuntime::AxVoice& CafeRuntime::ax_voice(uint32_t address) {
    if (address < kAxVoiceBase ||
        address >= kAxVoiceBase + ax_voices_.size() * kAxVoiceSize ||
        (address - kAxVoiceBase) % kAxVoiceSize != 0) {
        throw GuestFault("invalid AX voice", address, kAxVoiceSize, 0,
                         MemoryAccess::read);
    }
    auto& voice = ax_voices_[(address - kAxVoiceBase) / kAxVoiceSize];
    if (!voice.acquired) {
        throw GuestFault("unacquired AX voice", address, kAxVoiceSize, 0,
                         MemoryAccess::read);
    }
    return voice;
}

void CafeRuntime::trace_audio_voice(const char* operation, const CPUContext& cpu, const AxVoice& voice) {
    if (!audio_capture_ || audio_capture_->done || audio_capture_->events >= 4096) return;
    ++audio_capture_->events;
    std::fprintf(stderr,
        "AUDIO-VOICE-UPDATE frame=%u op=%s voice=%08X lr=%08X arg4=%08X arg5=%08X data=%08X offset=%u end=%u loop=%u loops=%u\n",
        audio_capture_->frame, operation, cpu.gpr[3], cpu.lr, cpu.gpr[4], cpu.gpr[5],
        voice.sample_data, voice.current_offset, voice.end_offset, voice.loop_offset, voice.loop_count);
}

int16_t CafeRuntime::ax_decode_sample(const GuestMemory& memory, AxVoice& voice) {
    if (voice.sample_data == 0) {
        return 0;
    }
    if (voice.format == 0x0A) {
        return static_cast<int16_t>(
            memory.read16(voice.sample_data + voice.current_offset * 2, 0));
    }
    if (voice.format == 0x19) {
        return static_cast<int16_t>(
            memory.read8(voice.sample_data + voice.current_offset, 0) << 8);
    }
    if (voice.format != 0) {
        return 0;
    }
    if ((voice.current_offset & 0xF) < 2) {
        voice.pred_scale =
            memory.read8(voice.sample_data + voice.current_offset / 2, 0);
        voice.current_offset += 2;
    }
    const uint8_t packed =
        memory.read8(voice.sample_data + voice.current_offset / 2, 0);
    int32_t nibble =
        (voice.current_offset & 1) == 0 ? packed >> 4 : packed & 0xF;
    if (nibble >= 8) {
        nibble -= 16;
    }
    const uint32_t coefficient = (voice.pred_scale >> 4) & 7;
    const int32_t decoded =
        ((1 << (voice.pred_scale & 0xF)) * nibble) +
        ((0x400 + voice.coefficients[coefficient * 2] * voice.previous[0] +
          voice.coefficients[coefficient * 2 + 1] * voice.previous[1]) >>
         11);
    return static_cast<int16_t>(
        std::clamp(decoded, int32_t{INT16_MIN}, int32_t{INT16_MAX}));
}

int16_t CafeRuntime::decode_audio_sample(AxVoice& voice) {
    return ax_decode_sample(image_.memory, voice);
}

bool CafeRuntime::advance_audio_voice(AxVoice& voice) {
    const int16_t sample = decode_audio_sample(voice);
    if (audio_capture_ && audio_capture_->active) {
        auto& samples = audio_capture_->source[static_cast<size_t>(&voice - ax_voices_.data())];
        // Ratios are guest-controlled; bound diagnostics even for malformed SRC.
        if (samples.size() < 4096) samples.push_back(sample);
    }
    voice.previous[1] = voice.previous[0];
    voice.previous[0] = sample;
    if (voice.current_offset == ax_relative_offset(voice.end_data, voice.end_offset, voice.sample_data, voice.format)) {
        ++voice.loop_count;
        if (!voice.looping) {
            voice.playing = false;
            return false;
        }
        voice.current_offset = voice.loop_offset;
        voice.sample_data = voice.loop_data;
        voice.pred_scale = voice.loop_pred_scale;
        if (!voice.streaming) {
            voice.previous = voice.loop_previous;
        }
        return true;
    }
    ++voice.current_offset;
    if (voice.format == 0 && (voice.current_offset & 0xF) < 2) {
        voice.pred_scale =
            image_.memory.read8(voice.sample_data + voice.current_offset / 2, 0);
        voice.current_offset += 2;
    }
    return true;
}

// nxbest3 silent AX (NWIIU_AX_SILENT / NWIIU_MUTE): the position side effects of decode_audio_sample and
// advance_audio_voice without sample reads, so offsets, loop counts and playing flags move exactly as in the mix.
void CafeRuntime::skip_audio_header(AxVoice& voice) {
    if (voice.sample_data != 0 && voice.format == 0 && (voice.current_offset & 0xF) < 2) voice.current_offset += 2;
}

bool CafeRuntime::advance_audio_voice_silent(AxVoice& voice) {
    skip_audio_header(voice);
    if (voice.current_offset == ax_relative_offset(voice.end_data, voice.end_offset, voice.sample_data, voice.format)) {
        ++voice.loop_count;
        if (!voice.looping) {
            voice.playing = false;
            return false;
        }
        voice.current_offset = voice.loop_offset;
        voice.sample_data = voice.loop_data;
        voice.pred_scale = voice.loop_pred_scale;
        if (!voice.streaming) voice.previous = voice.loop_previous;
        return true;
    }
    ++voice.current_offset;
    if (voice.format == 0 && (voice.current_offset & 0xF) < 2) voice.current_offset += 2;
    return true;
}

void CafeRuntime::advance_audio_frame_silent() {
    ++audio_silent_frames_;
    for (uint32_t index = 0; index < ax_voices_.size(); ++index) {
        auto& voice = ax_voices_[index];
        if (!voice.acquired || !voice.playing) continue;
        uint32_t steps = 0;
        for (uint32_t sample_index = 0; sample_index < audio_renderer_samples_ && voice.playing; ++sample_index) {
            skip_audio_header(voice);  // decode_audio_sample's side effect
            ++steps;
            voice.fraction += voice.ratio;
            while (voice.fraction >= 0x10000 && voice.playing) {
                voice.fraction -= 0x10000;
                advance_audio_voice_silent(voice);
            }
        }
        // the per-sample volume ramp in closed form (a constant delta clamps the same way)
        voice.volume = static_cast<uint16_t>(std::clamp<int64_t>(
            static_cast<int64_t>(voice.volume) + static_cast<int64_t>(voice.volume_delta) * steps, 0, UINT16_MAX));
        const uint32_t address = kAxVoiceBase + index * kAxVoiceSize;
        image_.memory.write32(address + 4, voice.playing, 0);
        image_.memory.write32(address + 0x40, ax_relative_offset(voice.sample_data, voice.current_offset, voice.data, voice.format), 0);
    }
}

bool CafeRuntime::audio_silent_from_env(const char* ax_silent, const char* mute) {
    if (ax_silent != nullptr && ax_silent[0] != '\0') return ax_silent[0] == '1';
    return mute != nullptr && mute[0] == '1';
}

void CafeRuntime::mix_audio_frame() {
    if (audio_capture_) audio_capture_->begin();
    // Slot (TV / DRC0 / DRC1), bus (main / Aux A/B/C), channel, sample.
    using Channels = std::array<std::array<int64_t, kAxSamples>, 6>;
    std::array<std::array<Channels, 4>, 3> buses{};
    const bool trace_music = NWII_CACHED_GETENV("NWIIU_MUSIC_TRACE") != nullptr;
    const bool trace_audio =
        NWII_CACHED_GETENV("NWIIU_AUDIO_TRACE") != nullptr;
    uint32_t active_voices = 0;
    uint32_t playing_voices = 0;
    uint32_t voices_with_data = 0;
    uint32_t voices_with_volume = 0;
    uint32_t voices_with_route = 0;
    for (uint32_t index = 0; index < ax_voices_.size(); ++index) {
        auto& voice = ax_voices_[index];
        if (!voice.acquired || !voice.playing) {
            if (ax_mix_trace_on()) {
                const std::lock_guard lock(ax_mix_trace_mutex());
                ax_voice_log().forget(index);  // a new sound in this slot prints its route again
            }
            continue;
        }
        if (audio_capture_ && audio_capture_->active) {
            audio_capture_->metadata << audio_capture_->frame << '\t' << audio_capture_->host_ns << '\t' << index << '\t'
                << voice.sample_data << '\t' << voice.current_offset << '\t' << voice.end_offset << '\t'
                << voice.loop_offset << '\t' << voice.ratio << '\t' << voice.volume << '\t' << voice.format << '\n';
        }
        ++active_voices;
        ++playing_voices;
        if (ax_mix_trace_on()) {
            const std::lock_guard lock(ax_mix_trace_mutex());
            audiodiag::VoiceRoute route;
            route.volume = voice.volume;
            for (uint32_t ch = 0; ch < 6; ++ch) {
                route.tv[ch] = voice.mix[0][0][ch].volume[0];
                for (uint32_t bus = 1; bus < 4; ++bus) route.aux[bus - 1] += voice.mix[0][0][ch].volume[bus];
            }
            for (uint32_t ch = 0; ch < 4; ++ch) route.drc[ch] = voice.mix[1][0][ch].volume[0];
            if (ax_voice_log().changed(index, route)) {
                const uint32_t rate = static_cast<uint32_t>(static_cast<uint64_t>(audio_renderer_samples_) * 1000 / 3 *
                                                            voice.ratio / 0x10000);
                std::fprintf(stderr, "%s\n", audiodiag::voice_line(index, voice.format, rate, route).c_str());
            }
        }
        voices_with_data += voice.sample_data != 0;
        voices_with_volume += voice.volume != 0;
        voices_with_route += voice.mix[0][0][0].volume[0] != 0 || voice.mix[0][0][1].volume[0] != 0;
        int32_t source_peak = 0;
        std::array<int64_t, kAxSamples> voice_samples{};
        uint32_t voice_sample_count = 0;
        for (uint32_t sample_index = 0;
             sample_index < audio_renderer_samples_ && voice.playing; ++sample_index) {
            const int16_t decoded = decode_audio_sample(voice);
            if (trace_music) {
                source_peak = std::max(source_peak, std::abs(static_cast<int32_t>(decoded)));
            }
            const int64_t sample = static_cast<int64_t>(decoded) * voice.volume / 0x8000;
            voice_samples[sample_index] = sample;
            ++voice_sample_count;
            voice.volume = static_cast<uint16_t>(std::clamp<int32_t>(
                static_cast<int32_t>(voice.volume) + voice.volume_delta, 0,
                UINT16_MAX));
            voice.fraction += voice.ratio;
            while (voice.fraction >= 0x10000 && voice.playing) {
                voice.fraction -= 0x10000;
                advance_audio_voice(voice);
            }
        }
        for (uint32_t device = 0; device < kAxDevices.size(); ++device) {
            for (uint32_t id = 0; id < kAxDevices[device]; ++id) {
                for (uint32_t channel = 0; channel < kAxChannels[device]; ++channel) {
                    auto& mix = voice.mix[device][id][channel];
                    for (uint32_t bus = 0; bus < 4; ++bus) {
                        auto& gain = mix.volume[bus];
                        const int16_t delta = mix.delta[bus];
                        if (gain == 0 && delta == 0) continue;
                        auto& output = buses[ax_slot(device, id)][bus][channel];
                        for (uint32_t i = 0; i < voice_sample_count; ++i) {
                            output[i] += voice_samples[i] * gain / 0x8000;
                            gain = static_cast<uint16_t>(std::clamp<int32_t>(
                                static_cast<int32_t>(gain) + delta, 0, UINT16_MAX));
                        }
                    }
                }
            }
        }
        if (audio_capture_ && audio_capture_->active) {
            const uint32_t rate = audio_renderer_samples_ * 1000 / 3;
            const auto name = "voice" + std::to_string(index);
            audio_capture_->write(name + "-source", audio_capture_->source[index],
                static_cast<uint32_t>(static_cast<uint64_t>(rate) * voice.ratio / 0x10000), 1);
            AxPlane output{};
            for (size_t i = 0; i < output.size(); ++i) output[i] = static_cast<int32_t>(voice_samples[i]);
            audio_capture_->write(name + "-src-gain", std::span<const int32_t>(output).first(audio_renderer_samples_), rate, 1);
        }
        if (trace_music) {
            static std::atomic<uint64_t> observations{};
            static std::atomic<uint32_t> reports{};
            const uint64_t sequence = observations.fetch_add(1, std::memory_order_relaxed) + 1;
            if ((sequence <= 8 || sequence % 1000 == 0) &&
                reports.fetch_add(1, std::memory_order_relaxed) < 128) {
                std::fprintf(stderr,
                    "MUSIC-SOURCE voice=%08X format=%04X data=%08X offset=%08X "
                    "peak=%d volume=%u route=%04X/%04X ratio=%08X\n",
                    kAxVoiceBase + index * kAxVoiceSize, voice.format, voice.sample_data,
                    voice.current_offset, source_peak, voice.volume,
                    voice.mix[0][0][0].volume[0], voice.mix[0][0][1].volume[0], voice.ratio);
            }
        }
        const uint32_t address = kAxVoiceBase + index * kAxVoiceSize;
        image_.memory.write32(address + 4, voice.playing, 0);
        image_.memory.write32(address + 0x40, ax_relative_offset(voice.sample_data, voice.current_offset, voice.data, voice.format), 0);
    }
    if (ax_mix_trace_on()) {
        const std::lock_guard lock(ax_mix_trace_mutex());
        auto& energy = ax_mix_energy();
        for (uint32_t i = 0; i < audio_renderer_samples_; ++i) {
            for (uint32_t ch = 0; ch < 6; ++ch) energy.add(audiodiag::MixEnergy::kTv + ch, double(buses[0][0][ch][i]));
            for (uint32_t ch = 0; ch < 4; ++ch) {
                energy.add(audiodiag::MixEnergy::kDrc0 + ch, double(buses[1][0][ch][i]));
                energy.add(audiodiag::MixEnergy::kDrc1 + ch, double(buses[2][0][ch][i]));
            }
            for (uint32_t bus = 1; bus < 4; ++bus) {
                double sum = 0;
                for (uint32_t ch = 0; ch < 6; ++ch) sum += double(buses[0][bus][ch][i]);
                energy.add(audiodiag::MixEnergy::kAux + bus - 1, sum);
            }
        }
        energy.samples += audio_renderer_samples_;
    }
    uint32_t nonzero = 0;
    int64_t peak = 0;
    for (uint32_t device = 0; device < kAxDevices.size(); ++device) {
        for (uint32_t id = 0; id < kAxDevices[device]; ++id) {
            const uint32_t slot = ax_slot(device, id);
            for (uint32_t bus = 0; bus < 4; ++bus) {
                const uint32_t base = bus == 0 ? kAxFinalMixData[device] :
                    ax_aux_data(device, id, bus - 1);
                if (bus != 0) {
                    // The real guest callback reads planar s32* channels through r3,
                    // user data in r4, and {u32 channels, u32 samples} through r5.
                    image_.memory.write32(base + kAxAuxInfo, kAxChannels[device], 0);
                    image_.memory.write32(base + kAxAuxInfo + 4, audio_renderer_samples_, 0);
                }
                for (uint32_t channel = 0; channel < kAxChannels[device]; ++channel) {
                    const uint32_t index = bus == 0 ? id * kAxChannels[device] + channel : channel;
                    const uint32_t samples = base + kAxSamplesOffset + index * kAxSampleStride;
                    if (bus != 0) image_.memory.write32(base + channel * 4, samples, 0);
                    AxPlane output{};
                    for (uint32_t i = 0; i < kAxSamples; ++i) {
                        const int64_t raw = buses[slot][bus][channel][i];
                        output[i] = static_cast<int32_t>(std::clamp<int64_t>(raw, INT32_MIN, INT32_MAX));
                        if (device == 0 && bus == 0 && channel < 2) {
                            nonzero += raw != 0;
                            peak = std::max(peak, std::abs(raw));
                        }
                    }
                    write_ax_plane(image_.memory, samples, output, audio_bulk_);
                }
            }
        }
    }
    if (audio_capture_) {
        const uint32_t rate = audio_renderer_samples_ * 1000 / 3;
        audio_capture_->planes("tv-main-input", image_.memory, kAxFinalMixData[0] + kAxSamplesOffset, audio_renderer_samples_, rate);
        audio_capture_->planes("tv-auxc-before", image_.memory, ax_aux_data(0, 0, 2) + kAxSamplesOffset, audio_renderer_samples_, rate);
    }
    if (trace_audio) {
        static std::atomic<uint64_t> frames{};
        const uint64_t sequence = frames.fetch_add(1, std::memory_order_relaxed) + 1;
        if (sequence <= 128 || sequence % 120 == 0) {
            std::fprintf(stderr,
                "AUDIO_MIX seq=%llu playing=%u data=%u volume=%u route=%u nonzero=%u peak=%lld\n",
                static_cast<unsigned long long>(sequence), playing_voices,
                voices_with_data, voices_with_volume, voices_with_route, nonzero,
                static_cast<long long>(peak));
        }
    }
}

void CafeRuntime::finish_audio_device(size_t device) {
    const auto configured = device_upsample_stages_.find(static_cast<uint32_t>(device));
    const bool before_final = configured == device_upsample_stages_.end() || configured->second == 0;
    const uint32_t count = before_final ? kAxSamples : audio_renderer_samples_;
    image_.memory.write16(kAxFinalMixData[device] + 6, static_cast<uint16_t>(count), 0);
    for (uint32_t id = 0; id < kAxDevices[device]; ++id) {
        for (uint32_t channel = 0; channel < kAxChannels[device]; ++channel) {
            const uint32_t main = kAxFinalMixData[device] + kAxSamplesOffset +
                (id * kAxChannels[device] + channel) * kAxSampleStride;
            std::array<int32_t, kAxSamples> input{};
            auto output = read_ax_plane(image_.memory, main, audio_bulk_);
            std::array<AxPlane, 3> returns{};
            for (uint32_t bus = 0; bus < 3; ++bus) {
                if (!aux_processed_[ax_slot(device, id)][bus]) continue;
                const uint32_t samples = ax_aux_data(device, id, bus) +
                    kAxSamplesOffset + channel * kAxSampleStride;
                returns[bus] = read_ax_plane(image_.memory, samples, audio_bulk_);
            }
            for (uint32_t i = 0; i < audio_renderer_samples_; ++i) {
                int64_t mixed = output[i];
                for (uint32_t bus = 0; bus < 3; ++bus) {
                    if (!aux_processed_[ax_slot(device, id)][bus]) continue;
                    mixed += static_cast<int64_t>(returns[bus][i]) *
                        aux_return_volume_[ax_slot(device, id)][bus] / 0x8000;
                }
                input[i] = static_cast<int32_t>(std::clamp<int64_t>(mixed, INT16_MIN, INT16_MAX));
            }
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t position = i * audio_renderer_samples_;
                const uint32_t index = position / count;
                const uint32_t next = std::min(index + 1, static_cast<uint32_t>(audio_renderer_samples_ - 1));
                const int64_t value = (static_cast<int64_t>(input[index]) * (count - position % count) +
                    static_cast<int64_t>(input[next]) * (position % count)) / count;
                output[i] = static_cast<int32_t>(value);
            }
            write_ax_plane(image_.memory, main, output, audio_bulk_);
        }
    }
    if (device == 0 && audio_capture_)
        audio_capture_->planes("tv-prefinal", image_.memory, kAxFinalMixData[0] + kAxSamplesOffset, count, count * 1000 / 3);
}

// ---- fable-L2 (2026-12-23) NWIIU_NX_AUDIO_OFFLOAD (runtime/ax_offload.h) -------------------------------------
// hw40: the AX mix cost 5 (hub) / 8 (level) ms per video frame on the guest thread, and most of it was not sound:
// 56 bus planes cleared, clamped and byte-swapped into guest memory per AX frame, 14 final-mix channels read,
// resampled and written back, for 2-4 playing voices. This path splits the frame:
//   guest thread, AX "begin" stage:  snapshot the playing voices (by value), move their offsets / loop state /
//       volume and mix ramps in closed form (exactly what the stock mix leaves behind; the guest reads them),
//       hand the snapshot to the mixer, copy the finished planes of frame n - delay into guest memory.
//   mixer (worker thread, or the guest thread in mode lean):  decode + resample + bus mix of the snapshot, with
//       the stock arithmetic; only the buses a voice feeds are touched.
// A plane that is silent and known to be zero in guest memory is not rewritten ("known": the host wrote zeros and
// no guest aux / final-mix callback has been handed that buffer since). The guest's callbacks, their arguments
// and their order are those of the stock path; in mode thread the samples they see are `delay` AX frames old.
void CafeRuntime::set_ax_offload(axoff::Mode mode, uint32_t delay_frames, bool verify) {
    ax_off_.reset();
    ax_decode_reset_.fill(true);
    if (mode == axoff::Mode::off) return;
    ax_off_ = std::make_unique<AxOffloadState>();
    ax_off_->mode = mode;
    ax_off_->delay = std::clamp<uint32_t>(delay_frames, 1, axoff::kMaxDelay);
    ax_off_->verify = verify;
    ax_off_->owner = this;
}

axoff::Mode CafeRuntime::ax_offload_mode() const { return ax_off_ ? ax_off_->mode : axoff::Mode::off; }
uint32_t CafeRuntime::ax_off_delay() const { return ax_off_ ? ax_off_->delay : 0; }
bool CafeRuntime::ax_off_verify() const { return ax_off_ && ax_off_->verify; }

CafeRuntime::AxOffloadStats CafeRuntime::ax_offload_stats() const {
    AxOffloadStats stats;
    if (!ax_off_) return stats;
    const auto get = [](const std::atomic<uint64_t>& v) { return v.load(std::memory_order_relaxed); };
    stats.frames = get(ax_off_->frames);
    stats.waits = get(ax_off_->waits);
    stats.wait_ns = get(ax_off_->wait_ns);
    stats.mix_ns = get(ax_off_->mix_ns);
    stats.planes_written = get(ax_off_->planes_written);
    stats.planes_skipped = get(ax_off_->planes_skipped);
    stats.fast_voices = get(ax_off_->fast_voices);
    stats.slow_voices = get(ax_off_->slow_voices);
    stats.verify_failures = get(ax_off_->verify_failures);
    stats.syncs = get(ax_off_->syncs);
    return stats;
}

uint64_t CafeRuntime::ax_voice_digest(bool decode_state) const {
    uint64_t hash = 0xCBF29CE484222325ull;
    const auto add = [&](uint64_t value) {
        hash ^= value;
        hash *= 0x100000001B3ull;
    };
    for (const AxVoice& voice : ax_voices_) {
        add(voice.acquired | voice.playing << 1 | voice.looping << 2 | voice.streaming << 3 |
            voice.protected_state << 4);
        add(voice.format);
        add(voice.volume);
        add(static_cast<uint16_t>(voice.volume_delta));
        for (const uint32_t v : {voice.data, voice.sample_data, voice.loop_data, voice.end_data, voice.loop_offset,
                                 voice.end_offset, voice.current_offset, voice.loop_count, voice.ratio,
                                 voice.fraction})
            add(v);
        for (const int16_t v : voice.coefficients) add(static_cast<uint16_t>(v));
        add(voice.loop_pred_scale);
        for (const int16_t v : voice.loop_previous) add(static_cast<uint16_t>(v));
        if (decode_state) {
            add(voice.pred_scale);
            for (const int16_t v : voice.previous) add(static_cast<uint16_t>(v));
        }
        for (const auto& device : voice.mix)
            for (const auto& id : device)
                for (const auto& channel : id)
                    for (uint32_t bus = 0; bus < 4; ++bus) {
                        add(channel.volume[bus]);
                        add(static_cast<uint16_t>(channel.delta[bus]));
                    }
    }
    return hash;
}

void CafeRuntime::ax_offload_sync() {
    if (!ax_off_ || ax_off_->mode != axoff::Mode::thread) return;
    auto& off = *ax_off_;
    off.syncs.fetch_add(1, std::memory_order_relaxed);
    off.pipe.drain();
    for (size_t index = 0; index < ax_voices_.size(); ++index) {
        if (ax_decode_reset_[index]) continue;  // the guest's values are newer than the chain's
        ax_voices_[index].previous = off.chain[index].previous;
        ax_voices_[index].pred_scale = off.chain[index].pred_scale;
        ax_decode_reset_[index] = true;  // equal now; the next snapshot reloads the chain from the voice
    }
}

// AXInit / AXQuit / savestate load: mixes still in the pipeline belong to the old voices, and guest memory may
// have been replaced.
void CafeRuntime::ax_offload_restart() {
    ax_decode_reset_.fill(true);
    if (!ax_off_) return;
    auto& off = *ax_off_;
    if (off.mode == axoff::Mode::thread) off.pipe.drain();
    off.valid_from = off.next_seq;
    off.current = nullptr;
    off.known_zero = 0;
    off.guest_final = true;
}

// The stock advance_audio_voice without the capture diagnostics (mixer side).
bool CafeRuntime::ax_advance_voice(const GuestMemory& memory, AxVoice& voice) {
    const int16_t sample = ax_decode_sample(memory, voice);
    voice.previous[1] = voice.previous[0];
    voice.previous[0] = sample;
    if (voice.current_offset ==
        ax_relative_offset(voice.end_data, voice.end_offset, voice.sample_data, voice.format)) {
        ++voice.loop_count;
        if (!voice.looping) {
            voice.playing = false;
            return false;
        }
        voice.current_offset = voice.loop_offset;
        voice.sample_data = voice.loop_data;
        voice.pred_scale = voice.loop_pred_scale;
        if (!voice.streaming) {
            voice.previous = voice.loop_previous;
        }
        return true;
    }
    ++voice.current_offset;
    if (voice.format == 0 && (voice.current_offset & 0xF) < 2) {
        voice.pred_scale = memory.read8(voice.sample_data + voice.current_offset / 2, 0);
        voice.current_offset += 2;
    }
    return true;
}

// Decode + resample + bus mix of one snapshot: the voice loop of mix_audio_frame on copies of the voices.
void CafeRuntime::ax_run_mix_job(const GuestMemory& memory, AxMixJob& job, AxOffloadState& state) {
    uint64_t touched = 0;
    const uint32_t renderer = job.renderer_samples;
    for (uint32_t entry = 0; entry < job.count; ++entry) {
        AxVoice& voice = job.voices[entry].voice;
        auto& chain = state.chain[job.voices[entry].index];
        if (!job.voices[entry].reset) {
            voice.previous = chain.previous;
            voice.pred_scale = chain.pred_scale;
        }
        std::array<int64_t, kAxSamples> voice_samples;
        uint32_t voice_sample_count = 0;
        for (uint32_t sample_index = 0; sample_index < renderer && voice.playing; ++sample_index) {
            const int16_t decoded = ax_decode_sample(memory, voice);
            const int64_t sample = static_cast<int64_t>(decoded) * voice.volume / 0x8000;
            voice_samples[sample_index] = sample;
            ++voice_sample_count;
            voice.volume = static_cast<uint16_t>(std::clamp<int32_t>(
                static_cast<int32_t>(voice.volume) + voice.volume_delta, 0, UINT16_MAX));
            voice.fraction += voice.ratio;
            while (voice.fraction >= 0x10000 && voice.playing) {
                voice.fraction -= 0x10000;
                ax_advance_voice(memory, voice);
            }
        }
        chain.previous = voice.previous;
        chain.pred_scale = voice.pred_scale;
        for (uint32_t device = 0; device < kAxDevices.size(); ++device) {
            for (uint32_t id = 0; id < kAxDevices[device]; ++id) {
                for (uint32_t channel = 0; channel < kAxChannels[device]; ++channel) {
                    auto& mix = voice.mix[device][id][channel];
                    for (uint32_t bus = 0; bus < 4; ++bus) {
                        auto& gain = mix.volume[bus];
                        const int16_t delta = mix.delta[bus];
                        if (gain == 0 && delta == 0) continue;
                        const uint32_t plane = ax_plane_id(ax_slot(device, id), bus, channel);
                        auto& output = state.accumulator[plane];
                        if ((touched >> plane & 1) == 0) {
                            output.fill(0);
                            touched |= uint64_t{1} << plane;
                        }
                        for (uint32_t i = 0; i < voice_sample_count; ++i) {
                            output[i] += voice_samples[i] * gain / 0x8000;
                            gain = static_cast<uint16_t>(std::clamp<int32_t>(
                                static_cast<int32_t>(gain) + delta, 0, UINT16_MAX));
                        }
                    }
                }
            }
        }
    }
    job.nonzero = 0;
    for (uint32_t plane = 0; plane < kAxPlanes; ++plane) {
        if ((touched >> plane & 1) == 0) continue;
        const auto& input = state.accumulator[plane];
        AxRaw& raw = job.raw[plane];
        uint32_t any = 0;
        for (uint32_t i = 0; i < kAxSamples; ++i) {
            const auto value = static_cast<uint32_t>(
                static_cast<int32_t>(std::clamp<int64_t>(input[i], INT32_MIN, INT32_MAX)));
            any |= value;
            raw[i] = NWII_BSWAP32(value);
        }
        if (any != 0) job.nonzero |= uint64_t{1} << plane;
    }
}

// What one AX frame of the stock mix does to a playing voice, without its samples: offset, loop state, playing
// flag, SRC fraction, volume and mix ramps. Closed form while the frame stays clear of the end / loop point
// (returns true), sample by sample otherwise.
bool CafeRuntime::ax_advance_voice_params(AxVoice& voice) {
    const uint32_t renderer = audio_renderer_samples_;
    uint32_t steps = 0;
    bool fast = false;
    if (voice.playing && voice.fraction < 0x10000 && voice.ratio < 0x80000000u &&
        (voice.format != 0 || voice.sample_data != 0)) {
        const uint64_t total = uint64_t{voice.fraction} + uint64_t{renderer} * voice.ratio;
        const uint64_t advances = total >> 16;
        const uint32_t end =
            ax_relative_offset(voice.end_data, voice.end_offset, voice.sample_data, voice.format);
        uint64_t first = voice.current_offset;
        uint64_t last;
        if (voice.format != 0) {
            last = first + advances;
        } else {
            // ADPCM: 14 sample nibbles after 2 header nibbles in every 16
            if (renderer != 0 && (first & 0xF) < 2) first += 2;
            if ((first & 0xF) < 2) {
                last = UINT64_MAX;  // no sample this frame and parked on a header: not a fast case
            } else {
                const uint64_t nibble = (first >> 4) * 14 + (first & 0xF) - 2 + advances;
                last = (nibble / 14) * 16 + nibble % 14 + 2;
            }
        }
        // the offsets compared with the end point this frame are first .. last - 1
        if (last <= UINT32_MAX && (end < first || end >= last)) {
            voice.current_offset = static_cast<uint32_t>(last);
            voice.fraction = static_cast<uint32_t>(total & 0xFFFF);
            steps = renderer;
            fast = true;
        }
    }
    if (!fast) {
        for (uint32_t sample_index = 0; sample_index < renderer && voice.playing; ++sample_index) {
            skip_audio_header(voice);  // decode_audio_sample's side effect
            ++steps;
            voice.fraction += voice.ratio;
            while (voice.fraction >= 0x10000 && voice.playing) {
                voice.fraction -= 0x10000;
                advance_audio_voice_silent(voice);
            }
        }
    }
    // a constant delta clamps the same way in one step as in `steps`
    voice.volume = static_cast<uint16_t>(std::clamp<int64_t>(
        static_cast<int64_t>(voice.volume) + static_cast<int64_t>(voice.volume_delta) * steps, 0, UINT16_MAX));
    for (uint32_t device = 0; device < kAxDevices.size(); ++device) {
        for (uint32_t id = 0; id < kAxDevices[device]; ++id) {
            for (uint32_t channel = 0; channel < kAxChannels[device]; ++channel) {
                auto& mix = voice.mix[device][id][channel];
                for (uint32_t bus = 0; bus < 4; ++bus) {
                    if (mix.delta[bus] == 0) continue;
                    mix.volume[bus] = static_cast<uint16_t>(std::clamp<int64_t>(
                        static_cast<int64_t>(mix.volume[bus]) + static_cast<int64_t>(mix.delta[bus]) * steps, 0,
                        UINT16_MAX));
                }
            }
        }
    }
    return fast;
}

void CafeRuntime::ax_offload_begin() {
    auto& off = *ax_off_;
    const bool threaded = off.mode == axoff::Mode::thread;
    const uint64_t seq = off.next_seq++;
    AxMixJob& job = off.pipe.slot(seq);
    job.renderer_samples = audio_renderer_samples_;
    job.count = 0;
    job.error = nullptr;
    uint32_t fast = 0, slow = 0;
    for (uint32_t index = 0; index < ax_voices_.size(); ++index) {
        auto& voice = ax_voices_[index];
        if (!voice.acquired || !voice.playing) continue;
        auto& entry = job.voices[job.count++];
        entry.index = static_cast<uint8_t>(index);
        entry.reset = !threaded || ax_decode_reset_[index];
        entry.voice = voice;
        ax_decode_reset_[index] = false;
        (ax_advance_voice_params(voice) ? fast : slow) += 1;
        const uint32_t address = kAxVoiceBase + index * kAxVoiceSize;
        image_.memory.write32(address + 4, voice.playing, 0);
        image_.memory.write32(address + 0x40,
            ax_relative_offset(voice.sample_data, voice.current_offset, voice.data, voice.format), 0);
    }
    off.frames.fetch_add(1, std::memory_order_relaxed);
    off.fast_voices.fetch_add(fast, std::memory_order_relaxed);
    off.slow_voices.fetch_add(slow, std::memory_order_relaxed);

    const AxMixJob* result = nullptr;
    if (!threaded) {
        const uint64_t t0 = ax_now_ns();
        ax_run_mix_job(image_.memory, job, off);
        off.mix_ns.fetch_add(ax_now_ns() - t0, std::memory_order_relaxed);
        // same frame: the voices keep the ADPCM history the stock mix would have left
        for (uint32_t entry = 0; entry < job.count; ++entry) {
            auto& voice = ax_voices_[job.voices[entry].index];
            voice.previous = job.voices[entry].voice.previous;
            voice.pred_scale = job.voices[entry].voice.pred_scale;
        }
        result = &job;
    } else {
        if (!off.pipe.started()) off.pipe.start(&AxOffloadState::run, &off);
        off.pipe.post();
        if (seq >= off.valid_from + off.delay) {
            const uint64_t want = seq - off.delay;
            if (off.pipe.done() <= want) {
                const uint64_t t0 = ax_now_ns();
                if (off.pipe.wait(want)) off.waits.fetch_add(1, std::memory_order_relaxed);
                off.wait_ns.fetch_add(ax_now_ns() - t0, std::memory_order_relaxed);
            }
            result = &off.pipe.slot(want);
            if (result->error) {
                // a guest fault in a sample read: raise it on the guest thread, as the stock mix would
                const std::exception_ptr error = result->error;
                off.current = nullptr;
                std::rethrow_exception(error);
            }
        }
    }
    off.current = result;

    uint32_t written = 0, skipped = 0;
    for (uint32_t device = 0; device < kAxDevices.size(); ++device) {
        for (uint32_t id = 0; id < kAxDevices[device]; ++id) {
            const uint32_t slot = ax_slot(device, id);
            for (uint32_t bus = 0; bus < 4; ++bus) {
                const uint32_t base = bus == 0 ? kAxFinalMixData[device] : ax_aux_data(device, id, bus - 1);
                if (bus != 0) {
                    image_.memory.write32(base + kAxAuxInfo, kAxChannels[device], 0);
                    image_.memory.write32(base + kAxAuxInfo + 4, audio_renderer_samples_, 0);
                }
                for (uint32_t channel = 0; channel < kAxChannels[device]; ++channel) {
                    const uint32_t samples = ax_plane_address(device, id, bus, channel);
                    if (bus != 0) image_.memory.write32(base + channel * 4, samples, 0);
                    const uint32_t plane = ax_plane_id(slot, bus, channel);
                    const uint64_t bit = uint64_t{1} << plane;
                    if (result != nullptr && (result->nonzero & bit) != 0) {
                        image_.memory.write_bytes(samples, ax_raw_bytes(result->raw[plane]), 0);
                        off.known_zero &= ~bit;
                        ++written;
                    } else if ((off.known_zero & bit) != 0) {
                        ++skipped;
                        if (off.verify) ax_offload_verify_zero(samples);
                    } else {
                        image_.memory.write_bytes(samples, ax_raw_bytes(kAxZeroRaw), 0);
                        off.known_zero |= bit;
                        ++written;
                    }
                }
            }
        }
    }
    off.planes_written.fetch_add(written, std::memory_order_relaxed);
    off.planes_skipped.fetch_add(skipped, std::memory_order_relaxed);
    off.report_voices += job.count;
    if (off.report_every != 0 && (seq + 1) % off.report_every == 0) {
        // per AX frame since the last line (2000 AX frames = 6 s of sound)
        const AxOffloadStats now = ax_offload_stats();
        const AxOffloadStats& last = off.report_last;
        const double n = static_cast<double>(off.report_every);
        std::fprintf(stderr,
            "nxaudio6: offload mode=%s delay=%u ax_frames=%llu voices/f=%.1f slow/f=%.2f planes_written/f=%.1f "
            "skipped/f=%.1f waits=%llu wait_us/f=%.1f mix_us/f=%.1f verify_fail=%llu\n",
            axoff::mode_name(off.mode), threaded ? off.delay : 0u, static_cast<unsigned long long>(now.frames),
            static_cast<double>(off.report_voices) / n, static_cast<double>(now.slow_voices - last.slow_voices) / n,
            static_cast<double>(now.planes_written - last.planes_written) / n,
            static_cast<double>(now.planes_skipped - last.planes_skipped) / n,
            static_cast<unsigned long long>(now.waits - last.waits),
            static_cast<double>(now.wait_ns - last.wait_ns) / 1e3 / n,
            static_cast<double>(now.mix_ns - last.mix_ns) / 1e3 / n,
            static_cast<unsigned long long>(now.verify_failures));
        off.report_last = now;
        off.report_voices = 0;
    }
}

void CafeRuntime::ax_offload_verify_zero(uint32_t samples) {
    AxRaw raw;
    image_.memory.read_bytes(samples, {reinterpret_cast<uint8_t*>(raw.data()), sizeof(raw)}, 0);
    if (raw == kAxZeroRaw) return;
    const uint64_t n = ax_off_->verify_failures.fetch_add(1, std::memory_order_relaxed);
    if (n < 8) std::fprintf(stderr, "nxaudio6: VERIFY-FAIL plane %08X is not zero (#%llu)\n", samples,
                            static_cast<unsigned long long>(n + 1));
}

// A guest aux callback is about to get this buffer: its planes are the guest's from here on.
void CafeRuntime::ax_offload_guest_aux(uint32_t data) {
    for (uint32_t device = 0; device < kAxDevices.size(); ++device) {
        for (uint32_t id = 0; id < kAxDevices[device]; ++id) {
            for (uint32_t bus = 0; bus < 3; ++bus) {
                if (ax_aux_data(device, id, bus) != data) continue;
                for (uint32_t channel = 0; channel < kAxChannels[device]; ++channel)
                    ax_off_->known_zero &= ~(uint64_t{1} << ax_plane_id(ax_slot(device, id), bus + 1, channel));
            }
        }
    }
}

bool CafeRuntime::ax_offload_host_final() const { return !ax_off_->guest_final; }
uint32_t CafeRuntime::ax_offload_final_count() const { return ax_off_->final_count; }
const std::array<std::array<int32_t, 144>, 2>& CafeRuntime::ax_offload_final_planes() const {
    return ax_off_->final_planes;
}

// finish_audio_device with the main plane taken from the mix result instead of guest memory (nothing writes it
// between the begin stage and here), and nothing done for a channel that is silent with no aux return, or that
// neither a guest final-mix callback nor the host capture will read.
void CafeRuntime::ax_offload_finish(size_t device) {
    auto& off = *ax_off_;
    const auto configured = device_upsample_stages_.find(static_cast<uint32_t>(device));
    const bool before_final = configured == device_upsample_stages_.end() || configured->second == 0;
    const uint32_t count = before_final ? kAxSamples : audio_renderer_samples_;
    image_.memory.write16(kAxFinalMixData[device] + 6, static_cast<uint16_t>(count), 0);
    uint32_t written = 0, skipped = 0;
    const bool observed = final_mix_callbacks_[device] != 0;  // guest code reads the buffer after this
    for (uint32_t id = 0; id < kAxDevices[device]; ++id) {
        const uint32_t slot = ax_slot(static_cast<uint32_t>(device), id);
        const bool any_return = aux_processed_[slot][0] || aux_processed_[slot][1] || aux_processed_[slot][2];
        for (uint32_t channel = 0; channel < kAxChannels[device]; ++channel) {
            const uint32_t plane = ax_plane_id(slot, 0, channel);
            const uint64_t bit = uint64_t{1} << plane;
            const bool main_nonzero = off.current != nullptr && (off.current->nonzero & bit) != 0;
            const bool heard = device == 0 && channel < 2;
            if (!observed && !heard) {
                // no guest callback gets this buffer and the host captures only TV left / right: the plane keeps
                // the begin-stage mix until capture clears it, a few host instructions from here
                ++skipped;
                continue;
            }
            if (!main_nonzero && !any_return) {
                // zeros in, zeros out; the plane is zero in guest memory since the begin stage
                if (heard) off.final_planes[channel].fill(0);
                ++skipped;
                continue;
            }
            const uint32_t main = ax_plane_address(static_cast<uint32_t>(device), id, 0, channel);
            AxPlane output{};
            if (main_nonzero) {
                const AxRaw& raw = off.current->raw[plane];
                for (uint32_t i = 0; i < kAxSamples; ++i) output[i] = static_cast<int32_t>(NWII_BSWAP32(raw[i]));
            }
            std::array<int32_t, kAxSamples> input{};
            std::array<AxPlane, 3> returns{};
            for (uint32_t bus = 0; bus < 3; ++bus) {
                if (!aux_processed_[slot][bus]) continue;
                const uint32_t samples = ax_aux_data(static_cast<uint32_t>(device), id, bus) +
                    kAxSamplesOffset + channel * kAxSampleStride;
                returns[bus] = read_ax_plane(image_.memory, samples, true);
            }
            for (uint32_t i = 0; i < audio_renderer_samples_; ++i) {
                int64_t mixed = output[i];
                for (uint32_t bus = 0; bus < 3; ++bus) {
                    if (!aux_processed_[slot][bus]) continue;
                    mixed += static_cast<int64_t>(returns[bus][i]) * aux_return_volume_[slot][bus] / 0x8000;
                }
                input[i] = static_cast<int32_t>(std::clamp<int64_t>(mixed, INT16_MIN, INT16_MAX));
            }
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t position = i * audio_renderer_samples_;
                const uint32_t index = position / count;
                const uint32_t next = std::min(index + 1, static_cast<uint32_t>(audio_renderer_samples_ - 1));
                const int64_t value = (static_cast<int64_t>(input[index]) * (count - position % count) +
                    static_cast<int64_t>(input[next]) * (position % count)) / count;
                output[i] = static_cast<int32_t>(value);
            }
            AxRaw raw;
            uint32_t any = 0;
            for (uint32_t i = 0; i < kAxSamples; ++i) {
                any |= static_cast<uint32_t>(output[i]);
                raw[i] = NWII_BSWAP32(static_cast<uint32_t>(output[i]));
            }
            if (any == 0 && (off.known_zero & bit) != 0) {
                ++skipped;
            } else {
                image_.memory.write_bytes(main, ax_raw_bytes(raw), 0);
                if (any == 0) off.known_zero |= bit;
                else off.known_zero &= ~bit;
                ++written;
            }
            if (heard) off.final_planes[channel] = output;
        }
    }
    // a registered final-mix callback is guest code with this buffer in r3
    if (final_mix_callbacks_[device] != 0) {
        for (uint32_t id = 0; id < kAxDevices[device]; ++id)
            for (uint32_t channel = 0; channel < kAxChannels[device]; ++channel)
                off.known_zero &= ~(uint64_t{1} << ax_plane_id(ax_slot(static_cast<uint32_t>(device), id), 0, channel));
    }
    if (device == 0) {
        off.final_count = count;
        off.guest_final = final_mix_callbacks_[0] != 0;
    }
    off.planes_written.fetch_add(written, std::memory_order_relaxed);
    off.planes_skipped.fetch_add(skipped, std::memory_order_relaxed);
}

// capture_audio_frame's clear of the device's final-mix planes.
void CafeRuntime::ax_offload_clear(size_t device) {
    auto& off = *ax_off_;
    uint32_t written = 0, skipped = 0;
    for (uint32_t id = 0; id < kAxDevices[device]; ++id) {
        for (uint32_t channel = 0; channel < kAxChannels[device]; ++channel) {
            const uint64_t bit = uint64_t{1} << ax_plane_id(ax_slot(static_cast<uint32_t>(device), id), 0, channel);
            const uint32_t samples = ax_plane_address(static_cast<uint32_t>(device), id, 0, channel);
            if ((off.known_zero & bit) != 0) {
                ++skipped;
                if (off.verify) ax_offload_verify_zero(samples);
                continue;
            }
            image_.memory.write_bytes(samples, ax_raw_bytes(kAxZeroRaw), 0);
            off.known_zero |= bit;
            ++written;
        }
    }
    if (device == 0) off.guest_final = true;  // the host copy is spent
    off.planes_written.fetch_add(written, std::memory_order_relaxed);
    off.planes_skipped.fetch_add(skipped, std::memory_order_relaxed);
}

bool CafeRuntime::audio_callback_current(AudioCallbackStage stage, uint32_t data,
                                         uint32_t function, uint32_t user_data) const {
    if (stage == AudioCallbackStage::aux) {
        for (const auto& [key, callback] : aux_callbacks_) {
            const auto [device, id, bus] = key;
            if (ax_aux_data(device, id, bus) == data) return callback.first == function && callback.second == user_data;
        }
        return false;
    }
    if (stage == AudioCallbackStage::final) {
        for (size_t device = 0; device < kAxFinalMixData.size(); ++device) {
            if (kAxFinalMixData[device] == data) return final_mix_callbacks_[device] == function;
        }
        return false;
    }
    return true;
}

bool CafeRuntime::prepare_audio_frame_works(uint32_t data) { return data == kAxFinalMixData[0]; }

bool CafeRuntime::is_audio_frame_callback(uint32_t function) const {
    if (function == 0) return false;
    if (function == frame_callback_) return true;
    return std::find(app_frame_callbacks_.begin(), app_frame_callbacks_.end(), function) != app_frame_callbacks_.end();
}

std::unique_lock<std::recursive_mutex> CafeRuntime::ax_guard() {
    std::unique_lock<std::recursive_mutex> guard(ax_mutex_, std::defer_lock);
    if (ax_lock_on_ && !cbungated::t_skip_lock) guard.lock();
    return guard;
}

bool CafeRuntime::begin_audio_callback_at(AudioCallbackStage stage, uint32_t data, uint64_t generation) {
    // test negative control only (set_ax_lock_skip_in_job_for_test): this thread's guards are no-ops for the job
    struct Skip {
        bool on;
        explicit Skip(bool s) : on(s) { if (on) cbungated::t_skip_lock = true; }
        ~Skip() { if (on) cbungated::t_skip_lock = false; }
    } skip(ax_lock_skip_job_);
    const auto guard = ax_guard();
    if (generation != audio_generation_) return false;
    begin_audio_callback(stage, data);
    return true;
}

bool CafeRuntime::prepare_audio_frame_at(uint32_t data, uint64_t generation) {
    const auto guard = ax_guard();
    if (generation != audio_generation_) return false;
    prepare_audio_frame(data);
    return true;
}

void CafeRuntime::begin_audio_callback(AudioCallbackStage stage, uint32_t data) {
    const auto guard = ax_guard();
    if (stage == AudioCallbackStage::begin) {
        aux_processed_ = {};
        if (audio_silent_) {
            advance_audio_frame_silent();
            return;
        }
        if (ax_off_) ax_offload_begin();
        else mix_audio_frame();
    }
    if (stage == AudioCallbackStage::aux && ax_off_) ax_offload_guest_aux(data);
    if (stage == AudioCallbackStage::final) {
        for (size_t device = 0; device < kAxFinalMixData.size(); ++device) {
            if (kAxFinalMixData[device] != data) continue;
            if (ax_off_) ax_offload_finish(device);
            else finish_audio_device(device);
        }
    }
}

void CafeRuntime::end_audio_callback(AudioCallbackStage stage, uint32_t data) {
    const auto guard = ax_guard();
    if (stage == AudioCallbackStage::aux) {
        if (audio_capture_ && data == ax_aux_data(0, 0, 2))
            audio_capture_->planes("tv-auxc-after", image_.memory, data + kAxSamplesOffset, audio_renderer_samples_, audio_renderer_samples_ * 1000 / 3);
        for (uint32_t slot = 0; slot < 3; ++slot) {
            for (uint32_t bus = 0; bus < 3; ++bus) {
                if (data == kAxAuxBase + (slot * 3 + bus) * kAxAuxStride) {
                    aux_processed_[slot][bus] = true;
                }
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_MUSIC_TRACE") != nullptr) {
            static std::atomic<uint64_t> frames{};
            const uint64_t sequence = frames.fetch_add(1, std::memory_order_relaxed) + 1;
            if (sequence <= 8 || sequence % 1000 == 0) {
                std::fprintf(stderr, "MUSIC-AUX completed=%llu data=%08X\n",
                    static_cast<unsigned long long>(sequence), data);
            }
        }
    }
    if (stage == AudioCallbackStage::final) capture_audio_frame(data);
}

void CafeRuntime::prepare_audio_frame(uint32_t data) {
    if (data == kAxFinalMixData[0]) {
        const auto guard = ax_guard();
        const audiocost::Scope cost;  // nxaudio: host mix-path time (runtime/audio_cost.h)
        benchcnt::ax_frames.fetch_add(1, std::memory_order_relaxed);
        aux_processed_ = {};
        if (audio_silent_) {
            advance_audio_frame_silent();
            return;
        }
        if (ax_off_) {
            ax_offload_begin();
            ax_offload_finish(0);
            return;
        }
        mix_audio_frame();
        finish_audio_device(0);
    }
}

void CafeRuntime::capture_audio_frame(uint32_t data) {
    if (audio_silent_) return;
    const auto guard = ax_guard();
    const audiocost::Scope cost;  // nxaudio: host mix-path time (runtime/audio_cost.h)
    size_t device = 0;
    while (device < kAxFinalMixData.size() &&
           kAxFinalMixData[device] != data) {
        ++device;
    }
    if (device == kAxFinalMixData.size()) {
        return;
    }

    if (device == 0) {
        auto& frame = audio_frames_[audio_write_];
        uint32_t nonzero_samples = 0;
        int32_t peak = 0;
        // fable-L2: no guest final-mix callback touched the buffer, so the host copy of finish is what is there
        const bool host_final = ax_off_ && ax_offload_host_final();
        const uint32_t count = host_final ? ax_offload_final_count() : image_.memory.read16(data + 6, 0);
        const uint32_t input_count = count == 96 ? 96 : kAxSamples;
        if (audio_capture_)
            audio_capture_->planes("tv-postfinal", image_.memory, data + kAxSamplesOffset, input_count, input_count * 1000 / 3);
        std::array<AxPlane, 2> planes = host_final ? ax_offload_final_planes() : std::array<AxPlane, 2>{
            read_ax_plane(image_.memory, data + kAxSamplesOffset, audio_bulk_),
            read_ax_plane(image_.memory, data + kAxSamplesOffset + kAxSampleStride, audio_bulk_)};
        if (!remix_matrices_.empty()) {
            const uint32_t count_out = image_.memory.read16(data + 10, 0);
            const auto channels = count_out ? count_out : kAxChannels[0];
            if (auto it = remix_matrices_.find({0, channels, 2}); it != remix_matrices_.end()) {
                std::array<std::array<double, kAxSamples>, 2> mixed{};
                for (uint32_t ch = 0; ch < channels; ++ch) {
                    const auto input = ch < 2 ? planes[ch] : read_ax_plane(
                        image_.memory, data + kAxSamplesOffset + ch * kAxSampleStride, audio_bulk_);
                    for (uint32_t out = 0; out < 2; ++out) {
                        const double gain = std::bit_cast<float>(image_.memory.read32(
                            it->second + 4 * (out * channels + ch), 0));
                        if (!std::isfinite(gain) || gain == 0) continue;
                        for (uint32_t n = 0; n < input_count; ++n)
                            mixed[out][n] += gain * static_cast<int16_t>(input[n]);
                    }
                }
                for (uint32_t out = 0; out < 2; ++out)
                    for (uint32_t n = 0; n < input_count; ++n)
                        planes[out][n] = static_cast<int32_t>(std::clamp(mixed[out][n], -32768., 32767.));
            }
        }
        for (uint32_t index = 0; index < kAxSamples; ++index) {
            for (uint32_t channel = 0; channel < 2; ++channel) {
                const uint32_t position = index * input_count;
                const uint32_t first = position / kAxSamples;
                const uint32_t next = std::min(first + 1, input_count - 1);
                const int32_t a = static_cast<int16_t>(planes[channel][first]);
                const int32_t b = static_cast<int16_t>(planes[channel][next]);
                const auto mixed = static_cast<int16_t>((static_cast<int64_t>(a) * (kAxSamples - position % kAxSamples) +
                    static_cast<int64_t>(b) * (position % kAxSamples)) / kAxSamples);
                const auto sample = static_cast<int16_t>(
                    (int32_t{mixed} * device_volume_[ax_slot(0, 0)]) / 0x8000);
                frame[index * 2 + channel] = sample;
                nonzero_samples += sample != 0;
                peak = std::max(peak, std::abs(static_cast<int32_t>(sample)));
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_AUDIO_TRACE") != nullptr) {
            static std::atomic<uint64_t> captured_frames{};
            const uint64_t sequence =
                captured_frames.fetch_add(1, std::memory_order_relaxed) + 1;
            if (sequence <= 128 || sequence % 120 == 0) {
                std::fprintf(stderr,
                             "AUDIO_CAPTURE seq=%llu nonzero=%u peak=%d "
                             "queued=%zu\n",
                             static_cast<unsigned long long>(sequence),
                             nonzero_samples, peak, audio_count_);
            }
        }
        if (audio_capture_ && audio_capture_->active) {
            std::array<int32_t, kAudioFrameSamples> output{};
            std::copy(frame.begin(), frame.end(), output.begin());
            audio_capture_->write("host-output", output, 48000, 2);
        }
        audio_write_ = (audio_write_ + 1) % audio_frames_.size();
        if (NWII_CACHED_GETENV("NWIIU_NX_AUDIO_TRIAL")) {
            axtrial::stats().completed.fetch_add(1, std::memory_order_relaxed);
            if (audio_count_ == audio_frames_.size()) axtrial::stats().overflow.fetch_add(1, std::memory_order_relaxed);
        }
        if (audio_count_ == audio_frames_.size()) {
            audio_read_ = (audio_read_ + 1) % audio_frames_.size();
        } else {
            ++audio_count_;
        }
        // asa-audio-1231: AX production gaps for the AUDIO-OUT line; host output energy for AX-MIX.
        static const bool stats_on = NWII_CACHED_GETENV("NWIIU_AUDIO_STATS") != nullptr;
        if (stats_on) {
            audiodiag::ax_gap().record(static_cast<int64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count()));
        }
        if (ax_mix_trace_on()) {
            const std::lock_guard lock(ax_mix_trace_mutex());
            static const bool offload_note = [this] {  // the offload mixer has no trace hooks: say so once
                if (ax_off_) std::fprintf(stderr, "AX-MIX note: NWIIU_AUDIO_OFFLOAD is on, mix columns stay -99 "
                                                  "(only out_db is measured)\n");
                return true;
            }();
            (void)offload_note;
            auto& energy = ax_mix_energy();
            const auto& out = audio_frames_[(audio_write_ + audio_frames_.size() - 1) % audio_frames_.size()];
            for (uint32_t index = 0; index < kAxSamples; ++index) {
                energy.add(audiodiag::MixEnergy::kOut, out[index * 2]);
                energy.add(audiodiag::MixEnergy::kOut + 1, out[index * 2 + 1]);
            }
            energy.out_samples += kAxSamples;
            if (++energy.frames >= 333) {
                std::fprintf(stderr, "%s\n", energy.line().c_str());
                energy = {};
            }
        }
    }

    if (device == 1 && ax_mix_trace_on()) {  // DRC0 final mix as the game left it (GamePad speaker; not played)
        const std::lock_guard lock(ax_mix_trace_mutex());
        auto& energy = ax_mix_energy();
        const uint32_t count = std::min<uint32_t>(image_.memory.read16(data + 6, 0), kAxSamples);
        for (uint32_t ch = 0; ch < 2; ++ch) {
            const auto plane = read_ax_plane(image_.memory, data + kAxSamplesOffset + ch * kAxSampleStride, audio_bulk_);
            for (uint32_t i = 0; i < count; ++i) energy.add(audiodiag::MixEnergy::kDrcFinal + ch, plane[i]);
        }
        energy.drcf_samples += count;
    }
    if (ax_off_) {
        ax_offload_clear(device);
        return;
    }
    for (uint32_t slot = 0;
         slot < kAxChannels[device] * kAxDevices[device]; ++slot) {
        const uint32_t samples =
            data + kAxSamplesOffset + slot * kAxSampleStride;
        write_ax_plane(image_.memory, samples, {}, audio_bulk_);
    }
}

bool CafeRuntime::pop_audio_frame(
    std::array<int16_t, kAudioFrameSamples>& samples) {
    if (audio_count_ == 0) {
        return false;
    }
    samples = audio_frames_[audio_read_];
    if (NWII_CACHED_GETENV("NWIIU_AUDIO_TRACE") != nullptr) {
        static std::atomic<uint64_t> popped_frames{};
        const uint64_t sequence =
            popped_frames.fetch_add(1, std::memory_order_relaxed) + 1;
        if (sequence <= 128 || sequence % 120 == 0) {
            uint32_t nonzero_samples = 0;
            int32_t peak = 0;
            for (const int16_t sample : samples) {
                nonzero_samples += sample != 0;
                peak = std::max(peak, std::abs(static_cast<int32_t>(sample)));
            }
            std::fprintf(stderr,
                         "AUDIO_POP seq=%llu nonzero=%u peak=%d queued=%zu\n",
                         static_cast<unsigned long long>(sequence),
                         nonzero_samples, peak, audio_count_);
        }
    }
    audio_read_ = (audio_read_ + 1) % audio_frames_.size();
    --audio_count_;
    return true;
}

void CafeRuntime::service_audio_frame() {
    if (machine_ == nullptr) {
        return;
    }
    // 800 stereo samples cover one 60 Hz vblank. Color Splash requests a
    // swap interval of two (30 Hz), so its audio callbacks must advance twice
    // as far per rendered frame to keep Cafe audio at 48 kHz.
    const uint32_t interval =
        std::clamp(gx2_.state().swap_interval, 1u, 4u);
    queue_audio_samples(800 * interval);
}

void CafeRuntime::service_audio_frames(uint32_t frames) {
    if (machine_ == nullptr || frames == 0) return;
    queue_audio_samples(frames * kAxSamples);
}

uint32_t CafeRuntime::audio_frames_pending() const {
    return machine_ != nullptr ? machine_->pending_audio_frames() : 0;
}

void CafeRuntime::service_audio_clock(uint64_t monotonic_ns, uint32_t restart_ms) {
    if (machine_ == nullptr) return;
    if (audio_host_ns_ == 0) {
        audio_host_ns_ = monotonic_ns;
        // Prime one video interval, then produce solely by elapsed host time.
        queue_audio_samples(800 * std::clamp(gx2_.state().swap_interval, 1u, 4u));
        return;
    }
    const uint64_t elapsed = monotonic_ns >= audio_host_ns_ ? monotonic_ns - audio_host_ns_ : 0;
    audio_host_ns_ = monotonic_ns;
    // Preserve elapsed time across slow frames. After a long load or pause
    // refill the initial reserve without carrying extra latency into gameplay.
    const uint64_t bounded = elapsed > 100'000'000
        ? std::clamp(restart_ms, 1u, 100u) * 1'000'000ULL : elapsed;
    const uint64_t numerator = bounded * 48000 + audio_host_fraction_;
    audio_host_fraction_ = numerator % 1'000'000'000;
    queue_audio_samples(static_cast<uint32_t>(numerator / 1'000'000'000));
}

void CafeRuntime::queue_audio_samples(uint32_t samples) {
    audio_sample_phase_ += samples;
    if (NWII_CACHED_GETENV("NWIIU_NX_AUDIO_TRIAL")) {
        const auto n = audio_sample_phase_ / kAxSamples;
        axtrial::stats().requested.fetch_add(n, std::memory_order_relaxed);
        axtrial::stats().last.store(n, std::memory_order_relaxed);
    }
    while (audio_sample_phase_ >= kAxSamples) {
        audio_sample_phase_ -= kAxSamples;
        machine_->queue_ax_frame(frame_callback_, frame_core_);
        for (size_t i = 0; i < app_frame_callbacks_.size(); ++i) {
            if (app_frame_callbacks_[i])
                machine_->queue_ax_frame(app_frame_callbacks_[i], app_frame_cores_[i]);
        }
        machine_->queue_audio_callback(0, {}, AudioCallbackStage::begin);
        if (audio_silent_) continue;  // nxbest3: no aux / final-mix callbacks (their only product is sound)
        if (audio_aux_enabled_) {
        for (const auto& [key, callback] : aux_callbacks_) {
            const auto [device, id, bus] = key;
            const uint32_t data = ax_aux_data(device, id, bus);
            machine_->queue_audio_callback(callback.first,
                {data, callback.second, data + kAxAuxInfo}, AudioCallbackStage::aux);
        }
        }
        for (size_t device = 0; device < final_mix_callbacks_.size(); ++device) {
            machine_->queue_audio_callback(final_mix_callbacks_[device],
                {kAxFinalMixData[device], 0, 0}, AudioCallbackStage::final);
        }
    }
}

void CafeRuntime::register_handler(std::string module, std::string symbol,
                                   HleHandler handler) {
    // nxcnt: guest heap calls, counted once here for every MEMAllocFrom* / MEMFreeTo* handler.
    if (const auto id = cnt::heap_id(module, symbol); id != cnt::kCount) {
        handler = [id, inner = std::move(handler)](CPUContext& cpu, GuestMemory& memory) {
            cnt::add(id);
            return inner(cpu, memory);
        };
    }
    // best5d (HW 12-23 crash on the title's first A press with sound on: "STOP guest_fault: invalid AX voice",
    // address 0): an AX voice call with a NULL voice is ignored and returns 0 instead of stopping the title. The game
    // keeps a NULL handle when a voice could not be had (our pool never steals a lower-priority voice as AX does).
    // Logged (first 16) with the caller and counted; a non-NULL invalid/unacquired voice still faults.
    if ((module == "snd_core" || module == "sndcore2") && is_ax_voice_call(symbol)) {
        handler = [this, name = symbol, inner = std::move(handler)](CPUContext& cpu, GuestMemory& memory) {
            if (cpu.gpr[3] != 0) return inner(cpu, memory);
            const uint64_t n = ax_null_voice_calls_.fetch_add(1, std::memory_order_relaxed);
            if (n < 16)
                std::fprintf(stderr, "AX-NULL-VOICE %s lr=%08X r4=%08X (ignored, #%llu)\n", name.c_str(), cpu.lr,
                             cpu.gpr[4], static_cast<unsigned long long>(n + 1));
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        };
    }
    if (NWII_CACHED_GETENV("NWIIU_MUSIC_TRACE") != nullptr &&
        (module == "snd_core" || module == "sndcore2") &&
        (symbol == "AXRegisterAuxCallback" || symbol == "AXSetAuxReturnVolume" ||
         symbol == "AXRegisterDeviceFinalMixCallback")) {
        handler = [name = module + "::" + symbol, inner = std::move(handler)](
                      CPUContext& cpu, GuestMemory& memory) {
            static std::atomic<uint32_t> reports{};
            if (reports.fetch_add(1, std::memory_order_relaxed) < 128) {
                std::fprintf(stderr,
                    "MUSIC-CALL symbol=%s lr=%08X args=%08X/%08X/%08X/%08X/%08X\n",
                    name.c_str(), cpu.lr, cpu.gpr[3], cpu.gpr[4], cpu.gpr[5],
                    cpu.gpr[6], cpu.gpr[7]);
            }
            return inner(cpu, memory);
        };
    }
    // fableF2: one predicate for the record wrapper and the import cache's kRecordable flag (gx2_gate.h).
    const bool records_display_command = gx2gate::records_display_command(module, symbol);
    if (records_display_command) {
        const uint32_t command =
            gx2_.register_display_list_handler(symbol, handler);
        handler = display_command_handler(gx2_, command, std::move(handler));
    }
    // Flight recorder: GX2 calls (verbose) and H264 calls (light) record the
    // symbol hash and the first three argument registers. The wrapper is
    // installed only when the recorder is on, so off costs nothing.
    if (flightrec::on() && (module == "gx2" || module == "h264")) {
        const bool light = module != "gx2";
        if (light || flightrec::verbose()) {
            const uint64_t name_hash = flightrec::hash_str(symbol.c_str());
            const uint16_t ev =
                light ? flightrec::EvImportCall : flightrec::EvGx2Call;
            handler = [name_hash, ev, handler = std::move(handler)](
                          CPUContext& cpu, GuestMemory& memory) {
                flightrec::rec(ev, name_hash, cpu.gpr[3], cpu.gpr[4],
                               cpu.gpr[5]);
                return handler(cpu, memory);
            };
        }
    }
    // nxpark (runtime/yield_park.h event mode, runtime/suspend_wait.h): calls that release something a parked
    // poller may be waiting for report a park event after they ran. Thread calls name the thread (r3 on entry)
    // whose suspend state may have changed. Installed only with NWIIU_YIELD_PARK_EVENT / NWIIU_SUSPEND_WAIT on.
    if (module == "coreinit" && CafeCoreinit::park_events_wanted()) {
        const bool thread_call = symbol == "OSSuspendThread" || symbol == "OSResumeThread" ||
                                 symbol == "OSContinueThread" || symbol == "OSRunThread";
        const bool release_call = symbol == "OSSignalSemaphore" || symbol == "OSSignalEvent" ||
                                  symbol == "OSSignalEventAll" || symbol == "OSSendMessage" ||
                                  symbol == "OSJamMessage" || symbol == "OSSignalCond" ||
                                  symbol == "OSWakeupThread";
        if (thread_call || release_call) {
            handler = [this, thread_call, inner = std::move(handler)](CPUContext& cpu, GuestMemory& memory) {
                const uint32_t thread = thread_call ? cpu.gpr[3] : 0;
                const HleAction action = inner(cpu, memory);
                if (machine_ != nullptr) machine_->coreinit().park_event(thread);
                return action;
            };
        }
    }
    if (startup_trace::enabled()) {
        handler = [name = module + "::" + symbol, inner = std::move(handler)](CPUContext& cpu, GuestMemory& memory) {
            startup_trace::Operation timing(name);
            return inner(cpu, memory);
        };
    }
    // nxcbgate: every AX import also takes the AX lock (a no-op unless NWIIU_CB_UNGATED is on), outermost, so the
    // deferred stage work of a borrowed callback (no gate) never overlaps an import on another core.
    if (module == "snd_core" || module == "sndcore2" || module == "snd_user" || module == "snduser2") {
        handler = [this, inner = std::move(handler)](CPUContext& cpu, GuestMemory& memory) {
            const auto guard = ax_guard();
            return inner(cpu, memory);
        };
    }
    auto module_it = handlers_.try_emplace(std::move(module)).first;
    if (module_it->first == "snd_core") {
        auto& compatibility_handlers = handlers_["sndcore2"];
        if (!compatibility_handlers.contains(symbol)) {
            compatibility_handlers.emplace(symbol, handler);
        }
    }
    const auto [handler_it, inserted] =
        module_it->second.emplace(std::move(symbol), std::move(handler));
    if (!inserted) {
        throw std::invalid_argument("Cafe handler pair already registered: " +
                                    module_it->first + "::" +
                                    handler_it->first);
    }
}

void CafeRuntime::register_imports(
    Executor& executor, const std::map<uint32_t, uint32_t>& guest_imports) const {
    size_t missing_count = 0;

    for (const auto& [address, target] : image_.imports) {
        if (auto guest = guest_imports.find(address); guest != guest_imports.end()) {
            executor.register_hle(address, [pc = guest->second](CPUContext& cpu, GuestMemory&) {
                cpu.pc = pc;
                return HleAction::reschedule;
            });
            continue;
        }
        // _iob is data, initialized by CafeCoreinit at its import address.
        if (target.module == "coreinit" &&
            (target.symbol == "_iob" || target.symbol == "environ" ||
             target.symbol == "__gh_FOPEN_MAX" ||
             target.symbol == "__cpp_exception_init_ptr" ||
             target.symbol == "__cpp_exception_cleanup_ptr")) {
            continue;  // data, initialized by CafeCoreinit
        }
        const auto module = handlers_.find(target.module);

        if (module != handlers_.end()) {
            const auto handler = module->second.find(target.symbol);

            if (handler != module->second.end()) {
                executor.register_hle(address, handler->second);
                if (const auto fast = fast_handlers_.find(target.module + "::" + target.symbol);
                    fast != fast_handlers_.end()) {
                    executor.register_fast_hle(address, fast->second);
                }
                continue;
            }
        }

        // An import the executor already serves (the SWHD tier's stop addresses, registered at executor construction
        // with NWIIU_SWHD_CPU=1): not missing, and a bring-up stub there would collide (ASA: "HLE address already
        // registered" at boot with NWIIU_STUB_MISSING_HLE=1 in its profile).
        if (executor.has_hle(address)) {
            continue;
        }
        ++missing_count;
        std::cout << "MISSING HLE: " << target.module << "::"
                  << target.symbol << " at 0x" << std::hex << address
                  << std::dec << '\n';
        // Bring-up aid (default off): NWIIU_STUB_MISSING_HLE=1 installs a stub
        // that returns 0 in r3 and logs its first call, so one run lists every
        // missing import a title reaches instead of stopping at the first.
        if (stub_missing_hle()) {
            executor.register_hle(address, missing_hle_stub(target));
        }
    }

    std::cout << "Total missing HLE imports: " << missing_count << '\n';
}
} // namespace nwii::runtime
