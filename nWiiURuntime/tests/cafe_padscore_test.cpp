#include "runtime/cafe_padscore.h"
#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "test_support.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::CafeRuntime;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::MemoryAccess;
using nwii::runtime::StopCategory;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kEnableUrcc = 0xC00083D8;
constexpr uint32_t kEnableWiiRemote = 0xC00083E8;
constexpr uint32_t kInitEx = 0xC0008138;
constexpr uint32_t kRingBuffer = 0x10000000;
constexpr uint32_t kMplsWorkSize = 0xC00080E8;
constexpr uint32_t kSetMplsWorkarea = 0xC0008270;
constexpr uint32_t kMplsBuffer = 0x10008000;
constexpr uint32_t kReadEx = 0xC00081A0;
constexpr uint32_t kInputImportBase = 0xC0010000;
constexpr uint32_t kVpadReadImport = kInputImportBase + 20 * 4;
constexpr uint32_t kDirection = 0x10010000;
constexpr uint32_t kVpadStatus = kRingBuffer + 0x300;
constexpr uint32_t kVpadError = kRingBuffer + 0x400;
constexpr uint32_t input_import(uint32_t index) {
    return kInputImportBase + index * 4;
}

void set_fpr_f32(CPUContext& cpu, std::size_t index, float value) {
    cpu.fpr[index][0] = std::bit_cast<uint64_t>(static_cast<double>(value));
}

void write_direction(nwii::runtime::GuestMemory& memory, uint32_t address,
                     const std::array<float, 9>& values) {
    for (std::size_t i = 0; i < values.size(); ++i) {
        memory.write32(address + static_cast<uint32_t>(i * sizeof(float)),
                       std::bit_cast<uint32_t>(values[i]), 0);
    }
}

