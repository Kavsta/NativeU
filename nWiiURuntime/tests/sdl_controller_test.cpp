#include "runtime/sdl_input_controls.h"
#include "test_support.h"

#include <iterator>
#include <string>

using namespace nwii::runtime;

namespace {
uint32_t press(const InputBindings& bindings, SDL_Scancode key) {
    std::array<bool, SDL_SCANCODE_COUNT> keys{};
    keys[key] = true;
    return bindings.keyboard_input(keys.data(), int(keys.size())).buttons;
}

void profile_bindings() {
    using namespace vpad_button;
    for (const char* profile : {"color-splash", "color-splash-fast"}) {
        const auto bindings = input_bindings_for_profile(profile, nullptr);
        test::require(bindings.path().filename() == "splash-controls.ini", "reuse SplashComp settings");
        test::require(press(bindings, SDL_SCANCODE_SPACE) == a && press(bindings, SDL_SCANCODE_RETURN) == b &&
                      press(bindings, SDL_SCANCODE_ESCAPE) == 0 && press(bindings, SDL_SCANCODE_T) == x &&
                      press(bindings, SDL_SCANCODE_Y) == y, "Color Splash face buttons");
    }
    for (const char* profile : std::array<const char*, 3>{nullptr, "wwhd-fast", "tphd"}) {
        const auto bindings = input_bindings_for_profile(profile, nullptr);
        test::require(bindings.path().filename() == "controls.ini", "shared settings for other games");
        test::require(press(bindings, SDL_SCANCODE_SPACE) == a && press(bindings, SDL_SCANCODE_RETURN) == a &&
                      press(bindings, SDL_SCANCODE_ESCAPE) == b, "shared keyboard defaults");
    }

    test::TempDir temp;
    const auto path = temp.path() / "custom.ini";
    std::ofstream(path) << "keyboard.a = Q\nkeyboard.y =\ngamepad.a = west\n";
    auto bindings = input_bindings_for_profile("color-splash-fast", path.string().c_str());
    std::string error;
    test::require(bindings.path() == path && bindings.load(error), "explicit input file takes priority");
    test::require(press(bindings, SDL_SCANCODE_Q) == a && press(bindings, SDL_SCANCODE_SPACE) == 0 &&
                  press(bindings, SDL_SCANCODE_Y) == 0 && bindings.name(0, false) == "west",
                  "keyboard and controller overrides including unbound keys");
    test::require(press(bindings, SDL_SCANCODE_RETURN) == b, "partial file inherits title defaults");
    bindings.reset();
    test::require(press(bindings, SDL_SCANCODE_SPACE) == a && press(bindings, SDL_SCANCODE_RETURN) == b &&
                  bindings.name(0, false) == "east", "reset restores title defaults");

    // asa-look: the GamePad panel pop-up key: Tab by default, never a GamePad button, rebindable, saved + loaded
    const size_t panel = InputBindings::gamepad_panel;
    test::require(panel < InputBindings::stick_start && std::string(input_actions[panel].name) == "gamepad_panel",
                  "the pop-up row sits among the button rows");
    test::require(bindings.key_bound(panel, SDL_SCANCODE_TAB) && !bindings.key_bound(panel, SDL_SCANCODE_T) &&
                  !bindings.key_bound(panel, SDL_SCANCODE_UNKNOWN) && !bindings.key_bound(InputBindings::count, SDL_SCANCODE_TAB) &&
                  bindings.name(panel, true) == "Tab" && bindings.name(panel, false).empty(), "Tab by default, no pad button");
    test::require(press(bindings, SDL_SCANCODE_TAB) == 0, "Tab reaches no GamePad button");
    test::require(bindings.rebind(panel, true, "G") && bindings.key_bound(panel, SDL_SCANCODE_G) &&
                  !bindings.key_bound(panel, SDL_SCANCODE_TAB), "rebind the pop-up key");
    test::require(bindings.save(error) && bindings.load(error) && bindings.key_bound(panel, SDL_SCANCODE_G),
                  "the pop-up key is saved and loaded");
    std::ofstream(path) << "keyboard.gamepad_panel =\n";
    test::require(bindings.load(error) && !bindings.key_bound(panel, SDL_SCANCODE_TAB) && bindings.name(panel, true).empty(),
                  "an empty binding turns the key off");
    const auto old_file = temp.path() / "old.ini";
    std::ofstream(old_file) << "keyboard.a = Q\n";  // a file from before the row: Tab by default
    auto old_bindings = input_bindings_for_profile(nullptr, old_file.string().c_str());
    test::require(old_bindings.load(error) && old_bindings.key_bound(panel, SDL_SCANCODE_TAB), "old files get Tab");
    test::require(!old_bindings.rebind(panel, false, "south") && old_bindings.name(0, false) == "east",
                  "no pad button for the pop-up row (and no swap away from A)");
    std::ofstream(old_file) << "keyboard.l = Tab\n";  // an old file that put Tab on L: L keeps it alone
    test::require(old_bindings.load(error) && !old_bindings.key_bound(panel, SDL_SCANCODE_TAB) &&
                  press(old_bindings, SDL_SCANCODE_TAB) == vpad_button::l, "an old Tab binding wins");
    std::ofstream(old_file) << "keyboard.l = Tab\nkeyboard.gamepad_panel = Tab\n";  // the file chose both: kept as written
    test::require(old_bindings.load(error) && old_bindings.key_bound(panel, SDL_SCANCODE_TAB), "an explicit row is kept");
    old_bindings.reset();
    test::require(old_bindings.save(error), "save the defaults");
    {
        std::ifstream in(old_file);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        test::require(text.find("gamepad_panel") == std::string::npos, "the default pop-up row is not written (older builds load the file)");
    }
    test::require(old_bindings.rebind(panel, true, "G") && old_bindings.save(error), "save a chosen pop-up key");
    {
        std::ifstream in(old_file);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        test::require(text.find("keyboard.gamepad_panel = G") != std::string::npos &&
                      text.find("gamepad.gamepad_panel") == std::string::npos, "a chosen key is written, never a pad line");
    }
}
} // namespace

