// nxm2: SDL3 core subset for NativeU on Horizon: init, one fixed 1280x720 "window", properties, hints, errors,
// time. Gamepad = libnx HID (nxm3, below); events and audio are inert here (audout comes later).
#include "runtime/thread_cpu.h"
#include "nx/audio_ring.h"
#include "nx/audio_transition.h"
#include "runtime/load_block.h"
#include "nx/fake_hid.h"
#include "runtime/pad_read_stats.h"
#include "nx/hid_map.h"
#include "runtime/thread_role.h"
#include "nx/nx_platform.h"
#include "nx/sdl_nx.h"

#include <SDL3/SDL.h>
#include <switch.h>

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "nx/pcm_level.h"

#include <map>
#include <mutex>
#include <memory>
#include <string>
#include <thread>
#include <variant>

namespace {
std::recursive_mutex g_mutex;
thread_local char t_error[512];

struct Props {
    std::map<std::string, std::variant<Sint64, void*>> values;
};
std::map<SDL_PropertiesID, Props> g_props;
SDL_PropertiesID g_next_props = 1;
std::map<std::string, std::string> g_hints;

struct NxWindow {
    int w{1280}, h{720};
    SDL_PropertiesID props{0};
};
NxWindow g_window;

const auto g_t0 = std::chrono::steady_clock::now();
bool g_keys[SDL_SCANCODE_COUNT]{};
}  // namespace

