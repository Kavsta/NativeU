#pragma once

// nucp S1 (2026-12-21) NWIIU_UNIFORM_DIRECT=1|verify (default off).
// Per-draw uniform images without the per-draw heap traffic:
//  - assemble() builds the same image as WiiURenderer::gpu_uniforms into a
//    reused scratch vector, reserved once for the image plus every suffix the
//    draw appends later (alpha test, component maps, shadow slots, the raster
//    z-mode vec4), so no draw reallocates or copies the image a second time;
//  - StageDedupe hands out the previous staging slot when a stage's image is
//    byte-equal to the one staged just before it (no second copy);
//  - PushShadow skips the SDL push when the slot equals the one already
//    pushed in this render pass (reset at every pass start).
// `verify` assembles both images, counts word mismatches and draws with the
// legacy one. Pure helpers: no SDL, no renderer state.

#include "runtime/gx2_uniform_read.h"
#include "runtime/latte_shader.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vector>

namespace nwii::runtime::unidirect {

enum class Mode : uint8_t { Off, On, Verify };

inline Mode parse_mode(const char* v) {
    if (v == nullptr || v[0] == '\0' || v[0] == '0') return Mode::Off;
    if (std::strcmp(v, "verify") == 0) return Mode::Verify;
    return v[0] == '1' ? Mode::On : Mode::Off;
}

// Words gpu_uniforms produces before any suffix.
inline size_t image_words(size_t registers, size_t refs, size_t fetch_blocks) {
    return registers + std::max<size_t>(1, refs) * 4 +
           fetch_blocks * size_t{latte_fetch_block_vectors(fetch_blocks)} * 4;
}

// Same image as WiiURenderer::gpu_uniforms (registers, one vec4 per block
// reference or one zero vec4 when there is none, then each fetch block as
// latte_fetch_block_vectors() vec4 with the bound bytes uploaded and the rest
// zero). `upload(address, std::span<uint32_t>)` fills guest words in host
// order. `out` keeps its capacity across calls; `tail_words` reserves room
// for what the caller appends afterwards.
template <typename Upload>
void assemble(std::vector<uint32_t>& out, std::span<const uint32_t> registers,
              std::span<const Gx2UniformBlockState> blocks,
              std::span<const LatteUniformBlockRef> refs,
              std::span<const uint32_t> fetch_blocks, size_t tail_words,
              Upload&& upload) {
    out.clear();
    out.reserve(image_words(registers.size(), refs.size(), fetch_blocks.size()) + tail_words);
    out.insert(out.end(), registers.begin(), registers.end());
    if (refs.empty()) {
        out.resize(out.size() + 4, 0u);
    } else {
        for (const auto ref : refs) {
            const auto vec = load_uniform_vector(blocks, ref, upload);
            out.insert(out.end(), vec.begin(), vec.end());
        }
    }
    const uint32_t fetch_vectors = latte_fetch_block_vectors(fetch_blocks.size());
    for (const uint32_t block : fetch_blocks) {
        const size_t first = out.size();
        out.resize(first + size_t{fetch_vectors} * 4, 0u);
        if (block < blocks.size() && blocks[block].valid) {
            const uint32_t words = std::min<uint32_t>(blocks[block].size / 4, fetch_vectors * 4);
            upload(blocks[block].address, std::span<uint32_t>(out).subspan(first, words));
        }
    }
}

// Staging dedupe for one stage: `words` is the staging word store, `slots`
// the (first word, bytes) table. Returns the slot to use; `stage` stages a
// new copy and returns its slot.
struct StageDedupe {
    int64_t last = -1;
    uint64_t hits = 0;
    void reset() { last = -1; }
    template <typename Slot, typename StageFn>
    uint32_t pick(std::span<const uint32_t> image, const std::vector<uint32_t>& words,
                  const std::vector<Slot>& slots, StageFn&& stage) {
        if (last >= 0 && static_cast<size_t>(last) < slots.size()) {
            const auto& s = slots[static_cast<size_t>(last)];
            if (s.bytes == image.size_bytes() && s.first + image.size() <= words.size() &&
                (image.empty() || std::memcmp(words.data() + s.first, image.data(), s.bytes) == 0)) {
                ++hits;
                return static_cast<uint32_t>(last);
            }
        }
        const uint32_t slot = stage(image);
        last = slot;
        return slot;
    }
};

// What the current render pass has pushed per stage.
struct PushShadow {
    static constexpr uint32_t kNone = UINT32_MAX;
    uint32_t vertex = kNone, fragment = kNone;
    uint64_t skipped = 0;
    void reset() { vertex = fragment = kNone; }
    // true = push needed (and remembered); false = the slot is already bound.
    bool need(uint32_t& stage, uint32_t slot) {
        if (stage == slot) { ++skipped; return false; }
        stage = slot;
        return true;
    }
};

}  // namespace nwii::runtime::unidirect
