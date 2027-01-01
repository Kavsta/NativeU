#include "runtime/pad_read_stats.h"
#include "runtime/cafe_padscore.h"

#include "runtime/cafe_runtime.h"
#include "runtime/env_cache.h"
#include "runtime/memory.h"

#include <atomic>
#include <bit>
#include <cstdio>
#include <limits>

namespace nwii::runtime {

namespace {
std::atomic<int> g_kpad_pro_override{-1};
std::atomic<int> g_players_override{0};
}  // namespace

int players_count() {
    const int o = g_players_override.load();
    if (o > 0) {
        return o;
    }
    static const int count = mac_players::players_from(NWII_CACHED_GETENV("NWIIU_PLAYERS"));
    return count;
}

void players_set_count_for_test(int count) { g_players_override.store(count); }

int CafePadscore::channel_player(uint32_t chan) const {
    const int count = players_count();
    if (count <= 1) {
        return -1;
    }
    // Player 1 on channel 0 (NWIIU_KPAD_PRO) keeps the Pro path above.
    const int p = mac_players::player_of_channel(chan, kpad_pro_mode() != kpad_pro::Mode::off, count);
    return p >= 1 ? p : -1;
}

bool CafePadscore::player_input(uint32_t chan, kpad_pro::Input& out) {
    const int p = channel_player(chan);
    if (p < 0 || !pro_hooks_.player_input) {
        return false;
    }
    return pro_hooks_.player_input(p, out);
}

bool CafePadscore::player_connected(uint32_t chan) {
    if (channel_player(chan) < 0) {
        return false;
    }
    std::lock_guard lock(players_mu_);
    kpad_pro::Input unused;
    return !chan_dropped_[chan] && player_input(chan, unused);
}

void CafePadscore::players_state_loaded() {
    std::lock_guard lock(players_mu_);
    ++load_generation_;
    notifier_.unknown.fill(true);
    chan_dropped_.fill(false);
    for (auto& r : chan_reader_) r = {};
}

void CafePadscore::players_tick() {
    if (players_count() <= 1) {
        return;
    }
    struct Call {
        uint32_t callback, chan;
        int32_t reason;
    };
    std::array<Call, 4> calls{};
    size_t n = 0;
    {
        std::lock_guard lock(players_mu_);
        for (uint32_t chan = 0; chan < 4; ++chan) {
            const int p = channel_player(chan);
            if (p < 0) {
                continue;
            }
            kpad_pro::Input input;
            const bool present = player_input(chan, input);
            if (chan_dropped_[chan] && present && kpad_pro::from_vpad(input.vpad_buttons) != 0) {
                chan_dropped_[chan] = false;  // hardware: a button press reconnects it
                std::fprintf(stderr, "[players] KPAD channel %u (player %d): reconnect on a button\n", chan, p + 1);
            }
            const bool connected = present && !chan_dropped_[chan];
            const uint32_t callback = state_.kpad_connect_callback[chan];
            int32_t reason = 0;
            // no callback yet: the change waits for one (it hears it once registered)
            if (callback == 0 || !(notifier_.unknown[chan] ? notifier_.force(chan, connected, &reason)
                                                          : notifier_.change(chan, connected, &reason))) {
                continue;
            }
            if (connected) {
                chan_reader_[chan] = {};
            }
            std::fprintf(stderr, "[players] KPAD channel %u (player %d): %s\n", chan, p + 1,
                         connected ? "connected" : "disconnected");
            calls[n++] = {callback, chan, reason};
        }
    }
    for (size_t i = 0; i < n; ++i) {
        if (pro_hooks_.queue_connect) {
            pro_hooks_.queue_connect(calls[i].callback, calls[i].chan, static_cast<uint32_t>(calls[i].reason));
        }
    }
}

uint32_t CafePadscore::read_player(GuestMemory& memory, uint32_t pc, uint32_t chan,
                                   uint32_t buffer, uint32_t length, uint32_t error_out) {
    kpad_pro::Input input;
    bool connected = false;
    bool take = false;
    kpad_pro::Sample sample;
    uint32_t count = 0;
    {
        std::lock_guard lock(players_mu_);
        connected = !chan_dropped_[chan] && player_input(chan, input);
        if (connected) {
            const uint64_t now = pro_hooks_.now_ticks ? pro_hooks_.now_ticks() : 0;
            take = chan_reader_[chan].take(now, length);
            if (take) {
                sample = chan_reader_[chan].next(input);
                count = ++player_samples_[chan];
            }
        }
    }
    if (!connected || !take) {
        if (error_out != 0) {
            memory.write32(error_out,
                           static_cast<uint32_t>(connected ? kpad_pro::kErrNoSampleData
                                                           : kpad_pro::kErrNoController),
                           pc);
        }
        return 0;
    }
    memory.validate_range(buffer, kpad_pro::kStatusSize, pc, MemoryAccess::write);
    const auto bytes = kpad_pro::encode(sample);
    for (uint32_t i = 0; i < kpad_pro::kStatusSize; ++i) {
        memory.write8(buffer + i, bytes[i], pc);
    }
    if (error_out != 0) {
        memory.write32(error_out, static_cast<uint32_t>(kpad_pro::kErrNone), pc);
    }
    if (count == 1) {
        std::fprintf(stderr, "[players] KPAD channel %u (player %d): first sample read by the game\n", chan,
                     channel_player(chan) + 1);
    }
    return 1;
}

kpad_pro::Mode kpad_pro_mode() {
    const int o = g_kpad_pro_override.load();
    if (o >= 0) {
        return static_cast<kpad_pro::Mode>(o);
    }
    static const kpad_pro::Mode mode =
        kpad_pro::mode_from(NWII_CACHED_GETENV("NWIIU_KPAD_PRO"));
    return mode;
}

void kpad_pro_set_mode_for_test(int mode) { g_kpad_pro_override.store(mode); }

void CafePadscore::kpad_pro_tick() {
    if (kpad_pro_mode() == kpad_pro::Mode::off || !state_.kpad_pro_disconnected) {
        return;
    }
    const kpad_pro::Input input = pro_hooks_.input ? pro_hooks_.input() : kpad_pro::Input{};
    if (kpad_pro::from_vpad(input.vpad_buttons) == 0) {
        return;
    }
    state_.kpad_pro_disconnected = false;
    ++state_.kpad_pro_reconnects;
    pro_reader_ = {};
    const uint32_t callback = state_.kpad_connect_callback[0];
    if (callback != 0 && pro_hooks_.queue_connect) {
        pro_hooks_.queue_connect(callback, 0, static_cast<uint32_t>(kpad_pro::kWpadErrNone));
    }
    std::fprintf(stderr, "KPAD-PRO reconnect on button %08X (callback %08X, NWIIU_KPAD_PRO)\n",
                 kpad_pro::from_vpad(input.vpad_buttons), callback);
}

uint32_t CafePadscore::read_pro(GuestMemory& memory, uint32_t pc,
                                uint32_t buffer, uint32_t length,
                                uint32_t error_out) {
    if (state_.kpad_pro_disconnected) {
        if (error_out != 0) {
            memory.write32(error_out, static_cast<uint32_t>(kpad_pro::kErrNoController), pc);
        }
        return 0;
    }
    const uint64_t now = pro_hooks_.now_ticks ? pro_hooks_.now_ticks() : 0;
    if (!pro_reader_.take(now, length)) {
        if (error_out != 0) {
            memory.write32(error_out, static_cast<uint32_t>(kpad_pro::kErrNoSampleData), pc);
        }
        return 0;
    }
    memory.validate_range(buffer, kpad_pro::kStatusSize, pc, MemoryAccess::write);
    const kpad_pro::Input input = pro_hooks_.input ? pro_hooks_.input() : kpad_pro::Input{};
    const auto bytes = kpad_pro::encode(pro_reader_.next(input));
    for (uint32_t i = 0; i < kpad_pro::kStatusSize; ++i) {
        memory.write8(buffer + i, bytes[i], pc);
    }
    if (error_out != 0) {
        memory.write32(error_out, static_cast<uint32_t>(kpad_pro::kErrNone), pc);
    }
    if (state_.kpad_pro_samples++ == 0 || (input.vpad_buttons != 0 && state_.kpad_pro_samples < 4096 &&
                                           NWII_CACHED_GETENV("NWIIU_PAD_TRACE") != nullptr)) {
        std::fprintf(stderr, "KPAD-PRO sample=%u hold=%08X lx=%.2f ly=%.2f (NWIIU_KPAD_PRO)\n",
                     state_.kpad_pro_samples, kpad_pro::from_vpad(input.vpad_buttons), input.lx,
                     input.ly);
    }
    return 1;
}

cafe_input::Direction CafePadscore::vpad_direction_for_read(
    uint32_t channel) const {
    if (channel >= state_.vpad_gyro.size()) {
        return cafe_input::kDefaultDirection;
    }
    const auto& settings = state_.vpad_gyro[channel];
    if (!settings.direction_revision_enabled) {
        return settings.direction;
    }
    return cafe_input::blend(settings.direction, settings.direction_base,
                             settings.direction_revision_weight);
}


void CafePadscore::register_handlers(CafeRuntime& runtime) {
    // WUT: void WPADEnableURCC(BOOL enable). Decaf treats it as a stub with no
    // controller side effect; the honest observable is the reached enable flag,
    // recorded the same way coreinit records OSEnableHomeButtonMenu's argument.
    runtime.register_handler(
        "padscore", "WPADEnableURCC", [this](CPUContext& cpu, GuestMemory&) {
            state_.urcc_enabled = cpu.gpr[3] != 0;
            return HleAction::return_to_lr;
        });
    // pushmo 12-31 (Pushmo World): WPADInit() starts the library (Cemu: no-op);
    // WPADGetStatus() = 1 (WPAD_STATUS_INITIALIZED: Pushmo spins after WPADInit until
    // it reads 1; 3 was a wrong guess and hung boot);
    // WPADSetConnectCallback(chan, cb) records cb and returns the previous one
    // (channels >= 4: nothing recorded, returns 0). No Wii Remote connects.
    runtime.register_handler("padscore", "WPADInit",
                             [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    runtime.register_handler("padscore", "WPADGetStatus", [](CPUContext& cpu, GuestMemory&) {
        cpu.gpr[3] = 1;
        return HleAction::return_to_lr;
    });
    runtime.register_handler(
        "padscore", "WPADSetConnectCallback", [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t channel = cpu.gpr[3];
            if (channel >= wpad_connect_callback_.size()) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            }
            const uint32_t previous = wpad_connect_callback_[channel];
            wpad_connect_callback_[channel] = cpu.gpr[4];
            cpu.gpr[3] = previous;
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
    // WPADDisconnect(chan): nothing to drop, except the NWIIU_KPAD_PRO Pro
    // Controller on channel 0, which disconnects (its connect callback hears
    // WPAD_ERR_NO_CONTROLLER) until a button on it is pressed (kpad_pro_tick).
    runtime.register_handler(
        "padscore", "WPADDisconnect",
        [this](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[3] < 4 && channel_player(cpu.gpr[3]) >= 0) {
                // macyoshi2p: a player 2-4 channel drops until a button on it
                // (players_tick tells the callback on the next read).
                std::lock_guard lock(players_mu_);
                if (!chan_dropped_[cpu.gpr[3]]) {
                    chan_dropped_[cpu.gpr[3]] = true;
                    std::fprintf(stderr, "[players] KPAD channel %u disconnected by the game\n", cpu.gpr[3]);
                }
                return HleAction::return_to_lr;
            }
            if (cpu.gpr[3] == 0 && kpad_pro_mode() != kpad_pro::Mode::off &&
                !state_.kpad_pro_disconnected) {
                state_.kpad_pro_disconnected = true;
                ++state_.kpad_pro_disconnects;
                const uint32_t callback = state_.kpad_connect_callback[0];
                if (callback != 0 && pro_hooks_.queue_connect) {
                    pro_hooks_.queue_connect(callback, 0,
                                             static_cast<uint32_t>(kpad_pro::kWpadErrNoController));
                }
                std::fprintf(stderr, "KPAD-PRO disconnected by the game (NWIIU_KPAD_PRO)\n");
            }
            return HleAction::return_to_lr;
        });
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
        [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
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
    // KPADRead(chan, buf, length) / KPADReadEx(chan, buf, length, err*): no
    // controller (-2) unless NWIIU_KPAD_PRO puts a Pro Controller on channel 0.
    runtime.register_handler(
        "padscore", "KPADRead",
        [this](CPUContext& cpu, GuestMemory& memory) {
            pad_stats::on_kpad();  // nxinput
            players_tick();  // macyoshi2p (no-op with NWIIU_PLAYERS <= 1)
            if (cpu.gpr[3] < 4 && channel_player(cpu.gpr[3]) >= 0) {
                cpu.gpr[3] = read_player(memory, cpu.pc, cpu.gpr[3], cpu.gpr[4], cpu.gpr[5], 0);
                return HleAction::return_to_lr;
            }
            if (cpu.gpr[3] == 0 && kpad_pro_mode() != kpad_pro::Mode::off) {
                cpu.gpr[3] = read_pro(memory, cpu.pc, cpu.gpr[4], cpu.gpr[5], 0);
                return HleAction::return_to_lr;
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "padscore", "KPADReadEx",
        [this](CPUContext& cpu, GuestMemory& memory) {
            pad_stats::on_kpad();  // nxinput
            players_tick();  // macyoshi2p (no-op with NWIIU_PLAYERS <= 1)
            if (cpu.gpr[3] < 4 && channel_player(cpu.gpr[3]) >= 0) {
                cpu.gpr[3] = read_player(memory, cpu.pc, cpu.gpr[3], cpu.gpr[4], cpu.gpr[5], cpu.gpr[6]);
                return HleAction::return_to_lr;
            }
            if (cpu.gpr[3] == 0 && kpad_pro_mode() != kpad_pro::Mode::off) {
                cpu.gpr[3] = read_pro(memory, cpu.pc, cpu.gpr[4], cpu.gpr[5], cpu.gpr[6]);
                return HleAction::return_to_lr;
            }
            if (cpu.gpr[6] != 0) {
                memory.write32(cpu.gpr[6], 0xFFFFFFFE, cpu.pc);
            }
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    // tphd-hle: the KPAD lifecycle and feature switches a title issues around
    // its pad setup. No Wii Remote exists, so these record state only.
    runtime.register_handler(
        "padscore", "KPADInit", [this](CPUContext&, GuestMemory&) {
            state_.kpad_initialized = true;  // KPADInitEx(NULL, 0)
            state_.kpad_ring_buffer = 0;
            state_.kpad_ring_count = 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "padscore", "KPADShutdown", [this](CPUContext&, GuestMemory&) {
            state_.kpad_initialized = false;
            return HleAction::return_to_lr;
        });
    const auto channel_flag = [this](std::array<bool, 4> PadscoreState::*flags,
                                     bool value) {
        return [this, flags, value](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[3] < 4) {
                (state_.*flags)[cpu.gpr[3]] = value;
            }
            return HleAction::return_to_lr;
        };
    };
    runtime.register_handler("padscore", "KPADEnableDPD",
                             channel_flag(&PadscoreState::kpad_dpd, true));
    runtime.register_handler("padscore", "KPADDisableDPD",
                             channel_flag(&PadscoreState::kpad_dpd, false));
    runtime.register_handler("padscore", "KPADEnableMpls",
                             channel_flag(&PadscoreState::kpad_mpls, true));
    runtime.register_handler("padscore", "KPADDisableMpls",
                             channel_flag(&PadscoreState::kpad_mpls, false));
    // KPADConnectCallback KPADSetConnectCallback(chan, callback): returns the
    // previously registered callback.
    runtime.register_handler(
        "padscore", "KPADSetConnectCallback",
        [this](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[3] >= 4) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            }
            const uint32_t channel = cpu.gpr[3];
            const uint32_t callback = cpu.gpr[4];
            const uint32_t previous = state_.kpad_connect_callback[channel];
            state_.kpad_connect_callback[channel] = callback;
            if (channel_player(channel) >= 0 && callback != previous) {
                // macyoshi2p: a new callback (not the same one again) hears a connected player once
                // (next players_tick, outside this call).
                std::lock_guard lock(players_mu_);
                notifier_.reported[channel] = false;
            }
            // NWIIU_KPAD_PRO: the Pro Controller on channel 0 is already
            // connected, so the new callback hears it once (chan, WPAD_ERR_NONE)
            // the way Cemu's padscore tick reports a connected controller.
            if (channel == 0 && callback != 0 &&
                kpad_pro_mode() != kpad_pro::Mode::off) {
                if (pro_hooks_.queue_connect && !state_.kpad_pro_disconnected) {
                    pro_hooks_.queue_connect(callback, channel,
                                             static_cast<uint32_t>(kpad_pro::kWpadErrNone));
                }
                ++state_.kpad_pro_connects;
                std::fprintf(stderr, "KPAD-PRO connect callback %08X queued for channel 0 (NWIIU_KPAD_PRO)\n",
                             callback);
            }
            cpu.gpr[3] = previous;
            return HleAction::return_to_lr;
        });

    // The two floats are passed in FPR1/FPR2 even though r4/r5 may be live.
    const auto register_pair = [&runtime](const char* module, const char* name, auto& pads, auto member) {
        runtime.register_handler(module, name, [&pads, member](CPUContext& cpu, GuestMemory&) {
            const auto channel = cpu.gpr[3];
            if (channel < pads.size()) {
                pads[channel].*member = {cafe_input::fpr_f32(cpu, 1), cafe_input::fpr_f32(cpu, 2)};
            }
            return HleAction::return_to_lr;
        });
    };
    using Kpad = cafe_input::KpadParameters;
    using Vpad = cafe_input::VpadParameters;
    register_pair("padscore", "KPADSetPosParam", state_.kpad_input, &cafe_input::KpadInputSettings::position_filter);
    register_pair("padscore", "KPADSetHoriParam", kpad_params_, &Kpad::horizontal_filter);
    register_pair("padscore", "KPADSetDistParam", kpad_params_, &Kpad::distance_filter);
    register_pair("padscore", "KPADSetAccParam", kpad_params_, &Kpad::acceleration_filter);
    register_pair("padscore", "KPADSetBtnRepeat", kpad_params_, &Kpad::button_repeat);
    register_pair("vpad", "VPADSetAccParam", vpad_params_, &Vpad::acceleration_filter);
    register_pair("vpad", "VPADSetBtnRepeat", vpad_params_, &Vpad::button_repeat);
    const auto stick_cross_clamp = [this](bool enabled) {
        return [this, enabled](CPUContext&, GuestMemory&) {
            state_.kpad_stick_cross_clamp_enabled = enabled;
            return HleAction::return_to_lr;
        };
    };
    runtime.register_handler("padscore", "KPADEnableStickCrossClamp",
                             stick_cross_clamp(true));
    runtime.register_handler("padscore", "KPADDisableStickCrossClamp",
                             stick_cross_clamp(false));

    // MotionPlus state stays independent for the four KPAD channels. A mode
    // getter writes the SDK enum to guest memory; a direction argument is the
    // full three-Vec basis, not the pointer value.
    runtime.register_handler(
        "padscore", "KPADGetMplsZeroDriftMode",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t channel = cpu.gpr[3];
            if (channel < state_.kpad_input.size()) {
                memory.write32(cpu.gpr[4],
                               state_.kpad_input[channel].motionplus.zero_drift_mode,
                               cpu.pc);
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "padscore", "KPADSetMplsZeroDriftMode",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t channel = cpu.gpr[3];
            if (channel < state_.kpad_input.size()) {
                state_.kpad_input[channel].motionplus.zero_drift_mode = cpu.gpr[4];
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "padscore", "KPADSetMplsDirection",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t channel = cpu.gpr[3];
            if (channel < state_.kpad_input.size()) {
                const auto direction = cafe_input::read_direction(
                    memory, cpu.gpr[4], cpu.pc);
                state_.kpad_input[channel].motionplus.direction = direction;
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "padscore", "KPADSetMplsDirReviseBase",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t channel = cpu.gpr[3];
            if (channel < state_.kpad_input.size()) {
                const auto direction = cafe_input::read_direction(
                    memory, cpu.gpr[4], cpu.pc);
                state_.kpad_input[channel].motionplus.direction_base = direction;
            }
            return HleAction::return_to_lr;
        });
    const auto kpad_motion_weight = [this, &runtime](const char* symbol,
                                           float cafe_input::KpadMotionSettings::*field) {
        runtime.register_handler(
            "padscore", symbol,
            [this, field](CPUContext& cpu, GuestMemory&) {
                const uint32_t channel = cpu.gpr[3];
                if (channel < state_.kpad_input.size()) {
                    state_.kpad_input[channel].motionplus.*field =
                        cafe_input::fpr_f32(cpu, 1);
                }
                return HleAction::return_to_lr;
            });
    };
    kpad_motion_weight("KPADSetMplsDirReviseParam",
                       &cafe_input::KpadMotionSettings::direction_revision_weight);
    kpad_motion_weight("KPADSetMplsDpdReviseParam",
                       &cafe_input::KpadMotionSettings::dpd_revision_weight);
    const auto kpad_motion_switch = [this, &runtime](const char* symbol, bool enabled,
                                           bool cafe_input::KpadMotionSettings::*field) {
        runtime.register_handler(
            "padscore", symbol,
            [this, enabled, field](CPUContext& cpu, GuestMemory&) {
                const uint32_t channel = cpu.gpr[3];
                if (channel < state_.kpad_input.size()) {
                    state_.kpad_input[channel].motionplus.*field = enabled;
                }
                return HleAction::return_to_lr;
            });
    };
    kpad_motion_switch("KPADDisableMplsDirRevise", false,
                       &cafe_input::KpadMotionSettings::direction_revision_enabled);
    kpad_motion_switch("KPADEnableMplsDirRevise", true,
                       &cafe_input::KpadMotionSettings::direction_revision_enabled);
    kpad_motion_switch("KPADEnableMplsDpdRevise", true,
                       &cafe_input::KpadMotionSettings::dpd_revision_enabled);
    kpad_motion_switch("KPADDisableMplsDpdRevise", false,
                       &cafe_input::KpadMotionSettings::dpd_revision_enabled);

    // VPAD gyro settings use the two DRC channels and the same direction ABI.
    runtime.register_handler(
        "vpad", "VPADGetGyroZeroDriftMode",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t channel = cpu.gpr[3];
            if (channel < state_.vpad_gyro.size()) {
                memory.write32(cpu.gpr[4], state_.vpad_gyro[channel].zero_drift_mode,
                               cpu.pc);
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "vpad", "VPADSetGyroZeroDriftMode",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t channel = cpu.gpr[3];
            if (channel < state_.vpad_gyro.size()) {
                state_.vpad_gyro[channel].zero_drift_mode = cpu.gpr[4];
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "vpad", "VPADSetGyroDirection",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t channel = cpu.gpr[3];
            if (channel < state_.vpad_gyro.size()) {
                const auto direction = cafe_input::read_direction(
                    memory, cpu.gpr[4], cpu.pc);
                state_.vpad_gyro[channel].direction = direction;
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "vpad", "VPADSetGyroDirReviseBase",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t channel = cpu.gpr[3];
            if (channel < state_.vpad_gyro.size()) {
                const auto direction = cafe_input::read_direction(
                    memory, cpu.gpr[4], cpu.pc);
                state_.vpad_gyro[channel].direction_base = direction;
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "vpad", "VPADSetGyroDirReviseParam",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t channel = cpu.gpr[3];
            if (channel < state_.vpad_gyro.size()) {
                state_.vpad_gyro[channel].direction_revision_weight =
                    cafe_input::fpr_f32(cpu, 1);
            }
            return HleAction::return_to_lr;
        });
    const auto vpad_direction_revision = [this, &runtime](const char* symbol, bool enabled) {
        runtime.register_handler(
            "vpad", symbol,
            [this, enabled](CPUContext& cpu, GuestMemory&) {
                const uint32_t channel = cpu.gpr[3];
                if (channel < state_.vpad_gyro.size()) {
                    state_.vpad_gyro[channel].direction_revision_enabled = enabled;
                }
                return HleAction::return_to_lr;
            });
    };
    vpad_direction_revision("VPADDisableGyroDirRevise", false);
    vpad_direction_revision("VPADEnableGyroDirRevise", true);

}
} // namespace nwii::runtime
