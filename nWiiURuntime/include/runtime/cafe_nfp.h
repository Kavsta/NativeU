#pragma once

#include <cstdint>

namespace nwii::runtime {
class CafeCoreinit;
class CafeRuntime;
class ExecutionImage;
class GuestMemory;

// nn_nfp (amiibo). A console with no NFC reader/tag: the library can be
// initialised and detection started, but no tag ever arrives, so the activate
// event is never signalled and every tag/application-area call reports that
// no tag is mounted. The Result values are synthetic (nn::Result layout
// (level << 29) | (module << 20) | description with a made-up NFP module id):
// titles only test the failure bit and hand the value to GetErrorCode.
inline constexpr uint32_t kNfpResultSuccess = 0;
inline constexpr uint32_t kNfpResultNotInitialized = 0xC0B00A80;
inline constexpr uint32_t kNfpResultNoTag = 0xA0B01D00;
inline constexpr uint32_t kNfpResultInvalidState = 0xC0B01100;

struct NfpState {
    bool initialized{};
    bool detecting{};
    uint32_t activate_event{};
    uint32_t deactivate_event{};

    bool operator==(const NfpState&) const = default;
};

class CafeNfp {
public:
    // zshaders2 NWIIU_NFP_EVENT_INIT=1 (default off, read per instance):
    // SetActivateEvent / SetDeactivateEvent initialise the event like the
    // console library (Cemu: OSInitEvent(e, not signalled, auto reset))
    // before recording it. Off, the pointer is only recorded: a title that
    // never calls OSInitEvent itself (TPHD polls the activate event with
    // OSWaitEventWithTimeout(e, 0)) then faults on an untagged event.
    explicit CafeNfp(ExecutionImage& image, CafeCoreinit* coreinit = nullptr);
    CafeNfp(const CafeNfp&) = delete;
    CafeNfp& operator=(const CafeNfp&) = delete;
    CafeNfp(CafeNfp&&) = delete;
    CafeNfp& operator=(CafeNfp&&) = delete;

    void register_handlers(CafeRuntime& runtime);
    const NfpState& state() const { return state_; }
    bool event_init() const { return event_init_; }

private:
    void init_event(uint32_t event, uint32_t pc);
    GuestMemory& memory_;
    CafeCoreinit* coreinit_{};
    bool event_init_{};
    NfpState state_;
};
} // namespace nwii::runtime
