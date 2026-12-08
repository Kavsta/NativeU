// pmharden: these tests use assert(); keep it live in Release (-DNDEBUG) builds.
#undef NDEBUG
// tphdgfx NWIIU_KPAD_PRO: a Wii U Pro Controller on KPAD / WPAD channel 0 (Cemu
// padscore semantics). Pure parts (mode, button map, KPADStatus layout, reader
// timing / trigger rules) plus the guest handlers on a Machine rig (WPADProbe,
// KPADReadEx / KPADRead, the queued connect callback, VPADRead idle / mirrored)
// for every mode via the test override. Synthetic data only.
#include "runtime/cafe_padscore.h"
#include "runtime/kpad_pro.h"
#include "runtime/machine.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {
using nwii::runtime::ExecutionImage;
using nwii::runtime::ImportTarget;
using nwii::runtime::Machine;
namespace kp = nwii::runtime::kpad_pro;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kDataSize = 0x40000;
constexpr uint32_t kImportBase = 0xC0001000;
constexpr uint32_t kCallback = 0x02000010;  // any guest address; only queued
constexpr uint32_t kStatus = kData + 0x1000;
constexpr uint32_t kErr = kData + 0x2000;
constexpr uint32_t kType = kData + 0x2010;
constexpr uint32_t kVpad = kData + 0x3000;

struct Rig {
    ExecutionImage image;
    std::map<std::string, uint32_t> address;
    std::unique_ptr<Machine> machine;

    Rig() {
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        image.memory.map(kReturn, 0x20, {true, false, true},
                         {reinterpret_cast<const uint8_t*>(
                              "\x60\0\0\0\x60\0\0\0\x60\0\0\0\x60\0\0\0"
                              "\x60\0\0\0\x60\0\0\0\x60\0\0\0\x60\0\0\0"),
                          0x20});
        image.memory.map(kData, kDataSize, {true, true, false});
        uint32_t next = kImportBase;
        for (const auto& [module, symbol] :
             std::vector<std::pair<std::string, std::string>>{
                 {"padscore", "KPADSetConnectCallback"}, {"padscore", "KPADReadEx"},
                 {"padscore", "KPADRead"}, {"padscore", "WPADProbe"},
                 {"padscore", "WPADDisconnect"},
                 {"vpad", "VPADRead"}, {"coreinit", "OSExitThread"}}) {
            address[symbol] = next;
            image.imports.emplace(next, ImportTarget{module, symbol});
            next += 4;
        }
        machine = std::make_unique<Machine>(image);
    }
    void call(const std::string& name, std::array<uint32_t, 8> args = {}) {
        auto& cpu = machine->main_context();
        cpu.running = true;
        cpu.pc = address.at(name);
        cpu.lr = kReturn;
        for (size_t i = 0; i < args.size(); ++i) {
            cpu.gpr[i + 3] = args[i];
        }
        machine->run(1, 1);
    }
    uint32_t r3() { return machine->main_context().gpr[3]; }
    uint32_t rd(uint32_t a) { return image.memory.read32(a, 0); }
    uint8_t rd8(uint32_t a) { return image.memory.read8(a, 0); }
    float rf(uint32_t a) {
        const uint32_t bits = rd(a);
        float f;
        std::memcpy(&f, &bits, sizeof f);
        return f;
    }
    // Moves guest time on by `ticks` (the 1 ms KPAD sample spacing).
    void wait_ticks(uint64_t ticks) {
        machine->advance_idle_to(machine->current_time_ticks() + ticks);
    }
    const nwii::runtime::PadscoreState& pad() {
        return machine->cafe_runtime().padscore().state();
    }
};

void test_mode_parse() {
    test::require(kp::mode_from(nullptr) == kp::Mode::off && kp::mode_from("") == kp::Mode::off &&
                      kp::mode_from("0") == kp::Mode::off,
                  "unset / empty / 0 = off");
    test::require(kp::mode_from("1") == kp::Mode::pro && kp::mode_from("yes") == kp::Mode::pro,
                  "1 (or any other non-zero value) = Pro Controller");
    test::require(kp::mode_from("2") == kp::Mode::mirror, "2 = mirror (GamePad gets the input too)");
}

