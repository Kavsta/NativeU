#include "runtime/cafe_nfp.h"

#include "runtime/cafe_coreinit.h"
#include "runtime/cafe_runtime.h"
#include "runtime/env_parse.h"
#include "runtime/execution_image.h"
#include "runtime/memory.h"

#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace nwii::runtime {

uint32_t nfp_error_code(uint32_t result) {
    if ((result & 0x80000000u) == 0) {
        return 0;
    }
    // Bits 27-28 == 3 marks the legacy layout (7-bit module, 10-bit
    // description); otherwise the module is 9 bits and the description 20.
    const bool legacy = ((result >> 27) & 3u) == 3u;
    const uint32_t module_mask = legacy ? 0x07F00000u : 0x1FF00000u;
    if ((result & module_mask) != (kNfpModule << 20)) {
        return kNfpErrorCodeBase;
    }
    const uint32_t description_mask = legacy ? 0x3FFu : 0xFFFFFu;
    return kNfpErrorCodeBase + ((result & description_mask) >> 7);
}

CafeNfp::CafeNfp(ExecutionImage& image, CafeCoreinit* coreinit)
    : memory_(image.memory), coreinit_(coreinit),
      log_(envparse::flag(std::getenv("NWIIU_NFP_LOG"))) {
    if (const char* gate = std::getenv("NWIIU_NFP_EVENT_INIT");
        gate != nullptr && gate[0] != '\0') {
        event_init_ = envparse::flag(gate);
    }
}

NfpLibState CafeNfp::lib_state() const {
    if (!state_.initialized) {
        return NfpLibState::none;
    }
    // No tag ever becomes active, so ACTIVE / MOUNT never occur.
    return state_.detecting ? NfpLibState::search : NfpLibState::init;
}

uint32_t CafeNfp::calls(const std::string& name) const {
    const auto found = calls_.find(name);
    return found == calls_.end() ? 0 : found->second;
}

void CafeNfp::init_event(uint32_t event, uint32_t pc) {
    if (event_init_ && coreinit_ != nullptr && event != 0) {
        coreinit_->init_event(event, 0, 1, pc);
    }
}

void CafeNfp::note(const char* name, uint32_t arg, uint32_t result) {
    ++calls_[name];
    if (log_ && logged_ < 64) {
        ++logged_;
        std::fprintf(stderr,
                     "NFP-CALL %s arg=%08X result=%08X state=%u (NWIIU_NFP_LOG)\n",
                     name, arg, result, static_cast<uint32_t>(lib_state()));
    }
}

