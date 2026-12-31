#include "runtime/cafe_zlib.h"

#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/memory.h"

#include <zlib.h>

#include <algorithm>
#include <cstring>
#include <span>
#include <vector>

namespace nwii::runtime {
namespace {
// z_stream word offsets in the guest layout.
constexpr uint32_t kNextIn = 0x00, kAvailIn = 0x04, kTotalIn = 0x08,
                   kNextOut = 0x0C, kAvailOut = 0x10, kTotalOut = 0x14,
                   kMsg = 0x18, kState = 0x1C, kDataType = 0x2C,
                   kAdler = 0x30;
}  // namespace

struct CafeZlib::Stream {
    z_stream z{};
};

CafeZlib::CafeZlib(ExecutionImage& image) : memory_(image.memory) {}

CafeZlib::~CafeZlib() {
    for (auto& [address, stream] : streams_) {
        inflateEnd(&stream->z);
    }
}

void CafeZlib::register_handlers(CafeRuntime& runtime) {
    // The three-argument entry uses zlib's default window. Do not shift
    // the guest's argument registers to call the four-argument form.
    auto init = [this](bool explicit_window) {
        return [this, explicit_window](CPUContext& cpu, GuestMemory&) {
            const uint32_t address = cpu.gpr[3];
            if (address == 0 || cpu.gpr[explicit_window ? 6 : 5] != kStreamSize) {
                cpu.gpr[3] = static_cast<uint32_t>(Z_VERSION_ERROR);
                return HleAction::return_to_lr;
            }
            memory_.validate_range(address, kStreamSize, cpu.pc,
                                   MemoryAccess::write);
            if (const auto old = streams_.find(address); old != streams_.end()) {
                inflateEnd(&old->second->z);
                streams_.erase(old);
            }
            auto stream = std::make_unique<Stream>();
            const int status =
                inflateInit2(&stream->z, explicit_window ? static_cast<int>(cpu.gpr[4]) : MAX_WBITS);
            if (status != Z_OK) {
                cpu.gpr[3] = static_cast<uint32_t>(status);
                return HleAction::return_to_lr;
            }
            memory_.write32(address + kMsg, 0, cpu.pc);
            memory_.write32(address + kState, address, cpu.pc);  // non-null token
            memory_.write32(address + kTotalIn, 0, cpu.pc);
            memory_.write32(address + kTotalOut, 0, cpu.pc);
            memory_.write32(address + kAdler, 0, cpu.pc);
            streams_.emplace(address, std::move(stream));
            cpu.gpr[3] = static_cast<uint32_t>(Z_OK);
            return HleAction::return_to_lr;
        };
    };
    // pushmo 12-31: one-shot compress(dest, destLen*, source, sourceLen) and
    // uncompress(...) with the host zlib (same format). *destLen is the guest
    // buffer size on entry and the produced size on return (big-endian word);
    // dest is written only on Z_OK.
    const auto one_shot = [this](bool pack) {
        return [this, pack](CPUContext& cpu, GuestMemory&) {
            const uint32_t dest = cpu.gpr[3], dest_len = cpu.gpr[4];
            const uint32_t source = cpu.gpr[5], source_len = cpu.gpr[6];
            if (dest_len == 0 || (source == 0 && source_len != 0)) {
                cpu.gpr[3] = static_cast<uint32_t>(Z_STREAM_ERROR);
                return HleAction::return_to_lr;
            }
            const uint32_t capacity = memory_.read32(dest_len, cpu.pc);
            if (capacity != 0 && dest == 0) {
                cpu.gpr[3] = static_cast<uint32_t>(Z_STREAM_ERROR);
                return HleAction::return_to_lr;
            }
            // Both ranges must be guest memory before any host buffer is sized
            // from them (a garbage length faults here, not as a 4 GB allocation).
            if (source_len != 0) memory_.validate_range(source, source_len, cpu.pc, MemoryAccess::read);
            if (capacity != 0) memory_.validate_range(dest, capacity, cpu.pc, MemoryAccess::write);
            std::vector<uint8_t> in(source_len);
            if (source_len != 0) memory_.read_bytes(source, in, cpu.pc);
            std::vector<uint8_t> out(std::max<uint32_t>(capacity, 1));
            uLongf produced = capacity;
            const int status = pack ? ::compress(out.data(), &produced, in.data(), source_len)
                                    : ::uncompress(out.data(), &produced, in.data(), source_len);
            if (status == Z_OK) {
                if (produced != 0) {
                    memory_.write_bytes(dest, std::span<const uint8_t>(out.data(), produced), cpu.pc);
                }
                memory_.write32(dest_len, static_cast<uint32_t>(produced), cpu.pc);
            }
            cpu.gpr[3] = static_cast<uint32_t>(status);
            return HleAction::return_to_lr;
        };
    };
    runtime.register_handler("zlib125", "compress", one_shot(true));
    runtime.register_handler("zlib125", "uncompress", one_shot(false));
    runtime.register_handler("zlib125", "inflateInit2_", init(true));
    runtime.register_handler("zlib125", "inflateInit_", init(false));
    // inflate(strm, flush)
    runtime.register_handler(
        "zlib125", "inflate", [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t address = cpu.gpr[3];
            const auto found = streams_.find(address);
            if (found == streams_.end()) {
                cpu.gpr[3] = static_cast<uint32_t>(Z_STREAM_ERROR);
                return HleAction::return_to_lr;
            }
            z_stream& z = found->second->z;
            const uint32_t next_in = memory_.read32(address + kNextIn, cpu.pc);
            const uint32_t avail_in = memory_.read32(address + kAvailIn, cpu.pc);
            const uint32_t next_out = memory_.read32(address + kNextOut, cpu.pc);
            const uint32_t avail_out =
                memory_.read32(address + kAvailOut, cpu.pc);
            if ((avail_in != 0 && next_in == 0) ||
                (avail_out != 0 && next_out == 0)) {
                cpu.gpr[3] = static_cast<uint32_t>(Z_STREAM_ERROR);
                return HleAction::return_to_lr;
            }
            std::vector<uint8_t> in(avail_in);
            if (avail_in != 0) {
                memory_.read_bytes(next_in, in, cpu.pc);
            }
            std::vector<uint8_t> out(avail_out);
            z.next_in = in.data();
            z.avail_in = avail_in;
            z.next_out = out.data();
            z.avail_out = avail_out;
            const int status = inflate(&z, static_cast<int>(cpu.gpr[4]));
            const uint32_t consumed = avail_in - z.avail_in;
            const uint32_t produced = avail_out - z.avail_out;
            if (produced != 0) {
                memory_.write_bytes(
                    next_out, std::span<const uint8_t>(out.data(), produced),
                    cpu.pc);
            }
            memory_.write32(address + kNextIn, next_in + consumed, cpu.pc);
            memory_.write32(address + kAvailIn, avail_in - consumed, cpu.pc);
            memory_.write32(address + kTotalIn, static_cast<uint32_t>(z.total_in),
                            cpu.pc);
            memory_.write32(address + kNextOut, next_out + produced, cpu.pc);
            memory_.write32(address + kAvailOut, avail_out - produced, cpu.pc);
            memory_.write32(address + kTotalOut,
                            static_cast<uint32_t>(z.total_out), cpu.pc);
            memory_.write32(address + kDataType,
                            static_cast<uint32_t>(z.data_type), cpu.pc);
            memory_.write32(address + kAdler, static_cast<uint32_t>(z.adler),
                            cpu.pc);
            z.next_in = nullptr;
            z.next_out = nullptr;
            cpu.gpr[3] = static_cast<uint32_t>(status);
            return HleAction::return_to_lr;
        });
    // inflateEnd(strm)
    runtime.register_handler(
        "zlib125", "inflateEnd", [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t address = cpu.gpr[3];
            const auto found = streams_.find(address);
            if (found == streams_.end()) {
                cpu.gpr[3] = static_cast<uint32_t>(Z_STREAM_ERROR);
                return HleAction::return_to_lr;
            }
            const int status = inflateEnd(&found->second->z);
            streams_.erase(found);
            memory_.write32(address + kState, 0, cpu.pc);
            cpu.gpr[3] = static_cast<uint32_t>(status);
            return HleAction::return_to_lr;
        });
}
} // namespace nwii::runtime
