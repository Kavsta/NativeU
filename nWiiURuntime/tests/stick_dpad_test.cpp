// nu-pad: stick -> four directions (stick_dpad.h) on synthetic stick input:
// radial dead zone, 8-way sector boundaries, diagonals, hysteresis (no flicker
// at a boundary or around the radius), 4-way mode, rotation, bit encodings for
// the VPAD stick-emulation hold bits / GamePad d-pad / sideways Wii Remote, and
// the NWIIU_STICK_DPAD word parser. Pure, no SDL, no guest.
#undef NDEBUG
#include "runtime/stick_dpad.h"
#include "test_support.h"

#include <cmath>
#include <cstdio>
#include <string>

using namespace nwii::runtime::stick_dpad;

namespace {
constexpr float kPi = 3.14159265358979F;

// Stick of magnitude `r` pointing `deg` degrees counter-clockwise from +x (right).
uint8_t at(State& s, float deg, float r = 1.0F, const Params& p = {}) {
    return update(s, r * std::cos(deg * kPi / 180.0F), r * std::sin(deg * kPi / 180.0F), p);
}
uint8_t fresh(float deg, float r = 1.0F, const Params& p = {}) {
    State s;
    return at(s, deg, r, p);
}
std::string name(uint8_t m) {
    std::string out;
    if (m & up) out += 'U';
    if (m & down) out += 'D';
    if (m & left) out += 'L';
    if (m & right) out += 'R';
    return out.empty() ? "-" : out;
}
void expect(uint8_t got, uint8_t want, const char* what) {
    if (got != want) {
        std::fprintf(stderr, "%s: got %s want %s\n", what, name(got).c_str(), name(want).c_str());
        test::require(false, what);
    }
}
}  // namespace

