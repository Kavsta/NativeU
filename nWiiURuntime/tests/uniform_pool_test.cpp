// nxL1A (2026-12-23): NWIIU_NX_UNIFORM_INPLACE pooled stage images (runtime/uniform_pool.h).
// Synthetic data only. The reference is the pre-nxL1A path: assemble() into one reused scratch,
// staged by stage_image(pool = nullptr) (compact copy / whole copy / StageDedupe).
#include "runtime/uniform_pool.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace {
using namespace nwii::runtime;

struct Slot {  // = WiiUGpu::UniformSlot
    uint32_t first{};
    uint32_t bytes{};
    uint32_t hole_at{};
    uint32_t hole_words{};
    uint32_t owner{unipool::kNone};
};

// What push_uniform hands the shim for a slot, as the full image the GPU reads
// (the hole is zero on the GPU side: sparse zero mode / zero ring).
std::vector<uint32_t> pushed(const unipool::Pool* pool, const std::vector<Slot>& slots,
                             const std::vector<uint32_t>& store, uint32_t slot) {
    const auto& u = slots[slot];
    const uint32_t* base = unipool::slot_data(pool, slots, store, slot);
    std::vector<uint32_t> out;
    if (u.hole_words == 0) {
        out.assign(base, base + u.bytes / 4);
        return out;
    }
    const uint32_t tail_words = u.bytes / 4 - u.hole_at - u.hole_words;
    const uint32_t* tail = unipool::tail_of(base, u.hole_at, u.hole_words, u.owner != unipool::kNone);
    out.assign(base, base + u.hole_at);
    out.resize(out.size() + u.hole_words, 0u);
    out.insert(out.end(), tail, tail + tail_words);
    return out;
}

struct Layout {
    std::vector<uint32_t> regs;
    std::array<Gx2UniformBlockState, 8> blocks{};
    std::vector<LatteUniformBlockRef> refs;
    std::vector<uint32_t> fetch;
};

Layout random_layout(std::mt19937& rng, uint32_t salt) {
    Layout l;
    l.regs.resize(rng() % 4 ? 1024 : (rng() % 32) * 4);
    for (auto& r : l.regs) r = rng() ^ salt;
    for (auto& b : l.blocks) {
        b.valid = rng() % 4 != 0;
        b.address = 0x10000000u + (rng() % 1024) * 64;
        b.size = (rng() % 6 == 0) ? 0u : (rng() % 8192) & ~3u;
    }
    l.refs.resize(rng() % 6);
    for (auto& r : l.refs) r = {static_cast<uint32_t>(rng() % 10), static_cast<uint32_t>(rng() % 300)};
    l.fetch.resize(rng() % 3);
    for (auto& f : l.fetch) f = rng() % 10;
    return l;
}

const auto kUpload = [](uint32_t address, std::span<uint32_t> out) {
    for (size_t i = 0; i < out.size(); ++i) out[i] = (address + uint32_t(i * 4)) * 2654435761u;
};

// One draw's image the way the renderer builds it: assemble (zfill on: assemble_reuse) + a suffix.
void build(std::vector<uint32_t>& out, unidirect::ZeroTails& zero, bool zfill, const Layout& l,
           uint32_t suffix) {
    if (zfill)
        unidirect::assemble_reuse(out, zero, l.regs, l.blocks, l.refs, l.fetch, 4, kUpload);
    else
        unidirect::assemble(out, l.regs, l.blocks, l.refs, l.fetch, 4, kUpload);
    out.insert(out.end(), {suffix, 0u, 0u, 0u});  // raster z-mode vec4 (appended after the image)
}

