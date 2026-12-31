#include "runtime/companion_blocks.h"

#include "runtime/patch_guard.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace nwii::runtime {
namespace {
bool env_is_one(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && std::string_view(value) == "1";
}

template<class Map>
bool any_in_range(const Map& entries, uint32_t start, uint64_t end) {
    const auto found = entries.lower_bound(start);
    return found != entries.end() && found->first < end;
}
}

std::span<const CompanionBlock>& companion_catalog() {
    static std::span<const CompanionBlock> catalog;
    return catalog;
}

bool companion_enabled() {
    static const bool on = env_is_one("NWIIU_COMPANION_NATIVE");
    return on;
}

bool companion_verify() {
    static const bool on = env_is_one("NWIIU_COMPANION_VERIFY");
    return on;
}

CompanionInstall install_companion_blocks(Executor& executor, ExecutionImage& image,
                                          std::span<const CompanionBlock> blocks, bool verify) {
    CompanionInstall result;
    result.offered = blocks.size();
    if (!image.memory.has_arena()) {
        result.blocked = blocks.size();
        return result;
    }
    for (const auto& block : blocks) {
        const uint64_t bytes = uint64_t{block.count} * 4;
        const uint64_t end = uint64_t{block.address} + bytes;
        if (block.thunk == nullptr || block.bytes == nullptr || block.count == 0 ||
            block.count > kCompanionMaxInstructions || (block.address & 3u) != 0 ||
            end > (uint64_t{1} << 32) || (verify && block.verify == nullptr)) {
            ++result.blocked;
            continue;
        }
        const auto size = static_cast<uint32_t>(bytes);
        const uint8_t* live = nullptr;
        bool mapped = true;
        try {
            live = image.memory.checked_span(block.address, size, block.address, MemoryAccess::execute);
        } catch (const GuestFault&) {
            mapped = false;
        }
        if (!mapped || live == nullptr) {
            ++result.blocked;
            continue;
        }
        // Text the guest can write is never baked: nothing would tell the block about a change.
        // Word by word: a range over two mappings is writable when either is.
        bool writable = false;
        for (uint32_t pc = block.address; !writable && pc < end; pc += 4) {
            try {
                static_cast<void>(image.memory.checked_span(pc, 4, pc, MemoryAccess::write));
                writable = true;
            } catch (const GuestFault&) {
            }
        }
        if (writable) {
            ++result.blocked;
            continue;
        }
        if (std::memcmp(live, block.bytes, size) != 0) {
            ++result.changed;
            continue;
        }
        // A loader-routed branch is fine only as the block's last instruction, and only with the
        // target the generator gave it: the loader leaves the code word alone, so the byte
        // compare above says nothing about where it goes. An import address, a host patch or
        // another native block anywhere in the range belongs to the dispatcher.
        const uint32_t last = block.address + size - 4;
        bool routed_inside = false;
        bool routed_last = false;
        uint32_t routed_target = 0;
        for (auto it = image.branch_overrides.lower_bound(block.address);
             it != image.branch_overrides.end() && it->first < end; ++it) {
            if (it->first != last) {
                routed_inside = true;
            } else {
                routed_last = true;
                routed_target = it->second;
            }
        }
        const bool routed_differs = routed_last != block.routed ||
                                    (routed_last && routed_target != block.routed_target);
        bool patched = range_has_patch(block.address, block.count);
        bool native = false;
        for (uint32_t pc = block.address; pc < end; pc += 4) {
            patched = patched || executor.is_patched(pc);
            native = native || executor.has_native(pc);
        }
        if (routed_inside || routed_differs || patched || native ||
            any_in_range(image.imports, block.address, end)) {
            ++result.blocked;
            continue;
        }
        executor.register_native(block.address, block.count, verify ? block.verify : block.thunk);
        ++result.installed;
    }
    return result;
}

void verify_companion_block(const CPUContext& cpu, GuestMemory& memory, const uint8_t* bytes,
                            uint32_t count) {
    const uint8_t* live = nullptr;
    try {
        live = memory.checked_span(cpu.pc, count * 4, cpu.pc, MemoryAccess::execute);
    } catch (const GuestFault&) {
    }
    if (live == nullptr || std::memcmp(live, bytes, size_t{count} * 4) != 0 ||
        range_has_patch(cpu.pc, count)) {
        std::fprintf(stderr, "COMPANION-VERIFY changed code under a native block pc=%08X count=%u\n",
                     cpu.pc, count);
        std::abort();
    }
}

} // namespace nwii::runtime
