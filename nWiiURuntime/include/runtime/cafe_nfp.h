#pragma once

#include "runtime/state_archive.h"

#include <cstdint>
#include <map>
#include <string>

namespace nwii::runtime {
class CafeCoreinit;
class CafeRuntime;
class ExecutionImage;
class GuestMemory;

// nn_nfp (amiibo) as a console with a GamePad (NFC reader) and no amiibo on it.
// The library initialises, detection starts and stops, the activate /
// deactivate events are initialised and never signalled (no tag arrives),
// and every call that needs a detected or mounted tag fails. Titles keep
// their own amiibo prompt up until the player cancels it (their own UI), as
// on hardware.
//
// Results follow nn::Result: (level << 29) | (module << 20) | description,
// module 27 = NN_NFP (titles check it: a failure of another module is not an
// amiibo error to them). Every "no tag / wrong state" failure is the STATUS
// level with description 0, as Cemu returns it; the two application-area
// descriptions are Cemu's NN_RESULT_NFP_CODE_* values.
inline constexpr uint32_t kNfpModule = 27;
constexpr uint32_t nfp_result(uint32_t level, uint32_t description) {
    return (level << 29) | (kNfpModule << 20) | description;
}
inline constexpr uint32_t kNfpResultSuccess = 0;
inline constexpr uint32_t kNfpResultStatus = nfp_result(5, 0);  // 0xA1B00000
inline constexpr uint32_t kNfpResultNoTag = kNfpResultStatus;
inline constexpr uint32_t kNfpResultNotInitialized = kNfpResultStatus;
inline constexpr uint32_t kNfpResultInvalidState = kNfpResultStatus;
inline constexpr uint32_t kNfpResultNoAppArea = nfp_result(5, 0x10400);
inline constexpr uint32_t kNfpResultAppAreaIdMismatch = nfp_result(5, 0x11300);
// nn::nfp::GetErrorCode: the 168-xxxx error-viewer range.
inline constexpr uint32_t kNfpErrorCodeBase = 1680000;

// nn::nfp::GetNfpState values (NFP_STATE_*).
enum class NfpLibState : uint32_t {
    none = 0,
    init = 1,
    search = 2,
    active = 3,
    deactive = 4,
    mount = 5,
    unexpected = 6,
    mount_rom = 7,
};

struct NfpState {
    bool initialized{};
    bool detecting{};
    uint32_t activate_event{};
    uint32_t deactivate_event{};

    bool operator==(const NfpState&) const = default;
};

// GetErrorCode(const nn::Result&) for a raw Result value: 0 for success, an
// NFP failure maps its description to 1680000 + (description >> 7), any other
// failure to 1680000 (Cemu's rule, including its 7-bit / 10-bit legacy form).
uint32_t nfp_error_code(uint32_t result);

class CafeNfp {
public:
    // nustate (savestate.h).
    void state_io(state::Archive& nwii_ar) { nwii_ar.fields(event_init_, state_); }
    // SetActivateEvent / SetDeactivateEvent initialise the event like the
    // console library (Cemu: OSInitEvent(e, not signalled, auto reset))
    // before recording it: titles hand over an event they never initialise
    // themselves and then poll it. tpnfp: default ON;
    // NWIIU_NFP_EVENT_INIT=0 (read per instance) only records the pointer.
    // NWIIU_NFP_LOG=1 prints the first 64 nn_nfp calls (`NFP-CALL`).
    explicit CafeNfp(ExecutionImage& image, CafeCoreinit* coreinit = nullptr);
    CafeNfp(const CafeNfp&) = delete;
    CafeNfp& operator=(const CafeNfp&) = delete;
    CafeNfp(CafeNfp&&) = delete;
    CafeNfp& operator=(CafeNfp&&) = delete;

    void register_handlers(CafeRuntime& runtime);
    const NfpState& state() const { return state_; }
    NfpLibState lib_state() const;
    bool event_init() const { return event_init_; }
    // Calls per export (short name, e.g. "StartDetection"), for tests / logs.
    uint32_t calls(const std::string& name) const;

private:
    void init_event(uint32_t event, uint32_t pc);
    void note(const char* name, uint32_t arg, uint32_t result);
    GuestMemory& memory_;
    CafeCoreinit* coreinit_{};
    bool event_init_{true};
    bool log_{};
    uint32_t logged_{};
    NfpState state_;
    std::map<std::string, uint32_t> calls_;
};
} // namespace nwii::runtime
