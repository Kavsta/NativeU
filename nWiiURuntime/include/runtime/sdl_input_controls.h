#pragma once

#include "runtime/dsu_controller.h"
#include "runtime/env_cache.h"
#include "runtime/input_bindings.h"
#include "runtime/mac_menu_controls.h"
#include "runtime/mac_players.h"
#include "runtime/pad_poller.h"
#include "runtime/padkit/pointer.h"
#include "runtime/sdl_controller.h"

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace nwii::runtime {

inline InputBindings input_bindings_for_profile(const char* profile,
                                                const char* custom = std::getenv("NWIIU_INPUT_CONFIG")) {
    const std::string_view name = profile ? profile : "";
    const bool splash = name == "color-splash" || name == "color-splash-fast";
    const auto preset = splash ? InputPreset::color_splash : InputPreset::shared;
    if (custom && *custom) return InputBindings(std::filesystem::absolute(custom), preset);

    // Reuse SplashComp's bindings without changing the shared controls of other games.
    const char* file = splash ? "splash-controls.ini" : "controls.ini";
    if (const char* home = std::getenv("HOME"); home && *home) {
#if defined(__APPLE__)
        return InputBindings(std::filesystem::path(home) / "Library/Application Support/nWiiURecomp" / file, preset);
#else
        return InputBindings(std::filesystem::path(home) / ".config/nWiiURecomp" / file, preset);
#endif
    }
    return InputBindings(std::filesystem::absolute(file), preset);
}

// macyoshi2p: the SDL side of mac_players::Players (players 2-4 read through
// the same bindings as player 1).
class SdlPlayersBackend {
public:
    explicit SdlPlayersBackend(const InputBindings& bindings) : bindings_(bindings) {}
    std::vector<uint32_t> list() const {
        std::vector<uint32_t> out;
        int count = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&count);
        for (int i = 0; i < count; ++i) out.push_back(ids[i]);
        SDL_free(ids);
        return out;
    }
    mac_players::DeviceInfo info(uint32_t id) const {
        mac_players::DeviceInfo d;
        d.id = id;
        const char* name = SDL_GetGamepadNameForID(id);
        d.name = name ? name : "SDL Gamepad";
        switch (SDL_GetGamepadTypeForID(id)) {
            case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT: d.kind = mac_players::Kind::joycon_left; break;
            case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: d.kind = mac_players::Kind::joycon_right; break;
            case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: d.kind = mac_players::Kind::joycon_pair; break;
            default: d.kind = mac_players::Kind::full; break;
        }
        char guid[33]{};
        const SDL_GUID g = SDL_GetGamepadGUIDForID(id);
        SDL_GUIDToString(g, guid, sizeof(guid));
        d.vidpid = (uint32_t(SDL_GetGamepadVendorForID(id)) << 16) | SDL_GetGamepadProductForID(id);
        d.backend = static_cast<char>(g.data[14]);  // SDL driver signature ('h' HIDAPI, 'm' MFi ...)
        // identity across reconnects: the serial (Bluetooth address) when SDL
        // has one, else the GUID (macOS device paths change per connection;
        // two identical pads then share a key and return to the lowest slot)
        std::string serial;
        if (SDL_Gamepad* pad = SDL_OpenGamepad(id)) {
            if (const char* s = SDL_GetGamepadSerial(pad); s && *s) serial = s;
            SDL_CloseGamepad(pad);  // reference counted: an open handle stays open
        }
        // vendor:product rather than the GUID: the GUID also carries the bus and
        // the driver, which change when a pad re-enumerates (playtest 12-30)
        char vp[16];
        std::snprintf(vp, sizeof vp, "%04x:%04x", d.vidpid >> 16, d.vidpid & 0xFFFF);
        const std::string base = d.vidpid != 0 ? std::string(vp) : std::string(guid);
        d.key = serial.empty() ? base : base + ":" + serial;
        return d;
    }
    bool present(uint32_t id) const {
        int count = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&count);
        bool found = false;
        for (int i = 0; i < count; ++i) found = found || ids[i] == id;
        SDL_free(ids);
        return found;
    }
    void* open(uint32_t id) const { return SDL_OpenGamepad(id); }
    void close(void* handle) const { SDL_CloseGamepad(static_cast<SDL_Gamepad*>(handle)); }
    VpadInput read(void* handle) const { return bindings_.gamepad_input(static_cast<SDL_Gamepad*>(handle)); }
    void set_player(void* handle, int slot) const {
        SDL_SetGamepadPlayerIndex(static_cast<SDL_Gamepad*>(handle), slot);
    }
    void log(const char* line) const { std::fprintf(stderr, "%s\n", line); }
    // Every SDL add / remove with what identifies it (the next playtest log
    // shows duplicates and flapping as they happen).
    void log_event(bool added, uint32_t id) const {
        if (!added) {
            std::fprintf(stderr, "[players] SDL remove id=%u t=%llu ms\n", id,
                         static_cast<unsigned long long>(SDL_GetTicks()));
            return;
        }
        const mac_players::DeviceInfo d = info(id);
        char guid[33]{};
        SDL_GUIDToString(SDL_GetGamepadGUIDForID(id), guid, sizeof(guid));
        const char* path = SDL_GetGamepadPathForID(id);
        std::fprintf(stderr, "[players] SDL add id=%u t=%llu ms name=\"%s\" vid:pid=%04x:%04x driver=%c type=%d guid=%s path=%s key=%s virtual=%d\n",
                     id, static_cast<unsigned long long>(SDL_GetTicks()), d.name.c_str(), d.vidpid >> 16,
                     d.vidpid & 0xFFFF, d.backend >= 32 && d.backend < 127 ? d.backend : '?',
                     int(SDL_GetGamepadTypeForID(id)), guid, path ? path : "-", d.key.c_str(),
                     SDL_IsJoystickVirtual(id) ? 1 : 0);
    }

