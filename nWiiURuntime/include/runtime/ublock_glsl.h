#pragma once
// nxublock step 1 (fabletricks brief 1, design items 1 + 6) NWIIU_NX_UBLOCK_BIND=1: the block-bound translator
// variant. The packed variant gathers one vec4 per referenced (block, vector) into b[] and copies up to 1536 vec4 of
// a VTX-fetched block into fbN[], all inside the stage's register block (VsRegs / PsRegs at binding 0). The bound
// variant keeps the register block with `vec4 b[1]` and no fbN[] (exactly the layout the packed path builds for a
// shader without block refs, so every suffix: zm, at, rsw, shadow slots, stays where the existing layout code puts
// it), and reads each guest block from its own uniform block at binding 1 + i (i = first-use index):
//   b[k]                       -> nu<s>_i[vector of ref k]
//   b[first + clamp(o+AR, ..)] -> nu<s>_i[vector of ref first + clamp(o+AR, ..)]   (a relative kcache window: one
//                                 block, consecutive vectors by construction)
//   fbN[idx], fbN.length()     -> nu<s>_i[idx], the packed fetch length (same clamp as before)
// The declared length of nu<s>_i is the longest read (vector + 1, or the fetch length); the renderer binds a slot of
// at least that many bytes with zeros past the guest block (ublock_bind.h slot_bytes), so every read sees what the
// packed image held: the block bytes, or zero past the block's size.
// A stage that does not fit (a block id >= 16, more than 15 distinct blocks, a read past 64 KiB, or text this pass
// does not recognise) keeps the packed variant; the stage records which one it got (LatteStage::ubind).
// Pure text pass, no translator state: tests/ublock_bind_test.cpp.

#include "runtime/latte_shader.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime::ublock {

inline constexpr uint32_t kDkUniformBindings = 16;                     // DK_NUM_UNIFORM_BUFS, uam limit
inline constexpr uint32_t kMaxBlocksPerStage = kDkUniformBindings - 1;  // binding 0 = c[]
inline constexpr uint32_t kGuestBlocks = 16;                           // GX2 uniform block locations per stage
inline constexpr uint32_t kMaxBindVectors = 0x10000 / 16;              // DK_UNIFORM_BUF_MAX_SIZE in vec4

// Distinct guest blocks one stage of a translation reads (kcache refs, then VTX-fetch blocks), first-use order.
// binding(i) = 1 + i. fits = every block id < 16 and at most 15 distinct blocks; otherwise the packed variant stays.
struct StagePlan {
    uint32_t count{};
    std::array<uint8_t, kGuestBlocks> blocks{};
    std::array<uint32_t, kGuestBlocks> vectors{};  // declared length of binding 1 + i (longest read, vec4)
    bool fits{true};
    uint32_t binding_of(uint32_t block) const {
        for (uint32_t i = 0; i < count; ++i)
            if (blocks[i] == block) return 1 + i;
        return 0;
    }
};
inline StagePlan plan_stage(std::span<const LatteUniformBlockRef> refs, std::span<const uint32_t> fetch_blocks) {
    StagePlan p;
    const auto add = [&p](uint32_t block, uint32_t vectors) {
        if (block >= kGuestBlocks) {
            p.fits = false;
            return;
        }
        for (uint32_t i = 0; i < p.count; ++i)
            if (p.blocks[i] == block) {
                p.vectors[i] = std::max(p.vectors[i], vectors);
                return;
            }
        p.vectors[p.count] = vectors;
        p.blocks[p.count++] = static_cast<uint8_t>(block);
    };
    for (const auto& r : refs) add(r.block, r.vector + 1);
    const uint32_t fetch_vectors = latte_fetch_block_vectors(fetch_blocks.size());
    for (const uint32_t b : fetch_blocks) add(b, fetch_vectors);
    if (p.count > kMaxBlocksPerStage) p.fits = false;
    for (uint32_t i = 0; i < p.count; ++i)
        if (p.vectors[i] > kMaxBindVectors) p.fits = false;
    return p;
}

// NWIIU_NX_UBLOCK_BIND=1 makes the translator emit the bound variant. It needs a backend that binds ranges (the
// Switch shim, or a test's fake: set_test_platform), the recorded stream (NWIIU_GPU_BATCH=2: the only submit path
// that carries the bind lists) and the default out-of-range rule (NWIIU_UB_OOR_READ=1 reads past a block, which a
// slot cannot). Read once; the renderer refuses the word with the same answer.
inline std::atomic<int>& test_platform_flag() {
    static std::atomic<int> v{0};
    return v;
}
inline void set_test_platform(bool on) { test_platform_flag().store(on ? 1 : 0); }
inline const char* bind_refusal() {
    const char* w = std::getenv("NWIIU_NX_UBLOCK_BIND");
    if (w == nullptr || std::strcmp(w, "1") != 0) return "word not 1";
#if !defined(__SWITCH__)
    if (test_platform_flag().load() == 0) return "no range-binding backend (Switch only)";
#endif
    const char* b = std::getenv("NWIIU_GPU_BATCH");
    if (b == nullptr || std::strcmp(b, "2") != 0) return "needs NWIIU_GPU_BATCH=2";
    const char* o = std::getenv("NWIIU_UB_OOR_READ");
    if (o != nullptr && o[0] == '1') return "NWIIU_UB_OOR_READ=1 reads past blocks";
    return nullptr;
}
inline bool bind_requested() {
    static const bool on = bind_refusal() == nullptr;
    return on;
}

