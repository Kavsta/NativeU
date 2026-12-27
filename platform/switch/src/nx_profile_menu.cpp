// nxpicker: thin console layer; list, input rules and countdown are nx/profile_pick.h (host-tested).
#include "nx/profile_menu.h"
#include "nx/nx_platform.h"
#include "nx/hid_setup.h"
#include "nx/sdl_nx.h"

#include <switch.h>

#include <cstdio>
#include <cstdlib>

// nxhandheldA: the one npad configuration of the process (nx/hid_setup.h, declared in nx/sdl_nx.h). Defined here (runtime
// library) so the SDL pad shim, which links after it, can call it too. First caller configures: the picker in ctor101
// when a profiles/ folder shows the menu, else the game's first pad poll.
bool nx_hid_setup() {
    static nwii::nx::hidsetup::Once once;
    return once.run([] {
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        hidInitializeTouchScreen();
    });
}

namespace nwii::nx::profiles {
static_assert(kPadRun == (HidNpadButton_A | HidNpadButton_X | HidNpadButton_ZR | HidNpadButton_Plus | HidNpadButton_Right));
static_assert(kPadPlain == HidNpadButton_B && kPadUp == HidNpadButton_AnyUp && kPadDown == HidNpadButton_AnyDown);

namespace {
constexpr size_t kRows = 36;  // the console is 80x45

// What the console reads, split by source (nxhandheldA): merged pad, styles, handheld connected, active Player ids,
// and the raw handheld / Player 1 samples. A missing A on one source shows here and in the boot log.
struct PadDiag {
    u64 held = 0, hh = 0, no1 = 0;
    u32 style = 0, ids = 0, no1_style = 0;
    bool handheld = false;
    bool operator!=(const PadDiag& o) const {
        return held != o.held || hh != o.hh || no1 != o.no1 || style != o.style || ids != o.ids ||
               no1_style != o.no1_style || handheld != o.handheld;
    }
};

PadDiag read_diag(const PadState& pad) {
    PadDiag d;
    d.held = padGetButtons(&pad);
    d.style = padGetStyleSet(&pad);
    d.ids = static_cast<u32>(pad.active_id_mask);
    d.handheld = padIsHandheld(&pad);
    HidNpadCommonState st{};
    if (hidGetNpadStatesHandheld(HidNpadIdType_Handheld, &st, 1) != 0) d.hh = st.buttons;
    d.no1_style = hidGetNpadStyleSet(HidNpadIdType_No1);
    if (d.no1_style & HidNpadStyleTag_NpadFullKey) {
        if (hidGetNpadStatesFullKey(HidNpadIdType_No1, &st, 1) != 0) d.no1 = st.buttons;
    } else if (d.no1_style & HidNpadStyleTag_NpadJoyDual) {
        if (hidGetNpadStatesJoyDual(HidNpadIdType_No1, &st, 1) != 0) d.no1 = st.buttons;
    }
    return d;
}

void draw(const std::vector<Profile>& list, const Menu& m, const PadDiag& d) {
    std::printf("\x1b[2J\x1b[1;1H NativeU profiles   Up/Down: choose   A/+ or tap: run   B: plain env.txt\n\n");
    const size_t first = first_row(m.index, kRows);
    for (size_t i = first; i < list.size() && i < first + kRows; ++i)
        std::printf(" %c %-24.24s %.50s\n", i == m.index ? '>' : ' ', list[i].name.c_str(), list[i].description.c_str());
    if (m.seconds_left() >= 0) std::printf("\n Starting %.40s in %d s...\n", list[m.index].name.c_str(), m.seconds_left());
    // A = 0x1, Plus = 0x400
    std::printf("\n pad 0x%llx style 0x%x handheld %d ids 0x%x | hh 0x%llx | p1 0x%llx (style 0x%x)\n",
                static_cast<unsigned long long>(d.held), d.style, d.handheld ? 1 : 0, d.ids,
                static_cast<unsigned long long>(d.hh), static_cast<unsigned long long>(d.no1), d.no1_style);
}
}  // namespace

int console_menu(const std::vector<Profile>& list, int last) {
    consoleInit(nullptr);
    // nxhandheldA: the same npad configuration as the game (nx_hid_setup, once per process) and every controller id.
    const bool configured = nx_hid_setup();
    PadState pad;
    padInitializeAny(&pad);
    Menu menu(list.size(), last);
    u64 before = armGetSystemTick();
    size_t shown_index = list.size();
    int shown_s = -2;
    PadDiag shown{}, d{};
    shown.held = ~u64{0};
    bool timed = false, tapped = false;
    int logged = 0;
    boot_markf("picker: menu up, %zu profiles, last=%d, hid %s", list.size(), last,
               configured ? "configured here" : "already configured");
    Act act = Act::stay;
    while (act == Act::stay) {
        if (!appletMainLoop()) {  // closed from the HOME menu
            consoleExit(nullptr);
            std::exit(0);
        }
        padUpdate(&pad);
        const u64 now = armGetSystemTick();
        const int ms = static_cast<int>(armTicksToNs(now - before) / 1'000'000ull);
        if (ms > 0) before = now;
        d = read_diag(pad);
        uint32_t keys = menu_bits(d.held);
        HidTouchScreenState touch{};
        if (hidGetTouchScreenStates(&touch, 1) != 0 && touch.count > 0) {
            keys |= kTouch;
            // a tap on a profile line picks that line (only on the press, so a held finger does not follow)
            const int row = touch_row(static_cast<int>(touch.touches[0].y), menu.index, list.size(), kRows);
            if (row >= 0 && (menu.prev & kTouch) == 0 && menu.age_ms >= kGraceMs) menu.index = static_cast<size_t>(row);
        }
        act = menu.step(keys, ms);
        timed = act == Act::run && menu.countdown_ms == 0;
        tapped = act == Act::run && (keys & kTouch) != 0;
        if (menu.index != shown_index || menu.seconds_left() != shown_s || d != shown) {
            if (d != shown && logged < 48) {  // boot log: every pad change while the menu is up (bounded)
                ++logged;
                boot_markf("picker: pad 0x%llx style 0x%x handheld %d ids 0x%x hh 0x%llx p1 0x%llx/0x%x",
                           static_cast<unsigned long long>(d.held), d.style, d.handheld ? 1 : 0, d.ids,
                           static_cast<unsigned long long>(d.hh), static_cast<unsigned long long>(d.no1), d.no1_style);
            }
            shown = d;
            shown_index = menu.index;
            shown_s = menu.seconds_left();
            draw(list, menu, d);
        }
        consoleUpdate(nullptr);  // waits for vsync
    }
    // HW best27: "A does nothing" left no trace. Say what was chosen on screen and in the boot log before and after the
    // console is torn down, so a freeze here is told apart from a button that never arrived.
    const char* what = act == Act::plain ? "plain env.txt" : list[menu.index].name.c_str();
    std::printf("\n Starting %.60s ...\n", what);
    consoleUpdate(nullptr);
    boot_markf("picker: chose %s by %s, pad=0x%llx", what, timed ? "timer" : tapped ? "touch" : "button",
               static_cast<unsigned long long>(d.held));
    std::fflush(stdout);
    consoleExit(nullptr);  // releases the framebuffer: deko3d takes the window later
    boot_mark("picker: console closed");
    return act == Act::run ? static_cast<int>(menu.index) : -1;
}

}  // namespace nwii::nx::profiles
