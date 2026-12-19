// pmharden: these tests use assert(); keep it live in Release (-DNDEBUG) builds.
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/cafe_nfp.h"
#include "runtime/machine.h"
#include "test_support.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace {
using nwii::runtime::ExecutionImage;
using nwii::runtime::ExecutionStop;
using nwii::runtime::Machine;
using nwii::runtime::NfpLibraryState;
using nwii::runtime::StopCategory;
namespace abi = nwii::runtime::abi;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kInit = 0xC0001000;
constexpr uint32_t kStart = 0xC0001004;
constexpr uint32_t kStop = 0xC0001008;
constexpr uint32_t kGetState = 0xC000100C;
constexpr uint32_t kSetActivateEvent = 0xC0001010;
constexpr uint32_t kSetDeactivateEvent = 0xC0001014;
constexpr uint32_t kWaitEventWithTimeout = 0xC0001018;
constexpr uint32_t kData = 0x10000000;

ExecutionImage make_image() {
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    image.entry_point = kReturn;
    std::array<uint8_t, 64> instructions{};
    for (size_t offset = 0; offset < instructions.size(); offset += 4) {
        instructions[offset] = 0x60; // PPC nop
    }
    image.memory.map(kReturn, static_cast<uint32_t>(instructions.size()),
                     {true, false, true}, instructions);
    image.memory.map(kData, 0x100, {true, true, false});
    image.imports.emplace(
        kInit, nwii::runtime::ImportTarget{"nn_nfp", "Initialize__Q2_2nn3nfpFv"});
    image.imports.emplace(
        kStart,
        nwii::runtime::ImportTarget{"nn_nfp", "StartDetection__Q2_2nn3nfpFv"});
    image.imports.emplace(
        kStop,
        nwii::runtime::ImportTarget{"nn_nfp", "StopDetection__Q2_2nn3nfpFv"});
    image.imports.emplace(
        kGetState,
        nwii::runtime::ImportTarget{"nn_nfp", "GetNfpState__Q2_2nn3nfpFv"});
    image.imports.emplace(
        kSetActivateEvent,
        nwii::runtime::ImportTarget{
            "nn_nfp", "SetActivateEvent__Q2_2nn3nfpFP7OSEvent"});
    image.imports.emplace(
        kSetDeactivateEvent,
        nwii::runtime::ImportTarget{
            "nn_nfp", "SetDeactivateEvent__Q2_2nn3nfpFP7OSEvent"});
    image.imports.emplace(
        kWaitEventWithTimeout,
        nwii::runtime::ImportTarget{"coreinit", "OSWaitEventWithTimeout"});
    return image;
}

ExecutionStop invoke(Machine& machine, uint32_t address,
                     std::array<uint32_t, 8> args = {}) {
    auto& cpu = machine.main_context();
    cpu.running = true;
    cpu.pc = address;
    cpu.lr = kReturn;
    for (size_t index = 0; index < args.size(); ++index) {
        cpu.gpr[index + 3] = args[index];
    }
    return machine.run(1, 1);
}

std::filesystem::path make_title_root(const char* title_id) {
    const auto suffix = std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const auto root = std::filesystem::temp_directory_path() /
                      ("nwiiu-cafe-nfp-" + suffix);
    std::filesystem::create_directories(root / "meta");
    std::filesystem::create_directories(root / "content");
    std::ofstream metadata(root / "meta/meta.xml", std::ios::binary);
    metadata << "<menu><title_id type=\"hexBinary\" length=\"8\">"
             << title_id << "</title_id><region>2</region></menu>";
    test::require(metadata.good(), "temporary title metadata writes");
    return root;
}

void test_real_library_state_values() {
    auto image = make_image();
    Machine machine(image);
    test::require(machine.nfp().library_state() == NfpLibraryState::none,
                  "uninitialized NFP state is NONE");

    const auto init_stop = invoke(machine, kInit);
    test::require(init_stop.category != StopCategory::missing_hle &&
                      machine.nfp().library_state() == NfpLibraryState::init,
                  "Initialize reports INIT state");
    const auto start_stop = invoke(machine, kStart);
    test::require(start_stop.category != StopCategory::missing_hle &&
                      machine.nfp().library_state() ==
                          NfpLibraryState::rw_search,
                  "tag-free detection reports RW_SEARCH");
    const auto state_stop = invoke(machine, kGetState);
    test::require(state_stop.category != StopCategory::missing_hle &&
                      machine.main_context().gpr[3] ==
                          static_cast<uint32_t>(NfpLibraryState::rw_search),
                  "GetNfpState returns the guest enum");
    const auto stop_stop = invoke(machine, kStop);
    test::require(stop_stop.category != StopCategory::missing_hle &&
                      machine.nfp().library_state() == NfpLibraryState::init,
                  "stopping detection returns to INIT");
}