private:
    const InputBindings& bindings_;
};

// SDL and DSU input for the Wii U GamePad channel shared by native runners.
class SdlInputControls {
public:
    void initialize() {
        const char* split = NWII_CACHED_GETENV("NWIIU_JOYCON_SPLIT");
        controller_.initialize(NWII_CACHED_GETENV("NWIIU_CONTROLLER_MAPPINGS"),
                               split != nullptr && split[0] == '1');
        start_players(SDL_GetTicks());
        std::error_code bindings_ec;
        if (std::filesystem::exists(bindings_.path(), bindings_ec)) {
            std::string error;
            if (!bindings_.load(error)) std::fprintf(stderr, "CONTROLS: %s\n", error.c_str());
        }
        controller_.select(bindings_.device);
        dsu_.initialize(NWII_CACHED_GETENV("NWIIU_DSU_SERVER"));
        start_fast_pad();
    }

    void shutdown() {
        poller_.stop();  // before the controller closes under it
        std::lock_guard lock(mu_);
        players_.reset();  // its gamepads close before the subsystem quits
        controller_.shutdown();
    }

    // nu-pad fast path (NWIIU_PAD_THREAD, default on; =0 off; =<us> the poll
    // period, default 1000): the physical gamepad is polled on its own thread
    // and published lock-free; the guest merges it at read time. Returns
    // nullptr when off (the main thread then reads the gamepad itself).
    const SeqLatch<VpadInput>* fast_latch() const { return poller_.running() ? &poller_.latch() : nullptr; }
    const PadPoller& poller() const { return poller_; }
    std::atomic<uint8_t>* fast_down_counts() { return poller_.running() ? poller_.down_counts() : nullptr; }
    std::atomic<uint32_t>* fast_downs() { return poller_.running() ? &poller_.downs() : nullptr; }