// nxbest3 NWIIU_NX_AUDIO=1: audout output pump (default off: the stream stays inert, as before). 48 kHz s16 stereo,
// three 1024-frame buffers (21.3 ms each, ~64 ms queued), on its own thread (role audio: core 2, priority 0x2B), paced
// by audout buffer release: each released buffer is refilled from the ring at once, silence for what is missing.
struct SDL_AudioStream {
    nwii::nx::audio::Ring ring{65536};  // nxaudio3: ~1365 ms, 256 KiB (was 8192 = 170 ms; adaptive pacing queues up to 800 ms)
    std::atomic<float> gain{1.0f};
    std::atomic<bool> running{false};
    std::atomic<bool> pump_done{true};   // nxfix2: DestroyAudioStream waits for the pump to leave
    std::atomic<uint64_t> buffers_played{0};
    nwii::nx::pcm::Level level;          // best7 nxpcm: is the PCM sound or zeros
    bool live{false};
    // nxaudio5: transition fade / stall loop (nx/audio_transition.h; off = the ring's own fill + concealment)
    std::unique_ptr<nwii::nx::audio::Transition> trans;
    std::atomic<uint64_t> t_fades_out{0}, t_fades_in{0}, t_quiet_ms{0}, t_trimmed_ms{0}, t_loops{0}, t_aborts{0};
    std::atomic<uint32_t> t_state{0};
    // nxaudio5 NWIIU_NX_AUDIO_DUMP=<path>: the final PCM (s16 stereo 48 kHz, raw) + <path>.csv (one row per buffer:
    // index, real frames, queued, transition state, weight, load hint). Diagnostics (rig) only; capped by
    // NWIIU_NX_AUDIO_DUMP_S (default 600 s).
    std::FILE* dump{nullptr};
    std::FILE* dump_meta{nullptr};
    uint64_t dump_left{0};
};
namespace {
constexpr uint32_t kOutFrames = 1024;
constexpr uint32_t kOutBuffers = 3;
// one audout buffer: ring -> out (transition state machine when on), stats, dump
void pump_fill(SDL_AudioStream* s, int16_t* out, uint32_t frames) {
    const uint32_t q = s->ring.queued();
    const bool hint = nwii::runtime::loadblock::episode_open_flag().load(std::memory_order_relaxed);
    const float gain = s->gain.load(std::memory_order_relaxed);
    uint32_t real;
    if (s->trans) {
        auto& t = *s->trans;
        real = t.pop(s->ring, out, frames, hint);
        if (gain < 1.0f)
            for (uint32_t i = 0; i < frames * 2; ++i) out[i] = static_cast<int16_t>(static_cast<float>(out[i]) * (gain < 0 ? 0 : gain));
        s->t_state.store(static_cast<uint32_t>(t.state()), std::memory_order_relaxed);
        s->t_fades_out.store(t.fades_out(), std::memory_order_relaxed);
        s->t_fades_in.store(t.fades_in(), std::memory_order_relaxed);
        s->t_quiet_ms.store(t.quiet_frames() / 48, std::memory_order_relaxed);
        s->t_trimmed_ms.store(t.trimmed() / 48, std::memory_order_relaxed);
        s->t_loops.store(t.loops(), std::memory_order_relaxed);
        s->t_aborts.store(t.aborts(), std::memory_order_relaxed);
    } else {
        real = s->ring.pop_fill(out, frames, gain);
    }
    s->level.add(out, frames * 2);  // best7 nxpcm
    if (s->dump != nullptr && s->dump_left >= frames) {
        std::fwrite(out, 4, frames, s->dump);
        s->dump_left -= frames;
        if (s->dump_meta != nullptr)
            std::fprintf(s->dump_meta, "%llu,%u,%u,%u,%.3f,%d\n", static_cast<unsigned long long>(s->buffers_played.load()),
                         real, q, s->trans ? static_cast<unsigned>(s->trans->state()) : 0u,
                         s->trans ? static_cast<double>(s->trans->weight()) : 0.0, hint ? 1 : 0);
        if (s->buffers_played.load(std::memory_order_relaxed) % 64 == 0) {
            std::fflush(s->dump);
            if (s->dump_meta != nullptr) std::fflush(s->dump_meta);
        }
        if (s->dump_left < frames) {
            std::fclose(s->dump);
            s->dump = nullptr;
            if (s->dump_meta != nullptr) std::fclose(s->dump_meta);
            s->dump_meta = nullptr;
        }
    }
}
void audio_pump(SDL_AudioStream* s) {
    struct Done { SDL_AudioStream* s; ~Done() { s->pump_done.store(true, std::memory_order_release); } } done{s};
    nwii::runtime::threadrole::apply(nwii::runtime::threadrole::Role::audio);
    constexpr size_t bytes = kOutFrames * 4;  // already 0x1000 aligned
    AudioOutBuffer bufs[kOutBuffers]{};
    for (uint32_t i = 0; i < kOutBuffers; ++i) {
        void* mem = std::aligned_alloc(0x1000, bytes);
        bufs[i].buffer = mem;
        bufs[i].buffer_size = bytes;
        bufs[i].data_size = bytes;
        bufs[i].data_offset = 0;
        pump_fill(s, static_cast<int16_t*>(mem), kOutFrames);
        armDCacheFlush(mem, bytes);
        audoutAppendAudioOutBuffer(&bufs[i]);
    }
    while (s->running.load(std::memory_order_relaxed)) {
        AudioOutBuffer* released = nullptr;
        u32 count = 0;
        if (R_FAILED(audoutWaitPlayFinish(&released, &count, 100'000'000ull)) || released == nullptr) continue;
        pump_fill(s, static_cast<int16_t*>(released->buffer), kOutFrames);
        armDCacheFlush(released->buffer, bytes);
        audoutAppendAudioOutBuffer(released);
        s->buffers_played.fetch_add(1, std::memory_order_relaxed);
        nwii::runtime::thrcensus::beat();
    }
}
SDL_AudioStream* g_audio_stream = nullptr;  // the pump's stream (static in SDL_OpenAudioDeviceStream)
// nxaudio: the pump is a libnx Thread, not a std::thread. With std::thread(...).detach() the process hit
// std::terminate (no active exception) ~15 ms after the pump started (Ryujinx, every NWIIU_NX_AUDIO=1 run since nxbest3;
// the title never reached the first guest run). A libnx thread with an explicit stack, priority and core is also what
// the devkitPro audout examples and SDL's Switch backend use.
constexpr size_t kPumpStack = 64 * 1024;
constexpr int kPumpPrio = 0x2B;
Thread g_pump_thread{};
bool g_pump_thread_open = false;
void audio_pump_entry(void* arg) { audio_pump(static_cast<SDL_AudioStream*>(arg)); }
}  // namespace

