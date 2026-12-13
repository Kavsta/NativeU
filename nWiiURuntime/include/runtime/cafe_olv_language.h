#pragma once

#include "runtime/cafe_runtime.h"
#include "runtime/memory.h"

namespace nwii::runtime {

// This sets a local search filter only. Downloading community posts remains
// subject to the offline service policy.
inline void register_post_language(CafeRuntime& runtime) {
    runtime.register_handler(
        "nn_olv", "SetLanguageId__Q3_2nn3olv25DownloadPostDataListParamFUc",
        [](CPUContext& cpu, GuestMemory& memory) {
            const auto self = cpu.gpr[3];
            if (self == 0) {
                cpu.gpr[3] = 0xC1106600u; // OLV invalid pointer
                return HleAction::return_to_lr;
            }
            // Flags, community ID and twelve 32-bit search PIDs precede
            // the language and its presence byte. Preserve the padding.
            constexpr uint32_t language = 0x38;
            memory.validate_range(self, language + 2, cpu.pc, MemoryAccess::write);
            memory.write8(self + language, static_cast<uint8_t>(cpu.gpr[4]), cpu.pc);
            memory.write8(self + language + 1, 1, cpu.pc);
            cpu.gpr[3] = 0x01100080u; // OLV success
            return HleAction::return_to_lr;
        });
}

} // namespace nwii::runtime
