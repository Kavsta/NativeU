#include "runtime/cafe_nfp.h"

#include "runtime/cafe_abi.h"
#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/machine.h"
#include "runtime/memory.h"

#include <charconv>
#include <fstream>
#include <string>
#include <system_error>

namespace nwii::runtime {
namespace {
constexpr uint64_t kMarioParty10UsTitleId = 0x0005000010162D00ULL;
constexpr uint64_t kMarioParty10PalTitleId = 0x0005000010162E00ULL;

uint64_t read_title_id(const std::filesystem::path& title_root) {
    if (title_root.empty()) {
        return 0;
    }
    std::ifstream metadata(title_root / "meta/meta.xml",
                           std::ios::binary | std::ios::ate);
    const auto size = metadata.tellg();
    if (size <= 0 || size > 512 * 1024) {
        return 0;
    }
    std::string xml(static_cast<size_t>(size), '\0');
    metadata.seekg(0);
    if (!metadata.read(xml.data(), static_cast<std::streamsize>(xml.size()))) {
        return 0;
    }

    const auto tag = xml.find("<title_id");
    const auto first = xml.find('>', tag);
    if (tag == std::string::npos || first == std::string::npos) {
        return 0;
    }
    const auto last = xml.find("</title_id>", first + 1);
    if (last == std::string::npos) {
        return 0;
    }
    const auto begin = xml.find_first_not_of(" \r\n\t", first + 1);
    if (begin == std::string::npos || begin >= last) {
        return 0;
    }
    const auto end = xml.find_last_not_of(" \r\n\t", last - 1);
    if (end == std::string::npos || end < begin) {
        return 0;
    }
    uint64_t title_id = 0;
    const auto [parsed_end, error] = std::from_chars(
        xml.data() + begin, xml.data() + end + 1, title_id, 16);
    return error == std::errc{} && parsed_end == xml.data() + end + 1
               ? title_id
               : 0;
}
} // namespace

CafeNfp::CafeNfp(ExecutionImage& image,
                 const std::filesystem::path& title_root)
    : memory_(image.memory) {
    const uint64_t title_id = read_title_id(title_root);
    mario_party_10_poll_yield_ = title_id == kMarioParty10UsTitleId ||
                                 title_id == kMarioParty10PalTitleId;
}

NfpLibraryState CafeNfp::library_state() const {
    if (!state_.initialized) {
        return NfpLibraryState::none;
    }
    return state_.detecting ? NfpLibraryState::rw_search
                            : NfpLibraryState::init;
}

void CafeNfp::register_handlers(CafeRuntime& runtime) {
    const auto result = [](CPUContext& cpu, uint32_t value) {
        cpu.gpr[3] = value;
        return HleAction::return_to_lr;
    };
    runtime.register_handler(
        "nn_nfp", "Initialize__Q2_2nn3nfpFv",
        [this, result](CPUContext& cpu, GuestMemory&) {
            state_.initialized = true;
            return result(cpu, kNfpResultSuccess);
        });
    runtime.register_handler(
        "nn_nfp", "Finalize__Q2_2nn3nfpFv",
        [this, result](CPUContext& cpu, GuestMemory&) {
            state_ = NfpState{};
            return result(cpu, kNfpResultSuccess);
        });
    runtime.register_handler(
        "nn_nfp", "GetNfpState__Q2_2nn3nfpFv",
        [this](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = static_cast<uint32_t>(library_state());
            if (mario_party_10_poll_yield_ && machine_ != nullptr) {
                machine_->sleep_current(abi::kTimerClockSpeed / 100);
                cpu.pc = cpu.lr;
                return HleAction::reschedule;
            }
            return HleAction::return_to_lr;
        });
    // The events are OSEvent* the title waits on; they are recorded and never
    // signalled (no tag is ever presented).
    runtime.register_handler(
        "nn_nfp", "SetActivateEvent__Q2_2nn3nfpFP7OSEvent",
        [this, result](CPUContext& cpu, GuestMemory&) {
            machine_->coreinit().initialize_event(cpu.gpr[3], 0, 1, cpu.pc);
            state_.activate_event = cpu.gpr[3];
            return result(cpu, kNfpResultSuccess);
        });
    runtime.register_handler(
        "nn_nfp", "SetDeactivateEvent__Q2_2nn3nfpFP7OSEvent",
        [this, result](CPUContext& cpu, GuestMemory&) {
            machine_->coreinit().initialize_event(cpu.gpr[3], 0, 1, cpu.pc);
            state_.deactivate_event = cpu.gpr[3];
            return result(cpu, kNfpResultSuccess);
        });
    runtime.register_handler(
        "nn_nfp", "StartDetection__Q2_2nn3nfpFv",
        [this, result](CPUContext& cpu, GuestMemory&) {
            if (!state_.initialized) {
                return result(cpu, kNfpResultNotInitialized);
            }
            state_.detecting = true;
            return result(cpu, kNfpResultSuccess);
        });
    runtime.register_handler(
        "nn_nfp", "StopDetection__Q2_2nn3nfpFv",
        [this, result](CPUContext& cpu, GuestMemory&) {
            if (!state_.initialized) {
                return result(cpu, kNfpResultNotInitialized);
            }
            state_.detecting = false;
            return result(cpu, kNfpResultSuccess);
        });
    // Unmount is the cleanup path after a tag leaves; with nothing mounted it
    // is harmless, so it succeeds once the library is initialised.
    runtime.register_handler(
        "nn_nfp", "Unmount__Q2_2nn3nfpFv",
        [this, result](CPUContext& cpu, GuestMemory&) {
            return result(cpu, state_.initialized ? kNfpResultSuccess
                                                  : kNfpResultNotInitialized);
        });
    // Everything that needs a mounted tag.
    for (const char* symbol :
         {"Mount__Q2_2nn3nfpFv", "Flush__Q2_2nn3nfpFv",
          "GetTagInfo__Q2_2nn3nfpFPQ3_2nn3nfp7TagInfo",
          "GetNfpCommonInfo__Q2_2nn3nfpFPQ3_2nn3nfp10CommonInfo",
          "GetNfpRegisterInfo__Q2_2nn3nfpFPQ3_2nn3nfp12RegisterInfo",
          "OpenApplicationArea__Q2_2nn3nfpFUi",
          "ReadApplicationArea__Q2_2nn3nfpFPvUi",
          "WriteApplicationArea__Q2_2nn3nfpFPCvUiRCQ3_2nn3nfp5TagId",
          "CreateApplicationArea__Q2_2nn3nfpFRCQ3_2nn3nfp25ApplicationAreaCreateInfo"}) {
        runtime.register_handler(
            "nn_nfp", symbol, [this, result](CPUContext& cpu, GuestMemory&) {
                return result(cpu, state_.initialized ? kNfpResultNoTag
                                                      : kNfpResultNotInitialized);
            });
    }
    // The amiibo settings applet cannot be launched here, and with no system
    // arguments there is no result to read back.
    runtime.register_handler(
        "nn_nfp",
        "SwitchToAmiiboSettings__Q2_2nn3nfpFRCQ3_2nn3nfp20AmiiboSettingsArgsInPCcUi",
        [result](CPUContext& cpu, GuestMemory&) {
            return result(cpu, kNfpResultInvalidState);
        });
    runtime.register_handler(
        "nn_nfp",
        "GetAmiiboSettingsResult__Q2_2nn3nfpFPQ3_2nn3nfp20AmiiboSettingsResultRC15SysArgDataBlock",
        [result](CPUContext& cpu, GuestMemory&) {
            return result(cpu, kNfpResultInvalidState);
        });
    // The two InitializeXxx helpers zero-fill a title-owned struct whose size
    // is not known here; the title fills every field it uses afterwards, so
    // they are deliberate no-ops.
    for (const char* symbol :
         {"InitializeCreateInfo__Q2_2nn3nfpFPQ3_2nn3nfp25ApplicationAreaCreateInfo",
          "InitializeAmiiboSettingsArgsIn__Q2_2nn3nfpFPQ3_2nn3nfp20AmiiboSettingsArgsIn"}) {
        runtime.register_handler(
            "nn_nfp", symbol, [](CPUContext&, GuestMemory&) {
                return HleAction::return_to_lr;
            });
    }
    // GetErrorCode(const nn::Result&): 0 for success, else a stable code in
    // the amiibo error-viewer range (163-xxxx).
    runtime.register_handler(
        "nn_nfp", "GetErrorCode__Q2_2nn3nfpFRCQ2_2nn6Result",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t value = memory_.read32(cpu.gpr[3], cpu.pc);
            cpu.gpr[3] = static_cast<int32_t>(value) >= 0
                             ? 0
                             : 1630000 + (value & 0xFFF);
            return HleAction::return_to_lr;
        });
}
} // namespace nwii::runtime