bool nx_sdl_audio_line(char* out, unsigned n) {
    SDL_AudioStream* s = g_audio_stream;
    if (s == nullptr || !s->live) return false;
    std::snprintf(out, n, "nxbest3: audout buffers=%llu underruns=%llu silent_ms=%llu concealed_ms=%llu dropped_ms=%llu queued_ms=%u"
                  " pcm_loud=%llu/%llu pcm_peak=%d",
                  static_cast<unsigned long long>(s->buffers_played.load()),
                  static_cast<unsigned long long>(s->ring.underruns()),
                  static_cast<unsigned long long>(s->ring.silent_frames() / 48),
                  static_cast<unsigned long long>(s->ring.concealed_frames() / 48),
                  static_cast<unsigned long long>(s->ring.dropped() / 48), s->ring.queued() / 48,
                  static_cast<unsigned long long>(s->level.loud.load()),
                  static_cast<unsigned long long>(s->level.buffers.load()), s->level.take_peak());
    if (s->trans) {  // nxaudio5
        const size_t used = std::strlen(out);
        if (used < n)
            std::snprintf(out + used, n - used, " | nxaudio5: %s state=%u fades_out=%llu fades_in=%llu aborts=%llu quiet_ms=%llu trimmed_ms=%llu loops=%llu",
                          s->trans->config().mode == nwii::nx::audio::TransitionMode::loop ? "loop" : "fade",
                          s->t_state.load(), static_cast<unsigned long long>(s->t_fades_out.load()),
                          static_cast<unsigned long long>(s->t_fades_in.load()),
                          static_cast<unsigned long long>(s->t_aborts.load()),
                          static_cast<unsigned long long>(s->t_quiet_ms.load()),
                          static_cast<unsigned long long>(s->t_trimmed_ms.load()),
                          static_cast<unsigned long long>(s->t_loops.load()));
    }
    return true;
}