void CafeNfp::register_handlers(CafeRuntime& runtime) {
    const auto bind = [&runtime](std::string_view symbol, auto&& body) {
        runtime.register_handler("nn_nfp", std::string(symbol), body);
    };
    const auto ret = [this](CPUContext& cpu, const char* name,
                            uint32_t value) {
        note(name, cpu.gpr[3], value);
        cpu.gpr[3] = value;
        return HleAction::return_to_lr;
    };
    // Initialize: Cemu clears detection and both event pointers.
    bind("Initialize__Q2_2nn3nfpFv", [this, ret](CPUContext& cpu, GuestMemory&) {
        state_ = NfpState{};
        state_.initialized = true;
        return ret(cpu, "Initialize", kNfpResultSuccess);
    });
    bind("Finalize__Q2_2nn3nfpFv", [this, ret](CPUContext& cpu, GuestMemory&) {
        state_ = NfpState{};
        return ret(cpu, "Finalize", kNfpResultSuccess);
    });
    // The events are OSEvent* the title polls or waits on. They are
    // initialised (console / Cemu) and recorded; with no tag neither is ever
    // signalled.
    bind("SetActivateEvent__Q2_2nn3nfpFP7OSEvent",
         [this, ret](CPUContext& cpu, GuestMemory&) {
             init_event(cpu.gpr[3], cpu.pc);
             if (!state_.initialized) {
                 return ret(cpu, "SetActivateEvent", kNfpResultNotInitialized);
             }
             state_.activate_event = cpu.gpr[3];
             return ret(cpu, "SetActivateEvent", kNfpResultSuccess);
         });
    bind("SetDeactivateEvent__Q2_2nn3nfpFP7OSEvent",
         [this, ret](CPUContext& cpu, GuestMemory&) {
             init_event(cpu.gpr[3], cpu.pc);
             if (!state_.initialized) {
                 return ret(cpu, "SetDeactivateEvent",
                            kNfpResultNotInitialized);
             }
             state_.deactivate_event = cpu.gpr[3];
             return ret(cpu, "SetDeactivateEvent", kNfpResultSuccess);
         });
    // INIT -> SEARCH -> INIT. Repeated starts / stops succeed (Cemu).
    bind("StartDetection__Q2_2nn3nfpFv",
         [this, ret](CPUContext& cpu, GuestMemory&) {
             if (!state_.initialized) {
                 return ret(cpu, "StartDetection", kNfpResultNotInitialized);
             }
             state_.detecting = true;
             return ret(cpu, "StartDetection", kNfpResultSuccess);
         });
    bind("StopDetection__Q2_2nn3nfpFv",
         [this, ret](CPUContext& cpu, GuestMemory&) {
             if (!state_.initialized) {
                 return ret(cpu, "StopDetection", kNfpResultNotInitialized);
             }
             state_.detecting = false;
             return ret(cpu, "StopDetection", kNfpResultSuccess);
         });
    // GetNfpState returns the state itself, not a Result.
    bind("GetNfpState__Q2_2nn3nfpFv", [this, ret](CPUContext& cpu, GuestMemory&) {
        return ret(cpu, "GetNfpState", static_cast<uint32_t>(lib_state()));
    });
    // Unmount is the cleanup path after a tag leaves; with nothing mounted it
    // is harmless (Cemu: always success), once the library is initialised.
    bind("Unmount__Q2_2nn3nfpFv", [this, ret](CPUContext& cpu, GuestMemory&) {
        return ret(cpu, "Unmount",
                   state_.initialized ? kNfpResultSuccess
                                      : kNfpResultNotInitialized);
    });
    // Everything that needs a detected / mounted tag: no tag is present.
    // Output structs are left untouched (Cemu writes them only on success).
    // Symbols: a title's real import table plus Cemu's nn_nfp export list.
    struct NeedsTag {
        const char* symbol;
        const char* name;
    };
    for (const NeedsTag& entry : {
             NeedsTag{"Mount__Q2_2nn3nfpFv", "Mount"},
             NeedsTag{"MountRom__Q2_2nn3nfpFv", "MountRom"},
             NeedsTag{"Flush__Q2_2nn3nfpFv", "Flush"},
             NeedsTag{"Restore__Q2_2nn3nfpFv", "Restore"},
             NeedsTag{"GetTagInfo__Q2_2nn3nfpFPQ3_2nn3nfp7TagInfo", "GetTagInfo"},
             NeedsTag{"GetNfpCommonInfo__Q2_2nn3nfpFPQ3_2nn3nfp10CommonInfo",
                      "GetNfpCommonInfo"},
             NeedsTag{"GetNfpRegisterInfo__Q2_2nn3nfpFPQ3_2nn3nfp12RegisterInfo",
                      "GetNfpRegisterInfo"},
             NeedsTag{"GetNfpRomInfo__Q2_2nn3nfpFPQ3_2nn3nfp7RomInfo",
                      "GetNfpRomInfo"},
             NeedsTag{"GetNfpReadOnlyInfo__Q2_2nn3nfpFPQ3_2nn3nfp12ReadOnlyInfo",
                      "GetNfpReadOnlyInfo"},
             NeedsTag{"SetNfpRegisterInfo__Q2_2nn3nfpFRCQ3_2nn3nfp15RegisterInfoSet",
                      "SetNfpRegisterInfo"},
             NeedsTag{"OpenApplicationArea__Q2_2nn3nfpFUi", "OpenApplicationArea"},
             NeedsTag{"ReadApplicationArea__Q2_2nn3nfpFPvUi",
                      "ReadApplicationArea"},
             NeedsTag{"WriteApplicationArea__Q2_2nn3nfpFPCvUiRCQ3_2nn3nfp5TagId",
                      "WriteApplicationArea"},
             NeedsTag{"CreateApplicationArea__Q2_2nn3nfpFRCQ3_2nn3nfp25ApplicationAreaCreateInfo",
                      "CreateApplicationArea"},
             NeedsTag{"DeleteApplicationArea__Q2_2nn3nfpFv",
                      "DeleteApplicationArea"},
         }) {
        const char* name = entry.name;
        bind(entry.symbol, [this, ret, name](CPUContext& cpu, GuestMemory&) {
            return ret(cpu, name,
                       state_.initialized ? kNfpResultNoTag
                                          : kNfpResultNotInitialized);
        });
    }
    // IsExistApplicationArea returns a bool: nothing is mounted.
    bind("IsExistApplicationArea__Q2_2nn3nfpFv",
         [ret](CPUContext& cpu, GuestMemory&) {
             return ret(cpu, "IsExistApplicationArea", 0);
         });
    // The amiibo settings applet cannot be launched here, and with no system
    // arguments there is no result to read back.
    bind("SwitchToAmiiboSettings__Q2_2nn3nfpFRCQ3_2nn3nfp20AmiiboSettingsArgsInPCcUi",
         [ret](CPUContext& cpu, GuestMemory&) {
             return ret(cpu, "SwitchToAmiiboSettings", kNfpResultInvalidState);
         });
    bind("GetAmiiboSettingsResult__Q2_2nn3nfpFPQ3_2nn3nfp20AmiiboSettingsResultRC15SysArgDataBlock",
         [ret](CPUContext& cpu, GuestMemory&) {
             return ret(cpu, "GetAmiiboSettingsResult", kNfpResultInvalidState);
         });
    // InitializeRegisterInfoSet zero-fills the 0x74-byte set (Cemu).
    bind("InitializeRegisterInfoSet__Q2_2nn3nfpFPQ3_2nn3nfp15RegisterInfoSet",
         [this, ret](CPUContext& cpu, GuestMemory&) {
             const uint32_t set = cpu.gpr[3];
             if (set != 0) {
                 for (uint32_t offset = 0; offset < 0x74; offset += 4) {
                     memory_.write32(set + offset, 0, cpu.pc);
                 }
             }
             return ret(cpu, "InitializeRegisterInfoSet", kNfpResultSuccess);
         });
    // The two InitializeXxx helpers zero-fill a title-owned struct whose size
    // is not known here; the title fills every field it uses afterwards, so
    // they are deliberate no-ops.
    for (const char* symbol :
         {"InitializeCreateInfo__Q2_2nn3nfpFPQ3_2nn3nfp25ApplicationAreaCreateInfo",
          "InitializeAmiiboSettingsArgsIn__Q2_2nn3nfpFPQ3_2nn3nfp20AmiiboSettingsArgsIn"}) {
        bind(symbol, [this](CPUContext& cpu, GuestMemory&) {
            note("InitializeHelper", cpu.gpr[3], 0);
            return HleAction::return_to_lr;
        });
    }
    // GetErrorCode(const nn::Result&).
    bind("GetErrorCode__Q2_2nn3nfpFRCQ2_2nn6Result",
         [this, ret](CPUContext& cpu, GuestMemory&) {
             const uint32_t value = memory_.read32(cpu.gpr[3], cpu.pc);
             return ret(cpu, "GetErrorCode", nfp_error_code(value));
         });
}
} // namespace nwii::runtime