ExecutionImage make_image() {
    ExecutionImage image;
    const uint8_t blr[4] = {0x4E, 0x80, 0x00, 0x20};
    image.memory.map(kReturn, 4, {true, false, true}, blr);
    // Writable backing large enough for the reached 64-entry KPAD ring buffer.
    image.memory.map(kRingBuffer, 0x2000, {true, true, false});
    // Writable backing for the 0x5FE0-byte MotionPlus work area.
    image.memory.map(kMplsBuffer, 0x6000, {true, true, false});
    image.imports.emplace(
        kEnableUrcc, nwii::runtime::ImportTarget{"padscore", "WPADEnableURCC"});
    image.imports.emplace(
        kEnableWiiRemote,
        nwii::runtime::ImportTarget{"padscore", "WPADEnableWiiRemote"});
    image.imports.emplace(
        kInitEx, nwii::runtime::ImportTarget{"padscore", "KPADInitEx"});
    image.imports.emplace(
        kMplsWorkSize,
        nwii::runtime::ImportTarget{"padscore", "KPADGetMplsWorkSize"});
    image.imports.emplace(
        kSetMplsWorkarea,
        nwii::runtime::ImportTarget{"padscore", "KPADSetMplsWorkarea"});
    image.imports.emplace(
        kReadEx, nwii::runtime::ImportTarget{"padscore", "KPADReadEx"});
    image.memory.map(kDirection, 0x100, {true, true, false});
    constexpr std::array input_symbols{
        std::pair{"padscore", "KPADSetPosParam"},
        std::pair{"padscore", "KPADEnableStickCrossClamp"},
        std::pair{"padscore", "KPADDisableStickCrossClamp"},
        std::pair{"padscore", "KPADGetMplsZeroDriftMode"},
        std::pair{"padscore", "KPADSetMplsZeroDriftMode"},
        std::pair{"padscore", "KPADSetMplsDirection"},
        std::pair{"padscore", "KPADSetMplsDirReviseBase"},
        std::pair{"padscore", "KPADSetMplsDirReviseParam"},
        std::pair{"padscore", "KPADSetMplsDpdReviseParam"},
        std::pair{"padscore", "KPADDisableMplsDirRevise"},
        std::pair{"padscore", "KPADEnableMplsDirRevise"},
        std::pair{"padscore", "KPADEnableMplsDpdRevise"},
        std::pair{"padscore", "KPADDisableMplsDpdRevise"},
        std::pair{"vpad", "VPADGetGyroZeroDriftMode"},
        std::pair{"vpad", "VPADSetGyroZeroDriftMode"},
        std::pair{"vpad", "VPADSetGyroDirection"},
        std::pair{"vpad", "VPADSetGyroDirReviseBase"},
        std::pair{"vpad", "VPADSetGyroDirReviseParam"},
        std::pair{"vpad", "VPADDisableGyroDirRevise"},
        std::pair{"vpad", "VPADEnableGyroDirRevise"},
    };
    for (std::size_t i = 0; i < input_symbols.size(); ++i) {
        image.imports.emplace(
            input_import(i),
            nwii::runtime::ImportTarget{input_symbols[i].first,
                                        input_symbols[i].second});
    }
    image.imports.emplace(kVpadReadImport,
                          nwii::runtime::ImportTarget{"vpad", "VPADRead"});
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


void read_vpad(Executor& executor, CPUContext& cpu, ExecutionImage& image) {
    cpu.gpr[3] = 0;
    cpu.gpr[4] = kVpadStatus;
    cpu.gpr[5] = 1;
    cpu.gpr[6] = kVpadError;
    invoke(executor, cpu, kVpadReadImport, "VPADRead returns through LR");
    test::require(cpu.gpr[3] == 1 &&
                      image.memory.read32(kVpadError, 0) == 0,
                  "VPADRead returns one GamePad sample");
}

bool close(float a, float b) {
    return std::abs(a - b) < 1.0e-4F;
}

bool direction_close(const nwii::runtime::cafe_input::Direction& a,
                     const nwii::runtime::cafe_input::Direction& b) {
    for (std::size_t i = 0; i < a.axes.size(); ++i) {
        if (!close(a.axes[i].x, b.axes[i].x) ||
            !close(a.axes[i].y, b.axes[i].y) ||
            !close(a.axes[i].z, b.axes[i].z)) {
            return false;
        }
    }
    return true;
}

void require_raw_gyro(const ExecutionImage& image,
                      const nwii::runtime::VpadInput& host) {
    for (std::size_t i = 0; i < host.gyro.size(); ++i) {
        test::require(image.memory.read32(
                          kVpadStatus + 0x38 +
                              static_cast<uint32_t>(i * sizeof(float)), 0) ==
                          std::bit_cast<uint32_t>(host.gyro[i]),
                      "VPADRead preserves each raw gyro field at 0x38");
    }
}

void test_enable_urcc_records_flag() {
    auto image = make_image();
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;

    test::require(!cafe.padscore().state().urcc_enabled,
                  "padscore starts with URCC disabled");

    cpu.gpr[3] = 1;
    invoke(executor, cpu, kEnableUrcc, "WPADEnableURCC returns through LR");
    test::require(cafe.padscore().state().urcc_enabled,
                  "WPADEnableURCC records the reached enable flag");

    cpu.gpr[3] = 0;
    invoke(executor, cpu, kEnableUrcc, "WPADEnableURCC returns through LR");
    test::require(!cafe.padscore().state().urcc_enabled,
                  "WPADEnableURCC records a later disable flag");
}

void test_enable_wii_remote_records_flag() {
    auto image = make_image();
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;

    test::require(!cafe.padscore().state().wiiremote_enabled,
                  "padscore starts with Wii Remote disabled");

    cpu.gpr[3] = 1;
    invoke(executor, cpu, kEnableWiiRemote,
           "WPADEnableWiiRemote returns through LR");
    test::require(cafe.padscore().state().wiiremote_enabled,
                  "WPADEnableWiiRemote records the reached enable flag");

    cpu.gpr[3] = 0;
    invoke(executor, cpu, kEnableWiiRemote,
           "WPADEnableWiiRemote returns through LR");
    test::require(!cafe.padscore().state().wiiremote_enabled,
                  "WPADEnableWiiRemote records a later disable flag");
}

void test_init_ex_records_ring_registration() {
    auto image = make_image();
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;

    test::require(!cafe.padscore().state().kpad_initialized &&
                      cafe.padscore().state().kpad_ring_buffer == 0 &&
                      cafe.padscore().state().kpad_ring_count == 0,
                  "padscore starts with KPAD uninitialized");

    cpu.gpr[3] = kRingBuffer;
    cpu.gpr[4] = 64;
    invoke(executor, cpu, kInitEx, "KPADInitEx returns through LR");
    test::require(cafe.padscore().state().kpad_initialized &&
                      cafe.padscore().state().kpad_ring_buffer == kRingBuffer &&
                      cafe.padscore().state().kpad_ring_count == 64,
                  "KPADInitEx records the reached ring buffer and count");
}

void test_init_ex_accepts_null_zero_count() {
    auto image = make_image();
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;

    // KPADInit() forwards KPADInitEx(NULL, 0); no extra ring buffer to map.
    cpu.gpr[3] = 0;
    cpu.gpr[4] = 0;
    invoke(executor, cpu, kInitEx, "KPADInitEx(NULL, 0) returns through LR");
    test::require(cafe.padscore().state().kpad_initialized &&
                      cafe.padscore().state().kpad_ring_buffer == 0 &&
                      cafe.padscore().state().kpad_ring_count == 0,
                  "KPADInitEx(NULL, 0) initializes with no ring buffer");
}

void test_init_ex_faults_on_unbacked_ring() {
    auto image = make_image();
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;
    const auto before = cafe.padscore().state();

    // count entries overrun the 0x2000 writable backing (64 fit, 256 do not).
    cpu.pc = kInitEx;
    cpu.lr = kReturn;
    cpu.gpr[3] = kRingBuffer;
    cpu.gpr[4] = 256;
    const auto stop = executor.run(cpu, cpu.instruction_count + 1);
    test::require(stop.category == StopCategory::guest_fault &&
                      stop.pc == kInitEx &&
                      stop.fault_access == MemoryAccess::write &&
                      cpu.pc == kInitEx,
                  "KPADInitEx faults when the ring buffer is not fully backed");
    test::require(cafe.padscore().state() == before,
                  "failed KPADInitEx leaves state unchanged");
}

void test_mpls_work_size_returns_source_value() {
    auto image = make_image();
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;

    cpu.gpr[3] = 0xDEADBEEF;
    invoke(executor, cpu, kMplsWorkSize, "KPADGetMplsWorkSize returns via LR");
    // Decaf padscore_kpad.cpp: KPADGetMplsWorkSize() returns 0x5FE0.
    test::require(cpu.gpr[3] == 0x5FE0,
                  "KPADGetMplsWorkSize returns the source-verified 0x5FE0");
}

void test_set_mpls_workarea_records_pointer() {
    auto image = make_image();
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;

    test::require(cafe.padscore().state().kpad_mpls_workarea == 0,
                  "padscore starts with no MotionPlus work area");

    cpu.gpr[3] = kMplsBuffer;
    invoke(executor, cpu, kSetMplsWorkarea,
           "KPADSetMplsWorkarea returns via LR");
    test::require(cafe.padscore().state().kpad_mpls_workarea == kMplsBuffer,
                  "KPADSetMplsWorkarea records the reached work-area pointer");
}

void test_set_mpls_workarea_faults_on_unbacked_buffer() {
    auto image = make_image();
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;
    const auto before = cafe.padscore().state();

    // 0x6000 backing minus a 0x100 offset leaves < 0x5FE0 writable bytes.
    cpu.pc = kSetMplsWorkarea;
    cpu.lr = kReturn;
    cpu.gpr[3] = kMplsBuffer + 0x100;
    const auto stop = executor.run(cpu, cpu.instruction_count + 1);
    test::require(stop.category == StopCategory::guest_fault &&
                      stop.pc == kSetMplsWorkarea &&
                      stop.fault_access == MemoryAccess::write &&
                      cpu.pc == kSetMplsWorkarea,
                  "KPADSetMplsWorkarea faults when the work area is too small");
    test::require(cafe.padscore().state() == before,
                  "failed KPADSetMplsWorkarea leaves state unchanged");
}
void test_read_ex_reports_no_controller_without_touching_samples() {
    auto image = make_image();
    image.memory.write32(kRingBuffer, 0xDEADBEEF, 0);
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;
    cpu.gpr[3] = 0;
    cpu.gpr[4] = 0xDEAD0000;
    cpu.gpr[5] = 16;
    cpu.gpr[6] = kRingBuffer;

    invoke(executor, cpu, kReadEx, "KPADReadEx returns through LR");
    test::require(cpu.gpr[3] == 0 &&
                      image.memory.read32(kRingBuffer, 0) == 0xFFFFFFFE,
                  "KPADReadEx reports no connected controller and zero samples");
}

void test_kpad_position_filter_uses_fprs_and_channel_state() {
    auto image = make_image();
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;

    test::require(cafe.padscore().state().kpad_input[2].position_filter ==
                      nwii::runtime::cafe_input::FilterParameters{0.0F, 1.0F},
                  "KPAD position filter defaults to radius 0 and sensitivity 1");
    cpu.gpr[3] = 2;
    cpu.gpr[4] = 0xDEADBEEF;
    cpu.gpr[5] = 0xBAD0BAD0;
    set_fpr_f32(cpu, 1, 2.5F);
    set_fpr_f32(cpu, 2, 0.25F);
    invoke(executor, cpu, input_import(0), "KPADSetPosParam returns through LR");
    test::require(cafe.padscore().state().kpad_input[2].position_filter ==
                      nwii::runtime::cafe_input::FilterParameters{2.5F, 0.25F},
                  "KPADSetPosParam reads the two FPRs, not GPR sentinels");
    test::require(cafe.padscore().state().kpad_input[1].position_filter ==
                      nwii::runtime::cafe_input::FilterParameters{0.0F, 1.0F},
                  "KPAD pointer filters are isolated by remote channel");

    cpu.gpr[3] = 0xFFFFFFFF;
    invoke(executor, cpu, input_import(1),
           "zero-argument KPADEnableStickCrossClamp ignores stale GPRs");
    test::require(cafe.padscore().state().kpad_stick_cross_clamp_enabled,
                  "KPADEnableStickCrossClamp records the global cross mode");
    invoke(executor, cpu, input_import(2),
           "KPADDisableStickCrossClamp restores the default mode");
    test::require(!cafe.padscore().state().kpad_stick_cross_clamp_enabled,
                  "KPADDisableStickCrossClamp restores circular mode");
}

void test_kpad_motionplus_getters_setters_and_direction_validation() {
    auto image = make_image();
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;

    test::require(cafe.padscore().state().kpad_input[0].motionplus.zero_drift_mode == 1,
                  "MotionPlus drift mode defaults to standard");
    test::require(!cafe.padscore().state().kpad_input[0].motionplus.direction_revision_enabled,
                  "KPAD direction revision is disabled by default");
    image.memory.write32(kRingBuffer + 0x100, 0xAAAAAAAA, 0);
    image.memory.write32(kRingBuffer + 0x104, 0xBBBBBBBB, 0);
    cpu.gpr[3] = 0;
    cpu.gpr[4] = kRingBuffer + 0x100;
    invoke(executor, cpu, input_import(3), "KPAD drift getter returns through LR");
    test::require(image.memory.read32(kRingBuffer + 0x100, 0) == 1 &&
                      image.memory.read32(kRingBuffer + 0x104, 0) == 0xBBBBBBBB,
                  "KPAD drift getter writes the enum without touching adjacent data");

    cpu.gpr[3] = 3;
    cpu.gpr[4] = 2;  // KPAD_MPLS_ZERODRIFT_TIGHT
    invoke(executor, cpu, input_import(4), "KPAD drift setter returns through LR");
    image.memory.write32(kRingBuffer + 0x100, 0xAAAAAAAA, 0);
    cpu.gpr[3] = 3;
    cpu.gpr[4] = kRingBuffer + 0x100;
    invoke(executor, cpu, input_import(3), "KPAD drift getter returns through LR");
    test::require(image.memory.read32(kRingBuffer + 0x100, 0) == 2 &&
                      cafe.padscore().state().kpad_input[0].motionplus.zero_drift_mode == 1,
                  "KPAD MotionPlus drift settings round-trip per channel");

    const auto before_bad_get = cafe.padscore().state();
    cpu.pc = input_import(3);
    cpu.lr = kReturn;
    cpu.gpr[3] = 3;
    cpu.gpr[4] = kRingBuffer + 0x1FFE;
    const auto bad_get = executor.run(cpu, cpu.instruction_count + 1);
    test::require(bad_get.category == StopCategory::guest_fault &&
                      bad_get.fault_access == MemoryAccess::write &&
                      cafe.padscore().state() == before_bad_get,
                  "KPAD drift getter validates the whole guest output before writing");

    const std::array<float, 9> direction{0.0F, 1.0F, 0.0F,
                                         -1.0F, 0.0F, 0.0F,
                                         0.0F, 0.0F, 1.0F};
    write_direction(image.memory, kDirection, direction);
    cpu.gpr[3] = 3;
    cpu.gpr[4] = kDirection;
    invoke(executor, cpu, input_import(5), "KPADSetMplsDirection returns through LR");
    invoke(executor, cpu, input_import(6), "KPADSetMplsDirReviseBase returns through LR");
    test::require(cafe.padscore().state().kpad_input[3].motionplus.direction.axes[0] ==
                      nwii::runtime::cafe_input::Vector3{0.0F, 1.0F, 0.0F} &&
                      cafe.padscore().state().kpad_input[3].motionplus.direction_base.axes[1] ==
                      nwii::runtime::cafe_input::Vector3{-1.0F, 0.0F, 0.0F},
                  "MotionPlus setters consume all three direction vectors");

    cpu.gpr[3] = 3;
    cpu.gpr[4] = 0x12345678;
    set_fpr_f32(cpu, 1, 0.625F);
    invoke(executor, cpu, input_import(7), "KPAD direction weight returns through LR");
    set_fpr_f32(cpu, 1, 0.375F);
    invoke(executor, cpu, input_import(8), "KPAD DPD weight returns through LR");
    test::require(cafe.padscore().state().kpad_input[3].motionplus.direction_revision_weight ==
                      0.625F &&
                      cafe.padscore().state().kpad_input[3].motionplus.dpd_revision_weight ==
                      0.375F,
                  "MotionPlus weights decode FPR1 independently of GPR sentinels");
    invoke(executor, cpu, input_import(9), "KPAD disable direction revise returns");
    invoke(executor, cpu, input_import(11), "KPAD enable DPD revise returns");
    test::require(!cafe.padscore().state().kpad_input[3].motionplus.direction_revision_enabled &&
                      cafe.padscore().state().kpad_input[3].motionplus.dpd_revision_enabled,
                  "MotionPlus direction and DPD correction switches are distinct");
    invoke(executor, cpu, input_import(10), "KPAD enable direction revise returns");
    invoke(executor, cpu, input_import(12), "KPAD disable DPD revise returns");

    const auto before = cafe.padscore().state();
    cpu.pc = input_import(5);
    cpu.lr = kReturn;
    cpu.gpr[3] = 3;
    cpu.gpr[4] = kDirection + 0xF0;
    const auto stop = executor.run(cpu, cpu.instruction_count + 1);
    test::require(stop.category == StopCategory::guest_fault &&
                      stop.fault_access == MemoryAccess::read &&
                      cafe.padscore().state() == before,
                  "bad KPAD direction pointer faults before changing state");
}


void test_vpad_gyro_state_and_direction_read() {
    auto image = make_image();
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;

    test::require(cafe.padscore().state().vpad_gyro[0].zero_drift_mode == 1,
                  "VPAD gyro drift mode defaults to standard");
    test::require(!cafe.padscore().state().vpad_gyro[0].direction_revision_enabled &&
                      !cafe.padscore().state().vpad_gyro[1].direction_revision_enabled,
                  "VPAD direction revision is disabled by default on both channels");

    image.memory.write32(kRingBuffer + 0x180, 0xAAAAAAAA, 0);
    image.memory.write32(kRingBuffer + 0x184, 0xBBBBBBBB, 0);
    cpu.gpr[3] = 0;
    cpu.gpr[4] = kRingBuffer + 0x180;
    invoke(executor, cpu, input_import(13), "VPAD drift getter returns through LR");
    test::require(image.memory.read32(kRingBuffer + 0x180, 0) == 1 &&
                      image.memory.read32(kRingBuffer + 0x184, 0) == 0xBBBBBBBB,
                  "VPAD drift getter writes only its four-byte output");

    cpu.gpr[3] = 1;
    cpu.gpr[4] = 3;  // VPAD_GYRO_ZERODRIFT_NONE
    invoke(executor, cpu, input_import(14), "VPAD drift setter returns through LR");
    image.memory.write32(kRingBuffer + 0x180, 0xAAAAAAAA, 0);
    cpu.gpr[3] = 1;
    cpu.gpr[4] = kRingBuffer + 0x180;
    invoke(executor, cpu, input_import(13), "VPAD drift getter returns through LR");
    test::require(image.memory.read32(kRingBuffer + 0x180, 0) == 3 &&
                      cafe.padscore().state().vpad_gyro[0].zero_drift_mode == 1,
                  "VPAD drift settings round-trip across isolated channels");

    const auto before_bad_get = cafe.padscore().state();
    cpu.pc = input_import(13);
    cpu.lr = kReturn;
    cpu.gpr[3] = 0;
    cpu.gpr[4] = kRingBuffer + 0x1FFE;
    const auto bad_get = executor.run(cpu, cpu.instruction_count + 1);
    test::require(bad_get.category == StopCategory::guest_fault &&
                      bad_get.fault_access == MemoryAccess::write &&
                      cafe.padscore().state() == before_bad_get,
                  "VPAD drift getter validates its guest output buffer");

    const std::array<float, 9> identity_values{1.0F, 0.0F, 0.0F,
                                                0.0F, 1.0F, 0.0F,
                                                0.0F, 0.0F, 1.0F};
    const std::array<float, 9> quarter_turn_values{0.0F, 1.0F, 0.0F,
                                                   -1.0F, 0.0F, 0.0F,
                                                   0.0F, 0.0F, 1.0F};
    const std::array<float, 9> half_turn_values{-1.0F, 0.0F, 0.0F,
                                                 0.0F, -1.0F, 0.0F,
                                                 0.0F, 0.0F, 1.0F};
    const std::array<float, 9> unknown_values{};
    write_direction(image.memory, kDirection, quarter_turn_values);
    write_direction(image.memory, kDirection + 0x40, identity_values);

    nwii::runtime::VpadInput host;
    host.gyro = {1.25F, -2.5F, 3.75F};
    cafe.set_vpad_input(host);

    // The defaults produce the identity direction and preserve nonzero host
    // gyro values through the actual VPADRead HLE path.
    read_vpad(executor, cpu, image);
    const auto default_direction = nwii::runtime::cafe_input::read_direction(
        image.memory, kVpadStatus + 0x6C, 0);
    test::require(default_direction ==
                      nwii::runtime::cafe_input::kDefaultDirection,
                  "VPADRead defaults direction to the TV-facing identity");
    require_raw_gyro(image, host);

    cpu.gpr[3] = 0;
    cpu.gpr[4] = kDirection;
    invoke(executor, cpu, input_import(15), "VPADSetGyroDirection returns through LR");
    cpu.gpr[4] = kDirection + 0x40;
    invoke(executor, cpu, input_import(16), "VPAD gyro revise base returns through LR");
    cpu.gpr[4] = 0xDEADBEEF;
    set_fpr_f32(cpu, 1, 0.5F);
    invoke(executor, cpu, input_import(17), "VPAD gyro revise weight returns through LR");

    // A configured direction is reported directly until the guest enables
    // correction; the default does not blend even with a nonzero weight.
    read_vpad(executor, cpu, image);
    const auto configured_quarter_turn = nwii::runtime::cafe_input::read_direction(
        image.memory, kVpadStatus + 0x6C, 0);
    nwii::runtime::cafe_input::Direction quarter_turn;
    quarter_turn.axes = {{{0.0F, 1.0F, 0.0F},
                          {-1.0F, 0.0F, 0.0F},
                          {0.0F, 0.0F, 1.0F}}};
    test::require(configured_quarter_turn == quarter_turn,
                  "disabled VPAD correction preserves the configured direction");
    require_raw_gyro(image, host);

    cpu.gpr[3] = 0;
    invoke(executor, cpu, input_import(19), "VPAD enable direction revise returns");
    read_vpad(executor, cpu, image);
    const auto halfway_quarter_turn = nwii::runtime::cafe_input::read_direction(
        image.memory, kVpadStatus + 0x6C, 0);
    constexpr float kHalf = 0.70710678118F;
    nwii::runtime::cafe_input::Direction expected_quarter_midpoint;
    expected_quarter_midpoint.axes = {{{kHalf, kHalf, 0.0F},
                                       {-kHalf, kHalf, 0.0F},
                                       {0.0F, 0.0F, 1.0F}}};
    nwii::runtime::cafe_input::Direction expected_half_turn_midpoint;
    expected_half_turn_midpoint.axes = {{{0.0F, 1.0F, 0.0F},
                                         {-1.0F, 0.0F, 0.0F},
                                         {0.0F, 0.0F, 1.0F}}};
    test::require(direction_close(halfway_quarter_turn,
                                  expected_quarter_midpoint),
                  "valid VPAD directions interpolate as a rotation");
    require_raw_gyro(image, host);

    // Linear basis blending would zero the X and Y axes at the midpoint of a
    // 180-degree correction. Quaternion interpolation must return a rigid
    // quarter-turn and retain the original gyro samples.
    write_direction(image.memory, kDirection, half_turn_values);
    cpu.gpr[3] = 0;
    cpu.gpr[4] = kDirection;
    invoke(executor, cpu, input_import(15), "VPAD 180-degree direction returns");
    read_vpad(executor, cpu, image);
    const auto halfway_half_turn = nwii::runtime::cafe_input::read_direction(
        image.memory, kVpadStatus + 0x6C, 0);
    test::require(direction_close(halfway_half_turn,
                                  expected_half_turn_midpoint),
                  "180-degree VPAD correction stays a valid rotation at its midpoint");
    require_raw_gyro(image, host);

    cpu.gpr[3] = 0;
    invoke(executor, cpu, input_import(18), "VPAD disable direction revise returns");
    read_vpad(executor, cpu, image);
    const auto disabled_direction = nwii::runtime::cafe_input::read_direction(
        image.memory, kVpadStatus + 0x6C, 0);
    nwii::runtime::cafe_input::Direction half_turn;
    half_turn.axes = {{{-1.0F, 0.0F, 0.0F},
                       {0.0F, -1.0F, 0.0F},
                       {0.0F, 0.0F, 1.0F}}};
    test::require(disabled_direction == half_turn,
                  "VPAD disable returns the configured direction without blending");
    require_raw_gyro(image, host);

    // A malformed base has no known rotation. Keep the current basis instead
    // of guessing a replacement or blending toward a degenerate matrix.
    write_direction(image.memory, kDirection + 0x80, unknown_values);
    cpu.gpr[3] = 0;
    cpu.gpr[4] = kDirection + 0x80;
    invoke(executor, cpu, input_import(16), "VPAD unknown revise base returns");
    invoke(executor, cpu, input_import(19), "VPAD re-enable direction revise returns");
    read_vpad(executor, cpu, image);
    const auto unknown_base_result = nwii::runtime::cafe_input::read_direction(
        image.memory, kVpadStatus + 0x6C, 0);
    test::require(unknown_base_result == half_turn,
                  "unknown VPAD correction bases leave the current direction intact");
    require_raw_gyro(image, host);

    // An unknown current direction also remains opaque when the base is valid.
    write_direction(image.memory, kDirection + 0x80, identity_values);
    write_direction(image.memory, kDirection, unknown_values);
    cpu.gpr[3] = 0;
    cpu.gpr[4] = kDirection;
    invoke(executor, cpu, input_import(15), "VPAD unknown current direction returns");
    cpu.gpr[4] = kDirection + 0x80;
    invoke(executor, cpu, input_import(16), "VPAD known revise base returns");
    read_vpad(executor, cpu, image);
    const auto unknown_current_result = nwii::runtime::cafe_input::read_direction(
        image.memory, kVpadStatus + 0x6C, 0);
    nwii::runtime::cafe_input::Direction unknown_current_direction;
    unknown_current_direction.axes = {{{0.0F, 0.0F, 0.0F},
                                       {0.0F, 0.0F, 0.0F},
                                       {0.0F, 0.0F, 0.0F}}};
    test::require(unknown_current_result == unknown_current_direction,
                  "unknown VPAD directions are not replaced with a guessed orientation");
    require_raw_gyro(image, host);

    nwii::runtime::cafe_input::write_direction(image.memory, kDirection + 0xC0,
                                               halfway_half_turn, 0);
    const auto decoded = nwii::runtime::cafe_input::read_direction(
        image.memory, kDirection + 0xC0, 0);
    test::require(decoded == halfway_half_turn,
                  "VPADRead direction round-trips through the big-endian basis");
}

void test_scripted_motion() {
    auto image = make_image();
    constexpr uint32_t swap = kVpadReadImport + 4;
    image.imports.emplace(swap, nwii::runtime::ImportTarget{"gx2", "GX2SwapScanBuffers"});
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);
    CPUContext cpu;
    const auto field = [&](uint32_t offset) {
        return std::bit_cast<float>(image.memory.read32(kVpadStatus + offset, 0));
    };
    read_vpad(executor, cpu, image);
    test::require(close(field(0x38), -15.f) && close(field(0x44), 0.f),
                  "first sample supplies pitch rate without jumping to the final pose");
    invoke(executor, cpu, swap, "scripted motion clock advances one swap");
    read_vpad(executor, cpu, image);
    test::require(close(field(0x24), 1.f) && close(field(0x28), 1.f) &&
                      close(field(0x38), 0.f) && close(field(0x44), -.25f) &&
                      close(field(0x6C + 7 * 4), 1.f),
                  "upright GamePad gravity, angle, stopped gyro and basis agree");
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--motion") {
        test_scripted_motion();
        return 0;
    }
    test_enable_urcc_records_flag();
    test_enable_wii_remote_records_flag();
    test_init_ex_records_ring_registration();
    test_init_ex_accepts_null_zero_count();
    test_init_ex_faults_on_unbacked_ring();
    test_mpls_work_size_returns_source_value();
    test_set_mpls_workarea_records_pointer();
    test_set_mpls_workarea_faults_on_unbacked_buffer();
    test_read_ex_reports_no_controller_without_touching_samples();
    test_kpad_position_filter_uses_fprs_and_channel_state();
    test_kpad_motionplus_getters_setters_and_direction_validation();
    test_vpad_gyro_state_and_direction_read();
}