extern "C" {

// ---------------------------------------------------------------- init / errors / time
bool SDL_Init(SDL_InitFlags) { return true; }
bool SDL_InitSubSystem(SDL_InitFlags) { return true; }
void SDL_Quit(void) {}
void SDL_QuitSubSystem(SDL_InitFlags) {}
void SDL_CleanupTLS(void) {}

bool SDL_SetError(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(t_error, sizeof t_error, fmt, ap);
    va_end(ap);
    return false;
}
const char* SDL_GetError(void) { return t_error; }

void SDL_Log(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    nwii::nx::log("SDL: %s", buf);
}

Uint64 SDL_GetTicks(void) {
    return Uint64(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_t0).count());
}
Uint64 SDL_GetTicksNS(void) {
    return Uint64(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - g_t0).count());
}
void SDL_Delay(Uint32 ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
int SDL_GetVersion(void) { return SDL_VERSION; }
void SDL_free(void* p) { std::free(p); }
size_t SDL_strlen(const char* s) { return std::strlen(s); }

const char* SDL_GetPixelFormatName(SDL_PixelFormat format) {
    switch (format) {
    case SDL_PIXELFORMAT_RGBA32: return "SDL_PIXELFORMAT_RGBA32";
    case SDL_PIXELFORMAT_BGRA32: return "SDL_PIXELFORMAT_BGRA32";
    default: return "SDL_PIXELFORMAT_UNKNOWN";
    }
}

SDL_GPUTextureFormat SDL_GetGPUTextureFormatFromPixelFormat(SDL_PixelFormat format) {
    switch (format) {
    case SDL_PIXELFORMAT_RGBA32: return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    case SDL_PIXELFORMAT_BGRA32: return SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
    default: return SDL_GPU_TEXTUREFORMAT_INVALID;
    }
}

// ---------------------------------------------------------------- properties / hints
SDL_PropertiesID SDL_CreateProperties(void) {
    std::lock_guard lock(g_mutex);
    const SDL_PropertiesID id = g_next_props++;
    g_props[id];
    return id;
}
void SDL_DestroyProperties(SDL_PropertiesID id) {
    std::lock_guard lock(g_mutex);
    g_props.erase(id);
}
bool SDL_SetNumberProperty(SDL_PropertiesID id, const char* name, Sint64 value) {
    std::lock_guard lock(g_mutex);
    g_props[id].values[name] = value;
    return true;
}
Sint64 SDL_GetNumberProperty(SDL_PropertiesID id, const char* name, Sint64 def) {
    std::lock_guard lock(g_mutex);
    auto it = g_props.find(id);
    if (it == g_props.end()) return def;
    auto v = it->second.values.find(name);
    if (v == it->second.values.end() || !std::holds_alternative<Sint64>(v->second)) return def;
    return std::get<Sint64>(v->second);
}
bool SDL_SetPointerProperty(SDL_PropertiesID id, const char* name, void* value) {
    std::lock_guard lock(g_mutex);
    g_props[id].values[name] = value;
    return true;
}
void* SDL_GetPointerProperty(SDL_PropertiesID id, const char* name, void* def) {
    std::lock_guard lock(g_mutex);
    auto it = g_props.find(id);
    if (it == g_props.end()) return def;
    auto v = it->second.values.find(name);
    if (v == it->second.values.end() || !std::holds_alternative<void*>(v->second)) return def;
    return std::get<void*>(v->second);
}

bool SDL_SetHint(const char* name, const char* value) {
    std::lock_guard lock(g_mutex);
    g_hints[name] = value ? value : "";
    return true;
}
bool SDL_SetHintWithPriority(const char* name, const char* value, SDL_HintPriority) { return SDL_SetHint(name, value); }
const char* SDL_GetHint(const char* name) {
    std::lock_guard lock(g_mutex);
    auto it = g_hints.find(name);
    return it == g_hints.end() ? nullptr : it->second.c_str();
}
bool SDL_ResetHint(const char* name) {
    std::lock_guard lock(g_mutex);
    g_hints.erase(name);
    return true;
}

// ---------------------------------------------------------------- window / display
SDL_Window* SDL_CreateWindow(const char*, int, int, SDL_WindowFlags) {
    return reinterpret_cast<SDL_Window*>(&g_window);
}
void SDL_DestroyWindow(SDL_Window*) {}
SDL_WindowFlags SDL_GetWindowFlags(SDL_Window*) { return SDL_WINDOW_INPUT_FOCUS | SDL_WINDOW_FULLSCREEN; }
SDL_WindowID SDL_GetWindowID(SDL_Window*) { return 1; }
bool SDL_GetWindowSize(SDL_Window*, int* w, int* h) {
    if (w) *w = g_window.w;
    if (h) *h = g_window.h;
    return true;
}
bool SDL_SetWindowTitle(SDL_Window*, const char*) { return true; }
bool SDL_SetWindowAlwaysOnTop(SDL_Window*, bool) { return true; }
bool SDL_SetWindowFullscreen(SDL_Window*, bool) { return true; }
bool SDL_SetWindowFullscreenMode(SDL_Window*, const SDL_DisplayMode*) { return true; }
bool SDL_SetWindowPosition(SDL_Window*, int, int) { return true; }
bool SDL_SetWindowSize(SDL_Window*, int, int) { return true; }
SDL_PropertiesID SDL_GetWindowProperties(SDL_Window*) {
    if (!g_window.props) g_window.props = SDL_CreateProperties();
    return g_window.props;
}
SDL_DisplayID* SDL_GetDisplays(int* count) {
    auto* ids = static_cast<SDL_DisplayID*>(std::calloc(2, sizeof(SDL_DisplayID)));
    ids[0] = 1;
    if (count) *count = 1;
    return ids;
}
SDL_DisplayID SDL_GetPrimaryDisplay(void) { return 1; }
bool SDL_GetDisplayUsableBounds(SDL_DisplayID, SDL_Rect* rect) {
    *rect = SDL_Rect{0, 0, 1280, 720};
    return true;
}

// ---------------------------------------------------------------- events / keyboard / mouse
// SDL normally refreshes controller state while pumping events. The input
// reader consumes this cached state when the separate polling thread is off.
bool SDL_PollEvent(SDL_Event*) { SDL_PumpEvents(); return false; }
void SDL_PumpEvents(void) { SDL_UpdateGamepads(); }
bool SDL_PushEvent(SDL_Event*) { return true; }
bool SDL_HasEvent(Uint32) { return false; }
bool SDL_HasEvents(Uint32, Uint32) { return false; }
SDL_Window* SDL_GetKeyboardFocus(void) { return reinterpret_cast<SDL_Window*>(&g_window); }
const bool* SDL_GetKeyboardState(int* numkeys) {
    if (numkeys) *numkeys = SDL_SCANCODE_COUNT;
    return g_keys;
}
SDL_Scancode SDL_GetScancodeFromName(const char*) { return SDL_SCANCODE_UNKNOWN; }
bool SDL_CaptureMouse(bool) { return true; }

// ---------------------------------------------------------------- audio (inert unless NWIIU_NX_AUDIO=1)
SDL_AudioStream* SDL_OpenAudioDeviceStream(SDL_AudioDeviceID, const SDL_AudioSpec* spec, SDL_AudioStreamCallback, void*) {
    static SDL_AudioStream stream{};
    const char* on = std::getenv("NWIIU_NX_AUDIO");
    if (on == nullptr || on[0] != '1' || stream.live) return &stream;
    if (spec != nullptr && (spec->freq != 48000 || spec->channels != 2 || spec->format != SDL_AUDIO_S16)) {
        nwii::nx::log("nxbest3: audout needs 48 kHz s16 stereo (got %d Hz, %d ch): audio stays off", spec->freq,
                      spec->channels);
        return &stream;
    }
    Result rc = audoutInitialize();
    if (R_SUCCEEDED(rc)) rc = audoutStartAudioOut();
    nwii::nx::log("nxbest3: audout init rc=0x%x rate=%u channels=%u format=%d", rc, audoutGetSampleRate(),
                  audoutGetChannelCount(), static_cast<int>(audoutGetPcmFormat()));
    if (R_FAILED(rc)) return &stream;
    {   // nxaudio2: underrun concealment (repeat recent audio instead of silence); NWIIU_NX_AUDIO_CONCEAL=0 turns it off
        const char* cv = std::getenv("NWIIU_NX_AUDIO_CONCEAL");
        stream.ring.set_conceal(cv == nullptr || cv[0] != '0');
        nwii::nx::log("nxaudio2: underrun concealment %s", stream.ring.conceal() ? "on" : "off");
    }
    {   // nxaudio5: transition fade / stall loop (replaces the concealment when on)
        const auto tc = nwii::nx::audio::parse_transition([](const char* k) { return static_cast<const char*>(std::getenv(k)); });
        if (tc.mode != nwii::nx::audio::TransitionMode::off) {
            stream.trans = std::make_unique<nwii::nx::audio::Transition>(tc);
            nwii::nx::log("nxaudio5: transition %s fade_out_ms=%u fade_in_ms=%u low_ms=%u hint_low_ms=%u stall_ms=%u resume_ms=%u keep_ms=%u loop_ms=%u xfade_ms=%u out_load_ms=%u in_load_ms=%u quiet_drain_pct=%u probe_ms=%u/%u",
                          tc.mode == nwii::nx::audio::TransitionMode::loop ? "stall-loop" : "fade", tc.fade_out / 48,
                          tc.fade_in / 48, tc.low / 48, tc.hint_low / 48, tc.stall / 48, tc.resume_hold / 48,
                          tc.keep / 48, tc.loop_len / 48, tc.loop_xfade / 48, tc.fade_out_load / 48, tc.fade_in_load / 48,
                          tc.quiet_drain_pct, tc.probe / 48, tc.probe_every / 48);
        }
        if (const char* dp = std::getenv("NWIIU_NX_AUDIO_DUMP"); dp != nullptr && dp[0] != '\0' && dp[0] != '0') {
            const char* ds = std::getenv("NWIIU_NX_AUDIO_DUMP_S");
            long sec = ds != nullptr ? std::strtol(ds, nullptr, 10) : 600;
            sec = sec < 1 ? 1 : sec > 3600 ? 3600 : sec;
            stream.dump = std::fopen(dp, "wb");
            if (stream.dump != nullptr) {
                std::setvbuf(stream.dump, nullptr, _IOFBF, 256 * 1024);
                stream.dump_left = static_cast<uint64_t>(sec) * 48000;
                const std::string meta = std::string(dp) + ".csv";
                stream.dump_meta = std::fopen(meta.c_str(), "w");
                if (stream.dump_meta != nullptr) std::fprintf(stream.dump_meta, "buffer,real,queued,state,weight,hint\n");
            }
            nwii::nx::log("nxaudio5: AUDIO-DUMP %s %s (%ld s max)", dp, stream.dump != nullptr ? "open" : "FAILED", sec);
        }
    }
    stream.running = true;
    stream.pump_done = false;
    rc = threadCreate(&g_pump_thread, audio_pump_entry, &stream, nullptr, kPumpStack, kPumpPrio, -2);
    if (R_SUCCEEDED(rc)) {
        g_pump_thread_open = true;
        rc = threadStart(&g_pump_thread);
    }
    if (R_FAILED(rc)) {
        nwii::nx::log("nxaudio: audout pump thread failed rc=0x%x: audio stays off", rc);
        if (g_pump_thread_open) threadClose(&g_pump_thread);
        g_pump_thread_open = false;
        stream.running = false;
        stream.pump_done = true;
        audoutStopAudioOut();
        audoutExit();
        return &stream;
    }
    g_audio_stream = &stream;
    stream.live = true;
    return &stream;
}
void SDL_DestroyAudioStream(SDL_AudioStream* s) {
    if (s == nullptr) return;
    s->running = false;  // the pump ends at its next release (<= 100 ms); wait for it, bounded
    for (int i = 0; i < 60 && !s->pump_done.load(std::memory_order_acquire); ++i) svcSleepThread(50'000'000ll);
    if (g_pump_thread_open && s->pump_done.load(std::memory_order_acquire)) {
        threadWaitForExit(&g_pump_thread);
        threadClose(&g_pump_thread);
        g_pump_thread_open = false;
        audoutStopAudioOut();
        audoutExit();
        s->live = false;
        if (s->dump != nullptr) { std::fclose(s->dump); s->dump = nullptr; }  // nxaudio5
        if (s->dump_meta != nullptr) { std::fclose(s->dump_meta); s->dump_meta = nullptr; }
    }
}
bool SDL_ResumeAudioStreamDevice(SDL_AudioStream*) { return true; }
bool SDL_PutAudioStreamData(SDL_AudioStream* s, const void* data, int bytes) {
    if (s != nullptr && s->live && data != nullptr && bytes > 0)
        s->ring.push(static_cast<const int16_t*>(data), static_cast<uint32_t>(bytes) / 4);
    return true;
}
// queued = the ring plus about two of the three audout buffers (the device's own queue)
int SDL_GetAudioStreamQueued(SDL_AudioStream* s) {
    return s != nullptr && s->live ? static_cast<int>((s->ring.queued() + 2 * kOutFrames) * 4) : 0;
}
float SDL_GetAudioStreamGain(SDL_AudioStream* s) { return s != nullptr ? s->gain.load() : 1.0f; }
bool SDL_SetAudioStreamGain(SDL_AudioStream* s, float g) {
    if (s != nullptr) s->gain = g;
    return true;
}
bool SDL_SetAudioStreamFrequencyRatio(SDL_AudioStream*, float) { return true; }
bool SDL_SetAudioStreamGetCallback(SDL_AudioStream*, SDL_AudioStreamCallback, void*) { return true; }
const char* SDL_GetCurrentAudioDriver(void) { return std::getenv("NWIIU_NX_AUDIO") && std::getenv("NWIIU_NX_AUDIO")[0] == '1' ? "nx-audout" : "nx-null"; }

}  // extern "C"