void test_button_map() {
    const std::pair<uint32_t, uint32_t> pairs[] = {
        {0x8000, kp::button::a},     {0x4000, kp::button::b},     {0x2000, kp::button::x},
        {0x1000, kp::button::y},     {0x0020, kp::button::l},     {0x0010, kp::button::r},
        {0x0080, kp::button::zl},    {0x0040, kp::button::zr},    {0x0008, kp::button::plus},
        {0x0004, kp::button::minus}, {0x0002, kp::button::home},  {0x0200, kp::button::up},
        {0x0100, kp::button::down},  {0x0800, kp::button::left},  {0x0400, kp::button::right},
        {0x40000, kp::button::stick_l}, {0x20000, kp::button::stick_r}};
    uint32_t all_vpad = 0, all_pro = 0;
    for (const auto& [vpad, pro] : pairs) {
        test::require(kp::from_vpad(vpad) == pro, "each GamePad button maps to its Pro button");
        all_vpad |= vpad;
        all_pro |= pro;
    }
    test::require(kp::from_vpad(all_vpad) == all_pro, "combined buttons map bit by bit");
    test::require(kp::from_vpad(0x00010000u | 0x00000001u) == 0,
                  "bits with no Pro button (stick emulation / reserved) are dropped");
    test::require(kp::button::a == 0x10 && kp::button::b == 0x40 && kp::button::plus == 0x400 &&
                      kp::button::up == 0x1 && kp::button::right == 0x8000,
                  "Pro bit values = WPAD_PRO_* (Cemu kProButton_*)");
}

void test_status_layout() {
    kp::Sample s;
    s.hold = kp::button::a | kp::button::zr;
    s.trig = kp::button::a;
    s.release = kp::button::b;
    s.lx = 0.5f;
    s.ly = -1.0f;
    s.rx = 0.0f;
    s.ry = 0.25f;
    const auto b = kp::encode(s);
    const auto be32 = [&](uint32_t o) {
        return (uint32_t{b[o]} << 24) | (uint32_t{b[o + 1]} << 16) | (uint32_t{b[o + 2]} << 8) | b[o + 3];
    };
    test::require(b.size() == 0xF0, "KPADStatus = 0xF0 bytes");
    test::require(be32(0) == 0 && be32(4) == 0 && be32(8) == 0,
                  "core hold / trig / release stay 0 for a Pro Controller");
    test::require(b[0x5C] == 31 && b[0x5D] == 0 && b[0x5E] == 0 && b[0x5F] == 22,
                  "devType URCC, wpadErr 0, no pointer, data format URCC");
    test::require(be32(0x60) == (kp::button::a | kp::button::zr) && be32(0x64) == kp::button::a &&
                      be32(0x68) == kp::button::b,
                  "extension hold / trig / release (big-endian)");
    test::require(be32(0x6C) == 0x3F000000u && be32(0x70) == 0xBF800000u && be32(0x74) == 0 &&
                      be32(0x78) == 0x3E800000u,
                  "left / right stick floats");
    test::require(be32(0x7C) == 0 && be32(0x80) == 1, "not charging, cable 1 (Cemu)");
    for (uint32_t o = 0x84; o < 0xF0; ++o) {
        test::require(b[o] == 0, "motion plus block zero");
    }
}

void test_reader_rules() {
    kp::Reader r;
    test::require(!r.take(1000, 0), "length 0 never takes a sample");
    test::require(r.take(1000, 16), "first read delivers");
    test::require(!r.take(1000 + kp::kMinReadTicks - 1, 16), "a second read within 1 ms: no sample");
    test::require(r.take(1000 + kp::kMinReadTicks, 16), "1 ms later: the next sample");
    kp::Reader t;
    const auto a = t.next({0x8000});
    test::require(a.hold == kp::button::a && a.trig == kp::button::a && a.release == 0, "press = trigger");
    const auto held = t.next({0x8000 | 0x0400});
    test::require(held.hold == (kp::button::a | kp::button::right) && held.trig == kp::button::right &&
                      held.release == 0,
                  "only the new button triggers while A stays held");
    const auto up = t.next({0});
    test::require(up.hold == 0 && up.trig == 0 && up.release == (kp::button::a | kp::button::right),
                  "release reports both");
    const auto sticks = t.next({0, 0.25f, -0.5f, 1.0f, -1.0f});
    test::require(sticks.lx == 0.25f && sticks.ly == -0.5f && sticks.rx == 1.0f && sticks.ry == -1.0f,
                  "sticks pass through unchanged");
}