// The bound variant of one stage's GLSL, or nullopt (keep the packed one). `set` = the register block's descriptor
// set (1 vertex, 3 fragment); the new blocks use the same set (dk_glsl keeps only the binding).
inline std::optional<std::string> rewrite_glsl(std::string_view glsl, std::span<const LatteUniformBlockRef> refs,
                                               std::span<const uint32_t> fetch_blocks, int set) {
    const StagePlan plan = plan_stage(refs, fetch_blocks);
    if (!plan.fits || plan.count == 0) return std::nullopt;
    const std::string block_name = set == 1 ? "VsRegs" : set == 3 ? "PsRegs" : "";
    if (block_name.empty()) return std::nullopt;
    const std::string decl_head = "uniform " + block_name + " { vec4 c[256]; vec4 b[";
    const size_t decl_at = glsl.find(decl_head);
    if (decl_at == std::string_view::npos || glsl.find(decl_head, decl_at + 1) != std::string_view::npos)
        return std::nullopt;
    const size_t decl_end = glsl.find("};\n", decl_at);
    if (decl_end == std::string_view::npos) return std::nullopt;
    // the register block without b[N] / fbN[]
    std::string decl(glsl.substr(decl_at, decl_end - decl_at));
    {
        const std::string b_old = "vec4 b[" + std::to_string(std::max<size_t>(1, refs.size())) + "]; ";
        const size_t at = decl.find(b_old);
        if (at == std::string::npos) return std::nullopt;
        decl.replace(at, b_old.size(), "vec4 b[1]; ");
        const uint32_t fv = latte_fetch_block_vectors(fetch_blocks.size());
        for (size_t i = 0; i < fetch_blocks.size(); ++i) {
            const std::string fb = "vec4 fb" + std::to_string(i) + "[" + std::to_string(fv) + "]; ";
            const size_t f = decl.find(fb);
            if (f == std::string::npos) return std::nullopt;
            decl.erase(f, fb.size());
        }
    }
    const std::string prefix = set == 1 ? "nuv" : "nup";
    const auto name = [&](uint32_t binding_index) { return prefix + std::to_string(binding_index); };
    std::string blocks;
    for (uint32_t i = 0; i < plan.count; ++i)
        blocks += "layout(std140, set=" + std::to_string(set) + ", binding=" + std::to_string(1 + i) +
                  ") uniform NuBlk" + name(i) + " { vec4 " + name(i) + "[" + std::to_string(plan.vectors[i]) +
                  "]; };\n";
    const auto ident = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    };
    const auto number = [&](std::string_view s, size_t at, size_t& end) -> std::optional<uint32_t> {
        end = at;
        uint64_t v = 0;
        while (end < s.size() && s[end] >= '0' && s[end] <= '9' && end - at < 9) v = v * 10 + uint64_t(s[end++] - '0');
        if (end == at) return std::nullopt;
        return static_cast<uint32_t>(v);
    };
    const uint32_t fetch_vectors = latte_fetch_block_vectors(fetch_blocks.size());
    // uses, outside the register block declaration
    const auto rewrite_uses = [&](std::string_view s, std::string& out) -> bool {
        size_t i = 0;
        while (i < s.size()) {
            const bool start = i == 0 || !ident(s[i - 1]);
            if (start && s.compare(i, 2, "b[") == 0) {
                size_t end = 0;
                const auto k = number(s, i + 2, end);
                if (!k || *k >= refs.size()) return false;
                const auto& ref = refs[*k];
                const uint32_t bi = plan.binding_of(ref.block);
                if (bi == 0) return false;
                if (end < s.size() && s[end] == ']') {
                    out += name(bi - 1) + "[" + std::to_string(ref.vector) + "]";
                    i = end + 1;
                    continue;
                }
                constexpr std::string_view rel = " + clamp(";
                if (s.compare(end, rel.size(), rel) != 0) return false;
                // a relative window: refs k.. are one block's consecutive vectors (latte_shader.cpp source())
                for (uint32_t v = 0; v < kLatteKcacheRelWindow; ++v) {
                    if (*k + v >= refs.size() || refs[*k + v].block != ref.block ||
                        refs[*k + v].vector != ref.vector + v)
                        return false;
                }
                out += name(bi - 1) + "[" + std::to_string(ref.vector) + std::string(rel);
                i = end + rel.size();
                continue;
            }
            if (start && s.compare(i, 2, "fb") == 0) {
                size_t end = 0;
                const auto n = number(s, i + 2, end);
                if (n) {
                    if (*n >= fetch_blocks.size()) return false;
                    const uint32_t bi = plan.binding_of(fetch_blocks[*n]);
                    if (bi == 0) return false;
                    constexpr std::string_view len = ".length()";
                    if (end < s.size() && s[end] == '[') {
                        out += name(bi - 1) + "[";
                        i = end + 1;
                        continue;
                    }
                    if (s.compare(end, len.size(), len) == 0) {
                        out += std::to_string(fetch_vectors);
                        i = end + len.size();
                        continue;
                    }
                    return false;
                }
            }
            out += s[i++];
        }
        return true;
    };
    std::string out;
    out.reserve(glsl.size() + blocks.size());
    if (!rewrite_uses(glsl.substr(0, decl_at), out)) return std::nullopt;
    out += decl;
    out += "};\n";
    out += blocks;
    if (!rewrite_uses(glsl.substr(decl_end + 3), out)) return std::nullopt;
    return out;
}

}  // namespace nwii::runtime::ublock