int main() {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_GAMEPAD)) return 77;
    profile_bindings();
    int devices = 0;
    SDL_free(SDL_GetGamepads(&devices));
    if (devices != 0) {
        SDL_Quit();
        return 77;  // Don't select or alter a physical controller during this test.
    }

    SdlController controller;
    controller.initialize(nullptr);
    const auto pump = [&controller] {
        SDL_Event event;
        while (SDL_PollEvent(&event)) controller.handle(event);
    };

    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.name = "VPAD regression fixture";
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    test::require(id != 0, "virtual controller attached");
    SDL_Joystick* joystick = SDL_OpenJoystick(id);
    test::require(joystick != nullptr, "virtual joystick opened");
    pump();

    test::require(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_EAST, true),
                  "virtual east button set");
    test::require(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_LEFT_STICK, true),
                  "virtual stick click set");
    test::require(SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTY, -32768),
                  "virtual left stick tilted up");
    test::require(SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHTX, 1000),
                  "virtual right stick near center");
    test::require(SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767),
                  "virtual trigger pulled");
    pump();
    const auto state = controller.read();
    test::require(state.buttons == (vpad_button::a | vpad_button::stick_l | vpad_button::zr),
                  "SDL position, click and trigger reach the correct VPAD bits");
    test::require(state.sticks[1] == 1.0f && state.sticks[2] == 0.0f,
                  "SDL Y points up and the radial dead zone filters drift");

    const auto splash = input_bindings_for_profile("color-splash", nullptr).gamepad_input(controller.gamepad());
    test::require(splash.buttons == state.buttons && splash.sticks == state.sticks,
                  "Color Splash uses the shared physical controller layout");

    SDL_CloseJoystick(joystick);
    test::require(SDL_DetachVirtualJoystick(id), "virtual controller detached");
    pump();
    const auto unplugged = controller.read();
    test::require(unplugged.buttons == 0 && unplugged.sticks == std::array<float, 4>{},
                  "controller unplug restores neutral input");
    controller.shutdown();
    SDL_Quit();
}
