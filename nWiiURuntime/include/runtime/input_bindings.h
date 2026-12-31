#pragma once

#include "runtime/vpad_input.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#endif
#include <utility>

namespace nwii::runtime {

enum class InputSource { automatic, keyboard, gamepad, dsu };
enum class InputPreset { shared, color_splash };

struct InputAction {
    const char* name;
    const char* label;
    uint32_t mask;
    SDL_Scancode key;
    const char* gamepad;
};

inline constexpr InputAction input_actions[] = {
    {"a", "A", vpad_button::a, SDL_SCANCODE_RETURN, "east"},
    {"b", "B", vpad_button::b, SDL_SCANCODE_ESCAPE, "south"},
    {"x", "X", vpad_button::x, SDL_SCANCODE_T, "north"},
    {"y", "Y", vpad_button::y, SDL_SCANCODE_Y, "west"},
    {"plus", "Plus / Pause", vpad_button::plus, SDL_SCANCODE_P, "start"},
    {"minus", "Minus", vpad_button::minus, SDL_SCANCODE_UNKNOWN, "back"},
    {"up", "D-pad Up", vpad_button::up, SDL_SCANCODE_UP, "dpup"},
    {"down", "D-pad Down", vpad_button::down, SDL_SCANCODE_DOWN, "dpdown"},
    {"left", "D-pad Left", vpad_button::left, SDL_SCANCODE_LEFT, "dpleft"},
    {"right", "D-pad Right", vpad_button::right, SDL_SCANCODE_RIGHT, "dpright"},
    {"l", "L", vpad_button::l, SDL_SCANCODE_UNKNOWN, "leftshoulder"},
    {"r", "R", vpad_button::r, SDL_SCANCODE_UNKNOWN, "rightshoulder"},
    {"zl", "ZL", vpad_button::zl, SDL_SCANCODE_UNKNOWN, "+lefttrigger"},
    {"zr", "ZR", vpad_button::zr, SDL_SCANCODE_UNKNOWN, "+righttrigger"},
    {"left_click", "Left Stick Click", vpad_button::stick_l, SDL_SCANCODE_UNKNOWN, "leftstick"},
    {"right_click", "Right Stick Click", vpad_button::stick_r, SDL_SCANCODE_UNKNOWN, "rightstick"},
    {"home", "Home", vpad_button::home, SDL_SCANCODE_UNKNOWN, "guide"},
    // asa-look: not a GamePad button. A tap of the key pops the GamePad panel up to 80 % and back (sdl_gamepad_display
    // toggle_popped; the keyboard twin of NWIIU_PAD_POPUP's held button). Keyboard only by default; mask 0: the game
    // never sees it. Must stay before the eight stick rows (stick_start).
    {"gamepad_panel", "GamePad Panel Pop-up", 0, SDL_SCANCODE_TAB, ""},
    {"left_stick_left", "Left Stick Left", 0, SDL_SCANCODE_A, "-leftx"},
    {"left_stick_right", "Left Stick Right", 0, SDL_SCANCODE_D, "+leftx"},
    {"left_stick_down", "Left Stick Down", 0, SDL_SCANCODE_S, "+lefty"},
    {"left_stick_up", "Left Stick Up", 0, SDL_SCANCODE_W, "-lefty"},
    {"right_stick_left", "Right Stick Left", 0, SDL_SCANCODE_J, "-rightx"},
    {"right_stick_right", "Right Stick Right", 0, SDL_SCANCODE_L, "+rightx"},
    {"right_stick_down", "Right Stick Down", 0, SDL_SCANCODE_K, "+righty"},
    {"right_stick_up", "Right Stick Up", 0, SDL_SCANCODE_I, "-righty"},
};

class InputBindings {
public:
    static constexpr size_t count = std::size(input_actions);
    static constexpr size_t stick_start = count - 8;
    static constexpr size_t gamepad_panel = [] {
        for (size_t i = 0; i < std::size(input_actions); ++i)
            if (std::string_view(input_actions[i].name) == "gamepad_panel") return i;
        return std::size(input_actions);
    }();
    static_assert(gamepad_panel < stick_start, "the pop-up row is a button row");
    static constexpr std::string_view sources[] = {"automatic", "keyboard", "gamepad", "dsu"};

