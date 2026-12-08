#pragma once

// tphdgfx NWIIU_KPAD_PRO (default off): a Wii U Pro Controller on KPAD / WPAD
// channel 0, Cemu padscore semantics (WPADProbe type 31 = URCC, KPADReadEx one
// sample per read with the Pro buttons / sticks in the extension block, a
// connect callback for channel 0 once it is registered). Titles that offer a
// "Controller Selection" (GamePad or Pro Controller) can then be played on the
// Pro path: it needs no GamePad screen (items / maps on the TV).
//   unset / 0 = off: no Wii remote / Pro Controller is ever connected (before).
//   1 = Pro Controller: host pad + pad script drive the Pro Controller; once
//       the game has read it (KPAD sample delivered) the GamePad stays
//       connected but idle (VPADRead error 0, no buttons / sticks; touch still
//       reaches it). Until then both get the input: a title that polls only the
//       GamePad before its Controller Selection still sees START.
//   2 = mirror: Pro Controller connected AND the GamePad gets the same input.
// Everything here is pure (no guest memory), so tests drive it with synthetic
// input; cafe_padscore.cpp / cafe_runtime.cpp do the guest side.

#include <array>
#include <cstdint>
#include <cstring>

namespace nwii::runtime::kpad_pro {

enum class Mode : uint8_t { off, pro, mirror };

inline Mode mode_from(const char* value) {
    if (value == nullptr || value[0] == '\0' || value[0] == '0') {
        return Mode::off;
    }
    return value[0] == '2' ? Mode::mirror : Mode::pro;
}

// WPAD device type / data format of the Pro Controller (Cemu kWAPDevURCC,
// kDataFormat_URCC), KPADStatus size and the KPAD error codes.
inline constexpr uint32_t kDeviceUrcc = 31;
inline constexpr uint32_t kDeviceNotFound = 253;
inline constexpr uint8_t kFormatUrcc = 22;
inline constexpr uint32_t kStatusSize = 0xF0;
inline constexpr int32_t kErrNone = 0;
inline constexpr int32_t kErrNoSampleData = -1;
inline constexpr int32_t kErrNoController = -2;
// WPAD connect-callback reasons.
inline constexpr int32_t kWpadErrNone = 0;
inline constexpr int32_t kWpadErrNoController = -1;
// KPADStatus field offsets (WUT kpad.h / Cemu KPADStatus_t).
inline constexpr uint32_t kOffDevType = 0x5C;
inline constexpr uint32_t kOffWpadErr = 0x5D;
inline constexpr uint32_t kOffFormat = 0x5F;
inline constexpr uint32_t kOffProHold = 0x60;
inline constexpr uint32_t kOffProTrig = 0x64;
inline constexpr uint32_t kOffProRelease = 0x68;
inline constexpr uint32_t kOffProLStick = 0x6C;
inline constexpr uint32_t kOffProRStick = 0x74;
inline constexpr uint32_t kOffProCharge = 0x7C;
inline constexpr uint32_t kOffProCable = 0x80;
// The console delivers a new KPAD sample every few ms and KPADRead(Ex) empties
// the queue: a second read within 1 ms returns no sample (Cemu, needed by games
// that read in a loop until 0). Guest timer = bus clock / 4 = 62.15625 MHz.
inline constexpr uint64_t kMinReadTicks = 62156;

// Pro Controller button bits (WPAD_PRO_*, Cemu kProButton_*).
namespace button {
enum : uint32_t {
    up = 0x1, left = 0x2, zr = 0x4, x = 0x8, a = 0x10, y = 0x20, b = 0x40,
    zl = 0x80, r = 0x200, plus = 0x400, home = 0x800, minus = 0x1000,
    l = 0x2000, down = 0x4000, right = 0x8000, stick_r = 0x10000,
    stick_l = 0x20000,
};
}

// GamePad (VPAD) button word -> Pro Controller word, same physical buttons.
constexpr uint32_t from_vpad(uint32_t vpad) {
    struct Pair { uint32_t vpad, pro; };
    constexpr Pair map[] = {
        {0x00002, button::home},  {0x00004, button::minus}, {0x00008, button::plus},
        {0x00010, button::r},     {0x00020, button::l},     {0x00040, button::zr},
        {0x00080, button::zl},    {0x00100, button::down},  {0x00200, button::up},
        {0x00400, button::right}, {0x00800, button::left},  {0x01000, button::y},
        {0x02000, button::x},     {0x04000, button::b},     {0x08000, button::a},
        {0x20000, button::stick_r}, {0x40000, button::stick_l},
    };
    uint32_t pro = 0;
    for (const auto& p : map) {
        if ((vpad & p.vpad) != 0) pro |= p.pro;
    }
    return pro;
}

struct Input {
    uint32_t vpad_buttons{};
    float lx{}, ly{}, rx{}, ry{};
};

struct Sample {
    uint32_t hold{}, trig{}, release{};
    float lx{}, ly{}, rx{}, ry{};
};

// Per-channel reader state: last hold word (trigger / release are computed per
// read, like KPAD) and the time of the last delivered sample.
struct Reader {
    uint32_t last_hold{};
    uint64_t last_tick{};
    bool delivered{};
    // False = no sample for this call (length 0, or within kMinReadTicks of
    // the previous delivered sample).
    bool take(uint64_t now_ticks, uint32_t length) {
        if (length == 0) return false;
        if (delivered && now_ticks - last_tick < kMinReadTicks) return false;
        delivered = true;
        last_tick = now_ticks;
        return true;
    }
    Sample next(const Input& in) {
        Sample s;
        s.hold = from_vpad(in.vpad_buttons);
        s.trig = s.hold & ~last_hold;
        s.release = last_hold & ~s.hold;
        last_hold = s.hold;
        s.lx = in.lx; s.ly = in.ly; s.rx = in.rx; s.ry = in.ry;
        return s;
    }
};

// One KPADStatus (0xF0 bytes, guest big-endian) for a Pro Controller sample:
// core buttons 0 (Cemu writes the Pro buttons only into the extension block),
// devType 31, wpadErr 0, no pointer, format URCC, ex.uc hold/trig/release,
// sticks, charge 0, cable 1.
inline std::array<uint8_t, kStatusSize> encode(const Sample& s) {
    std::array<uint8_t, kStatusSize> out{};
    const auto put32 = [&](uint32_t offset, uint32_t value) {
        out[offset] = static_cast<uint8_t>(value >> 24);
        out[offset + 1] = static_cast<uint8_t>(value >> 16);
        out[offset + 2] = static_cast<uint8_t>(value >> 8);
        out[offset + 3] = static_cast<uint8_t>(value);
    };
    const auto putf = [&](uint32_t offset, float value) {
        uint32_t bits;
        std::memcpy(&bits, &value, sizeof bits);
        put32(offset, bits);
    };
    out[kOffDevType] = static_cast<uint8_t>(kDeviceUrcc);
    out[kOffWpadErr] = 0;
    out[kOffFormat] = kFormatUrcc;
    put32(kOffProHold, s.hold);
    put32(kOffProTrig, s.trig);
    put32(kOffProRelease, s.release);
    putf(kOffProLStick, s.lx);
    putf(kOffProLStick + 4, s.ly);
    putf(kOffProRStick, s.rx);
    putf(kOffProRStick + 4, s.ry);
    put32(kOffProCharge, 0);
    put32(kOffProCable, 1);
    return out;
}

}  // namespace nwii::runtime::kpad_pro
