// NativeU comp_sel_replicate mask 1. Apply to the view, never to stored texels
// or colour attachments. GX2 4 and 5 still request constant zero and one.
#pragma once
#include <cstdint>
namespace gfxdk {
constexpr uint32_t sampled_component(uint32_t fmt,uint32_t sel,bool depth,bool enable) {
    const uint32_t hw = fmt & 0x3Fu;
    return enable && !depth && (hw==0x01u || hw==0x34u) && sel>=1u && sel<=3u ? 0u : sel;
}
}
