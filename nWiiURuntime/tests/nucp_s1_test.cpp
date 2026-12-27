// nucp S0/S1 (2026-12-21): CP_PROF accounting, UNIFORM_DIRECT image assembly +
// staging dedupe + push shadow, PREP_INDEX_MEMO. Synthetic data only.
#include "runtime/cp_prof.h"
#include "runtime/gx2_prep_index_hash.h"
#include "runtime/prep_index_memo.h"
#include "runtime/uniform_direct.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace {
using namespace nwii::runtime;

// ---------------------------------------------------------------- CP_PROF
void test_prof_phases_and_report() {
    cpprof::Prof p{cpprof::parse_window("1,10")};
    test::require(p.window == 10, "window from the word");
    test::require(cpprof::parse_window("0") == 0 && cpprof::parse_window(nullptr) == 0, "off");
    test::require(cpprof::parse_window("1") == 300, "default window 300");
    p.mark(cpprof::Shader, 5);  // outside a draw: ignored
    test::require(p.phase_ns[cpprof::Shader] == 0, "mark outside a draw is ignored");
    p.begin_draw(100);
    p.mark(cpprof::Shader, 150);
    p.mark(cpprof::Prep, 170);
    p.flush_begin(200);   // ends the running phase as Record
    p.flush_end(260);     // flush inside the draw
    p.end_draw(300);      // tail
    test::require(p.phase_ns[cpprof::Shader] == 50 && p.phase_ns[cpprof::Prep] == 20 &&
                      p.phase_ns[cpprof::Record] == 30 && p.phase_ns[cpprof::Flush] == 60 &&
                      p.phase_ns[cpprof::Tail] == 40,
                  "sequential marks split the draw");
    test::require(p.draw_phase_ns() == 200, "phases sum to the draw time");
    p.flush_begin(1000);
    p.flush_end(1500);
    test::require(p.event_ns[cpprof::EvFlushOut] == 500 && p.phase_ns[cpprof::Flush] == 60,
                  "flush outside a draw is an event");
    p.count(cpprof::VsUniBytes, 10 * 1024);
    for (int i = 0; i < 9; ++i) test::require(p.swap(i).empty(), "no line before the window");
    const auto line = p.swap(10);
    test::require(line.find("CP-PROF swap=10 frames=10 draws=0.1/f draw_us=0.20") == 0,
                  "report head: " + line);
    test::require(line.find(" shader=0.000/0.05") != std::string::npos, "shader us/draw");
    test::require(line.find("vs_uni_kb=1.0") != std::string::npos, "uniform KB per frame");
    test::require(p.counts[cpprof::Draws] == 0 && p.frames == 0 && p.draw_phase_ns() == 0,
                  "window reset");
}

// --------------------------------------------------------- UNIFORM_DIRECT
// Verbatim copy of WiiURenderer::gpu_uniforms (2026-12-21) as the reference.
template <typename Upload>
std::vector<uint32_t> legacy_uniforms(std::span<const uint32_t> registers,
                                      std::span<const Gx2UniformBlockState> blocks,
                                      std::span<const LatteUniformBlockRef> refs,
                                      std::span<const uint32_t> fetch_blocks, size_t suffix_words,
                                      Upload upload) {
    std::vector<uint32_t> values;
    values.reserve(registers.size() + std::max<size_t>(1, refs.size()) * 4 +
                   fetch_blocks.size() * latte_fetch_block_vectors(fetch_blocks.size()) * 4 +
                   suffix_words);
    values.insert(values.end(), registers.begin(), registers.end());
    const uint32_t fetch_vectors = latte_fetch_block_vectors(fetch_blocks.size());
    const auto append_fetch_blocks = [&] {
        for (const uint32_t block : fetch_blocks) {
            const size_t first = values.size();
            values.resize(first + fetch_vectors * 4);
            if (block < blocks.size() && blocks[block].valid) {
                const uint32_t words = std::min<uint32_t>(blocks[block].size / 4, fetch_vectors * 4);
                upload(blocks[block].address, std::span(values).subspan(first, words));
            }
        }
    };
    if (refs.empty()) {
        values.resize(values.size() + 4);
        append_fetch_blocks();
        return values;
    }
    for (const auto ref : refs) {
        const auto vec = load_uniform_vector(blocks, ref, upload);
        values.insert(values.end(), vec.begin(), vec.end());
    }
    append_fetch_blocks();
    return values;
}

