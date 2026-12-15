#include "runtime/cafe_act.h"
#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "test_support.h"

#include <cstdint>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::CafeRuntime;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::StopCategory;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kInitialize = 0xC00046E8;
constexpr uint32_t kGetSlotNo = 0xC0004660;
constexpr uint32_t kGetParentalSlot = 0xC0004618;
constexpr uint32_t kNetwork = 0xC0010000;
constexpr uint32_t kResidence = 0xC0010004;
constexpr uint32_t kOccupied = 0xC0010008;
constexpr uint32_t kData = 0x10000000;

ExecutionImage make_image() {
    ExecutionImage image;
    const uint8_t blr[4] = {0x4E, 0x80, 0x00, 0x20};
    image.memory.map(kReturn, 4, {true, false, true}, blr);
    image.imports.emplace(
        kInitialize,
        nwii::runtime::ImportTarget{"nn_act", "Initialize__Q2_2nn3actFv"});
    image.imports.emplace(
        kGetSlotNo,
        nwii::runtime::ImportTarget{"nn_act", "GetSlotNo__Q2_2nn3actFv"});
    image.imports.emplace(
        kGetParentalSlot,
        nwii::runtime::ImportTarget{
            "nn_act", "GetParentalControlSlotNoEx__Q2_2nn3actFPUcUc"});
    image.imports.emplace(
        kNetwork, nwii::runtime::ImportTarget{"nn_act", "IsNetworkAccount__Q2_2nn3actFv"});
    image.imports.emplace(
        kResidence, nwii::runtime::ImportTarget{"nn_act", "GetSimpleAddressId__Q2_2nn3actFv"});
    image.imports.emplace(
        kOccupied, nwii::runtime::ImportTarget{"nn_act", "IsSlotOccupied__Q2_2nn3actFUc"});
    return image;
}

// Runs a single reached import and asserts a normal LR return.
void invoke(Executor& executor, CPUContext& cpu, uint32_t import,
            const char* what) {
    cpu.pc = import;
    cpu.lr = kReturn;
    const auto stop = executor.run(cpu, cpu.instruction_count + 1);
    test::require(stop.category == StopCategory::instruction_budget &&
                      cpu.pc == kReturn,
                  what);
}

void test_initialize_returns_success_and_counts_references() {
    auto image = make_image();
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;

    test::require(cafe.act().state().init_ref_count == 0,
                  "nn::act starts uninitialized");

    invoke(executor, cpu, kInitialize, "nn::act::Initialize returns through LR");
    test::require(cpu.gpr[3] == nwii::runtime::kNnResultSuccess,
                  "nn::act::Initialize returns nn::ResultSuccess (0)");
    test::require(cafe.act().state().init_ref_count == 1,
                  "nn::act::Initialize takes the first reference");

    invoke(executor, cpu, kInitialize, "nn::act::Initialize returns through LR");
    test::require(cpu.gpr[3] == nwii::runtime::kNnResultSuccess,
                  "nn::act::Initialize stays successful when nested");
    test::require(cafe.act().state().init_ref_count == 2,
                  "nn::act::Initialize counts a nested reference");
}

void test_offline_task() {
    auto image = make_image();
    constexpr uint32_t run = 0xC0010020;
    image.imports.emplace(run, nwii::runtime::ImportTarget{
        "nn_boss", "Run__Q3_2nn4boss4TaskFb"});
    constexpr uint32_t construct = run + 4;
    image.imports.emplace(construct, nwii::runtime::ImportTarget{
        "nn_boss", "__ct__Q3_2nn4boss10TaskResultFQ2_2nn6Result"});
    image.memory.map(kData, 12, {true, true, false});
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;
    for (uint32_t foreground : {0u, 1u}) {
        cpu.gpr[4] = foreground;
        invoke(executor, cpu, run, "unregistered offline task returns");
        test::require(cpu.gpr[3] == 0xa021f900u,
                      "SpotPass reports a missing task without queuing work");
    }
    image.memory.write32(kData + 8, 0x11223344, 0);
    for (const auto result : {0xa021f900u, 0u, 0xc0712c80u}) {
        image.memory.write32(kData, result, 0);
        cpu.gpr[3] = kData + 4;
        cpu.gpr[4] = kData;
        invoke(executor, cpu, construct, "construct offline task result");
        const uint32_t expected = result == 0 ? 0x10000u :
                                  result == 0xa021f900u ? 0x70000u : 0;
        test::require(image.memory.read32(kData + 4, 0) == expected &&
                          image.memory.read32(kData + 8, 0) == 0x11223344,
                      "result conversion writes exactly one guest TaskResult");
    }
}

