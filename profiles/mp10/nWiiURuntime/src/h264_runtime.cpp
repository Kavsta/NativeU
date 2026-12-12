#include "runtime/cafe_runtime.h"
#include "runtime/env_cache.h"
#include "runtime/machine.h"
#include "runtime/memory.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <span>
#include <vector>
#if defined(__APPLE__)
#include <VideoToolbox/VideoToolbox.h>
#endif

namespace nwii::runtime {
namespace {
constexpr uint32_t kInvalid = 0x1010000;
constexpr uint32_t kBadStream = 0x1000000;
constexpr uint32_t kMaxBitstreamSize = 32 * 1024 * 1024;

struct AnnexBNal {
    size_t start;
    std::span<const uint8_t> data;

    uint8_t type() const { return data.front() & 31; }
};

std::vector<AnnexBNal> annex_b_nals(std::span<const uint8_t> bytes) {
    std::vector<std::pair<size_t, size_t>> starts;
    for (size_t i = 0; i + 3 <= bytes.size(); ++i) {
        if (bytes[i] != 0 || bytes[i + 1] != 0) {
            continue;
        }
        size_t prefix = 0;
        if (bytes[i + 2] == 1) {
            prefix = 3;
        } else if (i + 4 <= bytes.size() && bytes[i + 2] == 0 &&
                   bytes[i + 3] == 1) {
            prefix = 4;
        }
        if (prefix != 0) {
            starts.emplace_back(i, i + prefix);
            i += prefix - 1;
        }
    }
    std::vector<AnnexBNal> units;
    units.reserve(starts.size());
    for (size_t i = 0; i < starts.size(); ++i) {
        const auto [start, data] = starts[i];
        size_t end = i + 1 < starts.size() ? starts[i + 1].first : bytes.size();
        while (end > data && bytes[end - 1] == 0) {
            --end;
        }
        if (data < end && (bytes[data] & 0x80) == 0) {
            units.push_back({start, bytes.subspan(data, end - data)});
        }
    }
    return units;
}

bool valid_bitstream(uint32_t address, uint32_t size, uint32_t offset) {
    return address != 0 && size <= kMaxBitstreamSize && offset < size &&
           size - offset >= 4 && size - 1 <= UINT32_MAX - address;
}

#if defined(__APPLE__)
CMVideoFormatDescriptionRef create_format(std::span<const uint8_t> sps,
                                         std::span<const uint8_t> pps) {
    if (sps.empty() || pps.empty()) {
        return nullptr;
    }
    const uint8_t* parameters[]{sps.data(), pps.data()};
    const size_t sizes[]{sps.size(), pps.size()};
    CMVideoFormatDescriptionRef format{};
    const auto result = CMVideoFormatDescriptionCreateFromH264ParameterSets(
        kCFAllocatorDefault, 2, parameters, sizes, 4, &format);
    return result == noErr ? format : nullptr;
}
#endif

struct DecodedFrame {
    uint32_t output{}, width{}, height{}, pitch{};
    double timestamp{};
    std::vector<uint8_t> pixels;
};
struct Decoder {
    uint32_t work{}, work_size{}, callback{}, user{}, stream{}, length{};
    double timestamp{};
    bool per_frame{};
#if defined(__APPLE__)
    CMVideoFormatDescriptionRef format{};
    VTDecompressionSessionRef session{};
    struct Request { uint32_t output; double timestamp; };
    std::deque<Request> requests;
    std::vector<uint8_t> sps, pps;
    std::deque<DecodedFrame> ready;
    ~Decoder() {
        if (session) { VTDecompressionSessionInvalidate(session); CFRelease(session); }
        if (format) CFRelease(format);
    }
    static void output(void* context, void* request, OSStatus status,
                       VTDecodeInfoFlags, CVImageBufferRef image,
                       CMTime, CMTime) {
        if (status || !image || !request) return;
        auto& self = *static_cast<Decoder*>(context);
        auto& req = *static_cast<Request*>(request);
        if (req.output == 0) return;
        CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        const uint32_t width = CVPixelBufferGetWidth(image);
        const uint32_t height = CVPixelBufferGetHeight(image);
        const uint32_t pitch = (width + 255u) & ~255u;
        DecodedFrame frame{req.output, width, height, pitch, req.timestamp, {}};
        frame.pixels.resize(static_cast<size_t>(pitch) * height * 3 / 2);
        for (size_t plane = 0; plane < 2; ++plane) {
            const auto* data = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(image, plane));
            const size_t stride = CVPixelBufferGetBytesPerRowOfPlane(image, plane);
            const size_t rows = plane == 0 ? height : height / 2;
            const size_t offset = plane == 0 ? 0 : static_cast<size_t>(pitch) * height;
            for (size_t row = 0; row < rows; ++row)
                std::copy_n(data + row * stride, width, frame.pixels.data() + offset + row * pitch);
        }
        CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        self.ready.push_back(std::move(frame));
    }
    uint32_t decode(std::span<const uint8_t> bytes, uint32_t destination) {
        std::vector<uint8_t> packet;
        // Cafe supplies Annex B access units. VideoToolbox consumes length-prefixed NALs.
        const auto units = annex_b_nals(bytes);
        if (units.empty()) return kBadStream;
        for (const auto& unit : units) {
            if (unit.type() == 7) sps.assign(unit.data.begin(), unit.data.end());
            else if (unit.type() == 8) pps.assign(unit.data.begin(), unit.data.end());
            else {
                const uint32_t size = unit.data.size();
                for (int shift = 24; shift >= 0; shift -= 8) packet.push_back(size >> shift);
                packet.insert(packet.end(), unit.data.begin(), unit.data.end());
            }
        }
        if (!session) {
            if (format) CFRelease(format);
            format = create_format(sps, pps);
            if (!format) return kBadStream;
            int32_t pixel_format = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
            CFNumberRef number = CFNumberCreate(nullptr, kCFNumberSInt32Type, &pixel_format);
            const void* keys[]{kCVPixelBufferPixelFormatTypeKey};
            const void* values[]{number};
            CFDictionaryRef attributes = CFDictionaryCreate(nullptr, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
            VTDecompressionOutputCallbackRecord cb{output, this};
            const auto status = VTDecompressionSessionCreate(nullptr, format, nullptr, attributes, &cb, &session);
            CFRelease(attributes); CFRelease(number);
            if (status) {
                std::fprintf(stderr, "H264-ERROR create-session status=%d\n", static_cast<int>(status));
                return kBadStream;
            }
        }
        if (packet.empty()) return 0;
        CMBlockBufferRef block{};
        CMSampleBufferRef sample{};
        OSStatus status = CMBlockBufferCreateWithMemoryBlock(nullptr, nullptr, packet.size(), nullptr, nullptr, 0, packet.size(), 0, &block);
        if (!status) status = CMBlockBufferReplaceDataBytes(packet.data(), block, 0, packet.size());
        const size_t size = packet.size();
        if (!status) status = CMSampleBufferCreateReady(nullptr, block, format, 1, 0, nullptr, 1, &size, &sample);
        if (!status) {
            requests.push_back({destination, timestamp});
            status = VTDecompressionSessionDecodeFrame(session, sample, 0, &requests.back(), nullptr);
            VTDecompressionSessionWaitForAsynchronousFrames(session);
        }
        if (sample) CFRelease(sample);
        if (block) CFRelease(block);
        if (status) std::fprintf(stderr, "H264-ERROR decode status=%d\n", static_cast<int>(status));
        return status ? kBadStream : 0;
    }
#endif
};

#if defined(__APPLE__)
HleAction deliver_frames(const std::shared_ptr<Decoder>& decoder, Machine& machine,
                         CPUContext& cpu, GuestMemory& memory) {
    while (!decoder->ready.empty()) {
        auto frame = std::move(decoder->ready.front());
        decoder->ready.pop_front();
        memory.write_bytes(frame.output, frame.pixels, cpu.pc);
        if (decoder->callback == 0) continue;

        // The decoder calls back on the requesting thread before returning.
        // Each callback consumes this result before the next one reuses it.
        const uint32_t arg = decoder->work + 256;
        const uint32_t result = arg + 32;
        for (uint32_t offset = 0; offset < 192; offset += 4) {
            memory.write32(arg + offset, 0, cpu.pc);
        }
        memory.write32(arg, 1, cpu.pc);
        memory.write32(arg + 4, arg + 16, cpu.pc);
        memory.write32(arg + 8, decoder->user, cpu.pc);
        memory.write32(arg + 16, result, cpu.pc);
        memory.write32(result, 100, cpu.pc);
        memory.write64(result + 8, std::bit_cast<uint64_t>(frame.timestamp), cpu.pc);
        memory.write32(result + 16, frame.width, cpu.pc);
        memory.write32(result + 20, frame.height, cpu.pc);
        memory.write32(result + 24, frame.pitch, cpu.pc);
        memory.write32(result + 0x44, frame.output, cpu.pc);
        if (NWII_CACHED_GETENV("NWIIU_H264_TRACE")) {
            std::fprintf(stderr,
                         "H264-FRAME %ux%u pitch=%u output=%08X callback=%08X timestamp=%g\n",
                         frame.width, frame.height, frame.pitch, frame.output,
                         decoder->callback, frame.timestamp);
        }
        return machine.invoke_guest_callback(
            cpu, decoder->callback, std::array{arg},
            [decoder, &machine](CPUContext& caller, GuestMemory& guest, const CPUContext&) {
                return deliver_frames(decoder, machine, caller, guest);
            });
    }
    return HleAction::return_to_lr;
}
#endif
}

void register_h264_decoder(CafeRuntime& runtime, Machine*& machine) {
    auto decoders = std::make_shared<std::map<uint32_t, std::shared_ptr<Decoder>>>();
    const auto bind = [&](const char* name, auto operation) {
        runtime.register_handler("h264", name,
            [decoders, &machine, operation, name](CPUContext& cpu, GuestMemory& memory) {
                const uint32_t context = cpu.gpr[3];
                cpu.gpr[3] = operation(cpu, memory, *decoders, machine);
                if (NWII_CACHED_GETENV("NWIIU_H264_TRACE"))
                    std::fprintf(stderr, "H264-CALL %s context=%08X result=%08X\n", name, context, cpu.gpr[3]);
                return HleAction::return_to_lr;
            });
    };
    bind("H264DECGetImageSize",
         [](auto& cpu, auto& memory, auto&, auto*) -> uint32_t {
             const auto [stream, length, offset, width, height] =
                 std::array{cpu.gpr[3], cpu.gpr[4], cpu.gpr[5], cpu.gpr[6], cpu.gpr[7]};
             if (!valid_bitstream(stream, length, offset) || width == 0 || height == 0) {
                 return kInvalid;
             }
#if defined(__APPLE__)
             std::vector<uint8_t> bytes(length - offset);
             memory.read_bytes(stream + offset, bytes, cpu.pc);
             std::span<const uint8_t> sps, pps;
             for (const auto& unit : annex_b_nals(bytes)) {
                 if (unit.type() == 7 && sps.empty()) sps = unit.data;
                 if (unit.type() == 8 && pps.empty()) pps = unit.data;
                 if (!sps.empty() && !pps.empty()) break;
             }
             auto* format = create_format(sps, pps);
             if (!format) return kBadStream;
             const auto dimensions = CMVideoFormatDescriptionGetDimensions(format);
             CFRelease(format);
             if (dimensions.width <= 0 || dimensions.height <= 0) return kBadStream;
             memory.validate(width, 4, cpu.pc, MemoryAccess::write);
             memory.validate(height, 4, cpu.pc, MemoryAccess::write);
             memory.write32(width, dimensions.width, cpu.pc);
             memory.write32(height, dimensions.height, cpu.pc);
             return 0;
#else
             (void)memory;
             return kBadStream;
#endif
         });
    bind("H264DECFindDecstartpoint",
         [](auto& cpu, auto& memory, auto&, auto*) -> uint32_t {
             const auto [stream, length, output] =
                 std::array{cpu.gpr[3], cpu.gpr[4], cpu.gpr[5]};
             if (!valid_bitstream(stream, length, 0) || output == 0) {
                 return kInvalid;
             }
             std::vector<uint8_t> bytes(length);
             memory.read_bytes(stream, bytes, cpu.pc);
             for (const auto& unit : annex_b_nals(bytes)) {
                 if (unit.type() == 7) {
                     memory.write32(output, unit.start, cpu.pc);
                     return 0;
                 }
             }
             return kBadStream;
         });
    bind("H264DECCheckDecunitLength",
         [](auto& cpu, auto& memory, auto&, auto*) -> uint32_t {
             const auto [stream, length, offset, output] =
                 std::array{cpu.gpr[4], cpu.gpr[5], cpu.gpr[6], cpu.gpr[7]};
             if (!valid_bitstream(stream, length, offset) || output == 0) {
                 return kInvalid;
             }
             std::vector<uint8_t> bytes(length - offset);
             memory.read_bytes(stream + offset, bytes, cpu.pc);
             bool saw_slice = false;
             size_t end = bytes.size();
             for (const auto& unit : annex_b_nals(bytes)) {
                 const uint8_t type = unit.type();
                 const bool picture_slice =
                     (type == 1 || type == 5) && unit.data.size() >= 2;
                 // first_mb_in_slice is Exp-Golomb coded. A leading 1
                 // denotes macroblock zero, the start of the next picture.
                 if (saw_slice &&
                     ((picture_slice && (unit.data[1] & 0x80) != 0) ||
                      type == 6 || type == 7 || type == 8 || type == 9 ||
                      type == 10 || type == 11)) {
                     end = unit.start;
                     break;
                 }
                 saw_slice |= picture_slice;
             }
             if (!saw_slice) return kBadStream;
             memory.write32(output, end, cpu.pc);
             return 0;
         });
    bind("H264DECInitParam", [](auto& cpu, auto& memory, auto& decoders, auto*) -> uint32_t {
        if (cpu.gpr[3] < 4096 || cpu.gpr[4] == 0) return kInvalid;
        memory.validate_range(cpu.gpr[4], cpu.gpr[3], cpu.pc, MemoryAccess::write);
        auto decoder = std::make_shared<Decoder>();
        decoder->work = cpu.gpr[4]; decoder->work_size = cpu.gpr[3];
        decoders[decoder->work] = std::move(decoder);
        return 0;
    });
    const auto find = [](auto& cpu, auto& decoders) -> Decoder* {
        auto it = decoders.find(cpu.gpr[3]);
        return it == decoders.end() ? nullptr : it->second.get();
    };
    for (const char* name : {"H264DECOpen", "H264DECBegin"})
        bind(name, [find](auto& cpu, auto&, auto& decoders, auto*) -> uint32_t { return find(cpu, decoders) ? 0 : kInvalid; });
    bind("H264DECClose", [](auto& cpu, auto&, auto& decoders, auto*) -> uint32_t { decoders.erase(cpu.gpr[3]); return 0; });
    bind("H264DECSetParam_FPTR_OUTPUT", [find](auto& cpu, auto&, auto& decoders, auto*) -> uint32_t {
        auto* d = find(cpu, decoders); if (!d) return kInvalid; d->callback = cpu.gpr[4]; return 0;
    });
    bind("H264DECSetParam_OUTPUT_PER_FRAME", [find](auto& cpu, auto&, auto& decoders, auto*) -> uint32_t {
        auto* d = find(cpu, decoders); if (!d) return kInvalid; d->per_frame = cpu.gpr[4] != 0; return 0;
    });
    bind("H264DECSetParam_USER_MEMORY", [find](auto& cpu, auto& memory, auto& decoders, auto*) -> uint32_t {
        auto* d = find(cpu, decoders); if (!d) return kInvalid; d->user = memory.read32(cpu.gpr[4], cpu.pc); return 0;
    });
    bind("H264DECSetBitstream", [find](auto& cpu, auto&, auto& decoders, auto*) -> uint32_t {
        auto* d = find(cpu, decoders); if (!d) return kInvalid;
        d->stream = cpu.gpr[4]; d->length = cpu.gpr[5];
        d->timestamp = std::bit_cast<double>(cpu.fpr[1][0]); return 0;
    });
    bind("H264DECSetParam", [find](auto& cpu, auto& memory, auto& decoders, auto*) -> uint32_t {
        auto* d = find(cpu, decoders); if (!d) return kInvalid;
        switch (cpu.gpr[4]) {
        case 1: d->callback = cpu.gpr[5]; break;
        case 0x70000001: d->user = cpu.gpr[5]; break;
        case 0x20000002: d->per_frame = memory.read8(cpu.gpr[5], cpu.pc) != 0; break;
        case 0x20000030: break;
        default: return kInvalid;
        }
        return 0;
    });
    runtime.register_handler("h264", "H264DECExecute",
        [decoders, &machine](CPUContext& cpu, GuestMemory& memory) {
            auto entry = decoders->find(cpu.gpr[3]);
            if (entry == decoders->end() || machine == nullptr ||
                !valid_bitstream(entry->second->stream, entry->second->length, 0)) {
                cpu.gpr[3] = kInvalid;
                return HleAction::return_to_lr;
            }
#if defined(__APPLE__)
            const auto decoder = entry->second;
            std::vector<uint8_t> bytes(decoder->length);
            memory.read_bytes(decoder->stream, bytes, cpu.pc);
            const auto status = decoder->decode(bytes, cpu.gpr[4]);
            cpu.gpr[3] = status ? status : 0xE4;
            return deliver_frames(decoder, *machine, cpu, memory);
#else
            (void)memory;
            cpu.gpr[3] = kInvalid;
            return HleAction::return_to_lr;
#endif
        });
    runtime.register_handler("h264", "H264DECEnd",
        [decoders, &machine](CPUContext& cpu, GuestMemory& memory) {
            auto entry = decoders->find(cpu.gpr[3]);
            if (entry == decoders->end() || machine == nullptr) {
                cpu.gpr[3] = kInvalid;
                return HleAction::return_to_lr;
            }
            cpu.gpr[3] = 0;
#if defined(__APPLE__)
            const auto decoder = entry->second;
            if (decoder->session) {
                VTDecompressionSessionFinishDelayedFrames(decoder->session);
                VTDecompressionSessionWaitForAsynchronousFrames(decoder->session);
            }
            return deliver_frames(decoder, *machine, cpu, memory);
#else
            (void)memory;
            return HleAction::return_to_lr;
#endif
        });
}
}
