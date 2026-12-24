// nxL1 (nxgen kind "shader"): drawprep::ShaderMemo keyed by write generation,
// on synthetic shader objects. Checks: off = the old memo; fast reads no
// program word for an unchanged program; a notified program write and an
// un-notified descriptor rewrite are both picked up; the command epoch rule;
// fetch shaders stay on the old path; a random model against the old memo and
// the uncached hash; an un-notified program write is the negative control
// (stale in fast, counted and corrected in verify).
#undef NDEBUG
#include "runtime/gx2_draw_prep.h"
#include "runtime/async_render.h"
#include "runtime/write_gen.h"
#include "test_support.h"

#include <cstdint>
#include <cstdio>
#include <memory>
#include <random>
#include <span>
#include <vector>

namespace {
using namespace nwii::runtime;
using namespace nwii::runtime::drawprep;

// Big-endian guest RAM. `spans` offers the bulk shader view (NWIIU_SHADER_SPANS).
struct Mem {
    std::vector<uint8_t> ram = std::vector<uint8_t>(1u << 20);
    bool spans{};
    mutable uint64_t reads{}, program_reads{}, byte_reads{};
    void read_bytes(uint32_t a, std::span<uint8_t> out, uint32_t) const {
        ++byte_reads;
        std::copy_n(ram.begin() + a, out.size(), out.begin());
    }
    // nxF3a: live spans (RenderMemory::live_span); [refuse_lo, refuse_hi) stands
    // for a captured piece / a page that is not fast-readable.
    bool live{};
    uint32_t refuse_lo{}, refuse_hi{};
    const uint8_t* live_span(uint32_t a, uint64_t n) const {
        if (!live || n == 0 || a + n > ram.size() || (a < refuse_hi && a + n > refuse_lo)) return nullptr;
        return ram.data() + a;
    }
    uint32_t prog_lo{0x40000}, prog_hi{0x100000};
    uint32_t read32(uint32_t a, uint32_t) const {
        ++reads;
        if (a >= prog_lo && a < prog_hi) ++program_reads;
        return (uint32_t{ram[a]} << 24) | (uint32_t{ram[a + 1]} << 16) | (uint32_t{ram[a + 2]} << 8) | ram[a + 3];
    }
    void write32(uint32_t a, uint32_t v) {
        ram[a] = uint8_t(v >> 24), ram[a + 1] = uint8_t(v >> 16), ram[a + 2] = uint8_t(v >> 8), ram[a + 3] = uint8_t(v);
    }
    const uint8_t* shader_bytes(uint32_t a, uint64_t n) const {
        if (!spans || a + n > ram.size()) return nullptr;
        if (a >= prog_lo && a < prog_hi) program_reads += n / 4;  // a bulk read is still a read
        return ram.data() + a;
    }
};

struct Scene {
    Mem mem;
    std::mt19937 rng;
    explicit Scene(uint32_t seed, bool spans = false) : rng(seed) { mem.spans = spans; }
    // descriptor at `d` -> program of `bytes` at `data`, random content
    void setup(uint32_t d, const ShaderLayout& l, uint32_t data, uint32_t bytes) {
        for (uint32_t i = 0; i < l.regs_bytes; i += 4) mem.write32(d + i, rng());
        mem.write32(d + l.size_offset, bytes);
        mem.write32(d + l.data_offset, data);
        for (uint32_t i = 0; i < bytes; i += 4) mem.write32(data + i, rng());
    }
};

constexpr ShaderTriple kT{0x1000, 0x2000, 0x3000};
constexpr uint32_t kVsData = 0x40000, kPsData = 0x50000, kFsData = 0x60000;
constexpr uint32_t kVsBytes = 0x1800, kPsBytes = 0x900, kFsBytes = 0x40;

void standard(Scene& s) {
    s.setup(kT.vs, vs_layout, kVsData, kVsBytes);
    s.setup(kT.ps, ps_layout, kPsData, kPsBytes);
    s.setup(kT.fs, fs_layout, kFsData, kFsBytes);
}

void test_kind_name() {
    test::require(wgen::parse_kinds("all", 0) == wgen::kAllKinds &&
                      (wgen::kAllKinds & wgen::bit(wgen::kShader)) == 0,
                  "\"all\" does not turn the shader kind on");
    test::require(wgen::parse_kinds("all,shader", 0) == (wgen::kAllKinds | wgen::bit(wgen::kShader)),
                  "all,shader");
    test::require(wgen::parse_kinds("shader", 0) == wgen::bit(wgen::kShader), "shader alone");
    test::require((wgen::kDefaultFastKinds & wgen::bit(wgen::kShader)) == 0, "not a fast default");
    const auto c = wgen::parse("1", nullptr, nullptr, nullptr, nullptr);
    test::require(!c.has(wgen::kShader), "NWIIU_NX_GEN=1 alone leaves the shader kind off");
}

void test_off_is_old(bool spans) {
    Scene s(1, spans);
    standard(s);
    ShaderMemo a, b;
    wgen::Map map;
    wgen::KindCounters counters;
    b.set_gen(&map, false, false, &counters);  // neither fast nor verify = off
    for (uint64_t swap = 1; swap < 6; ++swap)
        for (int i = 0; i < 4; ++i) {
            const uint64_t x = a.resolve(s.mem, kT, swap);
            test::require(b.resolve(s.mem, kT, swap) == x && x == shader_combined_hash(s.mem, kT), "off == old");
        }
    test::require(a.stats().rehashes == b.stats().rehashes && a.stats().hits == b.stats().hits &&
                      counters.reuse[wgen::kShader] == 0 && counters.fresh[wgen::kShader] == 0,
                  "off: same work, no counters");
}

void test_fast_reads_no_program(bool spans) {
    Scene s(2, spans);
    standard(s);
    wgen::Map map;
    wgen::KindCounters counters;
    ShaderMemo memo;
    memo.set_gen(&map, true, false, &counters);
    const uint64_t ref = shader_combined_hash(s.mem, kT);
    test::require(memo.resolve(s.mem, kT, 1) == ref, "first draw = uncached hash");
    test::require(memo.stats().rehashes == 3 && counters.fresh[wgen::kShader] == 2, "3 hashes, vs + ps fresh");
    // the fetch program (old path) is read every draw / swap; vs + ps programs never again
    s.mem.prog_hi = kFsData;
    s.mem.program_reads = 0;
    const uint64_t reads0 = s.mem.reads;
    for (uint64_t swap = 1; swap < 40; ++swap)
        for (int i = 0; i < 5; ++i) test::require(memo.resolve(s.mem, kT, swap) == ref, "reuse = same hash");
    test::require(s.mem.program_reads == 0, "unchanged vs / ps programs are never read again");
    test::require(memo.stats().rehashes == 3 + 38, "only the fetch shader is hashed once per swap");
    test::require(counters.reuse[wgen::kShader] == 2 * 39 * 5 && counters.bad[wgen::kShader] == 0, "reuse counted");
    if (spans) test::require(s.mem.reads - reads0 < 39 * 5 * 2 + 38 * 4, "spans: no descriptor word reads either");
    s.mem.prog_hi = 0x100000;

    // a notified program write (unsampled word) is picked up at once, even inside the swap
    s.mem.write32(kVsData + 12, 0x11111111);
    map.bump(kVsData + 12, 4, wgen::kSrcDcFlush);
    const uint64_t ref2 = shader_combined_hash(s.mem, kT);
    test::require(ref2 != ref && memo.resolve(s.mem, kT, 40) == ref2 && memo.resolve(s.mem, kT, 40) == ref2,
                  "notified program write -> new hash");
    // descriptor rewritten with no notification: register word, then a new program pointer
    s.mem.write32(kT.ps + 0x20, 0xDEADBEEF);
    const uint64_t ref3 = shader_combined_hash(s.mem, kT);
    test::require(ref3 != ref2 && memo.resolve(s.mem, kT, 41) == ref3, "descriptor register word compared");
    s.setup(0x9000, ps_layout, 0x70000, 0x400);  // another shader's bytes
    s.mem.write32(kT.ps + ps_layout.data_offset, 0x70000);
    s.mem.write32(kT.ps + ps_layout.size_offset, 0x400);
    const uint64_t ref4 = shader_combined_hash(s.mem, kT);
    test::require(ref4 != ref3 && memo.resolve(s.mem, kT, 42) == ref4 && memo.resolve(s.mem, kT, 43) == ref4,
                  "descriptor re-pointed at another program");
    // GX2Invalidate shader mode still drops entries
    memo.invalidate_all();
    test::require(memo.size() == 0 && memo.resolve(s.mem, kT, 43) == ref4, "invalidate_all");
}

void test_epoch() {
    Scene s(3);
    standard(s);
    wgen::Map map;
    wgen::KindCounters counters;
    ShaderMemo memo;
    memo.set_gen(&map, true, false, &counters);
    // the program was bumped after this command was captured: its bytes are not known for it
    map.bump(kVsData, kVsBytes, wgen::kSrcDcFlush);
    memo.set_gen_epoch(map.now() - 1);
    const uint64_t ref = shader_combined_hash(s.mem, kT);
    for (uint64_t swap = 1; swap < 4; ++swap)
        for (int i = 0; i < 3; ++i) test::require(memo.resolve(s.mem, kT, swap) == ref, "unknown: old path");
    // ps is known (never bumped) and reused; vs falls back every time: 1 hash per swap like the old memo
    test::require(memo.stats().rehashes == 3 + 2 * 2, "unknown generation = old once-per-swap work");
    const uint64_t reuse0 = counters.reuse[wgen::kShader];
    memo.set_gen_epoch(map.now());  // a command captured after the bump
    test::require(memo.resolve(s.mem, kT, 4) == ref, "known again");  // vs hashed + labelled here
    s.mem.prog_hi = kFsData;
    s.mem.program_reads = 0;
    test::require(memo.resolve(s.mem, kT, 5) == ref && s.mem.program_reads == 0 &&
                      counters.reuse[wgen::kShader] > reuse0,
                  "later command reuses");
    // sync mode default epoch (~0u): everything is known
    ShaderMemo sync;
    sync.set_gen(&map, true, false, &counters);
    sync.resolve(s.mem, kT, 1);
    s.mem.program_reads = 0;
    test::require(sync.resolve(s.mem, kT, 2) == ref && s.mem.program_reads == 0, "sync mode reuses");
}

void test_fetch_shader_old_path() {
    Scene s(4);
    standard(s);
    wgen::Map map;
    wgen::KindCounters counters;
    ShaderMemo memo, old;
    memo.set_gen(&map, true, false, &counters);
    memo.resolve(s.mem, kT, 1);
    old.resolve(s.mem, kT, 1);
    // GX2InitFetchShaderEx-style rewrite: scalar host writes, nothing bumped
    for (uint32_t i = 0; i < kFsBytes; i += 4) s.mem.write32(kFsData + i, 0xF00D0000u + i);
    test::require(memo.resolve(s.mem, kT, 2) == shader_combined_hash(s.mem, kT) &&
                      memo.resolve(s.mem, kT, 2) == old.resolve(s.mem, kT, 2),
                  "fetch program rewritten without a bump: seen like before");
}

void test_verify_negative_control() {
    Scene s(5);
    standard(s);
    wgen::Map map;
    {
        wgen::KindCounters counters;
        ShaderMemo fast;
        fast.set_gen(&map, true, false, &counters);
        const uint64_t h0 = fast.resolve(s.mem, kT, 1);
        s.mem.write32(kVsData + 12, 0x22222222);  // unsampled word, NOT notified: breaks the contract
        test::require(fast.resolve(s.mem, kT, 2) == h0 && h0 != shader_combined_hash(s.mem, kT),
                      "negative control: an un-notified program write is stale in fast mode");
        s.mem.write32(kVsData + 12, 0x33333333);
    }
    for (const bool fast_too : {false, true}) {
        wgen::KindCounters counters;
        ShaderMemo v;
        v.set_gen(&map, fast_too, true, &counters);
        v.resolve(s.mem, kT, 1);
        test::require(v.resolve(s.mem, kT, 1) == shader_combined_hash(s.mem, kT) &&
                          counters.checked[wgen::kShader] == 2 && counters.bad[wgen::kShader] == 0,
                      "verify: every reuse checked, none bad");
        s.mem.write32(kVsData + 12, 0x44444444u + fast_too);  // un-notified
        test::require(v.resolve(s.mem, kT, 2) == shader_combined_hash(s.mem, kT) &&
                          counters.bad[wgen::kShader] == 1,
                      "verify: the un-notified write is counted and the fresh hash returned");
        test::require(v.resolve(s.mem, kT, 2) == shader_combined_hash(s.mem, kT) &&
                          counters.bad[wgen::kShader] == 1,
                      "verify: relabelled after the mismatch");
    }
}

// Random model. Two memos on the same RAM: `old` (kind off) and `gen` (fast).
// strict = guest writes land only between swaps and are notified (what a
// title does): gen == old == uncached for every draw.
// loose = notified writes also inside a swap. There the old memo's guarantee
// is only "a hash of the program as it was at some point of the current swap"
// (a fingerprint hit serves the hash taken earlier in the swap), so gen is
// held to the same guarantee: each component hash is one the component had
// since the swap began.
void test_random_model(bool strict, bool spans) {
    for (uint32_t seed = 0; seed < 40; ++seed) {
        Scene s(1000 + seed, spans);
        std::mt19937 rng(77 + seed);
        constexpr uint32_t kShaders = 6;
        const auto vs = [](uint32_t i) { return 0x1000 + i * 0x100; };
        const auto ps = [](uint32_t i) { return 0x2000 + i * 0x100; };
        const auto fs = [](uint32_t i) { return 0x3000 + i * 0x100; };
        const auto vsd = [](uint32_t i) { return 0x40000 + i * 0x3000; };  // shares 4 KiB pages with nothing
        const auto psd = [](uint32_t i) { return 0x80000 + i * 0x0C00; };  // pages shared between programs
        const auto fsd = [](uint32_t i) { return 0xC0000 + i * 0x100; };
        for (uint32_t i = 0; i < kShaders; ++i) {
            s.setup(vs(i), vs_layout, vsd(i), 0x400 + i * 0x230 * 4);
            s.setup(ps(i), ps_layout, psd(i), 0x200 + i * 0x60 * 4);
            s.setup(fs(i), fs_layout, fsd(i), 0x20 + i * 8);
        }
        wgen::Map map;
        wgen::KindCounters counters;
        ShaderMemo old, gen;
        gen.set_gen(&map, true, false, &counters);
        uint64_t swap = 1;
        // component hashes seen since the swap began: [stage][shader]
        std::vector<uint64_t> seen[3][kShaders];
        const auto note = [&](bool fresh_swap) {
            for (uint32_t i = 0; i < kShaders; ++i) {
                const uint64_t now[3] = {shader_component_hash(s.mem, vs(i), vs_layout),
                                         shader_component_hash(s.mem, ps(i), ps_layout),
                                         shader_component_hash(s.mem, fs(i), fs_layout)};
                for (int k = 0; k < 3; ++k) {
                    if (fresh_swap) seen[k][i].clear();
                    seen[k][i].push_back(now[k]);
                }
            }
        };
        note(true);
        const auto mutate = [&] {
            const uint32_t i = rng() % kShaders;
            switch (rng() % 6) {
            case 0: {  // program word, notified by range
                const uint32_t size = s.mem.read32(vs(i) + vs_layout.size_offset, 0);
                const uint32_t at = vsd(i) + (rng() % (size / 4)) * 4;
                s.mem.write32(at, rng());
                map.bump(at, 4, wgen::kSrcDcFlush);
                break;
            }
            case 1: {  // pixel program reloaded, notified by GX2Invalidate (shader mode, range)
                for (uint32_t k = 0; k < 0x200 + i * 0x60 * 4; k += 4) s.mem.write32(psd(i) + k, rng());
                map.invalidate(wgen::kInvCpu | wgen::kInvShader, psd(i), 0x200 + i * 0x60 * 4);
                old.invalidate_range(psd(i), psd(i) + 0x200 + i * 0x60 * 4);
                gen.invalidate_range(psd(i), psd(i) + 0x200 + i * 0x60 * 4);
                break;
            }
            case 2:  // descriptor register word: plain store, no notification
                s.mem.write32(vs(i) + (rng() % (vs_layout.regs_bytes / 4)) * 4, rng());
                break;
            case 3: {  // descriptor re-pointed at another shader's program, no notification
                const uint32_t j = rng() % kShaders;
                s.mem.write32(ps(i) + ps_layout.data_offset, psd(j));
                s.mem.write32(ps(i) + ps_layout.size_offset, 0x200 + j * 0x60 * 4);
                break;
            }
            case 4:  // fetch program rebuilt by the HLE: scalar writes, no notification
                s.mem.write32(fsd(i) + (rng() % 8) * 4, rng());
                break;
            default:  // a neighbour's flush on a descriptor page (bumps, changes nothing)
                map.bump(vs(i), 0x40, wgen::kSrcMemWrite);
                break;
            }
        };
        uint64_t draws = 0;
        for (int step = 0; step < 1500; ++step) {
            const uint32_t op = rng() % 100;
            if (op < 6) {
                ++swap;
                for (uint32_t n = rng() % 4; n != 0; --n) mutate();  // between swaps
                note(true);
            } else if (!strict && op < 10) {
                mutate();  // inside a swap
                note(false);
            } else {
                // every 7th command was captured before the newest bump
                gen.set_gen_epoch(rng() % 7 == 0 && map.now() != 0 ? map.now() - 1 : ~0u);
                const uint32_t iv = rng() % kShaders, ip = rng() % kShaders, ifs = rng() % kShaders;
                const ShaderTriple t{vs(iv), ps(ip), fs(ifs)};
                const uint64_t a = old.resolve(s.mem, t, swap);
                const uint64_t b = gen.resolve(s.mem, t, swap);
                ++draws;
                if (strict) {
                    test::require(b == a && b == shader_combined_hash(s.mem, t),
                                  "strict model: gen == old == uncached");
                    continue;
                }
                const auto within = [&](uint64_t h) {
                    for (const uint64_t v : seen[0][iv])
                        for (const uint64_t p : seen[1][ip])
                            for (const uint64_t f : seen[2][ifs])
                                if (combine_shader_hashes(v, p, f) == h) return true;
                    return false;
                };
                test::require(within(a), "loose model: the old memo serves a hash of this swap");
                test::require(within(b), "loose model: gen serves a hash of this swap");
            }
        }
        test::require(draws > 1000 && counters.reuse[wgen::kShader] > draws / 2, "the model reuses");
        test::require(gen.stats().rehashes < old.stats().rehashes, "fewer full hashes than the old memo");
    }
}

// nxF3a NWIIU_NX_SHADER_BULK: word on == word off on every draw of the random
// model (notified and un-notified writes), with and without the gen kind.
void test_bulk_random(bool with_gen, bool strict) {
    for (uint32_t seed = 0; seed < 30; ++seed) {
        Scene s(3000 + seed);
        s.mem.live = true;
        std::mt19937 rng(11 + seed);
        constexpr uint32_t kShaders = 6;
        const auto vs = [](uint32_t i) { return 0x1000 + i * 0x100; };
        const auto ps = [](uint32_t i) { return 0x2000 + i * 0x100; };
        const auto fs = [](uint32_t i) { return 0x3000 + i * 0x100; };
        const auto vsd = [](uint32_t i) { return 0x40000 + i * 0x3000; };
        const auto psd = [](uint32_t i) { return 0x80000 + i * 0x0C00; };
        const auto fsd = [](uint32_t i) { return 0xC0000 + i * 0x800; };
        for (uint32_t i = 0; i < kShaders; ++i) {
            s.setup(vs(i), vs_layout, vsd(i), 0x400 + i * 0x230 * 4);
            s.setup(ps(i), ps_layout, psd(i), 0x200 + i * 0x60 * 4);
            // the last fetch program is above the cap (word path)
            s.setup(fs(i), fs_layout, fsd(i), i + 1 == kShaders ? 0x600 : 0x20 + i * 8);
        }
        wgen::Map map;
        wgen::KindCounters co, cb;
        ShaderMemo off, on;
        if (with_gen) {
            off.set_gen(&map, true, false, &co);
            on.set_gen(&map, true, false, &cb);
        }
        on.set_bulk(true);
        uint64_t swap = 1;
        for (int step = 0; step < 1500; ++step) {
            const uint32_t op = rng() % 100;
            const uint32_t i = rng() % kShaders;
            if (op < 6) {
                ++swap;
                switch (rng() % 4) {
                case 0: {
                    const uint32_t at = vsd(i) + (rng() % 0x100) * 4;
                    s.mem.write32(at, rng());
                    map.bump(at, 4, wgen::kSrcDcFlush);
                    break;
                }
                case 1: s.mem.write32(vs(i) + (rng() % (vs_layout.regs_bytes / 4)) * 4, rng()); break;
                case 2: s.mem.write32(fsd(i) + (rng() % 8) * 4, rng()); break;
                default: s.mem.write32(fs(i) + fs_layout.data_offset, fsd(rng() % kShaders)); break;
                }
            } else {
                if (!strict && op < 12) s.mem.write32(fsd(i) + (rng() % 8) * 4, rng());  // inside a swap
                if (op >= 90) {  // some range refuses a span for a while
                    const uint32_t at = op & 1 ? fsd(i) + 4 : vs(i) + 8;
                    s.mem.refuse_lo = at, s.mem.refuse_hi = at + 4;
                } else if (op >= 80) {
                    s.mem.refuse_lo = s.mem.refuse_hi = 0;
                }
                const ShaderTriple t{vs(i), ps(rng() % kShaders), fs(rng() % kShaders)};
                const uint64_t a = off.resolve(s.mem, t, swap);
                const uint64_t b = on.resolve(s.mem, t, swap);
                // vs / ps change only between swaps, so the current bytes are the
                // answer on every draw; inside a swap (loose) the byte memo is
                // exact, only its word-path fallbacks (over the cap, refused
                // span) keep the old once-per-swap guarantee
                const bool word_path = t.fs == fs(kShaders - 1) || s.mem.refuse_hi != 0;
                if (strict || !word_path) test::require(b == shader_combined_hash(s.mem, t), "bulk on == uncached");
                if (strict) test::require(a == b, "bulk on == off");
            }
        }
        test::require(on.fetch_hits() > on.fetch_fresh() && off.fetch_hits() == 0 && off.fetch_fresh() == 0,
                      "the byte memo reuses, and only with the word");
    }
}

void test_bulk_fetch_and_fallbacks() {
    Scene s(8);
    standard(s);
    s.mem.live = true;
    ShaderMemo memo;
    memo.set_bulk(true);
    const uint64_t ref = shader_combined_hash(s.mem, kT);
    test::require(memo.resolve(s.mem, kT, 1) == ref && memo.fetch_fresh() == 1 && memo.fetch_hits() == 0, "fill");
    s.mem.reads = 0, s.mem.prog_lo = kFsData, s.mem.program_reads = 0;
    test::require(memo.resolve(s.mem, kT, 1) == ref && memo.fetch_hits() == 1 && s.mem.program_reads == 0,
                  "same bytes: no fetch word read");
    // a fetch program byte flip (unsampled word, no notification) is seen on the next draw
    s.mem.ram[kFsData + 9] ^= 1;
    const uint64_t flipped = shader_combined_hash(s.mem, kT);
    test::require(flipped != ref && memo.resolve(s.mem, kT, 1) == flipped && memo.fetch_fresh() == 2, "byte flip");
    test::require(memo.resolve(s.mem, kT, 1) == flipped && memo.fetch_hits() == 2, "copy refreshed by the re-hash");
    // span refused (captured piece / unreadable page): the word path, same hash
    for (const uint32_t at : {uint32_t{kT.fs + 8}, kFsData + 4}) {
        s.mem.refuse_lo = at, s.mem.refuse_hi = at + 4;
        const uint64_t hits = memo.fetch_hits(), fresh = memo.fetch_fresh();
        s.mem.ram[kFsData + 13] ^= 1;
        test::require(memo.resolve(s.mem, kT, 2) == shader_combined_hash(s.mem, kT) && memo.fetch_hits() == hits &&
                          memo.fetch_fresh() == fresh,
                      "refused span: word path");
        s.mem.refuse_lo = s.mem.refuse_hi = 0;
        s.mem.ram[kFsData + 13] ^= 1;
        test::require(memo.resolve(s.mem, kT, 2) == shader_combined_hash(s.mem, kT), "back on the byte path");
    }
    // program over the cap: word path
    s.setup(kT.fs, fs_layout, kFsData, ShaderMemo::kFetchProgramCap + 4);
    const uint64_t fresh = memo.fetch_fresh();
    test::require(memo.resolve(s.mem, kT, 3) == shader_combined_hash(s.mem, kT) && memo.fetch_fresh() == fresh,
                  "over the cap: word path");
    s.setup(kT.fs, fs_layout, kFsData, ShaderMemo::kFetchProgramCap);
    test::require(memo.resolve(s.mem, kT, 3) == shader_combined_hash(s.mem, kT) && memo.fetch_fresh() == fresh + 1,
                  "at the cap: byte memo");
    // invalidate drops byte entries too
    memo.invalidate_range(kFsData, kFsData + 4);
    test::require(memo.resolve(s.mem, kT, 3) == shader_combined_hash(s.mem, kT) && memo.fetch_fresh() == fresh + 2,
                  "GX2Invalidate drops the entry");
    // word off: live spans are never asked
    ShaderMemo old;
    test::require(old.resolve(s.mem, kT, 1) == shader_combined_hash(s.mem, kT) && old.fetch_fresh() == 0, "off");
}

void test_bulk_verify() {
    Scene s(9);
    standard(s);
    s.mem.live = true;
    wgen::KindCounters counters;
    ShaderMemo memo;
    memo.set_bulk(true, true, &counters);
    const uint64_t ref = shader_combined_hash(s.mem, kT);
    memo.resolve(s.mem, kT, 1);
    test::require(memo.resolve(s.mem, kT, 1) == ref && counters.checked[wgen::kShader] == 1 &&
                      counters.bad[wgen::kShader] == 0,
                  "verify: fetch reuse checked, none bad");
}

// fetch_rates: same bytes = the same rates object with no copy, a changed
// byte = copied and parsed again; word off / refused span = the copy path.
void test_bulk_fetch_rates() {
    Scene s(10);
    standard(s);
    s.mem.live = true;
    FetchRateCache cache;
    std::vector<uint8_t> scratch;
    // two CF words of zero and a RETURN-less body: content does not matter here
    const auto get = [&](bool bulk) -> const std::vector<LatteFetchRate>& {
        return cached_fetch_rates(s.mem, cache, scratch, kT.fs, kFsData, kFsBytes, bulk);
    };
    const auto* first = &get(true);
    test::require(s.mem.byte_reads == 1, "fill copies");
    test::require(&get(true) == first && s.mem.byte_reads == 1, "same bytes: same rates object, no copy");
    s.mem.ram[kFsData + 21] ^= 1;
    get(true);
    test::require(s.mem.byte_reads == 2 && cache[kT.fs].program[21] == s.mem.ram[kFsData + 21],
                  "changed byte: parsed again from the new bytes");
    test::require(&get(true) == first && s.mem.byte_reads == 2, "and reused again");
    s.mem.refuse_lo = kFsData + 8, s.mem.refuse_hi = kFsData + 12;
    get(true);
    test::require(s.mem.byte_reads == 3, "refused span: copy path");
    s.mem.refuse_lo = s.mem.refuse_hi = 0;
    get(false);
    test::require(s.mem.byte_reads == 4, "word off: copy path");
}

// The real RenderMemory::live_span: refused when a captured byte is in the
// range, on a page that is not fast-readable, across an unmapped page, with a
// read check; answered from the SnapView's cached gap.
void test_live_span() {
    GuestMemory guest(GmemMode::fast);
    guest.map(0x11000, 0x2000, {true, true, false});
    guest.map(0x13000, 0x1000, {false, true, false});
    for (uint32_t a = 0x11000; a < 0x13000; a += 4) guest.write32(a, a, 0);
    if (guest.mode() != GmemMode::fast || !guest.fast_read_span(0x11000, 4)) {
        std::puts("live_span: no fast arena here, skipped");
        return;
    }
    RenderMemory view(guest);
    test::require(view.live_span(0x11100, 64) == guest.fast_read_span(0x11100, 64) && view.live_span(0x11100, 64),
                  "plain live");
    test::require(!view.live_span(0x11100, 0) && !view.live_span(0x12FFC, 8) && !view.live_span(0x13000, 4) &&
                      !view.live_span(0x14000, 4) && !view.live_span(0xFFFFFFFC, 8),
                  "empty / unreadable / unmapped / wrapping");
    std::array<uint8_t, 4> bytes{};
    std::vector<rthread::SnapRange> ranges{{0x11200, 4, 0}};
    std::vector<rthread::SnapView::Sorted> scratch;
    const rthread::SnapView one(ranges.data(), 1, bytes.data());
    view.overlay(&one);
    test::require(view.live_span(0x11100, 0x100) && !view.live_span(0x11100, 0x101) && !view.live_span(0x111F0, 0x40) &&
                      view.live_span(0x11204, 16),
                  "overlay overlap");
    // > 64 ranges: find() fills the gap cache that clear_of() answers from
    for (uint32_t i = 1; i < 80; ++i) ranges.push_back({0x11200 + i * 0x20, 4, 0});
    const rthread::SnapView many(ranges.data(), ranges.size(), bytes.data(), &scratch);
    view.overlay(&many);
    test::require(many.find(0x11208, 4) == nullptr, "a gap");
    test::require(many.clear_of(0x11208, 8) && many.clear_of(0x11204, 0x1C) && !many.clear_of(0x11204, 0x1D) &&
                      !many.clear_of(0x11200, 4),
                  "gap answer == overlap test");
    test::require(view.live_span(0x11208, 8) && !view.live_span(0x11208, 0x40), "through live_span");
    view.overlay(nullptr);
    rthread::ReadCheck check;
    view.check(&check);
    test::require(!view.live_span(0x11100, 64), "read verification keeps single reads");
    view.check(nullptr);
    RenderSnapshot snapshot;
    snapshot.add(0x11100, 64);
    snapshot.finalize(guest);
    view.bind(&snapshot);
    test::require(!view.live_span(0x11100, 64), "a bound snapshot is not live");
}

// NWIIU_NX_GEN_WHO census: the source of the newest bump over a range.
void test_who() {
    wgen::Map map;
    test::require(!map.who_enabled() && map.range_who(0x1000, 64) == wgen::kSources, "off: no answer");
    map.bump(0x5000, 16, wgen::kSrcDcZero);  // before the census: not remembered
    map.enable_who();
    test::require(map.range_who(0x1000, 64) == wgen::kSources, "never bumped");
    map.bump(0x1000, 64, wgen::kSrcDcFlush);
    map.bump(0x2000, 64, wgen::kSrcMemWrite);
    test::require(map.range_who(0x1000, 64) == wgen::kSrcDcFlush && map.range_who(0x2010, 4) == wgen::kSrcMemWrite,
                  "per page");
    test::require(map.range_who(0x1000, 0x2000) == wgen::kSrcMemWrite, "a range names its newest bump");
    map.bump(0x1FF0, 0x20, wgen::kSrcDcZero);  // spans both pages
    test::require(map.range_who(0x1000, 4) == wgen::kSrcDcZero && map.range_who(0x2000, 4) == wgen::kSrcDcZero,
                  "false sharing inside a 4 KiB page is visible");
    map.bump_all(wgen::kSrcGx2InvalAll);
    test::require(map.range_who(0x1000, 4) == wgen::kSrcGx2InvalAll && map.range_who(0x9000, 4) == wgen::kSrcGx2InvalAll,
                  "bump-all is the newest everywhere");
    map.bump(0x9000, 4, wgen::kSrcStreamOut);
    test::require(map.range_who(0x9000, 4) == wgen::kSrcStreamOut, "a later range bump wins over bump-all");
    const uint32_t g = map.range_gen(0x9000, 4);
    test::require(g == map.now(), "the census does not change generations");
}

// NWIIU_NX_GEN_COMPARE: a retained range whose generation moved but whose
// bytes did not keeps its block (and the index scan keyed by content_gen).
void test_store_compare() {
    std::vector<uint8_t> storage(1u << 20);
    std::vector<uint8_t> live(4096);
    std::mt19937 rng(9);
    for (auto& b : live) b = uint8_t(rng());
    uint64_t copies = 0;
    const auto copy = [&](uint8_t* d) {
        ++copies;
        std::memcpy(d, live.data(), 2048);
    };
    for (const uint32_t cap : {0u, 1024u, 65536u}) {
        wgen::Store store(storage.data(), storage.size(), 0);
        store.set_compare(cap);
        bool hit = false, bad = false;
        uint32_t cg = 0;
        const uint64_t o1 = store.get(0x10000000, 2048, 5, 1, 0, false, copy, &hit, &bad, &cg);
        test::require(o1 != wgen::Store::kMiss && !hit && cg == 5, "fill: content generation = its generation");
        test::require(store.get(0x10000000, 2048, 5, 2, 1, false, copy, &hit, &bad, &cg) == o1 && hit && cg == 5,
                      "same generation: reuse");
        // the generation moved, the bytes did not (a neighbour on the page)
        const uint64_t o2 = store.get(0x10000000, 2048, 9, 3, 2, false, copy, &hit, &bad, &cg);
        if (cap >= 2048) {
            test::require(o2 == o1 && hit && cg == 5 && store.stats().same == 1 && store.stats().refills == 0,
                          "compare: equal bytes keep the block and its content generation");
            test::require(std::memcmp(store.bytes_at(o2), live.data(), 2048) == 0, "block == live bytes");
            const uint64_t c0 = copies;
            test::require(store.get(0x10000000, 2048, 9, 4, 3, false, copy, &hit, &bad, &cg) == o1 && hit &&
                              cg == 5 && copies == c0,
                          "relabelled: the next use at that generation reads nothing");
        } else {
            test::require(o2 != wgen::Store::kMiss && !hit && cg == 9 && store.stats().same == 0 &&
                              store.stats().refills == 1,
                          "off / above the cap: refill as before");
        }
        // the bytes really changed
        live[100] ^= 0x5A;
        const uint64_t o3 = store.get(0x10000000, 2048, 12, 5, 4, false, copy, &hit, &bad, &cg);
        test::require(o3 != wgen::Store::kMiss && !hit && cg == 12 &&
                          std::memcmp(store.bytes_at(o3), live.data(), 2048) == 0,
                      "changed bytes: a new block with the new bytes and a new content generation");
        // a queued command (ticket 6 not completed) keeps reading its block: the next change gets another one
        live[101] ^= 0x33;
        const uint64_t o4 = store.get(0x10000000, 2048, 15, 6, 4, false, copy, &hit, &bad, &cg);
        test::require(o4 != wgen::Store::kMiss && o4 != o3 && !hit && cg == 15,
                      "a block a queued command still reads is never overwritten");
        live[101] ^= 0x33;
        live[100] ^= 0x5A;
    }
    // random model: whatever the cap, a served block always equals the live bytes of its call,
    // and content_gen changes exactly when the served bytes change
    for (const uint32_t cap : {0u, 4096u}) {
        wgen::Store store(storage.data(), storage.size(), 0);
        store.set_compare(cap);
        wgen::Map map;
        std::vector<uint8_t> ram(16 * 4096);
        std::vector<uint8_t> last(2048);
        uint32_t last_cg = 0;
        uint64_t ticket = 0, same = 0;
        for (int step = 0; step < 4000; ++step) {
            const uint32_t op = rng() % 10;
            if (op < 3) {  // neighbour write on the same page, notified
                ram[2048 + rng() % 2048] = uint8_t(rng());
                map.bump(0x10000800, 16, wgen::kSrcMemWrite);
            } else if (op < 4) {  // the range itself, notified
                ram[rng() % 2048] = uint8_t(rng());
                map.bump(0x10000000, 2048, wgen::kSrcDcFlush);
            } else if (op < 5) {
                store.end_frame(ticket);
            }
            bool hit = false, bad = false;
            uint32_t cg = 0;
            const uint32_t gen = map.range_gen(0x10000000, 2048);
            ++ticket;
            const uint64_t off = store.get(0x10000000, 2048, gen, ticket, ticket - 1, false,
                                           [&](uint8_t* d) { std::memcpy(d, ram.data(), 2048); }, &hit, &bad, &cg);
            if (off == wgen::Store::kMiss) continue;  // draining: the caller copies as before
            test::require(std::memcmp(store.bytes_at(off), ram.data(), 2048) == 0, "served block == live bytes");
            if (step != 0 && last_cg != 0)
                test::require((cg == last_cg) == (std::memcmp(last.data(), ram.data(), 2048) == 0) || cap == 0,
                              "content generation changes exactly with the bytes");
            if (cap == 0 && cg == last_cg)
                test::require(std::memcmp(last.data(), ram.data(), 2048) == 0, "off: same generation = same bytes");
            std::memcpy(last.data(), ram.data(), 2048);
            last_cg = cg;
        }
        same += store.take_stats().same;
        test::require((cap == 0) == (same == 0), "compare hits only with the word");
    }
}

}  // namespace

int main() {
    test_kind_name();
    test_who();
    test_store_compare();
    for (const bool spans : {false, true}) {
        test_off_is_old(spans);
        test_fast_reads_no_program(spans);
    }
    test_epoch();
    test_fetch_shader_old_path();
    test_verify_negative_control();
    for (const bool with_gen : {false, true})
        for (const bool strict : {true, false}) test_bulk_random(with_gen, strict);
    test_bulk_fetch_and_fallbacks();
    test_bulk_verify();
    test_bulk_fetch_rates();
    test_live_span();
    for (const bool spans : {false, true}) {
        test_random_model(true, spans);
        test_random_model(false, spans);
    }
    std::puts("shader_gen_memo_test OK");
    return 0;
}
