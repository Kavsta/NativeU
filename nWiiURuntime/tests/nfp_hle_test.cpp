// Keep assert-style checks live in Release builds.
#undef NDEBUG
// tpnfp: the generic nn_nfp HLE = a console with a GamePad and no amiibo.
// State transitions (GetNfpState), event initialisation / no signalling,
// the "no tag" failures (module 27), GetErrorCode, and the amiibo-thread
// poll pattern (OSWaitEventWithTimeout(e, 0) with r4 left as scratch).
// Synthetic data only.
#include "runtime/cafe_abi.h"
#include "runtime/cafe_nfp.h"
#include "runtime/machine.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {
using nwii::runtime::ExecutionImage;
using nwii::runtime::ExecutionStop;
using nwii::runtime::ImportTarget;
using nwii::runtime::Machine;
using nwii::runtime::NfpLibState;
using nwii::runtime::StopCategory;
namespace abi = nwii::runtime::abi;
namespace rt = nwii::runtime;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kDataSize = 0x10000;
constexpr uint32_t kImportBase = 0xC0001000;

const std::vector<std::pair<std::string, std::string>> kImports{
    {"nn_nfp", "Initialize__Q2_2nn3nfpFv"},
    {"nn_nfp", "Finalize__Q2_2nn3nfpFv"},
    {"nn_nfp", "SetActivateEvent__Q2_2nn3nfpFP7OSEvent"},
    {"nn_nfp", "SetDeactivateEvent__Q2_2nn3nfpFP7OSEvent"},
    {"nn_nfp", "StartDetection__Q2_2nn3nfpFv"},
    {"nn_nfp", "StopDetection__Q2_2nn3nfpFv"},
    {"nn_nfp", "GetNfpState__Q2_2nn3nfpFv"},
    {"nn_nfp", "Mount__Q2_2nn3nfpFv"},
    {"nn_nfp", "MountRom__Q2_2nn3nfpFv"},
    {"nn_nfp", "Unmount__Q2_2nn3nfpFv"},
    {"nn_nfp", "Flush__Q2_2nn3nfpFv"},
    {"nn_nfp", "GetTagInfo__Q2_2nn3nfpFPQ3_2nn3nfp7TagInfo"},
    {"nn_nfp", "GetNfpCommonInfo__Q2_2nn3nfpFPQ3_2nn3nfp10CommonInfo"},
    {"nn_nfp", "GetNfpRegisterInfo__Q2_2nn3nfpFPQ3_2nn3nfp12RegisterInfo"},
    {"nn_nfp", "GetNfpRomInfo__Q2_2nn3nfpFPQ3_2nn3nfp7RomInfo"},
    {"nn_nfp", "GetNfpReadOnlyInfo__Q2_2nn3nfpFPQ3_2nn3nfp12ReadOnlyInfo"},
    {"nn_nfp", "SetNfpRegisterInfo__Q2_2nn3nfpFRCQ3_2nn3nfp15RegisterInfoSet"},
    {"nn_nfp", "OpenApplicationArea__Q2_2nn3nfpFUi"},
    {"nn_nfp", "ReadApplicationArea__Q2_2nn3nfpFPvUi"},
    {"nn_nfp", "WriteApplicationArea__Q2_2nn3nfpFPCvUiRCQ3_2nn3nfp5TagId"},
    {"nn_nfp",
     "CreateApplicationArea__Q2_2nn3nfpFRCQ3_2nn3nfp25ApplicationAreaCreateInfo"},
    {"nn_nfp", "DeleteApplicationArea__Q2_2nn3nfpFv"},
    {"nn_nfp", "IsExistApplicationArea__Q2_2nn3nfpFv"},
    {"nn_nfp",
     "InitializeRegisterInfoSet__Q2_2nn3nfpFPQ3_2nn3nfp15RegisterInfoSet"},
    {"nn_nfp", "GetErrorCode__Q2_2nn3nfpFRCQ2_2nn6Result"},
    {"coreinit", "OSWaitEventWithTimeout"},
};