void test_guest_off() {
    nwii::runtime::kpad_pro_set_mode_for_test(0);
    Rig rig;
    rig.machine->cafe_runtime().set_vpad_buttons(0x8000);
    rig.call("WPADProbe", {0, kType});
    test::require(rig.r3() == 0xFFFFFFFFu && rig.rd(kType) == 0xFF, "off: no controller on channel 0");
    rig.call("KPADReadEx", {0, kStatus, 1, kErr});
    test::require(rig.r3() == 0 && rig.rd(kErr) == 0xFFFFFFFEu, "off: KPADReadEx = no controller (-2)");
    rig.call("KPADSetConnectCallback", {0, kCallback});
    test::require(rig.machine->cancel_pending_callbacks(kCallback) == 0 && rig.pad().kpad_pro_connects == 0,
                  "off: no connect callback");
    rig.call("VPADRead", {0, kVpad, 1, kErr});
    test::require(rig.r3() == 1 && rig.rd(kVpad) == 0x8000, "off: the GamePad gets the host buttons");
}

void test_guest_pro() {
    nwii::runtime::kpad_pro_set_mode_for_test(static_cast<int>(kp::Mode::pro));
    Rig rig;
    auto& runtime = rig.machine->cafe_runtime();
    rig.call("KPADSetConnectCallback", {1, kCallback});
    test::require(rig.pad().kpad_pro_connects == 0, "channel 1: nothing connects");
    rig.call("KPADSetConnectCallback", {0, kCallback});
    test::require(rig.pad().kpad_pro_connects == 1 && rig.pad().kpad_connect_callback[0] == kCallback,
                  "channel 0: the callback is recorded and the connect is reported");
    test::require(rig.machine->cancel_pending_callbacks(kCallback) == 1,
                  "the guest connect callback is queued exactly once");
    rig.call("KPADSetConnectCallback", {0, 0});
    test::require(rig.pad().kpad_pro_connects == 1, "clearing the callback queues nothing");

    runtime.set_vpad_buttons(0x0008);  // host PLUS before the game ever read the Pro Controller
    rig.call("VPADRead", {0, kVpad, 1, kErr});
    test::require(rig.r3() == 1 && rig.rd(kVpad) == 0x0008,
                  "Pro mode, no KPAD read yet: the GamePad still gets the input (title START)");
    runtime.set_vpad_buttons(0);
    rig.call("VPADRead", {0, kVpad, 1, kErr});
    rig.call("WPADProbe", {0, kType});
    test::require(rig.r3() == 0 && rig.rd(kType) == kp::kDeviceUrcc, "WPADProbe(0) = Pro Controller (31)");
    rig.call("WPADProbe", {1, kType});
    test::require(rig.r3() == 0xFFFFFFFFu, "WPADProbe(1) = none");

    runtime.set_vpad_buttons(0x8000);  // host A
    runtime.set_vpad_sticks(0.5f, -0.5f, -0.25f, 0.0f);  // inside the unit circle (host sticks are normalised)
    rig.call("KPADReadEx", {0, kStatus, 16, kErr});
    test::require(rig.r3() == 1 && rig.rd(kErr) == 0, "one sample, error 0");
    test::require(rig.rd8(kStatus + 0x5C) == 31 && rig.rd8(kStatus + 0x5F) == 22, "Pro status header");
    test::require(rig.rd(kStatus + 0x60) == kp::button::a && rig.rd(kStatus + 0x64) == kp::button::a,
                  "host A = Pro A held + triggered");
    test::require(rig.rf(kStatus + 0x6C) == 0.5f && rig.rf(kStatus + 0x70) == -0.5f &&
                      rig.rf(kStatus + 0x74) == -0.25f,
                  "host sticks reach the Pro sticks");
    rig.call("KPADReadEx", {0, kStatus, 16, kErr});
    test::require(rig.r3() == 0 && rig.rd(kErr) == 0xFFFFFFFFu, "read again at once: no sample (-1)");
    rig.wait_ticks(2 * kp::kMinReadTicks);
    rig.call("KPADReadEx", {0, kStatus, 16, kErr});
    test::require(rig.r3() == 1 && rig.rd(kStatus + 0x60) == kp::button::a && rig.rd(kStatus + 0x64) == 0,
                  "still held: no new trigger");
    runtime.set_vpad_buttons(0);
    rig.wait_ticks(2 * kp::kMinReadTicks);
    rig.call("KPADRead", {0, kStatus, 16});
    test::require(rig.r3() == 1 && rig.rd(kStatus + 0x60) == 0 && rig.rd(kStatus + 0x68) == kp::button::a,
                  "KPADRead (no error out) reports the release");
    rig.call("KPADReadEx", {1, kStatus, 16, kErr});
    test::require(rig.r3() == 0 && rig.rd(kErr) == 0xFFFFFFFEu, "channel 1 stays empty");
    test::require(rig.pad().kpad_pro_samples == 3, "three samples delivered");

    runtime.set_vpad_buttons(0x8000);
    rig.call("VPADRead", {0, kVpad, 1, kErr});
    test::require(rig.r3() == 1 && rig.rd(kErr) == 0 && rig.rd(kVpad) == 0 && rig.rd(kVpad + 0x0C) == 0 &&
                      rig.rd(kVpad + 0x10) == 0,
                  "Pro mode after the first KPAD read: the GamePad is connected but gets no buttons / sticks");
    nwii::runtime::kpad_pro_set_mode_for_test(-1);
}