int main() {
    // --- radial dead zone: engage 0.5, release 0.3 (a pair, not per axis) ---
    expect(fresh(0.0F, 0.49F), 0, "below engage radius is neutral");
    expect(fresh(0.0F, 0.51F), right, "above engage radius engages");
    {
        State s;
        expect(at(s, 0.0F, 0.6F), right, "engage right");
        expect(at(s, 0.0F, 0.4F), right, "held between release and engage (hysteresis)");
        expect(at(s, 0.0F, 0.31F), right, "held just above release radius");
        expect(at(s, 0.0F, 0.29F), 0, "dropped below release radius");
        expect(at(s, 0.0F, 0.4F), 0, "does not re-engage below the engage radius");
    }
    // A pair deadzone: x = 0.4, y = 0.4 has magnitude 0.566 (engages) though each axis < 0.5.
    expect(fresh(45.0F, 0.566F), up | right, "diagonal engages on magnitude, not per axis");
    expect(fresh(0.0F, 0.0F), 0, "centre");
    {
        State s;
        expect(update(s, NAN, 0.0F), 0, "NaN x is neutral");
        expect(update(s, 0.0F, INFINITY), 0, "inf y is neutral");
    }

    // --- cardinals at the eight compass points (8-way default, range 135) ---
    expect(fresh(0.0F), right, "right");
    expect(fresh(90.0F), up, "up");
    expect(fresh(180.0F), left, "left");
    expect(fresh(-90.0F), down, "down");
    expect(fresh(45.0F), up | right, "up-right diagonal");
    expect(fresh(135.0F), up | left, "up-left diagonal");
    expect(fresh(-135.0F), down | left, "down-left diagonal");
    expect(fresh(-45.0F), down | right, "down-right diagonal");

    // --- sector boundaries: 22.5 deg between a cardinal and a diagonal (+-6 deg band) ---
    expect(fresh(15.0F), right, "15 deg is still pure right");
    expect(fresh(30.0F), up | right, "30 deg is the up-right diagonal");
    expect(fresh(60.0F), up | right, "60 deg is the up-right diagonal");
    expect(fresh(75.0F), up, "75 deg is pure up");
    expect(fresh(105.0F), up, "105 deg is pure up");
    expect(fresh(120.0F), up | left, "120 deg is up-left");
    expect(fresh(165.0F), left, "165 deg is pure left");
    expect(fresh(195.0F), left, "195 deg is pure left");
    expect(fresh(-165.0F), left, "-165 deg is pure left (wrap at 180)");
    expect(fresh(-179.0F), left, "-179 deg is pure left");
    expect(fresh(179.0F), left, "179 deg is pure left");
    expect(fresh(-15.0F), right, "-15 deg is still pure right");
    expect(fresh(-60.0F), down | right, "-60 deg is down-right");
    expect(fresh(-100.0F), down, "-100 deg is down");

    // --- hysteresis: sweeping across a boundary flips once each way, with a gap ---
    {
        State s;
        int flips = 0;
        uint8_t last = at(s, 0.0F);
        // A stick jittering +-2 deg around the 22.5 deg boundary: no flicker.
        for (int i = 0; i < 400; ++i) {
            const float deg = 22.5F + ((i % 2) ? 2.0F : -2.0F);
            const uint8_t m = at(s, deg);
            if (m != last) ++flips;
            last = m;
        }
        test::require(flips == 0, "no flicker for +-2 deg jitter at the sector boundary");
        // Slow sweep 0 -> 60 -> 0 deg: exactly two transitions (engage up, release down).
        State t;
        last = at(t, 0.0F);
        flips = 0;
        float switch_up = -1.0F, switch_down = -1.0F;
        for (float deg = 0.0F; deg <= 60.0F; deg += 0.25F) {
            const uint8_t m = at(t, deg);
            if (m != last) { ++flips; if (switch_up < 0) switch_up = deg; }
            last = m;
        }
        for (float deg = 60.0F; deg >= 0.0F; deg -= 0.25F) {
            const uint8_t m = at(t, deg);
            if (m != last) { ++flips; switch_down = deg; }
            last = m;
        }
        test::require(flips == 2, "a sweep out and back flips exactly twice");
        test::require(switch_up > switch_down + 8.0F, "engage and release angles are separated (hysteresis band)");
    }
    // Magnitude noise at the engage radius does not flicker either.
    {
        State s;
        int flips = 0;
        uint8_t last = at(s, 0.0F, 0.7F);
        for (int i = 0; i < 400; ++i) {
            const uint8_t m = at(s, 0.0F, 0.5F + ((i % 2) ? 0.03F : -0.03F));
            if (m != last) ++flips;
            last = m;
        }
        test::require(flips == 0, "no flicker for radius noise around the engage radius");
    }

    // --- 4-way mode (range 90): exactly one direction at all times, nearest wins ---
    {
        Params four;
        four.range_deg = 90.0F;
        State s;
        for (float deg = -180.0F; deg < 180.0F; deg += 0.5F) {
            const uint8_t m = at(s, deg, 1.0F, four);
            test::require(m == up || m == down || m == left || m == right,
                          "4-way: exactly one direction (no gap, no diagonal)");
        }
        expect(fresh(40.0F, 1.0F, four), right, "4-way: 40 deg is right");
        expect(fresh(50.0F, 1.0F, four), up, "4-way: 50 deg is up");
        // Hysteresis in 4-way: holding right, 47 deg stays right, 55 goes up.
        State t;
        at(t, 0.0F, 1.0F, four);
        expect(at(t, 47.0F, 1.0F, four), right, "4-way: boundary hysteresis keeps right at 47");
        expect(at(t, 55.0F, 1.0F, four), up, "4-way: switches to up at 55");
        expect(at(t, 43.0F, 1.0F, four), up, "4-way: and stays up at 43");
    }
    // --- a gap in the wedges (range 45) still yields one direction ---
    {
        Params narrow;
        narrow.range_deg = 45.0F;
        for (float deg = -180.0F; deg < 180.0F; deg += 3.0F) {
            State s;
            const uint8_t m = at(s, deg, 1.0F, narrow);
            test::require(m != 0, "narrow wedges: never engaged-but-neutral");
        }
    }
    // --- rotation turns the axes (45 deg: the "cross" becomes an X) ---
    {
        Params rot;
        rot.rotation_deg = 45.0F;
        rot.range_deg = 90.0F;
        expect(fresh(45.0F, 1.0F, rot), right, "rotated 45: a diagonal push is right");
        expect(fresh(135.0F, 1.0F, rot), up, "rotated 45: 135 deg is up");
    }

    // --- bit encodings ---
    test::require(vpad_emulation_bits(up, false) == 0x10000000, "L up bit");
    test::require(vpad_emulation_bits(down, false) == 0x08000000, "L down bit");
    test::require(vpad_emulation_bits(left, false) == 0x40000000, "L left bit");
    test::require(vpad_emulation_bits(right, false) == 0x20000000, "L right bit");
    test::require(vpad_emulation_bits(up, true) == 0x01000000, "R up bit");
    test::require(vpad_emulation_bits(down, true) == 0x00800000, "R down bit");
    test::require(vpad_emulation_bits(left, true) == 0x04000000, "R left bit");
    test::require(vpad_emulation_bits(right, true) == 0x02000000, "R right bit");
    test::require(vpad_emulation_bits(up | right, false) == (0x10000000 | 0x20000000), "diagonal sets two bits");
    test::require((kEmulationMaskL & kEmulationMaskR) == 0, "L and R emulation masks are disjoint");
    test::require(vpad_dpad_bits(up | left) == (0x200 | 0x800), "GamePad d-pad bits");
    test::require(vpad_dpad_bits(down | right) == (0x100 | 0x400), "GamePad d-pad bits (down/right)");
    // Sideways Remote: player-up = d-pad RIGHT, down = LEFT, left = UP, right = DOWN.
    test::require(wpad_sideways_bits(up) == wpad_core::right, "sideways: up -> RIGHT");
    test::require(wpad_sideways_bits(down) == wpad_core::left, "sideways: down -> LEFT");
    test::require(wpad_sideways_bits(left) == wpad_core::up, "sideways: left -> UP");
    test::require(wpad_sideways_bits(right) == wpad_core::down, "sideways: right -> DOWN");
    test::require(wpad_sideways_bits(up | right) == (wpad_core::right | wpad_core::down), "sideways diagonal");
    test::require(wpad_core::left == 1 && wpad_core::right == 2 && wpad_core::down == 4 && wpad_core::up == 8,
                  "WPAD core d-pad bit values");

    // --- NWIIU_STICK_DPAD word ---
    test::require(!parse_modes(nullptr).any() && !parse_modes("").any() && !parse_modes("0").any(), "default off");
    test::require(parse_modes("1").gamepad && !parse_modes("1").pro, "1 = gamepad");
    test::require(parse_modes("pro").pro && !parse_modes("pro").gamepad, "pro");
    test::require(parse_modes("remote").remote, "remote");
    {
        const auto m = parse_modes("gamepad,remote");
        test::require(m.gamepad && m.remote && !m.pro, "comma list");
        const auto a = parse_modes("all");
        test::require(a.gamepad && a.pro && a.remote, "all");
        test::require(!parse_modes("bogus,,x").any(), "unknown tokens ignored");
    }

    // --- a full circle sweep never produces an impossible combination ---
    {
        State s;
        for (float deg = 0.0F; deg < 720.0F; deg += 0.7F) {
            const uint8_t m = at(s, deg);
            test::require(!((m & up) && (m & down)) && !((m & left) && (m & right)),
                          "never opposite directions together");
            test::require(m != 0, "full-magnitude circle is never neutral");
        }
    }
    std::puts("stick_dpad_test ok");
    return 0;
}