void test_offline_account() {
    auto image = make_image();
    constexpr uint32_t current = 0xC001000C, by_slot = 0xC0010010;
    image.imports.emplace(current, nwii::runtime::ImportTarget{
        "nn_act", "GetPersistentId__Q2_2nn3actFv"});
    image.imports.emplace(by_slot, nwii::runtime::ImportTarget{
        "nn_act", "GetPersistentIdEx__Q2_2nn3actFUc"});
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;
    for (bool initialized : {false, true}) {
        if (initialized) invoke(executor, cpu, kInitialize, "initialize offline profile");
        invoke(executor, cpu, current, "current account identity");
        const auto expected = initialized ? nwii::runtime::kActDefaultPersistentId : 0u;
        test::require(cpu.gpr[3] == expected, "persistent ID follows account lifetime");
        for (uint32_t query : {kNetwork, kResidence}) {
            cpu.gpr[3] = 0x12345678;
            invoke(executor, cpu, query, "offline account lookup returns through LR");
            test::require(cpu.gpr[3] == 0, "no network link or residence");
        }
        for (uint32_t slot : {0u, 1u, 2u, 12u, 13u, 254u, 255u, 0x10001u}) {
            cpu.gpr[3] = slot;
            invoke(executor, cpu, kOccupied, "account slot lookup returns through LR");
            test::require(cpu.gpr[3] == (initialized && (slot & 0xff) == 1),
                          "only the initialized local account occupies a slot");
            cpu.gpr[3] = slot;
            invoke(executor, cpu, by_slot, "explicit account identity");
            const bool local = (slot & 0xff) == 1 || (slot & 0xff) == 254;
            test::require(cpu.gpr[3] == (local ? expected : 0u),
                          "missing accounts never inherit the local ID");
        }
    }
}

void test_get_slot_no_returns_default_local_slot() {
    auto image = make_image();
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;

    invoke(executor, cpu, kGetSlotNo, "nn::act::GetSlotNo returns through LR");
    test::require(cpu.gpr[3] == nwii::runtime::kActDefaultSlot,
                  "nn::act::GetSlotNo returns the default local account slot 1");
}
void test_get_parental_control_slot_writes_default_account_value() {
    auto image = make_image();
    image.memory.map(kData, 1, {true, true, false});
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;
    cpu.gpr[3] = kData;
    cpu.gpr[4] = nwii::runtime::kActDefaultSlot;

    invoke(executor, cpu, kGetParentalSlot,
           "nn::act::GetParentalControlSlotNoEx returns through LR");
    test::require(
        cpu.gpr[3] == nwii::runtime::kNnResultSuccess &&
            image.memory.read8(kData, 0) ==
                nwii::runtime::kActDefaultParentalControlSlot,
        "parental-control query returns the default account slot value");
}

