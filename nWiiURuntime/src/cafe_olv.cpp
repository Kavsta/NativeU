#include "runtime/cafe_olv_language.h"
#include "runtime/cafe_olv.h"

#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/memory.h"

namespace nwii::runtime {
namespace {
constexpr uint32_t kUploadedPostDataSize = 0xC208;
constexpr uint32_t kDownloadedPostDataSize = 0xC208;
constexpr uint32_t kDownloadedDataBaseSize = 0xC008;
constexpr uint32_t kDownloadedTopicDataSize = 0x1000;
constexpr uint32_t kDownloadPostDataListParamSize = 0x1000;
}

CafeOlv::CafeOlv(ExecutionImage& image) : memory_(image.memory) {}

void CafeOlv::register_handlers(CafeRuntime& runtime) {
    register_post_language(runtime);
    runtime.register_handler(
        "nn_olv", "SetFlags__Q3_2nn3olv15InitializeParamFUi",
        [](CPUContext& cpu, GuestMemory& memory) {
            memory.write32(cpu.gpr[3], cpu.gpr[4], cpu.pc);
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv", "PreloadPostApp__Q2_2nn3olvFv",
        [](CPUContext& cpu, GuestMemory&) {
            // No external applet is launched on the offline host.
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv", "__ct__Q3_2nn3olv15InitializeParamFv",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t self = cpu.gpr[3];
            memory_.validate(self, 0x40, cpu.pc, MemoryAccess::write);
            for (uint32_t offset = 0; offset < 0x40; offset += 4) {
                memory_.write32(self + offset, 0, cpu.pc);
            }
            memory_.write32(self + 4, 0x1B7F, cpu.pc);
            cpu.gpr[3] = self;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv", "SetWork__Q3_2nn3olv15InitializeParamFPUcUi",
        [this](CPUContext& cpu, GuestMemory&) {
            memory_.write32(cpu.gpr[3] + 8, cpu.gpr[4], cpu.pc);
            memory_.write32(cpu.gpr[3] + 0xC, cpu.gpr[5], cpu.pc);
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv",
        "Initialize__Q2_2nn3olvFPCQ3_2nn3olv15InitializeParam",
        [this](CPUContext& cpu, GuestMemory&) {
            initialized_ = true;
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv", "IsInitialized__Q2_2nn3olvFv",
        [this](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = initialized_;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv", "Finalize__Q2_2nn3olvFv",
        [this](CPUContext& cpu, GuestMemory&) {
            initialized_ = false;
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv", "SetReportTypes__Q3_2nn3olv6ReportFUi",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv", "SetReportTypes__Q3_2nn3olv15InitializeParamFUi",
        [](CPUContext& cpu, GuestMemory& memory) {
            memory.write32(cpu.gpr[3] + 4, cpu.gpr[4], cpu.pc);
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    // Offline OLV does not launch a posting applet. Its result container
    // starts empty, has no owned host resources, and preserves the object
    // pointer on construction and destruction.
    runtime.register_handler(
        "nn_olv", "__ct__Q3_2nn3olv16UploadedPostDataFv",
        [](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t self = cpu.gpr[3];
            memory.validate_range(self, kUploadedPostDataSize, cpu.pc, MemoryAccess::write);
            constexpr uint8_t zero = 0;
            memory.fill(self, kUploadedPostDataSize, {&zero, 1}, cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv", "__dt__Q3_2nn3olv16UploadedDataBaseFv",
        [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    runtime.register_handler(
        "nn_olv", "TestFlags__Q3_2nn3olv16UploadedPostDataCFUi",
        [](CPUContext& cpu, GuestMemory& memory) {
            cpu.gpr[3] = (memory.read32(cpu.gpr[3], cpu.pc) & cpu.gpr[4]) != 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv", "__ct__Q3_2nn3olv18DownloadedPostDataFv",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto self = cpu.gpr[3];
            memory_.validate(self, kDownloadedPostDataSize, cpu.pc,
                             MemoryAccess::write);
            for (uint32_t offset = 0; offset < kDownloadedDataBaseSize;
                 offset += sizeof(uint32_t)) {
                memory_.write32(self + offset, 0, cpu.pc);
            }
            memory_.write32(self + 0xC000, kDownloadedPostDataVtable, cpu.pc);
            memory_.write32(self + 0xC008, 0, cpu.pc);
            memory_.write32(self + 0xC00C, 0, cpu.pc);
            memory_.write32(self + 0xC010, 0, cpu.pc);
            cpu.gpr[3] = self;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv", "__ct__Q3_2nn3olv19DownloadedTopicDataFv",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto self = cpu.gpr[3];
            memory_.validate(self, kDownloadedTopicDataSize, cpu.pc,
                             MemoryAccess::write);
            memory_.write32(self, 0, cpu.pc);
            memory_.write32(self + 4, 0, cpu.pc);
            cpu.gpr[3] = self;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv", "__ct__Q3_2nn3olv25DownloadPostDataListParamFv",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto self = cpu.gpr[3];
            memory_.validate(self, kDownloadPostDataListParamSize, cpu.pc,
                             MemoryAccess::write);
            for (uint32_t offset = 0; offset < kDownloadPostDataListParamSize;
                 offset += sizeof(uint32_t)) {
                memory_.write32(self + offset, 0, cpu.pc);
            }
            cpu.gpr[3] = self;
            return HleAction::return_to_lr;
        });
    // Miiverse upload parameters. Nothing can be uploaded (no network), so the
    // local building blocks only need to accept their input.
    runtime.register_handler(
        "nn_olv", "AddCommonData__Q3_2nn3olv15UploadParamBaseFUiPCUcT1",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;  // nn::Result success
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv", "GetDataTypeNum__Q3_2nn3olv15UploadParamBaseCFUi",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;  // no data of any type has been added
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv", "SetWork__Q3_2nn3olv28UploadPostDataByPostAppParamFPUcUi",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    // Search keys and topic tags only parameterise requests that never run
    // offline: accept them (Cemu: success).
    for (const char* symbol :
         {"SetSearchKey__Q3_2nn3olv19UploadPostDataParamFPCwUc",
          "SetSearchKey__Q3_2nn3olv25DownloadPostDataListParamFPCw",
          "SetTopicTag__Q3_2nn3olv19UploadPostDataParamFPCw"}) {
        runtime.register_handler("nn_olv", symbol,
                                 [](CPUContext& cpu, GuestMemory&) {
                                     cpu.gpr[3] = 0;
                                     return HleAction::return_to_lr;
                                 });
    }
    // A downloaded post never carries a Mii here: OLV_RESULT_MISSING_DATA
    // (Cemu nn_olv_Common.h: level 6, module 17, code 208), output untouched.
    runtime.register_handler(
        "nn_olv", "GetMiiData__Q3_2nn3olv18DownloadedDataBaseCFP12FFLStoreData",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = (6u << 29) | (17u << 20) | (208u << 7);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv", "__dt__Q3_2nn3olv28UploadPostDataByPostAppParamFv",
        [](CPUContext& cpu, GuestMemory&) {
            return HleAction::return_to_lr;  // destructor returns `this`
        });
}
} // namespace nwii::runtime
