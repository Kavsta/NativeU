#include "runtime/cafe_olv_language.h"
#include "runtime/cafe_olv.h"

#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/memory.h"

#include <array>

namespace nwii::runtime {
namespace {
constexpr uint32_t kDownloadedPostDataSize = 0xC208;
constexpr uint32_t kDownloadedDataBaseSize = 0xC008;
constexpr uint32_t kDownloadedTopicDataSize = 0x1000;
constexpr uint32_t kDownloadPostDataListParamSize = 0x1000;
constexpr uint32_t kParamFlags = 0x00;
constexpr uint32_t kParamCommunityId = 0x04;
constexpr uint32_t kParamMaxPosts = 0x3C;
constexpr uint32_t kParamSearchKey = 0x40;
constexpr uint32_t kParamMaxBodyLength = 0x8C0;
constexpr uint32_t kTopicCommunityId = 0x04;
constexpr uint32_t kSearchKeySlotSize = 152 * sizeof(uint16_t);
constexpr uint32_t kMaxSearchKeyLength = 50;
constexpr uint32_t kOlvSuccess = 0x01100080;
constexpr uint32_t kOlvInvalidParameter = 0xC1106480;
constexpr uint32_t kOlvInvalidPointer = 0xC1106600;
}

CafeOlv::CafeOlv(ExecutionImage& image) : memory_(image.memory) {}

void CafeOlv::register_handlers(CafeRuntime& runtime) {
    register_post_language(runtime);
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
    const auto set_post_list_word = [this](uint32_t offset, uint32_t lower,
                                           uint32_t upper) {
        return [this, offset, lower, upper](CPUContext& cpu, GuestMemory&) {
            const uint32_t self = cpu.gpr[3];
            const uint32_t value = cpu.gpr[4];
            if (self == 0) {
                cpu.gpr[3] = kOlvInvalidPointer;
            } else if (value < lower || value > upper) {
                cpu.gpr[3] = kOlvInvalidParameter;
            } else {
                memory_.validate(self, offset + sizeof(uint32_t), cpu.pc,
                                 MemoryAccess::write);
                memory_.write32(self + offset, value, cpu.pc);
                cpu.gpr[3] = kOlvSuccess;
            }
            return HleAction::return_to_lr;
        };
    };
    runtime.register_handler(
        "nn_olv", "SetPostDataMaxNum__Q3_2nn3olv25DownloadPostDataListParamFUi",
        set_post_list_word(kParamMaxPosts, 1, UINT32_MAX));
    runtime.register_handler(
        "nn_olv", "SetBodyTextMaxLength__Q3_2nn3olv25DownloadPostDataListParamFUi",
        set_post_list_word(kParamMaxBodyLength, 0, 255));
    runtime.register_handler(
        "nn_olv", "SetFlags__Q3_2nn3olv25DownloadPostDataListParamFUi",
        set_post_list_word(kParamFlags, 0, UINT32_MAX));
    runtime.register_handler(
        "nn_olv", "SetSearchKey__Q3_2nn3olv25DownloadPostDataListParamFPCw",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t self = cpu.gpr[3];
            const uint32_t search = cpu.gpr[4];
            if (self == 0 || search == 0) {
                cpu.gpr[3] = self == 0 ? kOlvInvalidPointer : kOlvInvalidParameter;
                return HleAction::return_to_lr;
            }
            std::array<uint8_t, kSearchKeySlotSize> key{};
            for (uint32_t i = 0; i <= kMaxSearchKeyLength; ++i) {
                const uint64_t address = uint64_t{search} + i * sizeof(uint16_t);
                if (address > UINT32_MAX - 1) {
                    cpu.gpr[3] = kOlvInvalidPointer;
                    return HleAction::return_to_lr;
                }
                const uint16_t code =
                    memory_.read16(static_cast<uint32_t>(address), cpu.pc);
                if (code == 0) {
                    memory_.validate(self, kParamSearchKey + kSearchKeySlotSize,
                                     cpu.pc,
                                     MemoryAccess::write);
                    memory_.write_bytes(self + kParamSearchKey, key, cpu.pc);
                    cpu.gpr[3] = kOlvSuccess;
                    return HleAction::return_to_lr;
                }
                key[2 * i] = static_cast<uint8_t>(code >> 8);
                key[2 * i + 1] = static_cast<uint8_t>(code);
            }
            cpu.gpr[3] = kOlvInvalidParameter;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_olv",
        "DownloadPostDataList__Q2_2nn3olvFPQ3_2nn3olv19DownloadedTopicData"
        "PQ3_2nn3olv18DownloadedPostDataPUiUiPCQ3_2nn3olv25DownloadPostDataListParam",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t topic = cpu.gpr[3];
            const uint32_t posts = cpu.gpr[4];
            const uint32_t count = cpu.gpr[5];
            const uint32_t capacity = cpu.gpr[6];
            const uint32_t param = cpu.gpr[7];
            if (topic == 0 || count == 0 || param == 0 ||
                (capacity != 0 && posts == 0)) {
                cpu.gpr[3] = kOlvInvalidPointer;
                return HleAction::return_to_lr;
            }
            memory_.validate(param, kParamCommunityId + sizeof(uint32_t),
                             cpu.pc, MemoryAccess::read);
            const uint32_t community =
                memory_.read32(param + kParamCommunityId, cpu.pc);
            memory_.validate(topic, kDownloadedTopicDataSize, cpu.pc,
                             MemoryAccess::write);
            memory_.validate(count, sizeof(uint32_t), cpu.pc,
                             MemoryAccess::write);
            // The local service has no posts. No entries in the caller's
            // post array belong to this response when its count is zero.
            constexpr std::array<uint8_t, kDownloadedTopicDataSize> empty_topic{};
            memory_.write_bytes(topic, empty_topic, cpu.pc);
            memory_.write32(topic + kTopicCommunityId, community, cpu.pc);
            memory_.write32(count, 0, cpu.pc);
            cpu.gpr[3] = kOlvSuccess;
            return HleAction::return_to_lr;
        });
}
} // namespace nwii::runtime
