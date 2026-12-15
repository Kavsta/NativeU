#include "runtime/cafe_act.h"

#include "runtime/cafe_runtime.h"

#include <array>

namespace nwii::runtime {
namespace {

constexpr uint32_t kFflMiiNameOffset = 0x1A;
constexpr uint32_t kFflCreatorNameOffset = 0x48;
constexpr uint32_t kFflMiiNameLengthMax = 10;
constexpr uint32_t kActMiiNameSize = kFflMiiNameLengthMax + 1;

constexpr uint16_t ffl_crc16_ccitt(const uint8_t* bytes, uint32_t size) {
    uint16_t crc = 0;
    for (uint32_t index = 0; index < size; ++index) {
        crc ^= static_cast<uint16_t>(bytes[index]) << 8;
        for (uint32_t bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000) != 0
                      ? static_cast<uint16_t>((crc << 1) ^ 0x1021)
                      : static_cast<uint16_t>(crc << 1);
        }
    }
    return crc;
}

constexpr std::array<uint8_t, kActFflStoreDataSize> make_default_local_mii() {
    std::array<uint8_t, kActFflStoreDataSize> data{};

    // The high nibble of byte 3 identifies Wii U as the birth platform.
    // A zero timestamp and device hash keep the local profile anonymous.
    data[3] = 0x40;
    data[0x0C] = 0xD0; // normal Mii created on Wii U; timestamp is zero.

    // Keep the offline profile anonymous and independent of console data.
    constexpr char16_t name[] = u"Local";
    for (uint32_t index = 0; index < 5; ++index) {
        const uint16_t character = static_cast<uint16_t>(name[index]);
        data[kFflMiiNameOffset + index * 2] = static_cast<uint8_t>(character);
        data[kFflMiiNameOffset + index * 2 + 1] =
            static_cast<uint8_t>(character >> 8);
        data[kFflCreatorNameOffset + index * 2] =
            static_cast<uint8_t>(character);
        data[kFflCreatorNameOffset + index * 2 + 1] =
            static_cast<uint8_t>(character >> 8);
    }
    data[0x2E] = 0x40; // neutral height
    data[0x2F] = 0x40; // neutral build
    // Feature positions and scales in FFLStoreData are literal packed
    // values. Leaving them zero stacks tiny features near the hairline.
    const auto field = [&](size_t pos, uint16_t value) {
        data[pos] = static_cast<uint8_t>(value);
        data[pos + 1] = static_cast<uint8_t>(value >> 8);
    };
    field(0x34, (3u << 13) | (4u << 9) | 2u);    // eye aspect, scale, style
    field(0x36, (12u << 9) | (2u << 5) | 4u);    // height, spacing, rotation
    field(0x38, (3u << 12) | (4u << 8) | 6u);    // brow aspect, scale, style
    field(0x3A, (10u << 9) | (2u << 5) | 6u);    // height, spacing, rotation
    field(0x3C, (9u << 9) | (4u << 5) | 1u);     // nose height, scale, style
    field(0x3E, (3u << 13) | (4u << 9) | 1u);    // mouth aspect, scale, style
    field(0x40, 13u);                             // mouth height

    // FFLStoreData stores its CRC-16/CCITT in big-endian order at 0x5E.
    const uint16_t crc = ffl_crc16_ccitt(data.data(), 0x5E);
    data[0x5E] = static_cast<uint8_t>(crc >> 8);
    data[0x5F] = static_cast<uint8_t>(crc);
    return data;
}

constexpr auto kDefaultLocalMii = make_default_local_mii();
static_assert(kActFflStoreDataSize == 0x60);
static_assert(kFflMiiNameOffset + kFflMiiNameLengthMax * 2 <=
              kActFflStoreDataSize);
static_assert(kFflCreatorNameOffset + kFflMiiNameLengthMax * 2 <=
              kActFflStoreDataSize);

uint16_t ffl_mii_name_character(uint32_t index) {
    const uint32_t offset = kFflMiiNameOffset + index * 2;
    return static_cast<uint16_t>(kDefaultLocalMii[offset]) |
           static_cast<uint16_t>(kDefaultLocalMii[offset + 1] << 8);
}

} // namespace

