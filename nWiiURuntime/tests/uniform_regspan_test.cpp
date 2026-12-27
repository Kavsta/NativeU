// nxregspan NWIIU_NX_UNIFORM_REGSPAN: register extents and span pushes, synthetic data.
#include "nx/uniform_hash.h"
#include "nx/uniform_zero_ring.h"
#include "runtime/draw_delta_state.h"
#include "runtime/execution_image.h"
#include "runtime/gx2_runtime.h"
#include "runtime/state_archive.h"
#include "runtime/uniform_direct.h"
#include "runtime/uniform_pool.h"
#include "runtime/uniform_regspan.h"
#include "test_support.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {
using namespace nwii::runtime;
namespace zring = nwii::nx::zring;
namespace uhash = nwii::nx::uhash;

constexpr uint32_t kBank = regspan::kBankWords;

// (a) A span push into a zero slot equals the old sparse / plain push byte for byte and writes no register word
// past the extent.
void test_spans_equal_old_push() {
    std::mt19937 rng(1);
    int sparse_rounds = 0, whole_rounds = 0;
    for (int round = 0; round < 5000; ++round) {
        const uint32_t written = round == 0 ? 17 : rng() % (kBank + 1);
        const uint32_t e = regspan::extent(written);
        const uint32_t mid = (1 + rng() % 8) * 4;
        const bool holed = rng() % 2;
        const uint32_t hole_words = holed ? (64 + rng() % 512) * 4 : 0;
        const uint32_t tail_words = (rng() % 6) * 4;
        std::vector<uint32_t> image(kBank + mid + hole_words + tail_words, 0u);
        for (uint32_t i = 0; i < written; ++i) image[i] = rng() | 1u;
        for (uint32_t i = kBank; i < kBank + mid; ++i) image[i] = rng();
        for (uint32_t i = kBank + mid + hole_words; i < image.size(); ++i) image[i] = rng();
        const uint32_t hole_at = holed ? kBank + mid : 0;
        const uint32_t bytes = static_cast<uint32_t>(image.size() * 4);
        const uint32_t size = (std::max(bytes, 16u) + 255u) & ~255u;

        const bool whole = !holed || rng() % 2;
        std::vector<uint32_t> compact;
        if (!whole) unidirect::append_compact(compact, image, {hole_at, hole_words});
        const uint32_t* base = whole ? image.data() : compact.data();

        std::vector<uint8_t> ref(size, 0), got(size, 0);
        zring::Dirty dref, dgot;
        if (holed) {
            const auto l = uhash::sparse_layout(hole_at * 4, hole_words * 4, unipool::tail_of(base, hole_at, hole_words, whole),
                                                tail_words * 4, true, false);
            zring::write_sparse(ref.data(), 0, 0, l, base, hole_at * 4, unipool::tail_of(base, hole_at, hole_words, whole),
                                l.tail_len ? l.tail_at + l.tail_len : hole_at * 4, size, true, &dref);
            ++sparse_rounds;
        } else {
            zring::write_plain(ref.data(), 0, 0, base, bytes, size, true, &dref);
        }
        regspan::Piece p[regspan::kMaxPieces];
        const int n = regspan::make_pieces(base, bytes, hole_at, hole_words, whole, e, p);
        test::require(n >= 0, "a full image has pieces");
        zring::write_pieces(got.data(), 0, 0, p, n, &dgot);
        test::require(got == ref, "span push == old push, round " + std::to_string(round));
        uint64_t reg_bytes = 0;
        for (int i = 0; i < n; ++i)
            if (p[i].offset < kBank * 4) reg_bytes += p[i].bytes;
        test::require(reg_bytes == uint64_t{e} * 4, "only [0, extent) of the bank is written");
        std::vector<uint8_t> dirty_cover(size, 0);
        dgot.clear(1, [&](uint32_t, uint32_t off, uint32_t len) { std::memset(dirty_cover.data() + off, 1, len); });
        for (uint32_t i = 0; i < size; ++i)
            test::require(dirty_cover[i] || got[i] == 0, "every written byte is recorded for the re-zero");
        std::vector<uint32_t> back;
        regspan::compose(p, n, bytes, back);
        test::require(back == image, "compose == image");
        test::require(zring::slot_matches(got.data(), image.data(), bytes, size), "slot_matches the image");
        if (whole) ++whole_rounds;
        if (e >= 4 && written > e - 4) {  // control: an extent one vec4 short loses bytes
            const int ns = regspan::make_pieces(base, bytes, hole_at, hole_words, whole,
                                                regspan::extent(written, true), p);
            std::vector<uint8_t> bad(size, 0);
            zring::Dirty d2;
            zring::write_pieces(bad.data(), 0, 0, p, ns, &d2);
            test::require(!zring::slot_matches(bad.data(), image.data(), bytes, size), "control: short extent is seen");
        }
        if (round == 0) test::require(e == 20 && reg_bytes == 80, "extent 17 words writes 20 register words (whole vec4)");
    }
    test::require(sparse_rounds > 1000 && whole_rounds > 1000, "both layouts covered");
    regspan::Piece p[regspan::kMaxPieces];
    std::vector<uint32_t> small(16, 1);
    test::require(regspan::make_pieces(small.data(), 64, 0, 0, true, 4, p) == -1, "no register bank: old path");
}