    explicit InputBindings(std::filesystem::path path, InputPreset preset = InputPreset::shared)
        : path_(std::move(path)), preset_(preset) {
        reset();
    }

    void reset() {
        source = InputSource::automatic;
        device.clear();
        for (size_t i = 0; i < count; ++i) {
            keys_[i] = {input_actions[i].key, SDL_SCANCODE_UNKNOWN};
            if (input_actions[i].mask == vpad_button::a) {
                // Color Splash reserves Return for B. Other titles accept either A key.
                if (preset_ == InputPreset::color_splash) keys_[i][0] = SDL_SCANCODE_SPACE;
                else keys_[i][1] = SDL_SCANCODE_SPACE;
            } else if (input_actions[i].mask == vpad_button::b && preset_ == InputPreset::color_splash) {
                keys_[i][0] = SDL_SCANCODE_RETURN;
            }
            set(i, false, input_actions[i].gamepad);
        }
    }

    std::string name(size_t index, bool keyboard) const {
        if (keyboard) {
            std::string result;
            for (const auto key : keys_[index]) {
                if (key == SDL_SCANCODE_UNKNOWN) continue;
                if (!result.empty()) result += " | ";
                result += SDL_GetScancodeName(key);
            }
            return result;
        }
        const auto& binding = gamepad_[index];
        if (binding.axis != SDL_GAMEPAD_AXIS_INVALID) {
            return std::string(binding.direction < 0 ? "-" : "+") +
                   SDL_GetGamepadStringForAxis(binding.axis);
        }
        if (binding.button != SDL_GAMEPAD_BUTTON_INVALID) {
            return button_name(binding.button);
        }
        return "";
    }

    bool set(size_t index, bool keyboard, const std::string& value) {
        if (index >= count) return false;
        if (keyboard) {
            std::array<SDL_Scancode, 2> keys{SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN};
            const auto divider = value.find(" | ");
            if (!value.empty()) {
                keys[0] = SDL_GetScancodeFromName(value.substr(0, divider).c_str());
                if (keys[0] == SDL_SCANCODE_UNKNOWN) return false;
                if (divider != std::string::npos) {
                    keys[1] = SDL_GetScancodeFromName(value.substr(divider + 3).c_str());
                    if (keys[1] == SDL_SCANCODE_UNKNOWN || keys[0] == keys[1]) return false;
                }
            }
            keys_[index] = keys;
            return true;
        }
        GamepadBinding binding;
        if (index == gamepad_panel && !value.empty()) return false;  // asa-look: keyboard only (mask 0: a pad button did nothing)
        if (!value.empty()) {
            if (value.front() == '+' || value.front() == '-') {
                binding.axis = SDL_GetGamepadAxisFromString(value.c_str() + 1);
                if (binding.axis == SDL_GAMEPAD_AXIS_INVALID) return false;
                binding.direction = value.front() == '-' ? -1 : 1;
            } else {
                binding.button = button_from_name(value);
                if (binding.button == SDL_GAMEPAD_BUTTON_INVALID) return false;
            }
        }
        gamepad_[index] = binding;
        return true;
    }

    bool rebind(size_t index, bool keyboard, const std::string& value) {
        if (index >= count) return false;
        const auto previous = name(index, keyboard);
        if (!set(index, keyboard, value)) return false;
        const auto next = name(index, keyboard);
        if (next.empty() || next == previous) return true;
        bool swapped = false;
        for (size_t i = 0; i < count; ++i) {
            if (i == index) continue;
            const bool conflict = keyboard
                ? std::ranges::any_of(keys_[index], [&](SDL_Scancode key) {
                    return key != SDL_SCANCODE_UNKNOWN && std::ranges::find(keys_[i], key) != keys_[i].end();
                })
                : name(i, false) == next;
            if (conflict) {
                set(i, keyboard, swapped ? "" : previous);
                swapped = true;
            }
        }
        return true;
    }

