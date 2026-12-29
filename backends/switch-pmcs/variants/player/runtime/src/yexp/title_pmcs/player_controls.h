#pragma once
#include <cstdint>
#include <cmath>
#include <algorithm>
namespace pmcsplayer {
struct Contact {
    uint16_t x = 0, y = 0, down = 0, invalid = 3;
};
// Encode the inverse of the HLE calibration. The last pixel must stay in bounds.
inline Contact contact(bool down, float x, float y) {
    if (!down || !(x >= 0 && x < 1 && y >= 0 && y < 1)) return {};
    // Sample the centre of the touched pixel. Use the same spans as
    // VPADGetTPCalibratedPoint, including the 3694-unit vertical range.
    const int px = std::min(1279, int(x * 1280 + 0.0001f)), py = std::min(719, int(y * 720 + 0.0001f));
    return {uint16_t(92 + ((2 * px + 1) * 3883) / 2560),
            uint16_t(4095 - 254 - ((2 * py + 1) * 3694) / 1440), 1, 0};
}
// Consume the chord until fully released, including when its keys lift separately.
struct Toggle {
    bool latched = false;
    bool step(uint32_t& buttons, uint32_t mask) {
        if (!(buttons & mask)) latched = false;
        const bool change = !latched && (buttons & mask) == mask;
        if (change) latched = true;
        if (latched) buttons &= ~mask;
        return change;
    }
};
}