// Random model: per draw both stages are built and staged through the reference (own scratch,
// no pool) and the pooled path; every pushed image must be identical, and equal to assemble().
void run_model(uint32_t seed, bool zfill, bool sparse, size_t budget, bool expect_over_budget) {
    std::mt19937 rng(seed);
    unipool::Pool pool(budget);
    std::vector<Slot> ref_slots, pool_slots;
    std::vector<uint32_t> ref_store, pool_store;
    unidirect::StageDedupe ref_d[2], pool_d[2];
    std::vector<uint32_t> ref_scratch[2], own_scratch[2];
    unidirect::ZeroTails ref_zero[2], own_zero[2];
    uint64_t ref_saved = 0, pool_saved = 0;
    std::vector<std::pair<uint32_t, uint32_t>> staged;  // (ref slot, pool slot)
    std::vector<std::vector<uint32_t>> expect;
    Layout last[2];
    uint64_t adopted = 0, over = 0, draws = 0;
    const auto check_batch = [&] {
        for (size_t i = 0; i < staged.size(); ++i) {
            const auto a = pushed(nullptr, ref_slots, ref_store, staged[i].first);
            const auto b = pushed(&pool, pool_slots, pool_store, staged[i].second);
            test::require(a == expect[i], "reference push == assemble() image (seed " + std::to_string(seed) + ")");
            test::require(b == a, "pooled push == reference push (seed " + std::to_string(seed) + " draw " +
                                      std::to_string(i) + ")");
        }
        staged.clear();
        expect.clear();
        ref_slots.clear();
        pool_slots.clear();
        ref_store.clear();
        pool_store.clear();
        for (auto& d : ref_d) d.reset();
        for (auto& d : pool_d) d.reset();
        pool.recycle();
    };
    for (int n = 0; n < 1500; ++n) {
        for (int s = 0; s < 2; ++s) {
            // repeats (dedupe), small layout changes and fresh layouts
            const uint32_t r = rng() % 10;
            Layout l = (r < 3 && n > 0) ? last[s] : random_layout(rng, uint32_t(n * 2 + s));
            if (r == 3 && n > 0) { l = last[s]; l.regs[0] ^= 1u; }
            last[s] = l;
            const uint32_t suffix = rng() % 3;
            build(ref_scratch[s], ref_zero[s], zfill, l, suffix);
            unipool::Buf* b = pool.scratch(s);
            std::vector<uint32_t>& img = b ? b->words : own_scratch[s];
            build(img, b ? b->zero : own_zero[s], zfill, l, suffix);
            test::require(img == ref_scratch[s], "pooled buffer image == reference image");
            if (!b) ++over;
            if (rng() % 8 == 0) continue;  // draw skipped (pipeline pending): nothing staged
            const unidirect::Hole hole =
                sparse ? unidirect::fetch_hole(l.regs.size(), l.refs.size(), l.fetch, l.blocks, 64) : unidirect::Hole{};
            const uint32_t rs = unipool::stage_image<Slot>(nullptr, s, ref_scratch[s], hole, sparse, true, ref_d[s],
                                                           ref_slots, ref_store, ref_saved);
            const uint64_t before = pool.stats().adopted;
            const uint32_t ps = unipool::stage_image<Slot>(&pool, s, img, hole, sparse, true, pool_d[s], pool_slots,
                                                           pool_store, pool_saved);
            adopted += pool.stats().adopted - before;
            staged.push_back({rs, ps});
            expect.push_back(ref_scratch[s]);
            if (rng() % 16 == 0) {  // the same image staged a second time in one draw
                const uint32_t ps2 = unipool::stage_image<Slot>(&pool, s, img, hole, sparse, true, pool_d[s],
                                                                pool_slots, pool_store, pool_saved);
                const uint32_t rs2 = unipool::stage_image<Slot>(nullptr, s, ref_scratch[s], hole, sparse, true,
                                                                ref_d[s], ref_slots, ref_store, ref_saved);
                staged.push_back({rs2, ps2});
                expect.push_back(ref_scratch[s]);
            }
            ++draws;
        }
        if (rng() % 40 == 0) check_batch();  // batch flush
    }
    check_batch();
    test::require(ref_saved == pool_saved, "sparse saved bytes counted the same");
    test::require(expect_over_budget || adopted > draws / 2,
                  "most images are adopted (seed " + std::to_string(seed) + ": " + std::to_string(adopted) + " of " +
                      std::to_string(draws) + ", dedupe " + std::to_string(pool_d[0].hits + pool_d[1].hits) + ")");
    test::require(!expect_over_budget || adopted > 0, "some images adopted under a small budget");
    test::require((over > 0) == expect_over_budget, "over-budget fallback seen as expected");
}

void test_model() {
    run_model(1, true, true, size_t{64} << 20, false);
    run_model(2, false, true, size_t{64} << 20, false);
    run_model(3, true, false, size_t{64} << 20, false);
    run_model(4, false, false, size_t{64} << 20, false);
    run_model(5, true, true, size_t{256} << 10, true);  // small budget: copy path for the rest of a batch
}

