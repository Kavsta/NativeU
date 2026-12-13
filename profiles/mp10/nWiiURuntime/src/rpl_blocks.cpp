#include "runtime/rpl_blocks.h"

#include "runtime/ppc_semantics.h"

namespace nwii::runtime {

// Keep ps_mul at the same register boundary as the interpreter. In a
// larger expression Clang may exchange the operands, which can change
// the sign of the stored result when both inputs are NaNs.
[[gnu::noinline]] void rpl_ps_mul(CPUContext& cpu, uint32_t d, uint32_t a, uint32_t c) {
    ppc::ps_mul(cpu, d, a, c);
}

[[gnu::noinline]] void rpl_store_single(CPUContext& cpu, GuestMemory& memory,
                                       uint32_t frs, uint32_t ra,
                                       int32_t displacement, bool update) {
    if (update) ppc::stfsu(cpu, memory, frs, ra, displacement);
    else ppc::stfs(cpu, memory, frs, ra, displacement);
}

[[gnu::noinline]] void rpl_store_pair(CPUContext& cpu, GuestMemory& memory,
                                     uint32_t frs, uint32_t ra, bool w,
                                     uint32_t gqr, int32_t displacement,
                                     bool update) {
    if (update) ppc::psq_stu(cpu, memory, frs, ra, w, gqr, displacement);
    else ppc::psq_st(cpu, memory, frs, ra, w, gqr, displacement);
}

size_t install_rpl_blocks(Executor& executor, const ExecutionImage& image,
                          const RplLinkedModule& module, RplCatalog catalog) {
    if (catalog.blocks.empty() || catalog.name != module.name ||
        catalog.digest.empty() || catalog.digest != module.sha256 ||
        !image.memory.has_arena()) {
        return 0;
    }
    // Offsets are relative to the first executable section. Only compile
    // immutable text. Imports and rebased words stay with the normal loader.
    const RplMappedSegment* text = nullptr;
    for (const auto& segment : module.segments) {
        if (segment.permissions.executable &&
            (!text || segment.address < text->address)) text = &segment;
    }
    if (!text || !text->permissions.readable || text->permissions.writable ||
        (text->address & 3u)) return 0;
    size_t installed = 0;
    for (const auto& block : catalog.blocks) {
        const uint64_t end = uint64_t{block.offset} + block.bytes.size();
        if (!block.thunk || block.bytes.empty() || (block.offset & 3u) ||
            (block.bytes.size() & 3u) || end > text->initial_data.size() ||
            end > text->size || text->address + end > (uint64_t{1} << 32)) continue;
        const auto pc = text->address + block.offset;
        const auto overlaps = [&](const auto& entries) {
            const auto it = entries.lower_bound(pc);
            return it != entries.end() && it->first < text->address + end;
        };
        if (overlaps(image.branch_overrides) || overlaps(image.imports) ||
            std::memcmp(text->initial_data.data() + block.offset,
                        block.bytes.data(), block.bytes.size()) != 0) continue;
        bool patched = false;
        for (size_t i = 0; i < block.bytes.size(); i += 4) {
            if (executor.is_patched(pc + i)) {
                patched = true;
                break;
            }
        }
        if (patched) continue;
        executor.register_native(pc, block.bytes.size() / 4, block.thunk);
        ++installed;
    }
    return installed;
}
} // namespace nwii::runtime