// The game drops the Pro Controller with WPADDisconnect (Twilight Princess HD
// does when one connects before its Controller Selection); a button on it
// connects it again, as on the console.
void test_guest_disconnect_reconnect() {
    nwii::runtime::kpad_pro_set_mode_for_test(static_cast<int>(kp::Mode::pro));
    Rig rig;
    auto& runtime = rig.machine->cafe_runtime();
    rig.call("KPADSetConnectCallback", {0, kCallback});
    test::require(rig.machine->cancel_pending_callbacks(kCallback) == 1, "connect reported at registration");
    rig.call("WPADDisconnect", {1});
    test::require(!rig.pad().kpad_pro_disconnected, "WPADDisconnect(1): nothing there, nothing changes");
    rig.call("WPADDisconnect", {0});
    test::require(rig.pad().kpad_pro_disconnected && rig.pad().kpad_pro_disconnects == 1,
                  "WPADDisconnect(0) drops the Pro Controller");
    test::require(rig.machine->cancel_pending_callbacks(kCallback) == 1,
                  "the connect callback hears the disconnect (WPAD_ERR_NO_CONTROLLER)");
    rig.call("WPADDisconnect", {0});
    test::require(rig.pad().kpad_pro_disconnects == 1, "a second disconnect is a no-op");
    rig.call("WPADProbe", {0, kType});
    test::require(rig.r3() == 0xFFFFFFFFu, "disconnected: WPADProbe(0) = no controller");
    rig.call("KPADReadEx", {0, kStatus, 16, kErr});
    test::require(rig.r3() == 0 && rig.rd(kErr) == 0xFFFFFFFEu, "disconnected: KPADReadEx = no controller (-2)");
    rig.call("VPADRead", {0, kVpad, 1, kErr});  // input tick, no button: stays disconnected
    test::require(rig.pad().kpad_pro_disconnected && rig.pad().kpad_pro_reconnects == 0,
                  "no button held: stays disconnected");
    runtime.set_vpad_buttons(0x8000);  // host A = a button on the Pro Controller
    rig.call("VPADRead", {0, kVpad, 1, kErr});
    test::require(!rig.pad().kpad_pro_disconnected && rig.pad().kpad_pro_reconnects == 1,
                  "a held button reconnects it");
    test::require(rig.machine->cancel_pending_callbacks(kCallback) == 1,
                  "the connect callback hears the reconnect (WPAD_ERR_NONE)");
    rig.call("WPADProbe", {0, kType});
    test::require(rig.r3() == 0 && rig.rd(kType) == kp::kDeviceUrcc, "reconnected: Pro Controller again");
    rig.call("KPADReadEx", {0, kStatus, 16, kErr});
    test::require(rig.r3() == 1 && rig.rd(kStatus + 0x60) == kp::button::a &&
                      rig.rd(kStatus + 0x64) == kp::button::a,
                  "reconnected: the press arrives as a fresh trigger");
    nwii::runtime::kpad_pro_set_mode_for_test(-1);
}

void test_guest_mirror() {
    nwii::runtime::kpad_pro_set_mode_for_test(static_cast<int>(kp::Mode::mirror));
    Rig rig;
    rig.machine->cafe_runtime().set_vpad_buttons(0x0008);  // PLUS
    rig.call("VPADRead", {0, kVpad, 1, kErr});
    test::require(rig.r3() == 1 && rig.rd(kVpad) == 0x0008, "mirror: the GamePad keeps the input");
    rig.call("KPADReadEx", {0, kStatus, 1, kErr});
    test::require(rig.r3() == 1 && rig.rd(kStatus + 0x60) == kp::button::plus,
                  "mirror: the Pro Controller gets the same press");
    nwii::runtime::kpad_pro_set_mode_for_test(-1);
}
}  // namespace

int main() {
    test_mode_parse();
    test_button_map();
    test_status_layout();
    test_reader_rules();
    test_guest_off();
    test_guest_pro();
    test_guest_disconnect_reconnect();
    test_guest_mirror();
    return 0;
}
