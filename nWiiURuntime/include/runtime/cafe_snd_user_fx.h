#pragma once

// snd_user AXFX effect layer (reverb, chorus, delay; stereo "Exp" and
// multi-channel variants) and the AXFX allocator hooks. Like Cemu
// (snd_user.cpp) there is no effect DSP: Init/Settings succeed, GetMemSize
// reports a small buffer so the guest allocates something non-null, and the
// AUX callbacks clear the wet return, so the effect bus adds nothing and the
// dry mix stays unchanged. Generic; only for module "snd_user" (snduser2 has
// its own handlers).

#include "runtime/cafe_runtime.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>

namespace nwii::runtime {

namespace snd_user_fx {
// AUXCBSAMPLEDATA: six channel pointers; AXAUXCBCHANNELINFO follows at +0x20
// in the buffers the runtime hands to AUX callbacks ({numChannels,
// numSamples}). Outside those buffers Cemu's 96 samples per frame apply.
inline constexpr uint32_t kAuxInfoOffset = 0x20;
inline constexpr uint32_t kDefaultSamples = 96;
inline constexpr uint32_t kMaxSamples = 0x400;

inline bool writable(GuestMemory& memory, uint32_t address, uint32_t size,
                     uint32_t pc) {
    try {
        memory.validate_range(address, size, pc, MemoryAccess::write);
        return true;
    } catch (...) {
        return false;
    }
}

inline void clear_channels(GuestMemory& memory, uint32_t data, uint32_t info,
                           uint32_t channels, uint32_t pc) {
    if (data == 0) {
        return;
    }
    uint32_t samples = kDefaultSamples;
    if (info != 0 && writable(memory, info, 8, pc)) {
        const uint32_t count = memory.read32(info + 4, pc);
        if (count != 0 && count <= kMaxSamples) {
            samples = count;
        }
        const uint32_t info_channels = memory.read32(info, pc);
        if (info_channels != 0 && info_channels < channels) {
            channels = info_channels;
        }
    }
    for (uint32_t channel = 0; channel < channels; ++channel) {
        const uint32_t samples_address = memory.read32(data + channel * 4, pc);
        if (samples_address == 0 ||
            !writable(memory, samples_address, samples * 4, pc)) {
            continue;
        }
        for (uint32_t i = 0; i < samples; ++i) {
            memory.write32(samples_address + i * 4, 0, pc);
        }
    }
}
} // namespace snd_user_fx

inline void register_snd_user_fx(CafeRuntime& runtime) {
    using namespace snd_user_fx;
    struct Hooks {
        std::array<uint32_t, 2> fx{};   // AXFXSetHooks(alloc, free)
        std::array<uint32_t, 2> fx2{};  // AXFX2SetMemAllocFns(alloc, free)
    };
    auto hooks = std::make_shared<Hooks>();
    const auto set = [hooks](std::array<uint32_t, 2> Hooks::*field) {
        return [hooks, field](CPUContext& cpu, GuestMemory&) {
            (*hooks).*field = {cpu.gpr[3], cpu.gpr[4]};
            return HleAction::return_to_lr;
        };
    };
    const auto get = [hooks](std::array<uint32_t, 2> Hooks::*field) {
        return [hooks, field](CPUContext& cpu, GuestMemory& memory) {
            const auto& value = (*hooks).*field;
            if (cpu.gpr[3] != 0) memory.write32(cpu.gpr[3], value[0], cpu.pc);
            if (cpu.gpr[4] != 0) memory.write32(cpu.gpr[4], value[1], cpu.pc);
            return HleAction::return_to_lr;
        };
    };
    runtime.register_handler("snd_user", "AXFXSetHooks", set(&Hooks::fx));
    runtime.register_handler("snd_user", "AXFXGetHooks", get(&Hooks::fx));
    runtime.register_handler("snd_user", "AXFX2SetMemAllocFns", set(&Hooks::fx2));
    runtime.register_handler("snd_user", "AXFX2GetMemAllocFns", get(&Hooks::fx2));

    struct Effect {
        const char* name;
        uint32_t channels;
        bool multi;  // MultiCh callbacks take AXAUXCBCHANNELINFO* in r5
    };
    for (const Effect effect :
         {Effect{"ReverbHiExp", 3, false}, Effect{"ReverbStdExp", 3, false},
          Effect{"ChorusExp", 3, false}, Effect{"DelayExp", 3, false},
          Effect{"MultiChReverb", 6, true}, Effect{"MultiChChorus", 6, true},
          Effect{"MultiChDelay", 6, true}}) {
        const std::string base = std::string("AXFX") + effect.name;
        for (const char* suffix : {"Init", "Settings", "SettingsUpdate"}) {
            runtime.register_handler("snd_user", base + suffix,
                                     [](CPUContext& cpu, GuestMemory&) {
                                         cpu.gpr[3] = 1;
                                         return HleAction::return_to_lr;
                                     });
        }
        runtime.register_handler("snd_user", base + "Shutdown",
                                 [](CPUContext&, GuestMemory&) {
                                     return HleAction::return_to_lr;
                                 });
        runtime.register_handler("snd_user", base + "GetMemSize",
                                 [](CPUContext& cpu, GuestMemory&) {
                                     cpu.gpr[3] = 0x100;
                                     return HleAction::return_to_lr;
                                 });
        runtime.register_handler(
            "snd_user", base + "Callback",
            [effect](CPUContext& cpu, GuestMemory& memory) {
                const uint32_t data = cpu.gpr[3];
                const uint32_t info = effect.multi ? cpu.gpr[5]
                                                   : data + kAuxInfoOffset;
                clear_channels(memory, data, info, effect.channels, cpu.pc);
                return HleAction::return_to_lr;
            });
    }
}

} // namespace nwii::runtime