// ---------------------------------------------------------------- gamepads (nxm3: libnx HID)
// One always-present virtual gamepad (id 1) fed by libnx's padUpdate over Player 1 + handheld: handheld,
// Pro Controller and a Joy-Con pair all merge into that state. Buttons/sticks map in nx/hid_map.h. The Wii U
// pad script (NWIIU_PAD_SCRIPT) is read inside the runtime and works unchanged on top of this.
static_assert(HidNpadButton_A == nwii::nx::hid_bit::A && HidNpadButton_B == nwii::nx::hid_bit::B &&
              HidNpadButton_X == nwii::nx::hid_bit::X && HidNpadButton_Y == nwii::nx::hid_bit::Y &&
              HidNpadButton_StickL == nwii::nx::hid_bit::StickL && HidNpadButton_StickR == nwii::nx::hid_bit::StickR &&
              HidNpadButton_L == nwii::nx::hid_bit::L && HidNpadButton_R == nwii::nx::hid_bit::R &&
              HidNpadButton_ZL == nwii::nx::hid_bit::ZL && HidNpadButton_ZR == nwii::nx::hid_bit::ZR &&
              HidNpadButton_Plus == nwii::nx::hid_bit::Plus && HidNpadButton_Minus == nwii::nx::hid_bit::Minus &&
              HidNpadButton_Left == nwii::nx::hid_bit::Left && HidNpadButton_Up == nwii::nx::hid_bit::Up &&
              HidNpadButton_Right == nwii::nx::hid_bit::Right && HidNpadButton_Down == nwii::nx::hid_bit::Down,
              "hid_map.h bit values must match libnx");

