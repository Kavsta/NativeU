#pragma once

#include "runtime/dsu_controller.h"
#include "runtime/env_cache.h"
#include "runtime/input_bindings.h"
#include "runtime/mac_menu_controls.h"
#include "runtime/pad_poller.h"
#include "runtime/sdl_controller.h"

#include <atomic>
#include <mutex>
#include <optional>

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

// SDL and DSU input for the Wii U GamePad channel shared by native runners.
class SdlInputControls {
public:
    void initialize() {
        controller_.initialize(NWII_CACHED_GETENV("NWIIU_CONTROLLER_MAPPINGS"));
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
};

} // namespace nwii::runtime
