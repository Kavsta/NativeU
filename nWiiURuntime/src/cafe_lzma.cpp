#include "runtime/cafe_runtime.h"

#include <array>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

#include "Lzma2Dec.h"

namespace nwii::runtime {
namespace {

// Offsets in the SDK 9.20 PPC32 CLzmaDec. CLzma2Dec embeds it at offset 0.
constexpr uint32_t kDictionary = 20;
constexpr uint32_t kDictionaryPos = 36;
constexpr uint32_t kDictionarySize = 40;

bool fits_guest_address_space(uint32_t address, uint32_t size) {
    return uint64_t{address} + size <= (uint64_t{1} << 32);
}

// The game supplies its own output dictionary. Probability tables stay on
// the host for the dictionary interface, and are released by FreeProbs or
// when the runtime ends. Host pointers never enter guest memory.
struct Decoder {
    explicit Decoder(bool lzma2) : lzma2(lzma2) {}

    CLzma2Dec state{};
    const bool lzma2;
    bool initialized{};

    ~Decoder() { std::free(state.decoder.probs); }
};

struct Decoders {
    std::mutex mutex;
    std::map<uint32_t, std::unique_ptr<Decoder>> by_address;
};

ISzAlloc allocator{
    [](void*, size_t size) { return std::malloc(size); },
    [](void*, void* ptr) { std::free(ptr); },
};

SRes allocate(Decoder& decoder, bool lzma2, const CPUContext& cpu, GuestMemory& memory) {
    if (lzma2) {
        return Lzma2Dec_AllocateProbs(&decoder.state, static_cast<Byte>(cpu.gpr[4]), &allocator);
    }
    std::array<Byte, LZMA_PROPS_SIZE> props{};
    if (cpu.gpr[5] < props.size()) {
        return SZ_ERROR_UNSUPPORTED;
    }
    memory.read_bytes(cpu.gpr[4], props, cpu.pc);
    return LzmaDec_AllocateProbs(&decoder.state.decoder, props.data(), props.size(), &allocator);
}

SRes decode(Decoder& decoder, bool lzma2, const CPUContext& cpu, GuestMemory& memory) {
    const auto address = cpu.gpr[3];
    if (!fits_guest_address_space(address, kDictionarySize + 4)) {
        return SZ_ERROR_PARAM;
    }
    memory.validate_range(address, kDictionarySize + 4, cpu.pc, MemoryAccess::read);
    const auto limit = cpu.gpr[4];
    const auto input = cpu.gpr[5];
    const auto input_size = memory.read32(cpu.gpr[6], cpu.pc);
    const auto dictionary = memory.read32(address + kDictionary, cpu.pc);
    const auto capacity = memory.read32(address + kDictionarySize, cpu.pc);
    const auto position = memory.read32(address + kDictionaryPos, cpu.pc);
    if (!decoder.initialized || position > limit || limit > capacity ||
        cpu.gpr[7] > LZMA_FINISH_END || (capacity != 0 && dictionary == 0) ||
        (input_size != 0 && input == 0) ||
        !fits_guest_address_space(dictionary, capacity) ||
        !fits_guest_address_space(input, input_size)) {
        return SZ_ERROR_PARAM;
    }
    memory.validate(address + kDictionaryPos, 4, cpu.pc, MemoryAccess::write);
    memory.validate(cpu.gpr[6], 4, cpu.pc, MemoryAccess::write);
    memory.validate(cpu.gpr[8], 4, cpu.pc, MemoryAccess::write);

    // Retain the dictionary across chunks through the existing guest-memory API.
    // The SDK needs contiguous buffers even when the guest spans several pages.
    memory.validate_range(input, input_size, cpu.pc, MemoryAccess::read);
    memory.validate_range(dictionary, capacity, cpu.pc, MemoryAccess::write);
    memory.validate_range(dictionary, capacity, cpu.pc, MemoryAccess::read);
    std::vector<Byte> source(input_size);
    std::vector<Byte> output(capacity);
    if (!source.empty()) {
        memory.read_bytes(input, source, cpu.pc);
    }
    if (!output.empty()) {
        memory.read_bytes(dictionary, output, cpu.pc);
    }
    Byte empty{};
    const Byte* src = source.empty() ? &empty : source.data();

    auto& state = decoder.state.decoder;
    state.dic = output.empty() ? &empty : output.data();
    state.dicPos = position;
    state.dicBufSize = capacity;
    SizeT consumed = input_size;
    auto status = LZMA_STATUS_NOT_SPECIFIED;
    const auto mode = static_cast<ELzmaFinishMode>(cpu.gpr[7]);
    const auto result = lzma2
        ? Lzma2Dec_DecodeToDic(&decoder.state, limit, src, &consumed, mode, &status)
        : LzmaDec_DecodeToDic(&state, limit, src, &consumed, mode, &status);
    state.dic = nullptr;
    state.buf = nullptr;

    if (state.dicPos > position) {
        memory.write_bytes(dictionary + position,
                           std::span(output).subspan(position, state.dicPos - position),
                           cpu.pc);
    }
    memory.write32(address + kDictionaryPos, static_cast<uint32_t>(state.dicPos), cpu.pc);
    memory.write32(cpu.gpr[6], static_cast<uint32_t>(consumed), cpu.pc);
    memory.write32(cpu.gpr[8], status, cpu.pc);
    return result;
}

} // namespace

void register_lzma920(CafeRuntime& runtime) {
    const auto states = std::make_shared<Decoders>();
    for (bool lzma2 : {false, true}) {
        const std::string name = lzma2 ? "Lzma2Dec_" : "LzmaDec_";
        runtime.register_handler("lzma920", name + "AllocateProbs",
            [states, lzma2](CPUContext& cpu, GuestMemory& memory) {
                std::lock_guard lock(states->mutex);
                const auto address = cpu.gpr[3];
                if (!fits_guest_address_space(address, kDictionarySize + 4)) {
                    cpu.gpr[3] = SZ_ERROR_PARAM;
                    return HleAction::return_to_lr;
                }
                memory.validate_range(address, kDictionarySize + 4, cpu.pc, MemoryAccess::write);
                auto decoder = std::make_unique<Decoder>(lzma2);
                const auto result = allocate(*decoder, lzma2, cpu, memory);
                if (result == SZ_OK) {
                    states->by_address.insert_or_assign(address, std::move(decoder));
                }
                cpu.gpr[3] = result;
                return HleAction::return_to_lr;
            });
        runtime.register_handler("lzma920", name + "Init",
            [states, lzma2](CPUContext& cpu, GuestMemory& memory) {
                std::lock_guard lock(states->mutex);
                if (const auto it = states->by_address.find(cpu.gpr[3]);
                    it != states->by_address.end() && it->second->lzma2 == lzma2) {
                    auto& decoder = *it->second;
                    if (lzma2) {
                        Lzma2Dec_Init(&decoder.state);
                    } else {
                        LzmaDec_Init(&decoder.state.decoder);
                    }
                    memory.write32(cpu.gpr[3] + kDictionaryPos, 0, cpu.pc);
                    decoder.initialized = true;
                }
                return HleAction::return_to_lr;
            });
        runtime.register_handler("lzma920", name + "DecodeToDic",
            [states, lzma2](CPUContext& cpu, GuestMemory& memory) {
                std::lock_guard lock(states->mutex);
                const auto it = states->by_address.find(cpu.gpr[3]);
                cpu.gpr[3] = it == states->by_address.end() || it->second->lzma2 != lzma2
                    ? SZ_ERROR_PARAM : decode(*it->second, lzma2, cpu, memory);
                return HleAction::return_to_lr;
            });
        runtime.register_handler("lzma920", name + "FreeProbs",
            [states](CPUContext& cpu, GuestMemory&) {
                std::lock_guard lock(states->mutex);
                states->by_address.erase(cpu.gpr[3]);
                return HleAction::return_to_lr;
            });
    }
}

} // namespace nwii::runtime