    void start_fast_pad() {
        const char* v = NWII_CACHED_GETENV("NWIIU_PAD_THREAD");
        uint32_t period_us = 1000;
        if (v != nullptr && v[0] != '\0') {
            if (v[0] == '0' && v[1] == '\0') return;
            const auto n = std::strtoul(v, nullptr, 10);
            if (n >= 100 && n <= 20000) period_us = static_cast<uint32_t>(n);
        }
        poller_.start([this](VpadInput& out) { return sample_gamepad(out); }, period_us);
        std::fprintf(stderr, "PAD-FAST thread started period_us=%u\n", period_us);
    }

    void update_capture(const MacMenuControls& menu) {
        const bool capture = menu.wants_gamepad_capture();
        if (capture != capturing_gamepad_) {
            if (capture) {
                const char* hint = SDL_GetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS);
                previous_background_hint_ = hint ? std::optional<std::string>(hint) : std::nullopt;
                SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
            } else if (previous_background_hint_) {
                SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, previous_background_hint_->c_str());
            } else {
                SDL_ResetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS);
            }
            capturing_gamepad_ = capture;
        }
    }

    void handle(const SDL_Event& event, MacMenuControls& menu) {
        {
            std::lock_guard lock(mu_);
            controller_.handle(event);
            if (players_) {
                if (event.type == SDL_EVENT_GAMEPAD_ADDED || event.type == SDL_EVENT_GAMEPAD_REMOVED)
                    players_backend_->log_event(event.type == SDL_EVENT_GAMEPAD_ADDED, event.gdevice.which);
                if (event.type == SDL_EVENT_GAMEPAD_ADDED) players_->on_added(event.gdevice.which, SDL_GetTicks());
                if (event.type == SDL_EVENT_GAMEPAD_REMOVED) players_->on_removed(event.gdevice.which, SDL_GetTicks());
                controller_.follow(players_->p1_device());
            }
        }
        if (event.type == SDL_EVENT_GAMEPAD_ADDED ||
            event.type == SDL_EVENT_GAMEPAD_REMAPPED ||
            event.type == SDL_EVENT_GAMEPAD_REMOVED) {
            menu.input_devices_changed();
        }
        if (menu.wants_gamepad_capture() && controller_.id() != 0) {
            if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && event.gbutton.which == controller_.id()) {
                const char* button = InputBindings::button_name(
                    static_cast<SDL_GamepadButton>(event.gbutton.button));
                if (button) menu.capture_gamepad(button);
            }
            if (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && event.gaxis.which == controller_.id() &&
                std::abs(int(event.gaxis.value)) >= 24576) {
                const char* axis = SDL_GetGamepadStringForAxis(static_cast<SDL_GamepadAxis>(event.gaxis.axis));
                if (axis) {
                    const auto binding = std::string(event.gaxis.value < 0 ? "-" : "+") + axis;
                    menu.capture_gamepad(binding.c_str());
                }
            }
        }
    }

    // asa-look: the GamePad panel pop-up key (input row gamepad_panel, default Tab); the name for the hint ("" unbound).
    bool is_gamepad_panel_key(SDL_Scancode key) const {
        std::lock_guard lock(mu_);
        return bindings_.source != InputSource::gamepad && bindings_.source != InputSource::dsu &&
               bindings_.key_bound(InputBindings::gamepad_panel, key);
    }
    std::string gamepad_panel_key_name() const {
        std::lock_guard lock(mu_);
        if (bindings_.source == InputSource::gamepad || bindings_.source == InputSource::dsu) return {};
        return bindings_.name(InputBindings::gamepad_panel, true);
    }

    // input-lib2: the controller's gyro for the pop-up's pointer (padkit::pointer::sdl_turn: turns/s, right / down).
    // The sensor is switched on the first time it is wanted (the panel popped up with the pointer word) and only on
    // a pad that has one. false = no live gyro (none, not wanted, or no sample).
    bool pointer_gyro(bool want, float& yaw, float& pitch) {
#ifdef NWIIU_PLATFORM_SWITCH
        (void)want, (void)yaw, (void)pitch;
        return false;  // (the NX SDL layer has no gamepad sensors; the Switch glue reads libnx itself)
#else
        std::lock_guard lock(mu_);
        SDL_Gamepad* pad = controller_.gamepad();
        if (!want || pad == nullptr || !SDL_GamepadHasSensor(pad, SDL_SENSOR_GYRO)) return false;
        if (!SDL_GamepadSensorEnabled(pad, SDL_SENSOR_GYRO) && !SDL_SetGamepadSensorEnabled(pad, SDL_SENSOR_GYRO, true))
            return false;
        float rate[3] = {};
        if (!SDL_GetGamepadSensorData(pad, SDL_SENSOR_GYRO, rate, 3)) return false;
        padkit::pointer::sdl_turn(rate[0], rate[1], rate[2], yaw, pitch);
        return true;
#endif
    }

    VpadInput read(const MacMenuControls& menu) {
        std::lock_guard lock(mu_);
        const bool editing = menu.editing_input();
        editing_.store(editing, std::memory_order_relaxed);  // the pad thread honours it too
        const auto source = bindings_.source;
        const auto enabled = [source, editing](InputSource type) {
            return !editing && (source == InputSource::automatic || source == type);
        };
        VpadInput keyboard;
        if (enabled(InputSource::keyboard)) {
            int num_keys{};
            const bool* keys = SDL_GetKeyboardState(&num_keys);
            keyboard = bindings_.keyboard_input(keys, num_keys);
            normalize_vpad_sticks(keyboard.sticks);
        }
        uint32_t buttons = keyboard.buttons;
        const char* auto_a_duration = NWII_CACHED_GETENV("NWIIU_AUTO_A_MS");
        const uint64_t auto_a_limit =
            auto_a_duration == nullptr
                ? 5000u
                : static_cast<uint64_t>(
                      std::strtoull(auto_a_duration, nullptr, 10));
        if (NWII_CACHED_GETENV("NWIIU_AUTO_A") != nullptr &&
            SDL_GetTicks() < auto_a_limit &&
            (SDL_GetTicks() / 500) % 2 == 0) {
            buttons |= vpad_button::a;
        }
        if (NWII_CACHED_GETENV("NWIIU_AUTO_START") != nullptr &&
            (SDL_GetTicks() / 500) % 2 == 0) {
            buttons |= vpad_button::plus;
        }
        // Read DSU each pump so switching sources does not leave old samples queued.
        VpadInput input = dsu_.read();
        if (!enabled(InputSource::dsu)) input = {};
        // With the pad thread the gamepad reaches the guest through the fast
        // latch (merged at read time); the main sample carries keyboard + DSU.
        const auto local = enabled(InputSource::gamepad) && !poller_.running()
            ? bindings_.gamepad_input(controller_.gamepad()) : VpadInput{};
        input.buttons |= buttons | local.buttons;
        for (size_t i = 0; i < input.sticks.size(); i += 2) {
            const auto magnitude = [i](const auto& sticks) {
                return sticks[i] * sticks[i] + sticks[i + 1] * sticks[i + 1];
            };
            if (magnitude(local.sticks) > magnitude(input.sticks)) {
                input.sticks[i] = local.sticks[i];
                input.sticks[i + 1] = local.sticks[i + 1];
            }
            if (magnitude(keyboard.sticks) > 0.0f) {
                input.sticks[i] = keyboard.sticks[i];
                input.sticks[i + 1] = keyboard.sticks[i + 1];
            }
        }
        return input;
    }

    void configure(InputControlAction action, int index, const char* value, InputControlsView& view) {
        std::lock_guard lock(mu_);
        auto candidate = bindings_;
        const auto devices = controller_.devices();
        view.status.clear();
        bool save = false;
        switch (action) {
            case InputControlAction::source:
                if (index >= 0 && index < int(std::size(InputBindings::sources))) {
                    candidate.source = static_cast<InputSource>(index);
                    save = true;
                }
                break;
            case InputControlAction::device:
                if (index == 0) {
                    candidate.device.clear();
                    save = true;
                } else if (index > 0 && size_t(index) <= devices.size()) {
                    candidate.device = devices[index - 1].key;
                    save = true;
                }
                break;
            case InputControlAction::key:
            case InputControlAction::gamepad:
            case InputControlAction::clear_key:
            case InputControlAction::clear_gamepad: {
                const bool keyboard = action == InputControlAction::key || action == InputControlAction::clear_key;
                save = candidate.rebind(size_t(index), keyboard, value ? value : "");
                if (!save) view.status = "Input could not be bound.";
                break;
            }
            case InputControlAction::reset:
                candidate.reset();
                save = true;
                break;
            case InputControlAction::reload:
                if (candidate.load(view.status)) {
                    bindings_ = std::move(candidate);
                    controller_.select(bindings_.device);
                    view.status = "Bindings reloaded.";
                }
                break;
            case InputControlAction::edit_file: {
                std::error_code ec;
                if (!std::filesystem::exists(bindings_.path(), ec)) {
                    bindings_.save(view.status);
                }
                break;
            }
            case InputControlAction::refresh:
                break;
        }
        if (save && candidate.save(view.status)) {
            bindings_ = std::move(candidate);
            controller_.select(bindings_.device);
            view.status = "Bindings saved.";
        }
        view.file = bindings_.path().string();
        view.source = static_cast<int>(bindings_.source);
        view.can_capture_gamepad = controller_.gamepad() && SDL_GamepadConnected(controller_.gamepad());
        view.device = 0;
        view.devices = {"First Available"};
        for (const auto& device : devices) {
            view.devices.push_back(device.name);
            if (device.key == bindings_.device) view.device = int(view.devices.size() - 1);
        }
        if (!bindings_.device.empty() && view.device == 0) {
            view.devices.emplace_back("Selected Controller Disconnected");
            view.device = int(view.devices.size() - 1);
        }
        view.rows.clear();
        for (size_t i = 0; i < InputBindings::count; ++i) {
            view.rows.push_back({input_actions[i].label, bindings_.name(i, true), bindings_.name(i, false),
                                 i != InputBindings::gamepad_panel});
        }
    }

    // macyoshi2p NWIIU_PLAYERS > 1: players 2-4 for the guest (index 0..2),
    // once per host frame; inactive = NWIIU_PLAYERS <= 1.
    bool players_active() const { return players_ != nullptr; }
    std::array<std::optional<VpadInput>, 3> read_players(uint64_t now_ms) {
        std::lock_guard lock(mu_);
        std::array<std::optional<VpadInput>, 3> out{};
        if (!players_) return out;
        players_->tick(now_ms);
        const bool editing = editing_.load(std::memory_order_relaxed);
        for (int p = 1; p < mac_players::kMaxPlayers; ++p) {
            VpadInput in;
            if (players_->read(p, in)) out[p - 1] = editing ? VpadInput{} : in;
        }
        return out;
    }
    const mac_players::Players<SdlPlayersBackend>* players() const { return players_.get(); }

    // NWIIU_PLAYERS (1..4); the scripted players 2.. (NWIIU_P2_SYNTH=1..3) plug in
    // NWIIU_P2_SYNTH_START_S (default 20) seconds after the start.
    void start_players(uint64_t now_ms) {
        const int count = mac_players::players_from(NWII_CACHED_GETENV("NWIIU_PLAYERS"));
        if (count <= 1) return;
        std::lock_guard lock(mu_);
        players_backend_ = std::make_unique<SdlPlayersBackend>(bindings_);
        const char* pin = NWII_CACHED_GETENV("NWIIU_P1_PAD");
        players_ = std::make_unique<mac_players::Players<SdlPlayersBackend>>(*players_backend_, count,
                                                                             pin && *pin ? pin : nullptr);
        for (uint32_t id : players_backend_->list()) players_backend_->log_event(true, id);
        if (pin && *pin) std::fprintf(stderr, "[players] NWIIU_P1_PAD=%s: only a pad whose name contains it is player 1\n", pin);
        int64_t synth_at = -1;
        int synth_count = 0;  // input-lib2: NWIIU_P2_SYNTH=1..3 scripted players (P2..)
        if (const char* synth = NWII_CACHED_GETENV("NWIIU_P2_SYNTH");
            synth && synth[0] >= '1' && synth[0] <= '3' && synth[1] == '\0') {
            synth_count = synth[0] - '0';
            const char* start_s = NWII_CACHED_GETENV("NWIIU_P2_SYNTH_START_S");
            const long seconds = start_s && *start_s ? std::strtol(start_s, nullptr, 10) : 20;
            synth_at = static_cast<int64_t>(now_ms) + (seconds < 0 ? 0 : seconds) * 1000;
        }
        std::fprintf(stderr, "[players] NWIIU_PLAYERS=%d: controllers join in connection order (P1 = GamePad + keyboard, P2-4 = Pro Controllers)%s\n",
                     count, synth_at >= 0 ? ", scripted players from P2 (NWIIU_P2_SYNTH)" : "");
        // best-0101: yoshi3p's NWIIU_P3_SYNTH=1 (with NWIIU_P2_SYNTH=1) still asks for a scripted P3 (= NWIIU_P2_SYNTH=2)
        if (const char* synth3 = NWII_CACHED_GETENV("NWIIU_P3_SYNTH"); synth_count == 1 && synth3 && synth3[0] == '1') {
            synth_count = 2;
            std::fprintf(stderr, "[players] scripted P3 (NWIIU_P3_SYNTH)\n");
        }
        players_->start(now_ms, synth_at, synth_count);
        controller_.follow(players_->p1_device());
        if (!bindings_.device.empty()) {
            std::fprintf(stderr, "[players] the controller chosen in the Input menu is not used with NWIIU_PLAYERS > 1: "
                                 "player 1 = the first controller connected\n");
        }
    }

    // The pad thread's sample: pump the gamepad driver, then read the pad through
    // the current bindings. false = no pad (or the pad source is disabled).
    void set_editing_for_test(bool editing) { editing_.store(editing, std::memory_order_relaxed); }
    bool sample_gamepad(VpadInput& out) {
        SDL_UpdateGamepads();  // thread-safe; keeps state fresh while the main thread is busy rendering
        std::lock_guard lock(mu_);
        // Menu rebinding (editing_input) mutes every source, the pad thread included.
        if (editing_.load(std::memory_order_relaxed)) return false;
        if (bindings_.source != InputSource::automatic && bindings_.source != InputSource::gamepad) return false;
        SDL_Gamepad* pad = controller_.gamepad();
        if (pad == nullptr || !SDL_GamepadConnected(pad)) return false;
        out = bindings_.gamepad_input(pad);
        return true;
    }

private:
    mutable std::mutex mu_;  // controller_ + bindings_: main thread vs the pad thread
    PadPoller poller_;
    std::atomic<bool> editing_{false};  // menu is editing input bindings (set by read())
    SdlController controller_;
    DsuController dsu_;
    InputBindings bindings_{input_bindings_for_profile(std::getenv("NWIIU_PROFILE"))};
    bool capturing_gamepad_{};
    std::optional<std::string> previous_background_hint_;
    std::unique_ptr<SdlPlayersBackend> players_backend_;  // macyoshi2p
    std::unique_ptr<mac_players::Players<SdlPlayersBackend>> players_;
};

} // namespace nwii::runtime