void test_offline_account_identity() {
    using namespace nwii::runtime;
    constexpr uint32_t transfer = 0xC0005030, mii = 0xC0005040;
    auto image = make_image();
    image.imports.emplace(transfer, ImportTarget{
        "nn_act", "GetTransferableIdEx__Q2_2nn3actFPULUiUc"});
    image.imports.emplace(mii, ImportTarget{
        "nn_act", "GetMiiEx__Q2_2nn3actFP12FFLStoreDataUc"});
    image.memory.map(kData, 0x80, {true, true, false});
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;
    for (const auto slot : {kActDefaultSlot, kActCurrentUserSlot, kActSystemSlot}) {
        cpu.gpr[3] = kData;
        cpu.gpr[4] = 123;
        cpu.gpr[5] = slot;
        invoke(executor, cpu, transfer, "offline transferable ID");
        const uint32_t key = slot == kActSystemSlot ? 0x80000000 : kActDefaultPersistentId;
        test::require(cpu.gpr[3] == kNnResultSuccess &&
                          image.memory.read64(kData, 0) == ((uint64_t{key} << 32) | 123),
                      "offline ID distinguishes local user and console");
    }
    cpu.gpr[3] = kData;
    cpu.gpr[5] = 2;
    invoke(executor, cpu, transfer, "absent account");
    test::require(cpu.gpr[3] == kActResultAccountNotFound &&
                      image.memory.read64(kData, 0) == 0x800000000000007Bull,
                  "invalid account leaves output alone");
    cpu.gpr[3] = kData;
    cpu.gpr[4] = kActDefaultSlot;
    image.memory.write8(kData + kActFflStoreDataSize, 0xCC, 0);
    invoke(executor, cpu, mii, "offline Mii");
    const auto eyebrow_y = (image.memory.read8(kData + 0x3B, 0) >> 1) & 31u;
    test::require(eyebrow_y >= 3 && eyebrow_y <= 18,
                  "profile has a valid eyebrow position");
    const auto field = [&](uint32_t offset) {
        return image.memory.read8(kData + offset, 0) |
               (image.memory.read8(kData + offset + 1, 0) << 8);
    };
    test::require(((field(0x34) >> 9) & 15) == 4 && ((field(0x36) >> 5) & 15) > 0 &&
                      ((field(0x36) >> 9) & 31) == 12 && ((field(0x38) >> 8) & 15) == 4,
                  "offline eyes and brows have visible size and spacing");
    test::require(((field(0x3C) >> 5) & 15) == 4 && ((field(0x3E) >> 9) & 15) == 4 &&
                      (field(0x40) & 31) == 13,
                  "offline nose and mouth have visible size and placement");
    uint16_t crc = 0;
    for (unsigned i = 0; i < kActFflStoreDataSize; ++i) {
        crc ^= uint16_t(image.memory.read8(kData + i, 0)) << 8;
        for (unsigned b = 0; b < 8; ++b)
            crc = (crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0);
    }
    test::require(cpu.gpr[3] == kNnResultSuccess && crc == 0 &&
                      image.memory.read8(kData + kActFflStoreDataSize, 0) == 0xCC,
                  "offline profile is a bounded FFL record with a valid checksum");
}