struct Rig {
    ExecutionImage image;
    std::map<std::string, uint32_t> address;
    std::unique_ptr<Machine> machine;

    Rig() {
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        image.memory.map(kReturn, 0x20, {true, false, true},
                         {reinterpret_cast<const uint8_t*>(
                              "\x60\0\0\0\x60\0\0\0\x60\0\0\0\x60\0\0\0"
                              "\x60\0\0\0\x60\0\0\0\x60\0\0\0\x60\0\0\0"),
                          0x20});
        image.memory.map(kData, kDataSize, {true, true, false});
        uint32_t next = kImportBase;
        for (const auto& [module, symbol] : kImports) {
            address[short_name(symbol)] = next;
            image.imports.emplace(next, ImportTarget{module, symbol});
            next += 4;
        }
        machine = std::make_unique<Machine>(image);
    }

    static std::string short_name(const std::string& symbol) {
        return symbol.substr(0, symbol.find("__"));
    }

    ExecutionStop call(const std::string& name,
                       std::array<uint32_t, 8> args = {}) {
        auto& cpu = machine->main_context();
        cpu.running = true;
        cpu.pc = address.at(name);
        cpu.lr = kReturn;
        for (size_t i = 0; i < args.size(); ++i) {
            cpu.gpr[i + 3] = args[i];
        }
        return machine->run(1, 1);
    }
    uint32_t r3() { return machine->main_context().gpr[3]; }
    uint32_t rd(uint32_t a) { return image.memory.read32(a, 0); }
    void wr(uint32_t a, uint32_t v) { image.memory.write32(a, v, 0); }
    const rt::CafeNfp& nfp() { return machine->nfp(); }
};

bool is_nfp_failure(uint32_t result) {
    return (result & 0x80000000u) != 0 &&
           ((result >> 20) & 0x1FFu) == rt::kNfpModule;
}

const std::vector<std::string> kNeedsTag{
    "Mount",
    "MountRom",
    "Flush",
    "GetTagInfo",
    "GetNfpCommonInfo",
    "GetNfpRegisterInfo",
    "GetNfpRomInfo",
    "GetNfpReadOnlyInfo",
    "SetNfpRegisterInfo",
    "OpenApplicationArea",
    "ReadApplicationArea",
    "WriteApplicationArea",
    "CreateApplicationArea",
    "DeleteApplicationArea",
};

void test_result_layout_is_module_27() {
    test::require(rt::kNfpResultStatus == 0xA1B00000u,
                  "STATUS level, NN_NFP module 27, description 0");
    test::require(rt::kNfpResultNoAppArea == 0xA1B10400u &&
                      rt::kNfpResultAppAreaIdMismatch == 0xA1B11300u,
                  "application-area descriptions as Cemu's NFP codes");
    test::require(is_nfp_failure(rt::kNfpResultNoTag) &&
                      is_nfp_failure(rt::kNfpResultNotInitialized) &&
                      is_nfp_failure(rt::kNfpResultInvalidState),
                  "every failure is an NFP-module failure");
}

