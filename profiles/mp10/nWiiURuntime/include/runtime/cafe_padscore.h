#pragma once

#include <array>
#include <cstdint>

namespace nwii::runtime {
class CafeRuntime;

// Host-observable padscore state. By default no Wii Remote is connected.
struct KpadFilterParameters {
    std::array<float, 2> position{};
    std::array<float, 2> horizontal{};
    std::array<float, 2> distance{};
    std::array<float, 2> acceleration{};

    bool operator==(const KpadFilterParameters&) const = default;
};

struct PadscoreState {
    bool urcc_enabled{};
    bool wiiremote_enabled{};
    // Optional extra sampling ring registration recorded by KPADInitEx.
    bool kpad_initialized{};
    uint32_t kpad_ring_buffer{};
    uint32_t kpad_ring_count{};
    // MotionPlus work area registered by KPADSetMplsWorkarea (pointer only).
    uint32_t kpad_mpls_workarea{};
    std::array<uint32_t, 7> kpad_connect_callbacks{};
    std::array<uint32_t, 7> kpad_dpd_callbacks{};
    std::array<bool, 7> kpad_dpd_enabled{};
    std::array<KpadFilterParameters, 7> kpad_filters{};

    bool operator==(const PadscoreState&) const = default;
};

// WUT padscore/kpad.h: sizeof(KPADUnifiedWpadStatus) == 0x44. KPADInitEx
// registers `count` such entries as the extra sampling ring buffer.
inline constexpr uint32_t kKpadUnifiedWpadStatusSize = 0x44;

// Decaf padscore_kpad.cpp: KPADGetMplsWorkSize() returns this fixed size, which
// is the byte count a KPADSetMplsWorkarea buffer must provide.
inline constexpr uint32_t kKpadMplsWorkSize = 0x5FE0;

class CafePadscore {
public:
    CafePadscore() = default;
    CafePadscore(const CafePadscore&) = delete;
    CafePadscore& operator=(const CafePadscore&) = delete;
    CafePadscore(CafePadscore&&) = delete;
    CafePadscore& operator=(CafePadscore&&) = delete;

    void register_handlers(CafeRuntime& runtime);
    void enable_virtual_remote() { virtual_remote_.enabled = true; }
    bool virtual_remote_enabled() const { return virtual_remote_.enabled; }
    void set_virtual_remote_input(uint32_t buttons, bool pointer_valid,
                                  float pointer_x, float pointer_y);
    const PadscoreState& state() const { return state_; }

private:
    struct VirtualRemote {
        bool enabled{};
        bool connect_pending{};
        bool dpd_finished_pending{};
        bool sampled{};
        uint32_t buttons{};
        uint32_t last_buttons{};
        uint64_t last_tick{};
        bool pointer_valid{};
        float pointer_x{};
        float pointer_y{};
    };

    PadscoreState state_;
    VirtualRemote virtual_remote_;
};
} // namespace nwii::runtime