// (b) A reused buffer under growing and shrinking extents holds the image assemble() builds.
void test_assemble_extents() {
    std::mt19937 rng(2);
    std::vector<uint32_t> scratch, fresh, control;
    unidirect::ZeroTails zero, control_zero;
    bool control_seen = false;
    std::array<Gx2UniformBlockState, 16> blocks{};
    const auto upload = [](uint32_t a, std::span<uint32_t> w) {
        for (size_t i = 0; i < w.size(); ++i) w[i] = a + static_cast<uint32_t>(i);
    };
    for (int round = 0; round < 4000; ++round) {
        std::vector<uint32_t> regs(kBank, 0u);
        const uint32_t written = rng() % (kBank + 1);
        for (uint32_t i = 0; i < written; ++i) regs[i] = rng() | 1u;
        for (auto& b : blocks) b = {rng() % 2 == 0, 0x1000u + (rng() % 64) * 64, (rng() % 8) * 64};
        std::vector<LatteUniformBlockRef> refs(rng() % 3);
        for (auto& r : refs) r = {static_cast<uint32_t>(rng() % 18), static_cast<uint32_t>(rng() % 60)};
        std::vector<uint32_t> fetch(rng() % 3);
        for (auto& f : fetch) f = rng() % 16;
        unidirect::assemble(fresh, regs, blocks, refs, fetch, 8, upload);
        if (rng() % 50 == 0) {  // a caller wrote inside the image (window rect) and told the state
            if (scratch.size() >= kBank) scratch[kBank - 1] = 0xDEADBEEF;
            zero.reset();
        }
        // some assemblies of the same buffer are full ones (the word's callers may mix)
        const size_t e = rng() % 8 == 0 ? SIZE_MAX : regspan::extent(written);
        unidirect::assemble_reuse(scratch, zero, regs, blocks, refs, fetch, 8, upload, e);
        test::require(scratch == fresh, "regspan image == assemble(), round " + std::to_string(round));
        scratch.resize(scratch.size() + rng() % 8, 7u);  // appended suffix
        control_zero.reg_dirty = 0;  // control: never clear the stale registers
        unidirect::assemble_reuse(control, control_zero, regs, blocks, refs, fetch, 8, upload, regspan::extent(written));
        control_seen |= control != fresh;
    }
    test::require(control_seen, "control: a skipped clear leaves a stale tail");
}

