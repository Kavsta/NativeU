#include "runtime/gx2r_resources.h"

#include "runtime/cafe_runtime.h"
#include "runtime/gx2_runtime.h"
#include "runtime/latte_surface.h"
#include "runtime/machine.h"
#include "runtime/memory.h"

#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <variant>

namespace nwii::runtime {
namespace {
constexpr uint32_t kBufferSize = 0x10;
constexpr uint32_t kSurfaceSize = 0x74;

constexpr uint32_t kResourceBindVertexBuffer = 1u << 4;
constexpr uint32_t kResourceBindIndexBuffer = 1u << 5;
constexpr uint32_t kResourceBindUniformBlock = 1u << 6;
constexpr uint32_t kResourceBindShaderProgram = 1u << 7;
constexpr uint32_t kResourceBindStreamOutput = 1u << 8;
constexpr uint32_t kResourceBindDisplayList = 1u << 9;
constexpr uint32_t kResourceBindGeometryRingBuffer = 1u << 10;
constexpr uint32_t kResourceUsageCpuRead = 1u << 11;
constexpr uint32_t kResourceUsageCpuWrite = 1u << 12;
constexpr uint32_t kResourceUsageGpuRead = 1u << 13;
constexpr uint32_t kResourceUsageGpuWrite = 1u << 14;
constexpr uint32_t kResourceBindTexture = 1u << 0;
constexpr uint32_t kResourceBindColorBuffer = 1u << 1;
constexpr uint32_t kResourceBindDepthBuffer = 1u << 2;
constexpr uint32_t kResourceBindScanBuffer = 1u << 3;
constexpr uint32_t kResourceDisableCpuInvalidate = 1u << 20;
constexpr uint32_t kResourceDisableGpuInvalidate = 1u << 21;
constexpr uint32_t kResourceAllocated = 1u << 29;
constexpr uint32_t kResourceLocked = 1u << 30;
constexpr uint32_t kBufferDestroyFlags = 0x00F80000u;
constexpr uint32_t kGx2InvalidateTexture = 1u << 1;
constexpr uint32_t kGx2InvalidateColorBuffer = 1u << 4;
constexpr uint32_t kGx2InvalidateDepthBuffer = 1u << 5;
constexpr uint32_t kGx2InvalidateCpu = 1u << 6;

uint32_t read_be32(const GuestMemory& memory, uint32_t address, uint32_t pc) {
    return (static_cast<uint32_t>(memory.read8(address, pc)) << 24) |
           (static_cast<uint32_t>(memory.read8(address + 1, pc)) << 16) |
           (static_cast<uint32_t>(memory.read8(address + 2, pc)) << 8) |
           memory.read8(address + 3, pc);
}

void write_be32(GuestMemory& memory, uint32_t address, uint32_t value,
                uint32_t pc) {
    memory.write8(address, static_cast<uint8_t>(value >> 24), pc);
    memory.write8(address + 1, static_cast<uint8_t>(value >> 16), pc);
    memory.write8(address + 2, static_cast<uint8_t>(value >> 8), pc);
    memory.write8(address + 3, static_cast<uint8_t>(value), pc);
}

uint32_t buffer_size(const GuestMemory& memory, uint32_t descriptor,
                     uint32_t pc) {
    const uint32_t element_size = read_be32(memory, descriptor + 4, pc);
    const uint32_t element_count = read_be32(memory, descriptor + 8, pc);
    const uint64_t raw_size =
        static_cast<uint64_t>(element_size) * element_count;
    if (raw_size > std::numeric_limits<uint32_t>::max() - 0x3Fu) {
        throw GuestFault("GX2R buffer size overflows", descriptor, kBufferSize,
                         pc, MemoryAccess::read);
    }
    return static_cast<uint32_t>((raw_size + 0x3Fu) & ~uint64_t{0x3F});
}

uint32_t buffer_alignment(uint32_t flags) {
    if ((flags & (kResourceBindStreamOutput | kResourceBindUniformBlock |
                  kResourceBindShaderProgram |
                  kResourceBindGeometryRingBuffer)) != 0) {
        return 0x100;
    }
    if ((flags & (kResourceBindVertexBuffer | kResourceBindIndexBuffer |
                  kResourceBindDisplayList)) != 0) {
        return 0x40;
    }
    return 0x100;
}

std::string surface_error(const LatteSurfaceComputeError& error,
                          uint32_t descriptor) {
    return "unsupported GX2R surface layout: descriptor=" +
           std::to_string(descriptor) + " dim=" +
           std::to_string(error.dim) + " format=" +
           std::to_string(error.format) + " aa=" +
           std::to_string(error.aa) + " tileMode=" +
           std::to_string(error.tile_mode) + " mipLevels=" +
           std::to_string(error.mip_levels) + " error=" +
           std::to_string(static_cast<unsigned>(error.code));
}

LatteSurfaceLayout calculate_surface_layout(GuestMemory& memory,
                                            uint32_t descriptor,
                                            uint32_t resource_flags,
                                            uint32_t pc) {
    // GX2RSurface overlays GX2Surface::use with GX2RResourceFlags. The
    // resource flags share the color/depth use bits consumed by the sizing
    // calculator, so pass them through without modifying the guest descriptor
    // until the layout has been validated.
    const LatteSurfaceDescriptor surface{
        read_be32(memory, descriptor + 0x00, pc),
        read_be32(memory, descriptor + 0x04, pc),
        read_be32(memory, descriptor + 0x08, pc),
        read_be32(memory, descriptor + 0x0C, pc),
        read_be32(memory, descriptor + 0x10, pc),
        read_be32(memory, descriptor + 0x14, pc),
        read_be32(memory, descriptor + 0x18, pc),
        resource_flags,
        read_be32(memory, descriptor + 0x30, pc),
        read_be32(memory, descriptor + 0x34, pc),
    };
    const auto result = calculate_surface_size_and_alignment(surface);
    if (const auto* error = std::get_if<LatteSurfaceComputeError>(&result)) {
        throw GuestFault(surface_error(*error, descriptor), descriptor,
                         kSurfaceSize, pc, MemoryAccess::read);
    }
    const auto layout = std::get<LatteSurfaceLayout>(result);
    write_be32(memory, descriptor + 0x10, layout.mip_levels, pc);
    write_be32(memory, descriptor + 0x20, layout.image_size, pc);
    write_be32(memory, descriptor + 0x28, layout.mipmap_size, pc);
    write_be32(memory, descriptor + 0x30, layout.tile_mode, pc);
    write_be32(memory, descriptor + 0x34, layout.swizzle, pc);
    write_be32(memory, descriptor + 0x38, layout.alignment, pc);
    write_be32(memory, descriptor + 0x3C, layout.pitch, pc);
    for (std::size_t index = 0; index < layout.mip_level_offsets.size();
         ++index) {
        write_be32(memory, descriptor + 0x40 +
                              static_cast<uint32_t>(index * 4),
                   layout.mip_level_offsets[index], pc);
    }
    return layout;
}

void validate_descriptor(GuestMemory& memory, uint32_t address,
                         uint32_t size, const CPUContext& cpu) {
    memory.validate_range(address, size, cpu.pc, MemoryAccess::read);
    memory.validate_range(address, size, cpu.pc, MemoryAccess::write);
}

struct SurfaceLevelRange {
    uint32_t pointer{};
    uint32_t size{};
};

std::optional<SurfaceLevelRange> surface_level_range(
    GuestMemory& memory, uint32_t descriptor, uint32_t mip_level,
    uint32_t pc) {
    const uint32_t levels = read_be32(memory, descriptor + 0x10, pc);
    const uint32_t image_size = read_be32(memory, descriptor + 0x20, pc);
    const uint32_t mipmap_size = read_be32(memory, descriptor + 0x28, pc);
    const uint32_t image_pointer = read_be32(memory, descriptor + 0x24, pc);
    const uint32_t mip_pointer = read_be32(memory, descriptor + 0x2C, pc);
    if (image_pointer == 0 || mip_level >= levels || levels == 0) {
        return std::nullopt;
    }
    if (mip_level == 0) {
        return SurfaceLevelRange{image_pointer, image_size};
    }
    if (mip_pointer == 0 || mip_level > 13) {
        return std::nullopt;
    }

    const uint32_t mip_index = mip_level - 1;
    const uint32_t offset = read_be32(
        memory, descriptor + 0x40 + mip_index * 4, pc);
    const uint32_t end = mip_level + 1 < levels
                             ? read_be32(memory,
                                         descriptor + 0x40 + mip_level * 4,
                                         pc)
                             : mipmap_size;
    if (end < offset || end > mipmap_size) {
        throw GuestFault("invalid GX2R surface mip offset",
                         descriptor + 0x40 + mip_index * 4, 4, pc,
                         MemoryAccess::read);
    }
    const uint64_t mip_address =
        static_cast<uint64_t>(mip_pointer) + offset;
    if (mip_address > std::numeric_limits<uint32_t>::max()) {
        throw GuestFault("GX2R surface mip pointer overflows", mip_pointer,
                         mipmap_size, pc, MemoryAccess::read);
    }
    return SurfaceLevelRange{static_cast<uint32_t>(mip_address), end - offset};
}

uint32_t surface_invalidate_mode(uint32_t surface_flags,
                                 uint32_t invalidate_flags) {
    uint32_t mode = 0;
    const uint32_t disable_flags =
        surface_flags | invalidate_flags;
    const bool cpu_requested =
        (invalidate_flags & (kResourceUsageCpuRead | kResourceUsageCpuWrite)) !=
        0;
    const bool gpu_requested =
        (invalidate_flags & (kResourceUsageGpuRead | kResourceUsageGpuWrite)) !=
        0;

    if (cpu_requested &&
        (disable_flags & kResourceDisableCpuInvalidate) == 0) {
        mode |= kGx2InvalidateCpu;
    }
    if (!gpu_requested ||
        (disable_flags & kResourceDisableGpuInvalidate) != 0) {
        return mode;
    }
    if ((surface_flags & kResourceBindTexture) != 0) {
        mode |= kGx2InvalidateTexture;
    }
    if ((surface_flags & (kResourceBindColorBuffer |
                          kResourceBindScanBuffer)) != 0) {
        mode |= kGx2InvalidateColorBuffer;
    }
    if ((surface_flags & kResourceBindDepthBuffer) != 0) {
        mode |= kGx2InvalidateDepthBuffer;
    }
    return mode;
}

HleAction invoke_allocator(CPUContext& cpu, Machine*& machine,
                           Gx2ScalarState<2>& allocator, uint32_t size,
                           uint32_t alignment, uint32_t flags,
                           std::function<HleAction(CPUContext&, uint32_t)>
                               completion) {
    const uint32_t allocate = allocator.args[0];
    if (allocate == 0) {
        cpu.gpr[3] = 0;
        return HleAction::return_to_lr;
    }
    if (machine == nullptr) {
        throw GuestFault("GX2R allocation requires an attached machine",
                         allocate, 4, cpu.pc, MemoryAccess::execute);
    }
    const std::array<uint32_t, 3> arguments{flags, size, alignment};
    return machine->invoke_guest_callback(
        cpu, allocate, arguments,
        [completion = std::move(completion)](
            CPUContext& restored, GuestMemory&, const CPUContext& result) {
            return completion(restored, result.gpr[3]);
        });
}

HleAction invoke_free(CPUContext& cpu, Machine*& machine,
                     Gx2ScalarState<2>& allocator, uint32_t flags,
                     uint32_t pointer,
                     std::function<HleAction(CPUContext&)> completion) {
    const uint32_t free_callback = allocator.args[1];
    if (free_callback == 0) {
        throw GuestFault("GX2R free callback is not registered", pointer, 4,
                         cpu.pc, MemoryAccess::execute);
    }
    if (machine == nullptr) {
        throw GuestFault("GX2R free requires an attached machine",
                         free_callback, 4, cpu.pc, MemoryAccess::execute);
    }
    const std::array<uint32_t, 2> arguments{flags, pointer};
    return machine->invoke_guest_callback(
        cpu, free_callback, arguments,
        [completion = std::move(completion)](
            CPUContext& restored, GuestMemory&, const CPUContext&) {
            return completion(restored);
        });
}

} // namespace

void register_gx2r_resource_handlers(CafeRuntime& runtime, GuestMemory& memory,
                                     Machine*& machine,
                                     Gx2ScalarState<2>& allocator,
                                     std::function<void(uint32_t, uint32_t,
                                                        uint32_t, uint32_t)>
                                         invalidate) {
    runtime.register_handler(
        "gx2", "GX2RGetBufferAlignment",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = buffer_alignment(cpu.gpr[3]);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2RGetBufferAllocationSize",
        [&memory](CPUContext& cpu, GuestMemory&) {
            memory.validate_range(cpu.gpr[3], kBufferSize, cpu.pc,
                                  MemoryAccess::read);
            cpu.gpr[3] = buffer_size(memory, cpu.gpr[3], cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2RBufferExists",
        [&memory](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[3] == 0) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            }
            memory.validate_range(cpu.gpr[3], kBufferSize, cpu.pc,
                                  MemoryAccess::read);
            cpu.gpr[3] = read_be32(memory, cpu.gpr[3] + 0x0C, cpu.pc) != 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2RCreateBuffer",
        [&memory, &machine, &allocator](CPUContext& cpu, GuestMemory&) {
            const uint32_t descriptor = cpu.gpr[3];
            validate_descriptor(memory, descriptor, kBufferSize, cpu);
            const uint32_t original_flags = read_be32(memory, descriptor, cpu.pc);
            const uint32_t size = buffer_size(memory, descriptor, cpu.pc);
            const uint32_t stored_flags =
                (original_flags & ~kResourceLocked) | kResourceAllocated;
            write_be32(memory, descriptor, stored_flags, cpu.pc);
            write_be32(memory, descriptor + 0x0C, 0, cpu.pc);
            return invoke_allocator(
                cpu, machine, allocator, size,
                buffer_alignment(original_flags), stored_flags,
                [&memory, descriptor, stored_flags, size,
                 alignment = buffer_alignment(original_flags), pc = cpu.pc](
                    CPUContext& caller, uint32_t pointer) {
                    if (pointer != 0 &&
                        (alignment & (alignment - 1u)) == 0 &&
                        (pointer & (alignment - 1u)) != 0) {
                        throw GuestFault(
                            "GX2R allocator returned a misaligned buffer",
                            pointer, size, pc, MemoryAccess::write);
                    }
                    if (pointer != 0) {
                        memory.validate_range(pointer, size, pc,
                                              MemoryAccess::write);
                    }
                    write_be32(memory, descriptor + 0x0C, pointer, pc);
                    write_be32(memory, descriptor, stored_flags, pc);
                    caller.gpr[3] = pointer != 0;
                    return HleAction::return_to_lr;
                });
        });
    runtime.register_handler(
        "gx2", "GX2RCreateBufferUserMemory",
        [&memory](CPUContext& cpu, GuestMemory&) {
            const uint32_t descriptor = cpu.gpr[3];
            const uint32_t pointer = cpu.gpr[4];
            const uint32_t size = cpu.gpr[5];
            validate_descriptor(memory, descriptor, kBufferSize, cpu);
            const uint32_t required_size =
                buffer_size(memory, descriptor, cpu.pc);
            const bool fits = size >= required_size && pointer != 0;
            if (fits) {
                memory.validate_range(pointer, required_size, cpu.pc,
                                      MemoryAccess::write);
            }
            uint32_t flags = read_be32(memory, descriptor, cpu.pc);
            flags &= ~(kResourceLocked | kResourceAllocated);
            write_be32(memory, descriptor, flags, cpu.pc);
            write_be32(memory, descriptor + 0x0C, fits ? pointer : 0,
                       cpu.pc);
            cpu.gpr[3] = fits;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2RDestroyBufferEx",
        [&memory, &machine, &allocator](CPUContext& cpu, GuestMemory&) {
            const uint32_t descriptor = cpu.gpr[3];
            validate_descriptor(memory, descriptor, kBufferSize, cpu);
            const uint32_t flags = read_be32(memory, descriptor, cpu.pc);
            const uint32_t pointer =
                read_be32(memory, descriptor + 0x0C, cpu.pc);
            if ((flags & kResourceAllocated) == 0 || pointer == 0) {
                write_be32(memory, descriptor + 0x0C, 0, cpu.pc);
                return HleAction::return_to_lr;
            }
            return invoke_free(
                cpu, machine, allocator, flags, pointer,
                [&memory, descriptor, pc = cpu.pc](CPUContext& caller) {
                    write_be32(memory, descriptor + 0x0C, 0, pc);
                    caller.gpr[3] = descriptor;
                    return HleAction::return_to_lr;
                });
        });
    runtime.register_handler(
        "gx2", "GX2RLockBufferEx",
        [&memory](CPUContext& cpu, GuestMemory&) {
            const uint32_t descriptor = cpu.gpr[3];
            memory.validate_range(descriptor, kBufferSize, cpu.pc,
                                  MemoryAccess::read);
            const uint32_t pointer =
                read_be32(memory, descriptor + 0x0C, cpu.pc);
            if (pointer != 0) {
                memory.validate_range(pointer,
                                      buffer_size(memory, descriptor, cpu.pc),
                                      cpu.pc, MemoryAccess::read);
            }
            cpu.gpr[3] = pointer;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2RUnlockBufferEx",
        [&memory](CPUContext& cpu, GuestMemory&) {
            const uint32_t descriptor = cpu.gpr[3];
            memory.validate_range(descriptor, kBufferSize, cpu.pc,
                                  MemoryAccess::read);
            const uint32_t pointer =
                read_be32(memory, descriptor + 0x0C, cpu.pc);
            if (pointer != 0) {
                memory.validate_range(pointer,
                                      buffer_size(memory, descriptor, cpu.pc),
                                      cpu.pc, MemoryAccess::read);
            }
            return HleAction::return_to_lr;
        });

    runtime.register_handler(
        "gx2", "GX2RCreateSurface",
        [&memory, &machine, &allocator](CPUContext& cpu, GuestMemory&) {
            const uint32_t descriptor = cpu.gpr[3];
            const uint32_t resource_flags = cpu.gpr[4];
            validate_descriptor(memory, descriptor, kSurfaceSize, cpu);
            const auto layout = calculate_surface_layout(
                memory, descriptor, resource_flags & ~kResourceLocked, cpu.pc);
            const uint32_t stored_flags =
                (resource_flags & ~kResourceLocked) | kResourceAllocated;
            write_be32(memory, descriptor + 0x1C, stored_flags, cpu.pc);
            write_be32(memory, descriptor + 0x24, 0, cpu.pc);
            write_be32(memory, descriptor + 0x2C, 0, cpu.pc);
            const uint64_t allocation_size =
                static_cast<uint64_t>(layout.image_size) + layout.mipmap_size;
            if (allocation_size > std::numeric_limits<uint32_t>::max() ||
                layout.alignment == 0) {
                throw GuestFault("invalid GX2R surface allocation layout",
                                 descriptor, kSurfaceSize, cpu.pc,
                                 MemoryAccess::read);
            }
            return invoke_allocator(
                cpu, machine, allocator,
                static_cast<uint32_t>(allocation_size), layout.alignment,
                stored_flags,
                [&memory, descriptor, stored_flags,
                 image_size = layout.image_size,
                 mipmap_size = layout.mipmap_size,
                 allocation_size = static_cast<uint32_t>(allocation_size),
                 alignment = layout.alignment, pc = cpu.pc](
                    CPUContext& caller, uint32_t pointer) {
                    uint32_t mip_pointer = 0;
                    if (pointer != 0) {
                        if ((alignment & (alignment - 1u)) != 0) {
                            throw GuestFault(
                                "unsupported GX2R surface alignment",
                                descriptor, alignment, pc,
                                MemoryAccess::read);
                        }
                        if ((pointer & (alignment - 1u)) != 0) {
                            throw GuestFault(
                                "GX2R allocator returned a misaligned surface",
                                pointer, allocation_size, pc,
                                MemoryAccess::write);
                        }
                        memory.validate_range(pointer, allocation_size, pc,
                                              MemoryAccess::write);
                        if (mipmap_size != 0) {
                            const uint64_t mip =
                                static_cast<uint64_t>(pointer) + image_size;
                            if (mip > std::numeric_limits<uint32_t>::max()) {
                                throw GuestFault(
                                    "GX2R surface mipmap pointer overflows",
                                    pointer, allocation_size, pc,
                                    MemoryAccess::write);
                            }
                            mip_pointer = static_cast<uint32_t>(mip);
                        }
                    }
                    write_be32(memory, descriptor + 0x24, pointer, pc);
                    write_be32(memory, descriptor + 0x2C, mip_pointer, pc);
                    write_be32(memory, descriptor + 0x1C, stored_flags, pc);
                    caller.gpr[3] = pointer != 0;
                    return HleAction::return_to_lr;
                });
        });
    runtime.register_handler(
        "gx2", "GX2RCreateSurfaceUserMemory",
        [&memory](CPUContext& cpu, GuestMemory&) {
            const uint32_t descriptor = cpu.gpr[3];
            const uint32_t image_pointer = cpu.gpr[4];
            const uint32_t mip_pointer = cpu.gpr[5];
            const uint32_t resource_flags = cpu.gpr[6];
            validate_descriptor(memory, descriptor, kSurfaceSize, cpu);
            const auto layout = calculate_surface_layout(
                memory, descriptor, resource_flags & ~kResourceLocked, cpu.pc);
            const bool fits =
                image_pointer != 0 &&
                (layout.mipmap_size == 0 || mip_pointer != 0);
            if (fits) {
                memory.validate_range(image_pointer, layout.image_size,
                                      cpu.pc, MemoryAccess::write);
                if (layout.mipmap_size != 0) {
                    memory.validate_range(mip_pointer, layout.mipmap_size,
                                          cpu.pc, MemoryAccess::write);
                }
            }
            uint32_t stored_flags =
                resource_flags & ~(kResourceLocked | kResourceAllocated);
            write_be32(memory, descriptor + 0x1C, stored_flags, cpu.pc);
            write_be32(memory, descriptor + 0x24, fits ? image_pointer : 0,
                       cpu.pc);
            write_be32(memory, descriptor + 0x2C, fits ? mip_pointer : 0,
                       cpu.pc);
            cpu.gpr[3] = fits;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2RSurfaceExists",
        [&memory](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[3] == 0) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            }
            memory.validate_range(cpu.gpr[3], kSurfaceSize, cpu.pc,
                                  MemoryAccess::read);
            const uint32_t flags = read_be32(memory, cpu.gpr[3] + 0x1C,
                                             cpu.pc);
            const uint32_t cpu_gpu_usage =
                kResourceUsageCpuRead | kResourceUsageCpuWrite |
                kResourceUsageGpuRead | kResourceUsageGpuWrite;
            cpu.gpr[3] =
                read_be32(memory, cpu.gpr[3] + 0x24, cpu.pc) != 0 &&
                (flags & cpu_gpu_usage) != 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2RDestroySurfaceEx",
        [&memory, &machine, &allocator](CPUContext& cpu, GuestMemory&) {
            const uint32_t descriptor = cpu.gpr[3];
            validate_descriptor(memory, descriptor, kSurfaceSize, cpu);
            const uint32_t flags = read_be32(memory, descriptor + 0x1C, cpu.pc);
            const uint32_t pointer =
                read_be32(memory, descriptor + 0x24, cpu.pc);
            if ((flags & kResourceAllocated) == 0 || pointer == 0) {
                write_be32(memory, descriptor + 0x24, 0, cpu.pc);
                write_be32(memory, descriptor + 0x2C, 0, cpu.pc);
                cpu.gpr[3] = pointer != 0;
                return HleAction::return_to_lr;
            }
            const uint32_t free_flags =
                flags | (cpu.gpr[4] & kBufferDestroyFlags);
            return invoke_free(
                cpu, machine, allocator, free_flags, pointer,
                [&memory, descriptor, pc = cpu.pc](CPUContext& caller) {
                    write_be32(memory, descriptor + 0x24, 0, pc);
                    write_be32(memory, descriptor + 0x2C, 0, pc);
                    caller.gpr[3] = 1;
                    return HleAction::return_to_lr;
                });
        });
    runtime.register_handler(
        "gx2", "GX2RInvalidateSurface",
        [&memory, invalidate = std::move(invalidate)](
            CPUContext& cpu, GuestMemory&) {
            const uint32_t descriptor = cpu.gpr[3];
            const uint32_t mip_level = cpu.gpr[4];
            const uint32_t invalidate_flags = cpu.gpr[5];
            validate_descriptor(memory, descriptor, kSurfaceSize, cpu);
            const auto range =
                surface_level_range(memory, descriptor, mip_level, cpu.pc);
            if (!range) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            }
            const uint32_t surface_flags =
                read_be32(memory, descriptor + 0x1C, cpu.pc);
            const uint32_t mode =
                surface_invalidate_mode(surface_flags, invalidate_flags);
            invalidate(mode, range->pointer, range->size, cpu.pc);
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2RLockSurfaceEx",
        [&memory](CPUContext& cpu, GuestMemory&) {
            const uint32_t descriptor = cpu.gpr[3];
            const uint32_t mip_level = cpu.gpr[4];
            validate_descriptor(memory, descriptor, kSurfaceSize, cpu);
            const auto range =
                surface_level_range(memory, descriptor, mip_level, cpu.pc);
            if (!range) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            }
            const uint32_t flags = read_be32(memory, descriptor + 0x1C, cpu.pc);
            const MemoryAccess access =
                (flags & kResourceUsageCpuWrite) != 0
                    ? MemoryAccess::write
                    : MemoryAccess::read;
            memory.validate_range(range->pointer, range->size, cpu.pc, access);
            write_be32(memory, descriptor + 0x1C, flags | kResourceLocked,
                       cpu.pc);
            cpu.gpr[3] = range->pointer;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "gx2", "GX2RUnlockSurfaceEx",
        [&memory](CPUContext& cpu, GuestMemory&) {
            const uint32_t descriptor = cpu.gpr[3];
            validate_descriptor(memory, descriptor, kSurfaceSize, cpu);
            const uint32_t flags = read_be32(memory, descriptor + 0x1C, cpu.pc);
            write_be32(memory, descriptor + 0x1C, flags & ~kResourceLocked,
                       cpu.pc);
            return HleAction::return_to_lr;
        });
}
} // namespace nwii::runtime
