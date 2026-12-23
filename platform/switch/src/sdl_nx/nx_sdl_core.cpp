// nxm2: SDL3 core subset for NativeU on Horizon: init, one fixed 1280x720 "window", properties, hints, errors,
// time. Gamepad = libnx HID (nxm3, below); events and audio are inert here (audout comes later).
#include "nx/hid_map.h"
#include "nx/nx_platform.h"

#include <SDL3/SDL.h>
#include <switch.h>

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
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

struct SDL_AudioStream {
    int unused;
};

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

// ---------------------------------------------------------------- audio (inert in M2)
SDL_AudioStream* SDL_OpenAudioDeviceStream(SDL_AudioDeviceID, const SDL_AudioSpec*, SDL_AudioStreamCallback, void*) {
    static SDL_AudioStream stream{};
    return &stream;
}
void SDL_DestroyAudioStream(SDL_AudioStream*) {}
bool SDL_ResumeAudioStreamDevice(SDL_AudioStream*) { return true; }
bool SDL_PutAudioStreamData(SDL_AudioStream*, const void*, int) { return true; }
int SDL_GetAudioStreamQueued(SDL_AudioStream*) { return 0; }
float SDL_GetAudioStreamGain(SDL_AudioStream*) { return 1.0f; }
bool SDL_SetAudioStreamGain(SDL_AudioStream*, float) { return true; }
bool SDL_SetAudioStreamFrequencyRatio(SDL_AudioStream*, float) { return true; }
bool SDL_SetAudioStreamGetCallback(SDL_AudioStream*, SDL_AudioStreamCallback, void*) { return true; }
const char* SDL_GetCurrentAudioDriver(void) { return "nx-null"; }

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

void pad_init_once() {
    if (g_pad_ready) return;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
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
    g_pad_state = nwii::nx::map_hid_to_sdl(in);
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
SDL_GamepadAxis SDL_GetGamepadAxisFromString(const char*) { return SDL_GAMEPAD_AXIS_INVALID; }
SDL_GamepadButton SDL_GetGamepadButtonFromString(const char*) { return SDL_GAMEPAD_BUTTON_INVALID; }
const char* SDL_GetGamepadStringForAxis(SDL_GamepadAxis) { return nullptr; }
const char* SDL_GetGamepadStringForButton(SDL_GamepadButton) { return nullptr; }
const char* SDL_GetGamepadName(SDL_Gamepad*) { return "Switch HID pad"; }
const char* SDL_GetGamepadNameForID(SDL_JoystickID) { return "Switch HID pad"; }
SDL_GUID SDL_GetGamepadGUIDForID(SDL_JoystickID) { return SDL_GUID{}; }
void SDL_GUIDToString(SDL_GUID, char* out, int cb) {
    if (out && cb > 0) out[0] = '\0';
}

}  // extern "C"