namespace {
PadState g_pad;
bool g_pad_ready = false;
nwii::nx::SdlPadState g_pad_state;
std::mutex g_pad_mutex;  // SDL_UpdateGamepads is called from the render and the fast pad threads

nwii::nx::PadActivity g_pad_activity;      // under g_pad_mutex
nwii::nx::FakeHidRoute g_fake_hid;         // nxinput: NWIIU_NX_FAKE_HID (test only)
uint64_t g_fake_samples = 0;               // under g_pad_mutex
nwii::nx::HidPad g_pad_first;              // the first sample with input (for the boot log)
uint32_t g_pad_first_style = 0, g_pad_first_handheld = 0;

void pad_init_once() {
    if (g_pad_ready) return;
    // Player 1 + handheld (padInitializeDefault), every standard style: Pro Controller / handheld / Joy-Con pair /
    // single left or right Joy-Con. Touch is initialised too (harmless; the GamePad touch screen has no source yet).
    // nxhandheldA: the npad configuration itself is shared with the profile picker (configured once per process).
    nx_hid_setup();
    padInitializeDefault(&g_pad);
    g_pad_ready = true;
}

constexpr SDL_JoystickID kPadId = 1;
SDL_Gamepad* pad_handle() {
    static int dummy;
    return reinterpret_cast<SDL_Gamepad*>(&dummy);
}

const SDL_GamepadButton kButtonOrder[] = {
    SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
    SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_GUIDE, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_STICK,
    SDL_GAMEPAD_BUTTON_RIGHT_STICK, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
    SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT,
    SDL_GAMEPAD_BUTTON_DPAD_RIGHT};
static_assert(sizeof(kButtonOrder) / sizeof(kButtonOrder[0]) == int(nwii::nx::PadButton::Count), "PadButton order");
const SDL_GamepadAxis kAxisOrder[] = {SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, SDL_GAMEPAD_AXIS_RIGHTX,
                                      SDL_GAMEPAD_AXIS_RIGHTY, SDL_GAMEPAD_AXIS_LEFT_TRIGGER,
                                      SDL_GAMEPAD_AXIS_RIGHT_TRIGGER};
}  // namespace

