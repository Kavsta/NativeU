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

struct ProcUiState {
    bool running{};
    uint32_t save_callback{};
    uint32_t save_callback_arg{};
    std::array<std::vector<ProcUiCallbackRegistration>,
               kProcUiCallbackTypeCount>
        callbacks{};
    uint32_t mem1_storage{};
    uint32_t mem1_bytes{};
    NWII_STATE_FIELDS(running, save_callback, save_callback_arg, callbacks, mem1_storage, mem1_bytes)

    bool operator==(const ProcUiState&) const = default;
};

class CafeProcUi {
public:
    // nustate (savestate.h).
    void state_io(state::Archive& ar) {
        if (ar.version() >= 5) {
            ar.fields(state_);
            return;
        }
        // v1–4 saved three words per callback, before per-core registration.
        struct OldCallback { uint32_t callback, param, priority; };
        static_assert(sizeof(OldCallback) == 12);
        struct OldState {
            bool running{};
            uint32_t save_callback{}, save_callback_arg{};
            std::array<std::vector<OldCallback>, kProcUiCallbackTypeCount> callbacks;
            uint32_t mem1_storage{}, mem1_bytes{};
            void state_io(state::Archive& a) {
                a.fields_named("running, save_callback, save_callback_arg, callbacks, mem1_storage, mem1_bytes",
                               running, save_callback, save_callback_arg, callbacks, mem1_storage, mem1_bytes);
            }
        } old;
        if (ar.saving()) {
            old.running = state_.running;
            old.save_callback = state_.save_callback;
            old.save_callback_arg = state_.save_callback_arg;
            old.mem1_storage = state_.mem1_storage;
            old.mem1_bytes = state_.mem1_bytes;
            for (size_t i = 0; i < old.callbacks.size(); ++i)
                for (const auto& c : state_.callbacks[i])
                    old.callbacks[i].push_back({c.callback, c.param, c.priority});
        }
        ar.fields(old);
        if (ar.loading()) {
            state_ = {old.running, old.save_callback, old.save_callback_arg, {}, old.mem1_storage, old.mem1_bytes};
            for (size_t i = 0; i < old.callbacks.size(); ++i)
                for (const auto& c : old.callbacks[i])
                    state_.callbacks[i].push_back({c.callback, c.param, c.priority, UINT32_MAX});
        }
    }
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