    static const char* button_name(SDL_GamepadButton button) {
        for (const auto& face : faces_) {
            if (button == face.button) return face.name;
        }
        return SDL_GetGamepadStringForButton(button);
    }

    VpadInput keyboard_input(const bool* keys, int num_keys) const {
        return read([&](size_t i) {
            return static_cast<float>(keys && std::ranges::any_of(keys_[i], [&](SDL_Scancode key) {
                return key != SDL_SCANCODE_UNKNOWN && key < num_keys && keys[key];
            }));
        });
    }

    VpadInput gamepad_input(SDL_Gamepad* pad) const {
        if (!pad || !SDL_GamepadConnected(pad)) return {};
        auto input = read([&](size_t i) {
            const auto& binding = gamepad_[i];
            if (binding.axis != SDL_GAMEPAD_AXIS_INVALID) {
                const int raw = SDL_GetGamepadAxis(pad, binding.axis) * binding.direction;
                return raw <= 0 ? 0.0f : std::min(1.0f, static_cast<float>(raw) / 32767.0f);
            }
            return static_cast<float>(binding.button != SDL_GAMEPAD_BUTTON_INVALID &&
                                      SDL_GetGamepadButton(pad, binding.button));
        });
        normalize_vpad_sticks(input.sticks, 0.14f);
        return input;
    }

    bool load(std::string& error) {
        std::ifstream file(path_);
        if (!file) {
            error = "Could not open the bindings file.";
            return false;
        }
        InputBindings candidate(path_, preset_);
        bool panel_line = false;  // asa-look: the file names the pop-up key
        std::string line;
        for (size_t number = 1; std::getline(file, line); ++number) {
            trim(line);
            if (line.empty() || line.front() == '#') continue;
            auto delimiter = line.find('=');
            if (delimiter != std::string::npos) {
                auto key = line.substr(0, delimiter);
                auto value = line.substr(delimiter + 1);
                trim(key);
                trim(value);
                if (key == "keyboard.gamepad_panel") panel_line = true;
                if (candidate.parse(key, value)) continue;
            }
            error = "Invalid binding on line " + std::to_string(number) + ".";
            return false;
        }
        if (!file.eof()) {
            error = "Could not read the bindings file.";
            return false;
        }
        // asa-look: a file from before the pop-up row that put its default key (Tab) on another row keeps that row
        // alone: the pop-up key stays unbound until chosen
        if (!panel_line) {
            for (size_t i = 0; i < count; ++i) {
                if (i == gamepad_panel) continue;
                for (const auto key : candidate.keys_[gamepad_panel]) {
                    if (key != SDL_SCANCODE_UNKNOWN && std::ranges::find(candidate.keys_[i], key) != candidate.keys_[i].end())
                        candidate.keys_[gamepad_panel] = {SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN};
                }
            }
        }
        *this = std::move(candidate);
        return true;
    }