void test_assemble_matches_legacy_with_reused_scratch() {
    std::mt19937 rng(1221);
    const auto upload = [](uint32_t address, std::span<uint32_t> out) {
        for (size_t i = 0; i < out.size(); ++i)
            out[i] = (address + uint32_t(i * 4)) * 2654435761u;  // synthetic guest words
    };
    std::vector<uint32_t> scratch;  // reused across every case: no stale words may leak
    for (int round = 0; round < 400; ++round) {
        std::vector<uint32_t> regs(rng() % 2 ? 1024 : (rng() % 64) * 4);
        for (auto& r : regs) r = rng();
        std::array<Gx2UniformBlockState, 16> blocks{};
        for (auto& b : blocks) {
            b.valid = rng() % 3 != 0;
            b.address = 0x10000000u + (rng() % 4096) * 64;
            b.size = (rng() % 5 == 0) ? 0u : (rng() % 32768) & ~3u;
        }
        std::vector<LatteUniformBlockRef> refs(rng() % 12);
        for (auto& r : refs) r = {static_cast<uint32_t>(rng() % 18), static_cast<uint32_t>(rng() % 600)};
        std::vector<uint32_t> fetch(rng() % 4);
        for (auto& f : fetch) f = rng() % 18;
        const auto expect = legacy_uniforms(regs, blocks, refs, fetch, 0, upload);
        const size_t tail = rng() % 40;
        unidirect::assemble(scratch, regs, blocks, refs, fetch, tail, upload);
        test::require(scratch == expect, "direct image == legacy image (round " +
                                             std::to_string(round) + ")");
        test::require(scratch.size() ==
                          unidirect::image_words(regs.size(), refs.size(), fetch.size()),
                      "image_words predicts the size");
        const auto* data = scratch.data();
        scratch.insert(scratch.end(), tail, 7u);
        test::require(scratch.data() == data, "the reserved tail never reallocates");
    }
}

struct Slot { uint32_t first{}, bytes{}; };

void test_stage_dedupe_and_push_shadow() {
    std::vector<uint32_t> words;
    std::vector<Slot> slots;
    const auto stage = [&](std::span<const uint32_t> w) {
        slots.push_back({static_cast<uint32_t>(words.size()), static_cast<uint32_t>(w.size_bytes())});
        words.insert(words.end(), w.begin(), w.end());
        return static_cast<uint32_t>(slots.size() - 1);
    };
    unidirect::StageDedupe d;
    const std::vector<uint32_t> a(1024, 1), b(1024, 2), a_short(1020, 1);
    const uint32_t s0 = d.pick(a, words, slots, stage);
    const uint32_t s1 = d.pick(a, words, slots, stage);
    test::require(s0 == s1 && slots.size() == 1 && d.hits == 1, "equal image reuses the slot");
    const uint32_t s2 = d.pick(b, words, slots, stage);
    test::require(s2 != s0 && slots.size() == 2, "different image stages a copy");
    const uint32_t s3 = d.pick(a_short, words, slots, stage);
    test::require(s3 != s2 && slots.size() == 3, "different size is never equal");
    words.clear();
    slots.clear();
    d.reset();
    test::require(d.pick(a, words, slots, stage) == 0 && slots.size() == 1,
                  "reset after the staging store is cleared");
    // stale index past a cleared store must not be returned
    unidirect::StageDedupe stale;
    stale.last = 5;
    test::require(stale.pick(b, words, slots, stage) == 1, "out-of-range last is ignored");

    unidirect::PushShadow p;
    test::require(p.need(p.vertex, 3) && !p.need(p.vertex, 3) && p.need(p.vertex, 4),
                  "push only when the slot changes");
    test::require(p.need(p.fragment, 3), "stages are independent");
    p.reset();
    test::require(p.need(p.vertex, 4) && p.skipped == 1, "a new pass pushes again");
    test::require(unidirect::parse_mode("verify") == unidirect::Mode::Verify &&
                      unidirect::parse_mode("1") == unidirect::Mode::On &&
                      unidirect::parse_mode(nullptr) == unidirect::Mode::Off,
                  "modes");
}

// --------------------------------------------------------- PREP_INDEX_MEMO
void test_index_memo() {
    prepdraw::IndexMemo m;
    m.swap(10);
    test::require(m.find(0x1000, 96) == nullptr, "empty");
    m.put(0x1000, 96, {1, 2});
    m.put(0x2000, 30, {3, 4});
    test::require(m.find(0x1000, 96) && *m.find(0x1000, 96) == prepdraw::IndexDigest{1, 2},
                  "hit");
    test::require(m.find(0x1000, 64) == nullptr, "size is part of the key");
    m.invalidate_range(0x3000, 0x4000);
    test::require(m.size() == 2, "disjoint invalidate keeps entries");
    m.invalidate_range(0x1050, 0x1060);
    test::require(m.find(0x1000, 96) == nullptr && m.find(0x2000, 30) != nullptr,
                  "overlapping invalidate drops only that entry");
    m.invalidate_range(0x201D, 0x2020);
    test::require(m.find(0x2000, 30) == nullptr, "last byte overlap drops");
    m.put(0x2000, 30, {3, 4});
    m.swap(10);
    test::require(m.size() == 1, "same swap keeps");
    m.swap(11);
    test::require(m.size() == 0, "a new swap drops everything");
    m.put(0x2000, 30, {3, 4});
    m.invalidate_all();
    test::require(m.size() == 0, "invalidate_all");
    test::require(prepdraw::parse_memo_mode("verify") == prepdraw::MemoMode::Verify &&
                      prepdraw::parse_memo_mode("1") == prepdraw::MemoMode::On &&
                      prepdraw::parse_memo_mode("0") == prepdraw::MemoMode::Off,
                  "memo modes");
}