extern "C" {
int SDL_AddGamepadMappingsFromFile(const char*) { return 0; }
SDL_JoystickID* SDL_GetGamepads(int* count) {
    auto* ids = static_cast<SDL_JoystickID*>(std::calloc(2, sizeof(SDL_JoystickID)));
    ids[0] = kPadId;
    if (count) *count = 1;
    return ids;
}
SDL_Gamepad* SDL_OpenGamepad(SDL_JoystickID) {
    std::lock_guard<std::mutex> lock(g_pad_mutex);
    pad_init_once();
    return pad_handle();
}
void SDL_CloseGamepad(SDL_Gamepad*) {}
bool SDL_GamepadConnected(SDL_Gamepad*) { return true; }
void SDL_UpdateGamepads(void) {
    std::lock_guard<std::mutex> lock(g_pad_mutex);
    pad_init_once();
    // Multiple pumps per frame share a coherent button and stick sample.
    static Uint64 next_sample{};
    const auto now = SDL_GetTicksNS();
    if (now < next_sample) return;
    next_sample = now + 4000000;
    padUpdate(&g_pad);
    nwii::nx::HidPad in;
    in.buttons = padGetButtons(&g_pad);
    const HidAnalogStickState l = padGetStickPos(&g_pad, 0), r = padGetStickPos(&g_pad, 1);
    in.lx = l.x; in.ly = l.y; in.rx = r.x; in.ry = r.y;
    // nxinput: NWIIU_NX_FAKE_HID (test only, nx/fake_hid.h) ORs scripted HID bits in here, below SDL, so Ryujinx
    // (no pad) exercises the same path a physical pad takes.
    static const bool fake_on = [] {
        const char* v = std::getenv("NWIIU_NX_FAKE_HID");
        if (v == nullptr || *v == '\0') return false;
        g_fake_hid.parse(v);
        std::fprintf(stderr, "NX-FAKE-HID presses=%d segments=%d rejected=%d value=%s\n", g_fake_hid.presses,
                     g_fake_hid.segs, g_fake_hid.rejected, v);
        if (g_fake_hid.segs > 1) {
            nwii::runtime::pad_stats::file_event_hook().store(+[](const char* path) {
                std::lock_guard<std::mutex> lock(g_pad_mutex);
                const uint64_t now = g_fake_hid.swap_clock
                    ? nwii::runtime::pad_stats::counters().swap.load(std::memory_order_relaxed)
                    : armTicksToNs(armGetSystemTick()) / 1000000ull;
                if (g_fake_hid.on_file(path, now))
                    std::fprintf(stderr, "NX-FAKE-HID segment=%d file=%s\n", g_fake_hid.active, path);
            });
        }
        return g_fake_hid.presses > 0;
    }();
    if (fake_on) {
        const uint64_t now = g_fake_hid.swap_clock
            ? nwii::runtime::pad_stats::counters().swap.load(std::memory_order_relaxed)
            : armTicksToNs(armGetSystemTick()) / 1000000ull;
        const uint64_t fake = g_fake_hid.buttons_at(now);
        if (fake != 0) ++g_fake_samples;
        in.buttons |= fake;
    }
    g_pad_state = nwii::nx::map_hid_to_sdl(in);
    if (g_pad_activity.step(in)) {
        g_pad_first = in;
        g_pad_first_style = padGetStyleSet(&g_pad);
        g_pad_first_handheld = padIsHandheld(&g_pad) ? 1u : 0u;
    }
}
Sint16 SDL_GetGamepadAxis(SDL_Gamepad*, SDL_GamepadAxis axis) {
    std::lock_guard<std::mutex> lock(g_pad_mutex);
    for (int i = 0; i < int(nwii::nx::PadAxis::Count); ++i) {
        if (kAxisOrder[i] == axis) return g_pad_state.axes[i];
    }
    return 0;
}
bool SDL_GetGamepadButton(SDL_Gamepad*, SDL_GamepadButton button) {
    std::lock_guard<std::mutex> lock(g_pad_mutex);
    for (int i = 0; i < int(nwii::nx::PadButton::Count); ++i) {
        if (kButtonOrder[i] == button) return (g_pad_state.buttons >> i) & 1u;
    }
    return false;
}
// nxslow: real names. The input bindings resolve their defaults ("start", "dpup", "+lefttrigger", "-leftx" ...)
// through these; returning INVALID left only A/B/X/Y bound on the Switch (no d-pad, +/-, L/R, ZL/ZR, sticks).
SDL_GamepadAxis SDL_GetGamepadAxisFromString(const char* name) {
    const int i = nwii::nx::pad_axis_from_name(name);
    return i < 0 ? SDL_GAMEPAD_AXIS_INVALID : kAxisOrder[i];
}
SDL_GamepadButton SDL_GetGamepadButtonFromString(const char* name) {
    const int i = nwii::nx::pad_button_from_name(name);
    return i < 0 ? SDL_GAMEPAD_BUTTON_INVALID : kButtonOrder[i];
}
const char* SDL_GetGamepadStringForAxis(SDL_GamepadAxis axis) {
    for (int i = 0; i < int(nwii::nx::PadAxis::Count); ++i)
        if (kAxisOrder[i] == axis) return nwii::nx::kPadAxisNames[i];
    return nullptr;
}
const char* SDL_GetGamepadStringForButton(SDL_GamepadButton button) {
    for (int i = 0; i < int(nwii::nx::PadButton::Count); ++i)
        if (kButtonOrder[i] == button) return nwii::nx::kPadButtonNames[i];
    return nullptr;
}
const char* SDL_GetGamepadName(SDL_Gamepad*) { return "Switch HID pad"; }
const char* SDL_GetGamepadNameForID(SDL_JoystickID) { return "Switch HID pad"; }
SDL_GUID SDL_GetGamepadGUIDForID(SDL_JoystickID) { return SDL_GUID{}; }
void SDL_GUIDToString(SDL_GUID, char* out, int cb) {
    if (out && cb > 0) out[0] = '\0';
}

}  // extern "C"

void nx_sdl_fake_route(int* active, int* segments, uint64_t* seg_t0) {
    std::lock_guard<std::mutex> lock(g_pad_mutex);
    *active = g_fake_hid.active;
    *segments = g_fake_hid.segs;
    std::memcpy(seg_t0, g_fake_hid.seg_t0, sizeof g_fake_hid.seg_t0);
}

NxPadActivity nx_sdl_pad_activity() {
    std::lock_guard<std::mutex> lock(g_pad_mutex);
    NxPadActivity a;
    a.samples = g_pad_activity.samples;
    a.changes = g_pad_activity.changes;
    a.buttons = g_pad_activity.last_buttons;
    a.seen = g_pad_activity.seen_input;
    a.first_buttons = g_pad_first.buttons & 0xFFFFull;
    a.first_lx = g_pad_first.lx; a.first_ly = g_pad_first.ly;
    a.first_style = g_pad_first_style;
    a.first_handheld = g_pad_first_handheld != 0;
    a.fake_samples = g_fake_samples;
    return a;
}
