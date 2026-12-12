#include "runtime/cafe_padscore.h"

#include "runtime/cafe_runtime.h"
#include "runtime/env_cache.h"
#include "runtime/machine.h"
#include "runtime/memory.h"

#include <bit>
#include <cstdio>
#include <limits>
#include <utility>
#include <string_view>

namespace nwii::runtime {

void CafePadscore::set_virtual_remote_input(uint32_t buttons, bool pointer_valid,
                                           float pointer_x, float pointer_y) {
    virtual_remote_.buttons = buttons;
    virtual_remote_.pointer_valid = pointer_valid;
    virtual_remote_.pointer_x = pointer_x;
    virtual_remote_.pointer_y = pointer_y;
}

void CafePadscore::register_handlers(CafeRuntime& runtime) {
    // The SDK retains this obsolete entry point for compatibility. Padscore
    // no longer calls the application-provided WPAD memory allocator.
    runtime.register_handler(
        "padscore", "WPADRegisterAllocator",
        [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    // WUT: void WPADEnableURCC(BOOL enable). Decaf treats it as a stub with no
    // controller side effect; the honest observable is the reached enable flag,
    // recorded the same way coreinit records OSEnableHomeButtonMenu's argument.
    runtime.register_handler(
        "padscore", "WPADEnableURCC", [this](CPUContext& cpu, GuestMemory&) {
            state_.urcc_enabled = cpu.gpr[3] != 0;
            return HleAction::return_to_lr;
        });
    // WUT: void WPADEnableWiiRemote(BOOL enable). Decaf stub; record the flag.
    runtime.register_handler(
        "padscore", "WPADEnableWiiRemote",
        [this](CPUContext& cpu, GuestMemory&) {
            state_.wiiremote_enabled = cpu.gpr[3] != 0;
            return HleAction::return_to_lr;
        });
    // WUT: void KPADInitEx(KPADUnifiedWpadStatus *buffer, uint32_t count).
    // Decaf's implementation is a stub that only forwards to WPADInit(); the
    // buffer/count pair is the extra sampling ring buffer the library records.
    // No controller is connected, so the honest observable is the registered
    // ring buffer, not any sampled data. The whole ring is validated for write
    // (KPAD stores samples into it) before any state changes, so a short or
    // unbacked buffer faults atomically. KPADInit() forwards (NULL, 0), which
    // registers no extra buffer.
    runtime.register_handler(
        "padscore", "KPADInitEx", [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t buffer = cpu.gpr[3];
            const uint32_t count = cpu.gpr[4];
            const uint64_t bytes =
                static_cast<uint64_t>(count) * kKpadUnifiedWpadStatusSize;
            if (bytes > std::numeric_limits<uint32_t>::max()) {
                throw GuestFault("KPAD ring buffer size overflow", buffer, 4,
                                 cpu.pc, MemoryAccess::write);
            }
            if (bytes != 0) {
                memory.validate_range(buffer, static_cast<uint32_t>(bytes),
                                      cpu.pc, MemoryAccess::write);
            }
            state_.kpad_initialized = true;
            state_.kpad_ring_buffer = buffer;
            state_.kpad_ring_count = count;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "padscore", "KPADInit", [this](CPUContext&, GuestMemory&) {
            state_.kpad_initialized = true;
            state_.kpad_ring_buffer = 0;
            state_.kpad_ring_count = 0;
            return HleAction::return_to_lr;
        });
    const auto set_callback =
        [](auto& callbacks, CPUContext& cpu, GuestMemory& memory) {
            const uint32_t channel = cpu.gpr[3];
            const uint32_t callback = cpu.gpr[4];
            if (channel >= callbacks.size()) {
                return uint32_t{0};
            }
            if (callback != 0) {
                if ((callback & 3u) != 0) {
                    throw GuestFault("invalid KPAD callback", callback, 4,
                                     cpu.pc, MemoryAccess::execute);
                }
                memory.validate(callback, 4, cpu.pc, MemoryAccess::execute);
            }
            const uint32_t old_callback = callbacks[channel];
            callbacks[channel] = callback;
            return old_callback;
        };
    runtime.register_handler(
        "padscore", "KPADSetConnectCallback",
        [this, set_callback](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t channel = cpu.gpr[3];
            const uint32_t callback = cpu.gpr[4];
            const uint32_t previous =
                set_callback(state_.kpad_connect_callbacks, cpu, memory);
            if (virtual_remote_.enabled && channel == 0 && callback != previous) {
                virtual_remote_.connect_pending = callback != 0;
            }
            cpu.gpr[3] = previous;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "padscore", "KPADSetControlDpdCallback",
        [this, set_callback](CPUContext& cpu, GuestMemory& memory) {
            set_callback(state_.kpad_dpd_callbacks, cpu, memory);
            return HleAction::return_to_lr;
        });
    for (const char* name : {"KPADEnableDPD", "KPADDisableDPD"}) {
        const bool enabled = std::string_view{name} == "KPADEnableDPD";
        runtime.register_handler(
            "padscore", name, [this, enabled](CPUContext& cpu, GuestMemory&) {
                const uint32_t channel = cpu.gpr[3];
                if (channel < state_.kpad_dpd_enabled.size()) {
                    if (virtual_remote_.enabled && channel == 0 &&
                        state_.kpad_dpd_enabled[channel] != enabled) {
                        // Complete on the next read, after the guest's enable
                        // or disable call has returned.
                        virtual_remote_.dpd_finished_pending = true;
                    }
                    state_.kpad_dpd_enabled[channel] = enabled;
                }
                return HleAction::return_to_lr;
            });
    }
    const std::array filters{
        std::pair{"KPADSetPosParam", &KpadFilterParameters::position},
        std::pair{"KPADSetHoriParam", &KpadFilterParameters::horizontal},
        std::pair{"KPADSetDistParam", &KpadFilterParameters::distance},
        std::pair{"KPADSetAccParam", &KpadFilterParameters::acceleration},
    };
    for (const auto& [name, filter] : filters) {
        runtime.register_handler(
            "padscore", name, [this, filter](CPUContext& cpu, GuestMemory&) {
                const uint32_t channel = cpu.gpr[3];
                if (channel < state_.kpad_filters.size()) {
                    state_.kpad_filters[channel].*filter = {
                        static_cast<float>(std::bit_cast<double>(cpu.fpr[1][0])),
                        static_cast<float>(std::bit_cast<double>(cpu.fpr[2][0])),
                    };
                }
                return HleAction::return_to_lr;
            });
    }
    // WUT: uint32_t KPADGetMplsWorkSize(void). Decaf returns the fixed
    // MotionPlus work-area size 0x5FE0; it takes no arguments and touches no
    // guest memory.
    runtime.register_handler(
        "padscore", "KPADGetMplsWorkSize", [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = kKpadMplsWorkSize;
            return HleAction::return_to_lr;
        });
    // WUT: void KPADSetMplsWorkarea(void *buf). Decaf's implementation is a
    // stub; the honest observable is the registered work-area pointer. The
    // buffer must supply the KPADGetMplsWorkSize byte count that KPAD writes
    // MotionPlus results into, so the whole range is write-validated before the
    // pointer is recorded and a short or unbacked buffer faults atomically.
    runtime.register_handler(
        "padscore", "KPADSetMplsWorkarea",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t buffer = cpu.gpr[3];
            memory.validate_range(buffer, kKpadMplsWorkSize, cpu.pc,
                                  MemoryAccess::write);
            state_.kpad_mpls_workarea = buffer;
            return HleAction::return_to_lr;
        });
    // This backend has no connected Wii Remote hardware to vibrate.
    runtime.register_handler(
        "padscore", "WPADControlMotor",
        [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    runtime.register_handler(
        "padscore", "WPADGetBatteryLevel",
        [this](CPUContext& cpu, GuestMemory&) {
            constexpr uint32_t kFullBattery = 4;
            cpu.gpr[3] = virtual_remote_.enabled && cpu.gpr[3] == 0
                             ? kFullBattery : 0;
            return HleAction::return_to_lr;
        });
    for (const char* symbol : {"WPADGetSpeakerVolume", "WPADIsMotorEnabled"}) {
        runtime.register_handler(
            "padscore", symbol, [](CPUContext& cpu, GuestMemory&) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            });
    }
    runtime.register_handler(
        "padscore", "WPADProbe",
        [this](CPUContext& cpu, GuestMemory& memory) {
            constexpr uint32_t kNoExtension = 253;
            constexpr uint32_t kNoController = static_cast<uint32_t>(-1);
            const bool connected = virtual_remote_.enabled && cpu.gpr[3] == 0;
            if (cpu.gpr[4] != 0) {
                memory.write32(cpu.gpr[4], connected ? 0 : kNoExtension, cpu.pc);
            }
            cpu.gpr[3] = connected ? 0 : kNoController;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "padscore", "WPADDisconnect",
        [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    runtime.register_handler(
        "padscore", "WPADDisableBluetooth",
        [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    runtime.register_handler(
        "padscore", "WPADCanSendStreamData",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "padscore", "WPADControlSpeaker",
        [this, &runtime](CPUContext& cpu, GuestMemory&) {
            if (!virtual_remote_.enabled) {
                return HleAction::return_to_lr;
            }
            constexpr uint32_t kNoController = static_cast<uint32_t>(-1);
            constexpr uint32_t kInvalid = static_cast<uint32_t>(-4);
            const uint32_t channel = cpu.gpr[3];
            const uint32_t command = cpu.gpr[4];
            const uint32_t callback = cpu.gpr[5];
            if (channel != 0 || command > 5) {
                cpu.gpr[3] = channel != 0 ? kNoController : kInvalid;
                return HleAction::return_to_lr;
            }
            cpu.gpr[3] = 0;
            if (callback == 0 || runtime.machine() == nullptr) {
                return HleAction::return_to_lr;
            }
            // The virtual remote has a silent speaker. Complete its guest
            // command so the title can finish registering the controller.
            const std::array<uint32_t, 2> args{channel, 0};
            return runtime.machine()->invoke_guest_callback(
                cpu, callback, args,
                [](CPUContext&, GuestMemory&, const CPUContext&) {
                    return HleAction::return_to_lr;
                });
        });
    runtime.register_handler(
        "padscore", "WPADSendStreamData",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0xFFFFFFFF;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "padscore", "WENCGetEncodeData",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    const auto read = [this, &runtime](CPUContext& cpu, GuestMemory& memory,
                                      uint32_t error_out) {
        constexpr uint32_t kNoController = static_cast<uint32_t>(-2);
        constexpr uint32_t kNoSamples = static_cast<uint32_t>(-1);
        constexpr uint64_t kMinSampleTicks = 62156; // 1 ms of guest time.
        constexpr uint32_t kKpadStatusSize = 0xF0;
        constexpr uint32_t kPositionX = 0x20;
        constexpr uint32_t kPositionY = 0x24;
        constexpr uint32_t kPositionValid = 0x5E;
        constexpr uint32_t kFormat = 0x5F;
        constexpr uint8_t kCoreDpdFormat = 2;
        constexpr uint32_t kDpdFinished = 1;
        const auto set_error = [&](uint32_t value) {
            if (error_out != 0) {
                memory.write32(error_out, value, cpu.pc);
            }
        };
        auto& remote = virtual_remote_;
        if (!remote.enabled || cpu.gpr[3] != 0) {
            set_error(kNoController);
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        }
        Machine* machine = runtime.machine();
        const uint64_t now = machine != nullptr ? machine->current_time_ticks() : 0;
        if (cpu.gpr[5] == 0 ||
            (machine != nullptr && remote.sampled && now >= remote.last_tick &&
             now - remote.last_tick < kMinSampleTicks)) {
            set_error(kNoSamples);
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        }
        if (error_out != 0) {
            memory.validate_range(error_out, 4, cpu.pc, MemoryAccess::write);
        }

        const uint32_t data = cpu.gpr[4];
        memory.validate_range(data, kKpadStatusSize, cpu.pc, MemoryAccess::write);
        const bool dpd_enabled = state_.kpad_dpd_enabled[0];
        const bool valid = dpd_enabled && remote.pointer_valid;
        constexpr std::array<uint8_t, kKpadStatusSize> empty_sample{};
        memory.write_bytes(data, empty_sample, cpu.pc);
        memory.write32(data, remote.buttons, cpu.pc);
        memory.write32(data + 4, remote.buttons & ~remote.last_buttons, cpu.pc);
        memory.write32(data + 8, remote.last_buttons & ~remote.buttons, cpu.pc);
        if (valid) {
            memory.write32(data + kPositionX,
                           std::bit_cast<uint32_t>(remote.pointer_x), cpu.pc);
            memory.write32(data + kPositionY,
                           std::bit_cast<uint32_t>(remote.pointer_y), cpu.pc);
            memory.write8(data + kPositionValid, 1, cpu.pc);
        }
        memory.write8(data + kFormat, dpd_enabled ? kCoreDpdFormat : 0, cpu.pc);
        if (remote.buttons != remote.last_buttons &&
            NWII_CACHED_GETENV("NWIIU_PAD_TRACE") != nullptr) {
            std::fprintf(stderr, "KPAD-REMOTE hold=%04X valid=%d x=%.3f y=%.3f lr=%08X\n",
                         remote.buttons, valid, remote.pointer_x, remote.pointer_y,
                         cpu.lr);
        }
        remote.last_buttons = remote.buttons;
        remote.last_tick = now;
        remote.sampled = true;
        set_error(0);
        cpu.gpr[3] = 1;

        uint32_t callback = 0;
        uint32_t reason = 0;
        if (machine != nullptr && remote.connect_pending) {
            remote.connect_pending = false;
            callback = state_.kpad_connect_callbacks[0];
        } else if (machine != nullptr && remote.dpd_finished_pending) {
            remote.dpd_finished_pending = false;
            callback = state_.kpad_dpd_callbacks[0];
            reason = kDpdFinished;
        }
        if (callback != 0) {
            if (NWII_CACHED_GETENV("NWIIU_PAD_TRACE") != nullptr) {
                std::fprintf(stderr, "KPAD-REMOTE callback=%08X reason=%u\n",
                             callback, reason);
            }
            const std::array<uint32_t, 2> args{0, reason};
            return machine->invoke_guest_callback(
                cpu, callback, args,
                [](CPUContext&, GuestMemory&, const CPUContext&) {
                    return HleAction::return_to_lr;
                });
        }
        return HleAction::return_to_lr;
    };
    runtime.register_handler(
        "padscore", "KPADRead",
        [read](CPUContext& cpu, GuestMemory& memory) {
            return read(cpu, memory, 0);
        });
    runtime.register_handler(
        "padscore", "KPADReadEx",
        [read](CPUContext& cpu, GuestMemory& memory) {
            return read(cpu, memory, cpu.gpr[6]);
        });
}
} // namespace nwii::runtime