void test_memo_digest_gives_the_same_key() {
    std::vector<uint8_t> idx(600);
    for (size_t i = 0; i < idx.size(); ++i) idx[i] = static_cast<uint8_t>(i * 7 + 3);
    prepdraw::KeyBuilder a, b;
    a.word(42);
    b.word(42);
    prepdraw::add_index_hash(a, idx.data(), idx.size());
    const auto d = prepdraw::index_digest(idx.data(), idx.size());
    prepdraw::add_index_digest(b, idx.size(), d);
    test::require(a.digest().a == b.digest().a && a.digest().b == b.digest().b,
                  "memoised digest adds the same key words as hashing the bytes");
    idx[17] ^= 1;
    test::require(!(prepdraw::index_digest(idx.data(), idx.size()) == d), "content changes the digest");
}
}  // namespace

// -------------------------------------------- NWIIU_NX_ZFILL_SKIP (nxzfill)
// assemble_reuse() on one persistent vector against a fresh assemble(), over
// random layouts and sizes, with the caller's tail appends / pads in between
// and the occasional in-image write followed by reset().
void test_assemble_reuse_matches_assemble() {
    std::mt19937 rng(0x2f11);
    const auto upload = [](uint32_t address, std::span<uint32_t> out) {
        for (size_t i = 0; i < out.size(); ++i) out[i] = (address + uint32_t(i)) | 0x80000000u;
    };
    std::vector<uint32_t> reused, fresh;
    unidirect::ZeroTails zero;
    std::array<Gx2UniformBlockState, 16> blocks{};
    for (int draw = 0; draw < 20000; ++draw) {
        const bool sticky = (draw / 500) % 2 != 0;  // runs of one layout too
        const size_t registers = sticky ? 1024 : std::array<size_t, 4>{0, 8, 256, 1024}[rng() % 4];
        std::vector<uint32_t> regs(registers);
        for (auto& w : regs) w = rng() | 1u;
        std::vector<LatteUniformBlockRef> refs(sticky ? 2 : rng() % 5);
        for (auto& r : refs) r = {static_cast<uint32_t>(rng() % 18), static_cast<uint32_t>(rng() % 64)};
        std::vector<uint32_t> fetch(sticky ? 1 : rng() % 4);
        for (auto& b : fetch) b = rng() % 18;  // past the block table = unbound
        for (auto& b : blocks) {
            b.valid = rng() % 8 != 0;
            b.address = (rng() % 4096) * 256;
            b.size = rng() % 3 == 0 ? (rng() % 8000) * 4 : (rng() % 64) * 16;
        }
        unidirect::assemble(fresh, regs, blocks, refs, fetch, 24, upload);
        unidirect::assemble_reuse(reused, zero, regs, blocks, refs, fetch, 24, upload);
        test::require(reused == fresh, "image differs at draw " + std::to_string(draw));
        // What the renderer does afterwards.
        if (rng() % 3 == 0) reused.resize(reused.size() + rng() % 2000, 0u);
        if (rng() % 2 == 0) reused.insert(reused.end(), {7u, 8u, 9u, 10u});
        if (rng() % 3 == 0 && reused.size() > fresh.size()) reused.back() = 0xDEADBEEFu;
        if (rng() % 97 == 0) {
            for (size_t i = 0; i < std::min<size_t>(16, reused.size()); ++i) reused[i] = 0xFFFFFFFFu;
            zero.reset();
        }
    }
    // Steady layout and shrinking / equal uploads: only the difference is cleared.
    zero.reset();
    reused.clear();
    const std::vector<uint32_t> fetch{0};
    blocks[0] = {};
    blocks[0].valid = true;
    blocks[0].size = 256;
    blocks[0].address = 4;
    unidirect::assemble_reuse(reused, zero, {}, blocks, {}, fetch, 0, upload);
    const uint64_t first = zero.cleared_words;
    for (int i = 0; i < 100; ++i)
        unidirect::assemble_reuse(reused, zero, {}, blocks, {}, fetch, 0, upload);
    test::require(zero.cleared_words == first, "steady draws clear nothing");
    blocks[0].size = 128;
    unidirect::assemble_reuse(reused, zero, {}, blocks, {}, fetch, 0, upload);
    test::require(zero.cleared_words == first + 32, "only the words the longer upload left");
    unidirect::assemble(fresh, {}, blocks, {}, fetch, 0, upload);
    test::require(reused == fresh, "steady image");
}

int main() {
    test_prof_phases_and_report();
    test_assemble_matches_legacy_with_reused_scratch();
    test_assemble_reuse_matches_assemble();
    test_stage_dedupe_and_push_shadow();
    test_index_memo();
    test_memo_digest_gives_the_same_key();
    return 0;
}