void test_state_transitions_without_a_tag() {
    unsetenv("NWIIU_NFP_LOG");
    Rig rig;
    rig.call("GetNfpState");
    test::require(rig.r3() == static_cast<uint32_t>(NfpLibState::none) &&
                      rig.nfp().lib_state() == NfpLibState::none,
                  "NONE before Initialize");
    rig.call("StartDetection");
    test::require(is_nfp_failure(rig.r3()) && !rig.nfp().state().detecting,
                  "StartDetection before Initialize fails, state unchanged");
    for (const auto& name : kNeedsTag) {
        rig.call(name, {kData + 0x100});
        test::require(rig.r3() == rt::kNfpResultNotInitialized,
                      "tag calls before Initialize fail");
    }
    rig.call("Initialize");
    rig.call("GetNfpState");
    test::require(rig.r3() == static_cast<uint32_t>(NfpLibState::init),
                  "Initialize: NONE -> INIT");
    rig.call("StartDetection");
    test::require(rig.r3() == 0, "StartDetection succeeds");
    rig.call("GetNfpState");
    test::require(rig.r3() == static_cast<uint32_t>(NfpLibState::search),
                  "StartDetection: INIT -> SEARCH");
    rig.call("StartDetection");
    test::require(rig.r3() == 0 && rig.nfp().lib_state() == NfpLibState::search,
                  "a second StartDetection succeeds and stays in SEARCH");
    // No tag ever arrives: Mount and every tag call fail, the state stays
    // SEARCH (never ACTIVE / MOUNT).
    for (const auto& name : kNeedsTag) {
        for (uint32_t o = 0; o < 0x100; o += 4) {
            rig.wr(kData + 0x100 + o, 0xA5A5A5A5);
        }
        rig.call(name, {kData + 0x100, 0x20});
        test::require(rig.r3() == rt::kNfpResultNoTag,
                      "every tag call reports no tag while detecting");
        bool untouched = true;
        for (uint32_t o = 0; o < 0x100; o += 4) {
            untouched = untouched && rig.rd(kData + 0x100 + o) == 0xA5A5A5A5;
        }
        test::require(untouched, "a failed tag call leaves the output alone");
        test::require(rig.nfp().lib_state() == NfpLibState::search,
                      "a failed tag call does not leave SEARCH");
    }
    rig.call("IsExistApplicationArea");
    test::require(rig.r3() == 0, "IsExistApplicationArea is FALSE");
    rig.call("Unmount");
    test::require(rig.r3() == 0, "Unmount with nothing mounted succeeds");
    rig.call("StopDetection");
    rig.call("GetNfpState");
    test::require(rig.r3() == static_cast<uint32_t>(NfpLibState::init),
                  "StopDetection: SEARCH -> INIT");
    rig.call("Finalize");
    rig.call("GetNfpState");
    test::require(rig.r3() == static_cast<uint32_t>(NfpLibState::none) &&
                      rig.nfp().state() == rt::NfpState{},
                  "Finalize: back to NONE with a clean state");
    test::require(rig.nfp().calls("StartDetection") == 3 &&
                      rig.nfp().calls("Mount") == 2,
                  "calls are counted per export");
}

