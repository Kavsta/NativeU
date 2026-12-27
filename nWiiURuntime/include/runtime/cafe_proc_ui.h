#pragma once

#include "runtime/state_archive.h"

#include <array>
#include <cstdint>
#include <vector>

namespace nwii::runtime {
class CafeRuntime;
class ExecutionImage;
class GuestMemory;

struct ProcUiCallbackRegistration {
    uint32_t callback{};
    uint32_t param{};
    uint32_t priority{};
    // Unpinned registrations use the ordinary process callback path.
    uint32_t core{UINT32_MAX};

    bool operator==(const ProcUiCallbackRegistration&) const = default;
};

// WUT ProcUICallbackType: ACQUIRE..HOME_BUTTON_DENIED (0..5).
inline constexpr uint32_t kProcUiCallbackTypeCount = 6;

// Save-state wire form of a registration: callback, param, priority (12 bytes, the layout states were written with).
struct ProcUiCallbackWire {
    uint32_t callback{};
    uint32_t param{};
    uint32_t priority{};
};
static_assert(sizeof(ProcUiCallbackWire) == 12);

struct ProcUiState {
    bool running{};
    uint32_t save_callback{};
    uint32_t save_callback_arg{};
    std::array<std::vector<ProcUiCallbackRegistration>,
               kProcUiCallbackTypeCount>
        callbacks{};
    uint32_t mem1_storage{};
    uint32_t mem1_bytes{};
    // The pinned core of ProcUIRegisterCallbackCore is stored but never read by the runtime, so it stays out of
    // save states: the wire keeps the 12-byte registrations (same schema key, older states still load) and a load
    // restores them unpinned.
    template <class NwiiStateAr>
    void state_io(NwiiStateAr& nwii_ar) {
        std::array<std::vector<ProcUiCallbackWire>, kProcUiCallbackTypeCount> wire{};
        if (!nwii_ar.loading() && !nwii_ar.schema())
            for (size_t t = 0; t < wire.size(); ++t)
                for (const auto& r : callbacks[t]) wire[t].push_back({r.callback, r.param, r.priority});
        nwii_ar.fields_named("running, save_callback, save_callback_arg, callbacks, mem1_storage, mem1_bytes",
                             running, save_callback, save_callback_arg, wire, mem1_storage, mem1_bytes);
        if (nwii_ar.loading())
            for (size_t t = 0; t < wire.size(); ++t) {
                callbacks[t].clear();
                for (const auto& w : wire[t]) callbacks[t].push_back({w.callback, w.param, w.priority, UINT32_MAX});
            }
    }

    bool operator==(const ProcUiState&) const = default;
};

class CafeProcUi {
public:
    // nustate (savestate.h).
    void state_io(state::Archive& nwii_ar) { nwii_ar.fields(state_); }
    explicit CafeProcUi(ExecutionImage& image);
    CafeProcUi(const CafeProcUi&) = delete;
    CafeProcUi& operator=(const CafeProcUi&) = delete;
    CafeProcUi(CafeProcUi&&) = delete;
    CafeProcUi& operator=(CafeProcUi&&) = delete;

    void register_handlers(CafeRuntime& runtime);
    const ProcUiState& state() const { return state_; }

private:
    GuestMemory& memory_;
    ProcUiState state_;
};
} // namespace nwii::runtime