void test_get_mii_name_uses_current_account_ffl_data() {
    using namespace nwii::runtime;
    constexpr uint32_t get_mii = 0xC0010014;
    constexpr uint32_t country = 0xC001001C, offset = 0xC0010020, uuid = 0xC0010024;
    constexpr uint32_t get_mii_name = 0xC0010018;
    constexpr uint32_t output = kData + 0x80;
    auto image = make_image();
    image.imports.emplace(get_mii, ImportTarget{
        "nn_act", "GetMii__Q2_2nn3actFP12FFLStoreData"});
    constexpr uint32_t settings = 0xC0010028;
    image.imports.emplace(settings, ImportTarget{"nn_act", "GetHostServerSettings__Q2_2nn3actFPcT1Uc"});
    image.imports.emplace(country, ImportTarget{"nn_act", "GetCountry__Q2_2nn3actFPc"});
    image.imports.emplace(offset, ImportTarget{"nn_act", "GetUtcOffset__Q2_2nn3actFv"});
    image.imports.emplace(uuid, ImportTarget{"nn_act", "GetUuidEx__Q2_2nn3actFP7ACTUuidUc"});
    image.imports.emplace(get_mii_name, ImportTarget{
        "nn_act", "GetMiiName__Q2_2nn3actFPw"});
    image.memory.map(kData, 0x100, {true, true, false});
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;

    image.memory.write16(output, 0xBEEF, 0);
    cpu.gpr[3] = output;
    invoke(executor, cpu, get_mii_name,
           "uninitialized GetMiiName returns through LR");
    test::require(cpu.gpr[3] == kActResultNotInitialised &&
                      image.memory.read16(output, 0) == 0xBEEF,
                  "GetMiiName reports an uninitialized ACT library without writing output");

    cpu.gpr[3] = 0;
    invoke(executor, cpu, kInitialize, "initialize ACT before reading Mii name");
    cpu.gpr[3] = output;
    cpu.gpr[4] = output + 1;
    cpu.gpr[5] = kActCurrentUserSlot;
    invoke(executor, cpu, settings, "query network settings on a local account");
    test::require(cpu.gpr[3] == kActResultAccountNotFound &&
                  image.memory.read16(output, 0) == 0xBEEF, "no network settings returned");
    cpu.gpr[3] = output;
    invoke(executor, cpu, country, "read local account country");
    test::require(cpu.gpr[3] == 0 && image.memory.read8(output, 0) == 0,
                  "no network country");
    cpu.gpr[3] = cpu.gpr[4] = 42;
    invoke(executor, cpu, offset, "read local offset");
    test::require(!cpu.gpr[3] && !cpu.gpr[4], "offline offset is 64-bit zero");
    for (auto slot : {1u, 2u}) {
        cpu.gpr[3] = output;
        cpu.gpr[4] = slot;
        invoke(executor, cpu, uuid, "slot UUID");
        test::require(cpu.gpr[3] == (slot == 1 ? kNnResultSuccess : kActResultAccountNotFound)
                      && image.memory.read8(output, 0) == kActDefaultUuid[0],
                      "UUID is available for the occupied slot only");
    }
    cpu.gpr[3] = kData;
    invoke(executor, cpu, get_mii, "read current account FFLStoreData");
    test::require(cpu.gpr[3] == kNnResultSuccess,
                  "current local account supplies its FFLStoreData");

    constexpr uint32_t kNameUnits = 10;
    constexpr uint32_t kNameOffset = 0x1A;
    image.memory.write8(output + (kNameUnits + 1) * 2, 0xCC, 0);
    cpu.gpr[3] = output;
    invoke(executor, cpu, get_mii_name,
           "initialized GetMiiName returns through LR");
    test::require(cpu.gpr[3] == kNnResultSuccess,
                  "GetMiiName succeeds for the current local account");

    for (uint32_t index = 0; index < kNameUnits; ++index) {
        const uint16_t expected = static_cast<uint16_t>(
            image.memory.read8(kData + kNameOffset + index * 2, 0) |
            (image.memory.read8(kData + kNameOffset + index * 2 + 1, 0)
             << 8));
        test::require(image.memory.read16(output + index * 2, 0) == expected,
                      "GetMiiName converts the FFL name code units to guest UTF-16");
    }
    test::require(image.memory.read16(output + kNameUnits * 2, 0) == 0 &&
                      image.memory.read8(output + (kNameUnits + 1) * 2, 0) == 0xCC,
                  "GetMiiName terminates the 11-unit ACT buffer without overrun");

    cpu.gpr[3] = 0;
    invoke(executor, cpu, get_mii_name,
           "null GetMiiName output returns through LR");
    test::require(cpu.gpr[3] == kActResultInvalidPointer,
                  "GetMiiName reports a null output pointer");
}

} // namespace

int main() {
    test_offline_account_identity();
    test_initialize_returns_success_and_counts_references();
    test_offline_account();
    test_offline_task();
    test_get_slot_no_returns_default_local_slot();
    test_get_parental_control_slot_writes_default_account_value();
    test_get_mii_name_uses_current_account_ffl_data();
    return 0;
}
