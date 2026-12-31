#pragma once

#include "runtime/state_archive.h"

#include "runtime/cafe_input.h"
#include "runtime/kpad_pro.h"

#include <array>
#include <cstdint>
#include <functional>

namespace nwii::runtime {
class CafeRuntime;
class GuestMemory;

// Host-observable padscore state. Fields are added only as the authenticated
// trace reaches the call that mutates them; no controller is connected in this
// deterministic runtime, so status/probe queries report source-accurate
// no-controller values rather than fabricated devices.
struct PadscoreState {
    bool urcc_enabled{};
    bool wiiremote_enabled{};
    // KPAD ring-buffer registration recorded by KPADInitEx. No controller is
    // connected, so this is registration bookkeeping only, never sample data.
    bool kpad_initialized{};
    uint32_t kpad_ring_buffer{};
    uint32_t kpad_ring_count{};
    // MotionPlus work area registered by KPADSetMplsWorkarea (pointer only).
    uint32_t kpad_mpls_workarea{};
    // tphd-hle: per-channel (4 Wii Remote channels) feature flags and connect
    // callbacks; no remote ever connects so the callbacks are only recorded.
    std::array<bool, 4> kpad_dpd{};
    std::array<bool, 4> kpad_mpls{};
    std::array<uint32_t, 4> kpad_connect_callback{};
    // Shared KPAD input policy and calibration, independent of Pro mapping.
    std::array<cafe_input::KpadInputSettings, 4> kpad_input{};
    bool kpad_stick_cross_clamp_enabled{};
    // DRC1/DRC2 gyro settings. Defaults match the documented standard drift
    // mode and TV-facing direction.
    std::array<cafe_input::VpadGyroSettings, 2> vpad_gyro{};
    // tphdgfx NWIIU_KPAD_PRO: connect callbacks queued for the Pro Controller
    // on channel 0 and Pro samples delivered by KPADRead(Ex).
    uint32_t kpad_pro_connects{};
    uint32_t kpad_pro_samples{};
    // WPADDisconnect(0) drops the Pro Controller like the console does; any
    // button on it reconnects it (connect callback again), as on hardware.
    bool kpad_pro_disconnected{};
    uint32_t kpad_pro_disconnects{};
    uint32_t kpad_pro_reconnects{};

    bool operator==(const PadscoreState&) const = default;
};

// WUT padscore/kpad.h: sizeof(KPADUnifiedWpadStatus) == 0x44. KPADInitEx
// registers `count` such entries as the extra sampling ring buffer.
inline constexpr uint32_t kKpadUnifiedWpadStatusSize = 0x44;

// Decaf padscore_kpad.cpp: KPADGetMplsWorkSize() returns this fixed size, which
// is the byte count a KPADSetMplsWorkarea buffer must provide.
inline constexpr uint32_t kKpadMplsWorkSize = 0x5FE0;

// tphdgfx NWIIU_KPAD_PRO: what the Pro Controller path needs from the runtime
// (CafeRuntime installs these): the current host / scripted pad input, a way to
// queue the guest connect callback (function, channel; reason = WPAD_ERR_NONE)
// and the guest time. Unset hooks = no input / no callback / time 0.
struct KpadProHooks {
    std::function<kpad_pro::Input()> input;
    // Queues the guest connect callback: r3 = channel, r4 = reason
    // (WPAD_ERR_NONE = 0 connected, WPAD_ERR_NO_CONTROLLER = -1 disconnected).
    std::function<void(uint32_t function, uint32_t channel, uint32_t reason)> queue_connect;
    std::function<uint64_t()> now_ticks;
};

// NWIIU_KPAD_PRO mode of this process (cached), test override first.
kpad_pro::Mode kpad_pro_mode();
void kpad_pro_set_mode_for_test(int mode);  // -1 = environment

class CafePadscore {
public:
    // nustate (savestate.h).
    void state_io(state::Archive& ar) {
        ar.fields(state_);
        if (ar.version() >= 6) {
            ar.fields(kpad_params_, vpad_params_);
        } else if (ar.loading()) {
            kpad_params_ = {};
            vpad_params_ = {};
        }
    }
    std::array<float, 2> vpad_repeat(uint32_t channel) const {
        return channel < vpad_params_.size() ? vpad_params_[channel].button_repeat
                                             : std::array<float, 2>{};
    }
    CafePadscore() = default;
    CafePadscore(const CafePadscore&) = delete;
    CafePadscore& operator=(const CafePadscore&) = delete;
    CafePadscore(CafePadscore&&) = delete;
    CafePadscore& operator=(CafePadscore&&) = delete;

    void register_handlers(CafeRuntime& runtime);
    const PadscoreState& state() const { return state_; }
    void set_kpad_pro_hooks(KpadProHooks hooks) { pro_hooks_ = std::move(hooks); }
    // NWIIU_KPAD_PRO: once per GamePad read (the title's input tick): a Pro
    // Controller the game disconnected reconnects when one of its buttons is
    // held (hardware: pressing a button on a Pro Controller connects it).
    void kpad_pro_tick();

    // The generic VPADRead adapter applies configured orientation only to the
    // direction field. Gyro samples remain the host-provided raw values.
    cafe_input::Direction vpad_direction_for_read(uint32_t channel) const;

private:
    // KPADRead / KPADReadEx on a channel with the Pro Controller: writes one
    // sample (or none, see kpad_pro::Reader::take) and returns the count.
    uint32_t read_pro(GuestMemory& memory, uint32_t pc, uint32_t buffer,
                      uint32_t length, uint32_t error_out);
    PadscoreState state_;
    std::array<cafe_input::KpadParameters, 4> kpad_params_{};
    std::array<cafe_input::VpadParameters, 2> vpad_params_{};
    KpadProHooks pro_hooks_;
    kpad_pro::Reader pro_reader_;
    // pushmo 12-31: WPADSetConnectCallback registrations (WPAD layer, apart from KPAD's). No
    // Wii Remote ever connects through this path, so they are only recorded (not in the savestate).
    std::array<uint32_t, 4> wpad_connect_callback_{};
public:
    uint32_t wpad_connect_callback(uint32_t channel) const {
        return channel < wpad_connect_callback_.size() ? wpad_connect_callback_[channel] : 0;
    }
};
} // namespace nwii::runtime
