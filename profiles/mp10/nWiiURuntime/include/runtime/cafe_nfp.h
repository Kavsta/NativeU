#pragma once

#include <cstdint>
#include <filesystem>

namespace nwii::runtime {
class CafeRuntime;
class ExecutionImage;
class GuestMemory;
class Machine;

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

enum class NfpLibraryState : uint32_t {
    none = 0,
    init = 1,
    rw_search = 2,
    rw_active = 3,
    rw_deactive = 4,
    rw_mount = 5,
    unexpected = 6,
    rw_mount_rom = 7,
};

struct NfpState {
    bool initialized{};
    bool detecting{};
    uint32_t activate_event{};
    uint32_t deactivate_event{};

    bool operator==(const NfpState&) const = default;
};

class CafeNfp {
public:
    explicit CafeNfp(ExecutionImage& image,
                     const std::filesystem::path& title_root = {});
    CafeNfp(const CafeNfp&) = delete;
    CafeNfp& operator=(const CafeNfp&) = delete;
    CafeNfp(CafeNfp&&) = delete;
    CafeNfp& operator=(CafeNfp&&) = delete;

    void register_handlers(CafeRuntime& runtime);
    void attach_machine(Machine& machine) { machine_ = &machine; }
    const NfpState& state() const { return state_; }
    NfpLibraryState library_state() const;

private:
    GuestMemory& memory_;
    NfpState state_;
    Machine* machine_{};
    bool mario_party_10_poll_yield_{};
};
} // namespace nwii::runtime