void test_adopt_rules() {
    unipool::Pool pool;
    unipool::Buf* b = pool.scratch(0);
    test::require(b != nullptr && pool.scratch(0) == b, "an unadopted scratch is handed out again");
    b->words.assign(64, 7u);
    std::vector<uint32_t> other(64, 7u);
    test::require(pool.adopt(0, other) == unipool::kNone, "another vector is copied, not adopted");
    test::require(pool.adopt(0, std::span<const uint32_t>(b->words).first(32)) == unipool::kNone,
                  "a part of the scratch is not adopted");
    test::require(pool.adopt(1, b->words) == unipool::kNone, "the other stage's image is not adopted");
    const uint32_t own = pool.adopt(0, b->words);
    test::require(own == 0 && pool.owned_count() == 1, "the whole scratch is adopted");
    test::require(pool.adopt(0, b->words) == own, "staged twice in one draw: the same owner");
    unipool::Buf* c = pool.scratch(0);
    test::require(c != nullptr && c != b, "after adoption the stage gets a new buffer");
    test::require(pool.owned(own).words.data() == b->words.data(), "the owned image stays put");
    c->words.assign(8, 1u);
    test::require(pool.adopt(0, b->words) == unipool::kNone, "an older adopted image is not the scratch any more");
    test::require(pool.stats().adopted == 1, "one adoption counted");
}

void test_recycle_order_and_budget() {
    unipool::Pool pool;
    std::vector<unipool::Buf*> first;
    for (int i = 0; i < 6; ++i) {
        unipool::Buf* b = pool.scratch(i & 1);
        b->words.assign(16 + i, uint32_t(i));
        test::require(pool.adopt(i & 1, b->words) == uint32_t(i), "owners in adoption order");
        first.push_back(b);
    }
    pool.recycle();
    test::require(pool.owned_count() == 0, "recycle empties the batch");
    for (int i = 0; i < 6; ++i) {
        unipool::Buf* b = pool.scratch(i & 1);
        test::require(b == first[i], "draw k of the next batch gets the buffer of draw k");
        pool.adopt(i & 1, b->words);
    }
    unipool::Pool tiny(64);
    unipool::Buf* b = tiny.scratch(0);
    b->words.assign(64, 0u);
    tiny.adopt(0, b->words);
    test::require(tiny.bytes() >= 256, "adopted capacity counted");
    test::require(tiny.scratch(0) == nullptr && tiny.stats().over_budget == 1, "over budget with no free buffer");
    tiny.recycle();
    test::require(tiny.scratch(0) == b, "after recycle the free buffer is handed out again");
}

void test_tail_of() {
    const uint32_t img[10] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    test::require(unipool::tail_of(img, 2, 5, true) == img + 7, "whole image: tail after the hole");
    test::require(unipool::tail_of(img, 2, 5, false) == img + 2, "compact copy: tail right after the head");
}

void test_pool_off_is_old_staging() {
    // pool == nullptr: dedupe hit on a byte-equal image, sparse never a dedupe candidate.
    std::vector<Slot> slots;
    std::vector<uint32_t> store;
    unidirect::StageDedupe d;
    uint64_t saved = 0;
    std::vector<uint32_t> a(2048, 3u);
    for (size_t i = 1024; i < 2048; ++i) a[i] = 0;
    a[2047] = 9;
    const uint32_t s0 = unipool::stage_image<Slot>(nullptr, 0, a, {}, false, true, d, slots, store, saved);
    const uint32_t s1 = unipool::stage_image<Slot>(nullptr, 0, a, {}, false, true, d, slots, store, saved);
    test::require(s0 == s1 && d.hits == 1 && store.size() == 2048, "byte-equal image reuses the slot");
    const unidirect::Hole h{1024, 1020};
    const uint32_t s2 = unipool::stage_image<Slot>(nullptr, 0, a, h, true, true, d, slots, store, saved);
    test::require(s2 == 1 && store.size() == 2048 + 1028 && saved == 1020 * 4, "sparse stored compact");
    test::require(d.last == -1, "a sparse slot resets the dedupe");
    const uint32_t s3 = unipool::stage_image<Slot>(nullptr, 0, a, {}, false, false, d, slots, store, saved);
    test::require(s3 == 2 && d.hits == 1, "direct off: always stored whole");
}

}  // namespace

int main() {
    test_adopt_rules();
    test_recycle_order_and_budget();
    test_tail_of();
    test_pool_off_is_old_staging();
    test_model();
    return 0;
}