// (c) No bank writer leaves a non-zero word at or past the mark.
void require_marks(const Gx2UniformBanks& b, const char* what) {
    for (uint32_t i = b.vertex_words(); i < kBank; ++i) test::require(b.vertex()[i] == 0, what);
    for (uint32_t i = b.pixel_words(); i < kBank; ++i) test::require(b.pixel()[i] == 0, what);
}
void test_bank_invariant() {
    GuestMemory memory;
    memory.map(0x10000000, 0x2000, {true, true, false});
    std::mt19937 rng(3);
    for (uint32_t i = 0; i < 1024; ++i) memory.write32(0x10000000 + i * 4, rng() | 1u, 0);
    auto src = std::make_unique<Gx2State>();
    auto copy = std::make_unique<Gx2State>();
    auto dec = std::make_unique<Gx2State>();
    auto enc = std::make_unique<dstate::StateEncoder>(dstate::state_plan());
    dstate::StateDelta d;
    dstate::StateRefs refs;
    for (int round = 0; round < 600; ++round) {
        if (rng() % 40 == 0) src->uniforms = Gx2UniformBanks{};
        const uint32_t count = rng() % 48;
        const uint32_t offset = rng() % (rng() % 4 == 0 ? 1024 - count : 128);
        src->uniforms.set(rng() % 2 != 0, memory, offset, count, 0x10000000 + (rng() % 64) * 4, 0);
        require_marks(src->uniforms, "set");
        copy->uniforms = src->uniforms;  // NWIIU_GX2_COMPACT_UNIFORMS=1
        require_marks(copy->uniforms, "compact copy");
        test::require(copy->uniforms == src->uniforms, "copy equal");
        state::Archive w;
        w.io(src->uniforms);
        state::Archive r(w.buffer());
        Gx2UniformBanks loaded;
        r.io(loaded);
        require_marks(loaded, "save state");
        test::require(loaded == src->uniforms && loaded.vertex_words() == src->uniforms.vertex_words(), "loaded equal");
        dstate::encode_state(*enc, *src, d, refs);
        dstate::apply_state(*dec, d, refs);
        require_marks(dec->uniforms, "delta codec");
        test::require(dec->uniforms.vertex_words() == src->uniforms.vertex_words() &&
                          dec->uniforms.pixel_words() == src->uniforms.pixel_words(),
                      "delta codec carries the marks");
    }
}

void test_parse_and_refusal() {
    using regspan::Mode;
    test::require(regspan::parse_mode(nullptr) == Mode::Off && regspan::parse_mode("") == Mode::Off &&
                      regspan::parse_mode("0") == Mode::Off && regspan::parse_mode("profile") == Mode::Profile &&
                      regspan::parse_mode("verify") == Mode::Verify && regspan::parse_mode("1") == Mode::On,
                  "parse");
    ::setenv("NWIIU_NX_UNIFORM_ZERO_RING", "1", 1);
    ::unsetenv("NWIIU_NX_UNIFORM_TRIM");
    test::require(regspan::refusal(true, 2) == nullptr, "runs");
    test::require(regspan::refusal(false, 2) != nullptr && regspan::refusal(true, 0) != nullptr, "needs direct + batch");
    ::setenv("NWIIU_NX_UNIFORM_TRIM", "1", 1);
    test::require(regspan::refusal(true, 2) != nullptr, "refused with trim");
    ::unsetenv("NWIIU_NX_UNIFORM_TRIM");
    ::unsetenv("NWIIU_NX_UNIFORM_ZERO_RING");
    test::require(regspan::refusal(true, 2) != nullptr, "needs the zero ring");
    regspan::Census c;
    c.add(0, 40), c.add(1, 512);
    test::require(c.go(), "go at half the bank");
    c.add(1, 516);
    test::require(!c.go(), "no go past half");
}
}  // namespace

int main() {
    ::setenv("NWIIU_GX2_COMPACT_UNIFORMS", "1", 1);
    test_spans_equal_old_push();
    test_assemble_extents();
    test_bank_invariant();
    test_parse_and_refusal();
    std::puts("uniform_regspan_test: ok");
}