    bool save(std::string& error) const {
        std::error_code ec;
        std::filesystem::create_directories(path_.parent_path(), ec);
        if (ec) {
            error = "Could not create the controls folder.";
            return false;
        }
#if defined(__unix__) || defined(__APPLE__)
        auto pattern = path_.string() + ".XXXXXX";
        const int fd = mkstemp(pattern.data());
        if (fd < 0) {
            error = "Could not create the bindings file.";
            return false;
        }
        FILE* file = fdopen(fd, "w");
        if (!file) {
            close(fd);
            std::filesystem::remove(pattern, ec);
            error = "Could not open the bindings file for writing.";
            return false;
        }
        std::fprintf(file, "# Empty bindings are disabled. Use | between alternate keyboard keys.\n"
                           "# Gamepad axis names start with + or -.\n"
                           "source = %s\ndevice = %s\n\n",
                     sources[static_cast<size_t>(source)].data(), device.c_str());
        for (const bool keyboard : {true, false}) {
            for (size_t i = 0; i < count; ++i) {
                // asa-look: the pop-up row only when it is not the default (Tab), never as a pad line, so a file this
                // build saves still loads in builds without the row (their load refuses unknown keys)
                if (i == gamepad_panel && (!keyboard || keys_[i] == std::array{input_actions[i].key, SDL_SCANCODE_UNKNOWN})) continue;
                std::fprintf(file, "%s.%s = %s\n", keyboard ? "keyboard" : "gamepad",
                             input_actions[i].name, name(i, keyboard).c_str());
            }
            std::fputc('\n', file);
        }
        const bool wrote = !std::ferror(file);
        const bool closed = std::fclose(file) == 0;
        if (wrote && closed) {
            std::filesystem::rename(pattern, path_, ec);
            if (!ec) return true;
        }
        std::filesystem::remove(pattern, ec);
#endif
        error = "Could not save the bindings file.";
        return false;
    }

    // asa-look: whether `key` is bound to row `index` (the pop-up key: a key-down event toggles, no hold).
    bool key_bound(size_t index, SDL_Scancode key) const {
        return index < count && key != SDL_SCANCODE_UNKNOWN && std::ranges::find(keys_[index], key) != keys_[index].end();
    }

    const std::filesystem::path& path() const { return path_; }
    InputSource source{};
    std::string device;

private:
    static constexpr struct {
        SDL_GamepadButton button;
        const char* name;
    } faces_[] = {
        {SDL_GAMEPAD_BUTTON_EAST, "east"}, {SDL_GAMEPAD_BUTTON_SOUTH, "south"},
        {SDL_GAMEPAD_BUTTON_NORTH, "north"}, {SDL_GAMEPAD_BUTTON_WEST, "west"},
    };

    static SDL_GamepadButton button_from_name(const std::string& value) {
        for (const auto& face : faces_) {
            if (value == face.name) return face.button;
        }
        return SDL_GetGamepadButtonFromString(value.c_str());
    }

    struct GamepadBinding {
        SDL_GamepadButton button{SDL_GAMEPAD_BUTTON_INVALID};
        SDL_GamepadAxis axis{SDL_GAMEPAD_AXIS_INVALID};
        int direction{1};
    };

    template<class Sample>
    static VpadInput read(Sample sample) {
        VpadInput result;
        for (size_t i = 0; i < stick_start; ++i) {
            if (sample(i) >= 0.5f) result.buttons |= input_actions[i].mask;
        }
        for (size_t i = 0; i < result.sticks.size(); ++i) {
            const auto negative = stick_start + i * 2;
            result.sticks[i] = sample(negative + 1) - sample(negative);
        }
        return result;
    }

    static void trim(std::string& value) {
        const auto start = value.find_first_not_of(" \t\r");
        value = start == std::string::npos ? "" : value.substr(start, value.find_last_not_of(" \t\r") - start + 1);
    }

    bool parse(std::string_view key, const std::string& value) {
        if (key == "source") {
            for (size_t i = 0; i < std::size(sources); ++i) {
                if (value == sources[i]) {
                    source = static_cast<InputSource>(i);
                    return true;
                }
            }
            return false;
        }
        if (key == "device") {
            device = value;
            return true;
        }
        const bool keyboard = key.starts_with("keyboard.");
        if (!keyboard && !key.starts_with("gamepad.")) return false;
        key.remove_prefix(keyboard ? 9 : 8);
        for (size_t i = 0; i < count; ++i) {
            if (key == input_actions[i].name) return set(i, keyboard, value);
        }
        return false;
    }

    std::filesystem::path path_;
    InputPreset preset_;
    std::array<std::array<SDL_Scancode, 2>, count> keys_{};
    std::array<GamepadBinding, count> gamepad_{};
};

} // namespace nwii::runtime