// The amiibo-thread pattern: SetActivateEvent / SetDeactivateEvent on events
// the title never initialised, StartDetection, then per loop
// OSWaitEventWithTimeout(e, 0) on both, compiled as li r6,0 / mr r5,r6 with r4
// left as scratch. With no tag every poll returns FALSE at once, nothing is
// ever signalled, and a cancel (StopDetection) goes through.
void test_events_initialised_and_never_signalled() {
    unsetenv("NWIIU_NFP_EVENT_INIT");
    unsetenv("NWIIU_WAIT_TIMEOUT_ABI");
    unsetenv("NWIIU_EVENT_LENIENT");
    Rig rig;
    test::require(rig.nfp().event_init(),
                  "event initialisation is on by default");
    constexpr uint32_t act = kData + 0x400;
    constexpr uint32_t deact = kData + 0x440;
    for (uint32_t o = 0; o < abi::kOsEventSize; o += 4) {
        rig.wr(act + o, 0x5A5A5A5A);
        rig.wr(deact + o, 0x5A5A5A5A);
    }
    rig.call("Initialize");
    rig.call("SetActivateEvent", {act});
    test::require(rig.r3() == 0, "SetActivateEvent succeeds");
    rig.call("SetDeactivateEvent", {deact});
    test::require(rig.r3() == 0, "SetDeactivateEvent succeeds");
    test::require(rig.rd(act) == abi::kOsEventTag &&
                      rig.rd(act + abi::kEventValueOffset) == 0 &&
                      rig.rd(act + abi::kEventModeOffset) == 1 &&
                      rig.rd(deact) == abi::kOsEventTag &&
                      rig.rd(deact + abi::kEventModeOffset) == 1,
                  "both events: OSInitEvent(e, not signalled, auto reset)");
    test::require(rig.nfp().state().activate_event == act &&
                      rig.nfp().state().deactivate_event == deact,
                  "both event pointers recorded");
    rig.call("StartDetection");
    const uint64_t start = rig.machine->coreinit().ticks();
    for (int poll = 0; poll < 8; ++poll) {
        for (uint32_t ev : {act, deact}) {
            const auto stop = rig.call("OSWaitEventWithTimeout",
                                       {ev, 1u + poll, 0, 0});
            test::require(stop.category == StopCategory::instruction_budget &&
                              rig.r3() == 0 &&
                              rig.machine->main_context().pc !=
                                  rig.address.at("OSWaitEventWithTimeout"),
                          "a timeout-0 poll returns FALSE at once");
        }
    }
    test::require(rig.machine->coreinit().ticks() - start < 0x10000,
                  "16 polls cost no virtual sleep (r4 is not part of the "
                  "timeout)");
    test::require(rig.rd(act + abi::kEventValueOffset) == 0 &&
                      rig.rd(deact + abi::kEventValueOffset) == 0,
                  "no event is ever signalled without a tag");
    rig.call("StopDetection");
    test::require(rig.r3() == 0 && rig.nfp().lib_state() == NfpLibState::init,
                  "the cancel path stops detection");
    // Initialize again clears the recorded events (Cemu).
    rig.call("Initialize");
    test::require(rig.nfp().state().activate_event == 0 &&
                      rig.nfp().state().deactivate_event == 0,
                  "Initialize clears the event pointers");

    setenv("NWIIU_NFP_EVENT_INIT", "0", 1);
    {
        Rig off;
        test::require(!off.nfp().event_init(),
                      "NWIIU_NFP_EVENT_INIT=0 turns initialisation off");
        off.wr(act, 0);
        off.call("Initialize");
        off.call("SetActivateEvent", {act});
        test::require(off.r3() == 0 && off.rd(act) == 0 &&
                          off.nfp().state().activate_event == act,
                      "=0: the pointer is only recorded");
    }
    unsetenv("NWIIU_NFP_EVENT_INIT");
}

void test_error_codes() {
    test::require(rt::nfp_error_code(0) == 0, "success maps to 0");
    test::require(rt::nfp_error_code(rt::kNfpResultStatus) == 1680000,
                  "STATUS / description 0 -> 1680000");
    test::require(rt::nfp_error_code(rt::kNfpResultNoAppArea) == 1680520 &&
                      rt::nfp_error_code(rt::kNfpResultAppAreaIdMismatch) ==
                          1680550,
                  "description >> 7 is added to 1680000");
    test::require(rt::nfp_error_code(0xA0B01D00u) == 1680000,
                  "a failure of another module -> 1680000");
    test::require(rt::nfp_error_code(0x99B00380u) == 1680007,
                  "legacy layout: 7-bit module, 10-bit description");
    Rig rig;
    rig.wr(kData + 0x40, rt::kNfpResultNoAppArea);
    rig.call("GetErrorCode", {kData + 0x40});
    test::require(rig.r3() == 1680520, "GetErrorCode reads the Result");
}

void test_register_info_set_zero_fill() {
    Rig rig;
    for (uint32_t o = 0; o < 0x80; o += 4) {
        rig.wr(kData + 0x200 + o, 0xFFFFFFFF);
    }
    rig.call("InitializeRegisterInfoSet", {kData + 0x200});
    bool zero = true;
    for (uint32_t o = 0; o < 0x74; o += 4) {
        zero = zero && rig.rd(kData + 0x200 + o) == 0;
    }
    test::require(rig.r3() == 0 && zero &&
                      rig.rd(kData + 0x200 + 0x74) == 0xFFFFFFFF,
                  "InitializeRegisterInfoSet zero-fills exactly 0x74 bytes");
}
} // namespace

int main() {
    test_result_layout_is_module_27();
    test_state_transitions_without_a_tag();
    test_events_initialised_and_never_signalled();
    test_error_codes();
    test_register_info_set_zero_fill();
    return 0;
}
