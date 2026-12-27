// bootimg: compile-card layout, SDL-free so it is unit-testable. The card is always centred on the window; a boot
// picture behind it only adds the inset translucent panel (the card must not move down over the picture).
#pragma once

#include <algorithm>
#include <cmath>

namespace nwii::runtime::progress {

struct CardRect {
    float x{}, y{}, w{}, h{};
};

struct CardLayout {
    float scale{1.0f};
    float cx{}, cy{};    // text-block anchor (title baseline row); centre of the window
    CardRect panel{};    // inset panel behind the card (drawn only with a boot picture)
};

// Vertical anchor of the card / loading block. Same with and without a boot picture.
inline float card_anchor_y(float H, bool /*bg_image*/) { return H / 2; }

inline CardLayout card_layout(float W, float H, bool bg_image) {
    CardLayout l;
    l.scale = std::max(1.0f, std::floor(H / 360.0f));
    l.cx = W / 2;
    l.cy = card_anchor_y(H, bg_image);
    const float pw = std::min(W * 0.62f, 640.0f * l.scale);
    l.panel = {l.cx - pw / 2, l.cy - 62 * l.scale, pw, 130 * l.scale};
    return l;
}

}  // namespace nwii::runtime::progress