void CafeAct::register_handlers(CafeRuntime& runtime) {
    // nn::Result nn::act::Initialize(void) -- Initialize__Q2_2nn3actFv.
    // Decaf nn_act_client.cpp: takes the client mutex, on the first reference
    // opens the /dev/act IPC client and its buffer allocator, increments the
    // reference count, and returns nn::ResultSuccess. This runtime has no IPC
    // client to open, so the honest observable is the reference count; the
    // return is nn::ResultSuccess (0) in r3.
    runtime.register_handler(
        "nn_act", "Initialize__Q2_2nn3actFv",
        [this](CPUContext& cpu, GuestMemory&) {
            ++state_.init_ref_count;
            cpu.gpr[3] = kNnResultSuccess;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_act", "Finalize__Q2_2nn3actFv",
        [this](CPUContext& cpu, GuestMemory&) {
            if (state_.init_ref_count == 0) {
                cpu.gpr[3] = kActResultNotInitialised;
            } else {
                --state_.init_ref_count;
                cpu.gpr[3] = kNnResultSuccess;
            }
            return HleAction::return_to_lr;
        });
    // SlotNo nn::act::GetSlotNo(void) -- GetSlotNo__Q2_2nn3actFv. Decaf
    // nn_act_clientstandardservice.cpp routes to GetCommonInfo(InfoType::SlotNo),
    // which the IOS fpd server answers with getSlotNoForAccount(currentAccount).
    // For the single default local account that current slot is 1. SlotNo is a
    // uint8_t returned in r3.
    runtime.register_handler(
        "nn_act", "GetSlotNo__Q2_2nn3actFv",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = kActDefaultSlot;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_act", "GetAccountId__Q2_2nn3actFPc",
        [this](CPUContext& cpu, GuestMemory& memory) {
            if (!state_.init_ref_count) cpu.gpr[3] = kActResultNotInitialised;
            else if (!cpu.gpr[3]) cpu.gpr[3] = kActResultInvalidPointer;
            else {
                memory.write8(cpu.gpr[3], 0, cpu.pc);
                cpu.gpr[3] = kActResultAccountNotFound;
            }
            return HleAction::return_to_lr;
        });
    // No network account is provisioned. Do not populate either server
    // output or substitute host credentials for the local console profile.
    runtime.register_handler(
        "nn_act", "GetHostServerSettings__Q2_2nn3actFPcT1Uc",
        [this](CPUContext& cpu, GuestMemory&) {
            if (!state_.init_ref_count) cpu.gpr[3] = kActResultNotInitialised;
            else if (!cpu.gpr[3] || !cpu.gpr[4]) cpu.gpr[3] = kActResultInvalidPointer;
            else cpu.gpr[3] = kActResultAccountNotFound;
            return HleAction::return_to_lr;
        });
    // The single local account has neither a network link nor a cached
    // network residence. The console country does not imply either.
    runtime.register_handler(
        "nn_act", "GetCountry__Q2_2nn3actFPc",
        [this](CPUContext& cpu, GuestMemory& memory) {
            if (!state_.init_ref_count) cpu.gpr[3] = kActResultNotInitialised;
            else if (!cpu.gpr[3]) cpu.gpr[3] = kActResultInvalidPointer;
            else {
                // A local-only account has no network country.
                memory.write8(cpu.gpr[3], 0, cpu.pc);
                cpu.gpr[3] = kNnResultSuccess;
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_act", "GetUtcOffset__Q2_2nn3actFv",
        [](CPUContext& cpu, GuestMemory&) {
            // Signed 64-bit microseconds. No time zone on a local account.
            cpu.gpr[3] = cpu.gpr[4] = 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_act", "IsNetworkAccount__Q2_2nn3actFv",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_act", "GetSimpleAddressId__Q2_2nn3actFv",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0; // Invalid address ID for an offline account.
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_act", "IsSlotOccupied__Q2_2nn3actFUc",
        [this](CPUContext& cpu, GuestMemory&) {
            const auto slot = static_cast<uint8_t>(cpu.gpr[3]);
            cpu.gpr[3] = state_.init_ref_count != 0 && slot == kActDefaultSlot;
            return HleAction::return_to_lr;
        });
    const auto persistent_id = [this](uint8_t slot) -> uint32_t {
        if (state_.init_ref_count == 0) return 0;
        return (slot == kActDefaultSlot || slot == kActCurrentUserSlot)
                   ? kActDefaultPersistentId : 0;
    };
    runtime.register_handler(
        "nn_act", "GetPersistentId__Q2_2nn3actFv",
        [persistent_id](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = persistent_id(kActCurrentUserSlot);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_act", "GetPersistentIdEx__Q2_2nn3actFUc",
        [persistent_id](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = persistent_id(static_cast<uint8_t>(cpu.gpr[3]));
            return HleAction::return_to_lr;
        });
    // GetMii reads the current account. GetMiiEx accepts an explicit slot.
    const auto get_mii = [](CPUContext& cpu, GuestMemory& memory, uint8_t slot) {
        const uint32_t output = cpu.gpr[3];
        if (output == 0) {
            cpu.gpr[3] = kActResultInvalidPointer;
        } else if (slot != kActDefaultSlot && slot != kActCurrentUserSlot) {
            cpu.gpr[3] = kActResultAccountNotFound;
        } else {
            memory.validate_range(output, kActFflStoreDataSize, cpu.pc,
                                  MemoryAccess::write);
            memory.write_bytes(output, kDefaultLocalMii, cpu.pc);
            cpu.gpr[3] = kNnResultSuccess;
        }
        return HleAction::return_to_lr;
    };
    runtime.register_handler(
        "nn_act", "GetMii__Q2_2nn3actFP12FFLStoreData",
        [get_mii](CPUContext& cpu, GuestMemory& memory) {
            return get_mii(cpu, memory, kActCurrentUserSlot);
        });
    runtime.register_handler(
        "nn_act", "GetMiiEx__Q2_2nn3actFP12FFLStoreDataUc",
        [get_mii](CPUContext& cpu, GuestMemory& memory) {
            return get_mii(cpu, memory, static_cast<uint8_t>(cpu.gpr[4]));
        });
    // GetMiiName returns the current account's FFLStoreData name as UTF-16.
    // The FFL record stores ten little-endian UTF-16 code units at 0x1A;
    // nn::act's output buffer has an eleventh unit for the terminator.
    runtime.register_handler(
        "nn_act", "GetMiiName__Q2_2nn3actFPw",
        [this](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t output = cpu.gpr[3];
            if (state_.init_ref_count == 0) {
                cpu.gpr[3] = kActResultNotInitialised;
            } else if (output == 0) {
                cpu.gpr[3] = kActResultInvalidPointer;
            } else {
                memory.validate_range(output, kActMiiNameSize * 2, cpu.pc,
                                      MemoryAccess::write);
                bool terminated = false;
                for (uint32_t index = 0; index < kFflMiiNameLengthMax;
                     ++index) {
                    uint16_t character = ffl_mii_name_character(index);
                    if (terminated) character = 0;
                    memory.write16(output + index * 2, character, cpu.pc);
                    terminated = terminated || character == 0;
                }
                memory.write16(output + kFflMiiNameLengthMax * 2, 0,
                               cpu.pc);
                cpu.gpr[3] = kNnResultSuccess;
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_act",
        "GetParentalControlSlotNoEx__Q2_2nn3actFPUcUc",
        [](CPUContext& cpu, GuestMemory& memory) {
            if (cpu.gpr[3] == 0) {
                cpu.gpr[3] = kActResultInvalidPointer;
                return HleAction::return_to_lr;
            }
            const uint8_t slot = static_cast<uint8_t>(cpu.gpr[4]);
            if (slot != kActDefaultSlot && slot != kActCurrentUserSlot) {
                cpu.gpr[3] = kActResultAccountNotFound;
                return HleAction::return_to_lr;
            }
            memory.write8(cpu.gpr[3], kActDefaultParentalControlSlot, cpu.pc);
            cpu.gpr[3] = kNnResultSuccess;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_act", "GetTransferableIdEx__Q2_2nn3actFPULUiUc",
        [](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t output = cpu.gpr[3];
            const uint8_t slot = static_cast<uint8_t>(cpu.gpr[5]);
            if (output == 0) {
                cpu.gpr[3] = kActResultInvalidPointer;
                return HleAction::return_to_lr;
            }
            if (slot != kActSystemSlot && slot != kActDefaultSlot &&
                slot != kActCurrentUserSlot) {
                cpu.gpr[3] = kActResultAccountNotFound;
                return HleAction::return_to_lr;
            }

            // Keep the console and offline account identifiers stable within
            // the local runtime, with the guest's requested namespace.
            constexpr uint32_t local_console_id = 0x80000000;
            const uint32_t local_id = slot == kActSystemSlot
                                          ? local_console_id
                                          : kActDefaultPersistentId;
            const uint64_t transferable_id =
                (static_cast<uint64_t>(local_id) << 32) | cpu.gpr[4];
            memory.write64(output, transferable_id, cpu.pc);
            cpu.gpr[3] = kNnResultSuccess;
            return HleAction::return_to_lr;
        });
    // nn::Result nn::act::GetUuid(ACTUuid*) -- GetUuid__Q2_2nn3actFP7ACTUuid.
    // The 16-byte UUID of the current (local, non-network) account. Decaf's
    // IOS fpd server derives it from account data; this runtime has none, so
    // the default local account reports a fixed, non-zero version-4 UUID.
    auto uuid = [](CPUContext& cpu, GuestMemory& memory) {
        if (cpu.gpr[3] == 0) {
            cpu.gpr[3] = kActResultInvalidPointer;
            return HleAction::return_to_lr;
        }
        memory.validate_range(cpu.gpr[3], kActUuidSize, cpu.pc,
                              MemoryAccess::write);
        for (uint32_t index = 0; index < kActUuidSize; ++index) {
            memory.write8(cpu.gpr[3] + index, kActDefaultUuid[index],
                          cpu.pc);
        }
        cpu.gpr[3] = kNnResultSuccess;
        return HleAction::return_to_lr;
    };
    runtime.register_handler("nn_act", "GetUuid__Q2_2nn3actFP7ACTUuid", uuid);
    runtime.register_handler(
        "nn_act", "GetUuidEx__Q2_2nn3actFP7ACTUuidUc",
        [this, uuid](CPUContext& cpu, GuestMemory& memory) {
            const auto slot = static_cast<uint8_t>(cpu.gpr[4]);
            if (!state_.init_ref_count) cpu.gpr[3] = kActResultNotInitialised;
            else if (!cpu.gpr[3]) cpu.gpr[3] = kActResultInvalidPointer;
            else if (slot != kActDefaultSlot && slot != kActCurrentUserSlot)
                cpu.gpr[3] = kActResultAccountNotFound;
            else return uuid(cpu, memory);
            return HleAction::return_to_lr;
        });
}
} // namespace nwii::runtime
