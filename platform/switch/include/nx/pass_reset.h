#pragma once
// kavintake: NWIIU_NX_STENCIL_RESET=1 (default off) makes SDL_BeginGPURenderPass start with stencil reference 0
// (Kavsta ca8f01e2). The shared draw stream's BindState assumes a fresh pass has reference 0 and omits
// SetGPUStencilReference for a first draw that wants 0; carrying the previous pass's value can skip a masked clear
// (Color Splash: painted rear sign, white water block). Mac SDL backends already start passes at 0.
#include <cstdint>

namespace nwii::nx::passreset {

constexpr bool parse(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }

constexpr uint8_t stencil_ref_at_pass_start(uint8_t previous, bool reset) { return reset ? uint8_t{0} : previous; }

}  // namespace nwii::nx::passreset