void test_mario_party_10_poll_yield(const char* title_id) {
    const auto title_root = make_title_root(title_id);
    auto image = make_image();
    Machine machine(image, title_root);
    const auto init_stop = invoke(machine, kInit);
    const auto start_stop = invoke(machine, kStart);
    test::require(init_stop.category != StopCategory::missing_hle &&
                      start_stop.category != StopCategory::missing_hle,
                  "Mario Party 10 NFP setup imports are registered");

    const auto before = machine.coreinit().ticks();
    const auto state_stop = invoke(machine, kGetState);
    test::require(state_stop.category != StopCategory::missing_hle &&
                      machine.main_context().gpr[3] == 2,
                  "Mario Party 10 poll returns RW_SEARCH");

    const auto wake_stop = machine.run(1, 1);
    const uint64_t elapsed = machine.coreinit().ticks() - before;
    test::require(wake_stop.category != StopCategory::missing_hle &&
                      elapsed >= abi::kBusClockSpeed / 4 / 100,
                  "Mario Party 10 NFP poll sleeps for 10 ms of Cafe ticks");
    std::filesystem::remove_all(title_root);
}

void test_other_titles_do_not_get_poll_delay() {
    auto image = make_image();
    Machine machine(image);
    const auto before = machine.coreinit().ticks();
    const auto state_stop = invoke(machine, kGetState);
    test::require(state_stop.category != StopCategory::missing_hle &&
                      machine.main_context().gpr[3] == 0,
                  "uninitialized state returns NONE");
    test::require(machine.coreinit().ticks() - before <
                      abi::kBusClockSpeed / 4 / 100,
                  "titles outside Mario Party 10 do not incur the workaround");
}

void test_nfp_registration_initializes_unsignaled_coreinit_events() {
    auto image = make_image();
    Machine machine(image);
    const uint32_t activate = kData;
    const uint32_t deactivate = kData + 0x40;

    const auto activate_stop = invoke(machine, kSetActivateEvent, {activate});
    const auto deactivate_stop =
        invoke(machine, kSetDeactivateEvent, {deactivate});
    test::require(activate_stop.category != StopCategory::missing_hle &&
                      deactivate_stop.category != StopCategory::missing_hle &&
                      machine.main_context().gpr[3] == 0,
                  "NFP event registration returns success without requiring init");
    test::require(
        machine.nfp().state().activate_event == activate &&
            machine.nfp().state().deactivate_event == deactivate,
        "NFP stores its activation and deactivation event objects");
    for (const uint32_t event : {activate, deactivate}) {
        test::require(
            image.memory.read32(event, 0) == abi::kOsEventTag &&
                image.memory.read32(event + abi::kEventValueOffset, 0) == 0 &&
                image.memory.read32(event + abi::kEventQueueOffset + 8, 0) ==
                    event &&
                image.memory.read32(event + abi::kEventModeOffset, 0) == 1,
            "NFP registers an unsignaled auto-reset Coreinit event");
    }

    const auto wait_stop = invoke(
        machine, kWaitEventWithTimeout, {activate, 0, 1});
    test::require(wait_stop.category != StopCategory::guest_fault &&
                      image.memory.read32(
                          activate + abi::kEventValueOffset, 0) == 0,
                  "registered no-tag event enters Coreinit timed wait unsignaled");
}
} // namespace

int main() {
    test_real_library_state_values();
    test_mario_party_10_poll_yield("0005000010162D00");
    test_mario_party_10_poll_yield("0005000010162E00");
    test_mario_party_10_poll_yield("0005000E10162D00");
    test_other_titles_do_not_get_poll_delay();
    test_nfp_registration_initializes_unsignaled_coreinit_events();
}
