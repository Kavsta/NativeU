// nxublock (fabletricks brief 1, step 0): ublock_bind.h on synthetic streams.
//  - word parser, per-stage binding plan against the deko3d / uam limit (16 bindings, binding 0 = c[]);
//  - Mirror: generation bump -> new slot, old slot freed 2 swaps after its last use, zero tail, pool bound;
//  - equivalence: packed images built by the real assembler (unidirect::assemble, both upload paths the renderer
//    uses: raw memcpy and SDL_Swap32(read32)) equal the slot bytes on every referenced vector, over random blocks
//    (partial sizes, unbound, address 0, out-of-range vectors, fetch blocks);
//  - negative controls that must fail: stale slot kept after a guest write, slot without zero tail, byte-swapped
//    slot fill, packed image short;
//  - Census: fresh / reuse / bytes per frame, go rule, push counters.
#include "runtime/ublock_bind.h"
#include "runtime/uniform_direct.h"
#include "runtime/snap_plan.h"

#include <map>
#include <random>
#include <string>

#include "test_support.h"

using namespace nwii::runtime;
using namespace nwii::runtime::ublock;

namespace {
double field(const std::string& line, const std::string& name) {
    const auto at = line.find(" " + name + "=");
    test::require(at != std::string::npos, "field present: " + name);
    return std::stod(line.substr(at + name.size() + 2));
}

// Guest memory model: raw bytes (uniform blocks hold little-endian words, as the title writes them).
struct Guest {
    std::map<uint32_t, uint8_t> bytes;
    uint8_t at(uint32_t a) const {
        const auto it = bytes.find(a);
        return it == bytes.end() ? 0 : it->second;
    }
    void read(uint32_t a, uint8_t* out, uint32_t n) const {
        for (uint32_t i = 0; i < n; ++i) out[i] = at(a + i);
    }
    // what GuestMemory::read32 returns: the big-endian word at a, as a host value
    uint32_t read32_be(uint32_t a) const {
        return uint32_t{at(a)} << 24 | uint32_t{at(a + 1)} << 16 | uint32_t{at(a + 2)} << 8 | at(a + 3);
    }
};
uint32_t swap32(uint32_t v) { return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24); }

struct Case {
    std::vector<Gx2UniformBlockState> blocks;
    std::vector<LatteUniformBlockRef> refs;
    std::vector<uint32_t> fetch;
    std::vector<uint32_t> regs;
};

Case random_case(std::mt19937& rng, Guest& g) {
    Case c;
    c.blocks.resize(16);
    for (uint32_t b = 0; b < 16; ++b) {
        auto& blk = c.blocks[b];
        const uint32_t kind = rng() % 10;
        blk.valid = kind != 0;
        blk.address = kind == 1 ? 0 : 0x10000000u + b * 0x20000u + (rng() % 4) * 0x100u;
        static constexpr uint32_t sizes[] = {16, 64, 100, 256, 1000, 4096, 8, 24576, 30000};
        blk.size = sizes[rng() % (sizeof sizes / sizeof sizes[0])];
        if (blk.valid && blk.address != 0)
            for (uint32_t i = 0; i < blk.size + 64; ++i) g.bytes[blk.address + i] = static_cast<uint8_t>(rng());
    }
    const uint32_t nrefs = rng() % 12;
    for (uint32_t i = 0; i < nrefs; ++i) c.refs.push_back({static_cast<uint32_t>(rng() % 16), static_cast<uint32_t>(rng() % 80)});
    const uint32_t nfetch = rng() % 4;
    for (uint32_t i = 0; i < nfetch; ++i) c.fetch.push_back(rng() % 16);
    c.regs.resize((rng() % 2) ? 256 * 4 : 0);
    for (auto& w : c.regs) w = rng();
    return c;
}

std::vector<uint32_t> assemble_raw(const Case& c, const Guest& g) {
    std::vector<uint32_t> out;
    unidirect::assemble(out, c.regs, c.blocks, c.refs, c.fetch, 0, [&](uint32_t a, std::span<uint32_t> w) {
        g.read(a, reinterpret_cast<uint8_t*>(w.data()), static_cast<uint32_t>(w.size_bytes()));
    });
    return out;
}
std::vector<uint32_t> assemble_swap(const Case& c, const Guest& g) {
    std::vector<uint32_t> out;
    unidirect::assemble(out, c.regs, c.blocks, c.refs, c.fetch, 0, [&](uint32_t a, std::span<uint32_t> w) {
        for (size_t i = 0; i < w.size(); ++i) w[i] = swap32(g.read32_be(a + uint32_t(i * 4)));
    });
    return out;
}

VerifyResult verify_with(Mirror& m, const Case& c, const Guest& g, std::span<const uint32_t> packed,
                         uint64_t key = 1, bool byteswap_fill = false) {
    return verify_stage(packed, c.regs.size(), c.blocks, c.refs, c.fetch, false, [&](uint32_t b) {
        const auto& blk = c.blocks[b];
        const auto& s = m.use(blk.address, blk.size, key, 0, [&](uint8_t* d, uint32_t n) {
            g.read(blk.address, d, n);
            if (byteswap_fill)
                for (uint32_t i = 0; i + 4 <= n; i += 4) std::swap(d[i], d[i + 3]), std::swap(d[i + 1], d[i + 2]);
        });
        return std::span<const uint8_t>(s.data);
    });
}
}  // namespace

int main() {
    // ---- word
    test::require(parse_mode("profile") == Mode::Profile && parse_mode("verify") == Mode::Verify &&
                      parse_mode("1") == Mode::On, "known values");
    for (const char* v : {static_cast<const char*>(nullptr), "", "0", "on", "Profile", "2"})
        test::require(parse_mode(v) == Mode::Off, "every other value is off");
    test::require(effective_mode(Mode::On) == Mode::Profile, "word 1 runs as profile until the bind path exists");

    // ---- plan vs the deko3d / uam limit
    {
        const std::vector<LatteUniformBlockRef> refs{{3, 0}, {3, 5}, {7, 1}};
        const std::vector<uint32_t> fetch{7, 9};
        const auto p = plan_stage(refs, fetch);
        test::require(p.fits && p.count == 3 && p.binding_of(3) == 1 && p.binding_of(7) == 2 && p.binding_of(9) == 3 &&
                          p.binding_of(4) == 0, "compact first-use bindings 1..n");
        std::vector<LatteUniformBlockRef> r15, r16;
        for (uint32_t b = 0; b < 15; ++b) r15.push_back({b, 0});
        for (uint32_t b = 0; b < 16; ++b) r16.push_back({b, 0});
        test::require(plan_stage(r15, {}).fits && plan_stage(r15, {}).binding_of(14) == 15, "15 blocks fit (binding 15)");
        test::require(!plan_stage(r16, {}).fits, "16 blocks + c[] exceed 16 bindings: packed fallback");
        const std::vector<LatteUniformBlockRef> bad{{16, 0}};
        test::require(!plan_stage(bad, {}).fits, "block id past 15 falls back");
        test::require(plan_stage({}, {}).count == 0 && plan_stage({}, {}).fits, "no blocks");
    }
    test::require(slot_bytes(100, 0) == 256 && slot_bytes(16, 0) == 256 && slot_bytes(300, 0) == 512 &&
                      slot_bytes(1u << 20, 0) == kMaxBindBytes && slot_bytes(16, 1000) == 1024,
                  "slot size: whole vec4, need, 256-aligned, 64 KiB cap");

    // ---- mirror model
    {
        Guest g;
        for (uint32_t i = 0; i < 100; ++i) g.bytes[0x1000 + i] = static_cast<uint8_t>(i + 1);
        Mirror m(4096);
        const auto fill = [&](uint8_t* d, uint32_t n) { g.read(0x1000, d, n); };
        const auto* s1 = &m.use(0x1000, 100, 7, 0, fill);
        test::require(s1->data.size() == 256, "slot 256 B");
        bool tail0 = true;
        for (size_t i = 96; i < s1->data.size(); ++i) tail0 = tail0 && s1->data[i] == 0;
        test::require(tail0 && s1->data[95] == 96, "whole vec4 copied, partial vector + tail zero");
        m.use(0x1000, 100, 7, 0, fill);
        auto st = m.take_stats();
        test::require(st.fresh == 1 && st.reuse == 1 && st.fresh_bytes == 96, "same generation: no bytes move");
        g.bytes[0x1000] = 0xEE;
        const auto& s2 = m.use(0x1000, 100, 8, 0, fill);
        test::require(s2.data[0] == 0xEE && m.slots() == 1 && m.retired() == 1, "generation bump: new slot, old retires");
        m.end_frame();
        test::require(m.retired() == 1, "still retired after 1 swap");
        m.end_frame();
        test::require(m.retired() == 0 && m.take_stats().freed == 1, "freed 2 swaps after its last use");
        // pool bound: 20 blocks of 256 B > 4096 B; unused ones are evicted after 2 swaps
        for (uint32_t i = 0; i < 20; ++i) m.use(0x8000 + i * 0x100, 256, 1, 0, fill);
        test::require(m.pool_bytes() > 4096, "over the bound before the sweep");
        for (int i = 0; i < 3; ++i) m.end_frame();
        test::require(m.pool_bytes() <= 4096 && m.take_stats().evicted > 0, "pool bound kept by evicting idle slots");
    }

    // ---- equivalence over random streams: packed (real assembler) == slots on every referenced vector
    {
        std::mt19937 rng(1224);
        uint64_t checked = 0, partial = 0;
        for (int trial = 0; trial < 3000; ++trial) {
            Guest g;
            const Case c = random_case(rng, g);
            Mirror m;
            const auto raw = assemble_raw(c, g);
            const auto swp = assemble_swap(c, g);
            test::require(raw == swp, "both upload paths give the same packed image (raw guest bytes)");
            const auto r = verify_with(m, c, g, raw);
            if (r.bad != 0) {
                std::fprintf(stderr, "trial %d bad=%u blocks=%08X\n", trial, r.bad, r.bad_blocks);
                test::require(false, "packed image equals the slot model");
            }
            checked += r.checked;
            partial += r.partial;
        }
        test::require(checked > 10000 && partial > 0, "the random streams cover refs, fetch blocks, partial sizes");
        std::printf("equivalence: checked=%llu partial=%llu\n", static_cast<unsigned long long>(checked),
                    static_cast<unsigned long long>(partial));
    }

    // ---- negative controls (each must report bad)
    {
        Guest g;
        Case c;
        c.blocks.resize(16);
        c.blocks[3] = {true, 0x2000, 64};
        for (uint32_t i = 0; i < 128; ++i) g.bytes[0x2000 + i] = static_cast<uint8_t>(0x40 + i);
        c.refs = {{3, 0}, {3, 3}, {3, 5}};  // vector 5 is past the 64-byte block: reads zero
        c.fetch = {3};
        Mirror m;
        auto packed = assemble_raw(c, g);
        test::require(verify_with(m, c, g, packed).bad == 0, "control base passes");
        // 1. stale slot: the guest rewrites the block, the key does not move
        g.bytes[0x2000 + 4] ^= 0xFF;
        packed = assemble_raw(c, g);
        test::require(verify_with(m, c, g, packed, 1).bad > 0, "NEG stale slot after a guest write is caught");
        test::require(verify_with(m, c, g, packed, 2).bad == 0, "the bumped key refreshes the slot");
        // 2. no zero tail: a slot that carries bytes past the block size
        {
            Case nofetch = c;
            nofetch.fetch.clear();
            const auto p2 = assemble_raw(nofetch, g);
            const auto r2 = verify_stage(p2, 0, nofetch.blocks, nofetch.refs, {}, false, [&](uint32_t) {
                static std::vector<uint8_t> s;
                s.assign(256, 0);
                g.read(0x2000, s.data(), 128);
                return std::span<const uint8_t>(s);
            });
            test::require(r2.bad > 0, "NEG slot without zero tail is caught");
        }
        // 3. byte-swapped fill (a slot built from read32 values without the swap back)
        {
            Mirror m2;
            test::require(verify_with(m2, c, g, packed, 5, true).bad > 0, "NEG byte-swapped slot is caught");
        }
        // 4. short packed image
        {
            Mirror m3;
            std::vector<uint32_t> shortp(packed.begin(), packed.begin() + 6);
            test::require(verify_with(m3, c, g, shortp, 9).bad > 0, "NEG short packed image is caught");
        }
        // OOR word: vectors past the block are not compared, only counted
        {
            Mirror m4;
            const auto r = verify_stage(packed, 0, c.blocks, c.refs, c.fetch, true, [&](uint32_t b) {
                const auto& s = m4.use(c.blocks[b].address, c.blocks[b].size, 2, 0,
                                       [&](uint8_t* d, uint32_t n) { g.read(c.blocks[b].address, d, n); });
                return std::span<const uint8_t>(s.data);
            });
            test::require(r.oor == 1 && r.bad == 0, "UB_OOR_READ: past-the-block vector counted as oor");
        }
    }

    // ---- partly captured block (b1 best28 verify failure): the snapshot holds only the referenced vector run
    // [0, 32) of a 128-byte block, live memory has newer bytes everywhere. The packed image reads each word
    // through the snapshot; the slot must be filled the same way (read_block_like_packed), not by a bulk read
    // that falls back to live for the whole range.
    {
        constexpr uint32_t kA = 0x3000, kSize = 128, kWin = 32;
        Guest snap, live;
        for (uint32_t i = 0; i < kSize; ++i) snap.bytes[kA + i] = static_cast<uint8_t>(0x10 + i),
                                             live.bytes[kA + i] = static_cast<uint8_t>(0xA0 + i);
        std::vector<uint8_t> snap_bytes(kWin);
        snap.read(kA, snap_bytes.data(), kWin);
        const auto captured = [&](uint32_t a, uint32_t n) -> const uint8_t* {
            return a >= kA && a + n <= kA + kWin ? snap_bytes.data() + (a - kA) : nullptr;
        };
        const auto read32 = [&](uint32_t a) { return captured(a, 4) ? snap.read32_be(a) : live.read32_be(a); };
        Case c;
        c.blocks.resize(16);
        c.blocks[2] = {true, kA, kSize};
        c.refs = {{2, 0}, {2, 1}};  // inside the captured run
        std::vector<uint32_t> packed;
        unidirect::assemble(packed, c.regs, c.blocks, c.refs, c.fetch, 0, [&](uint32_t a, std::span<uint32_t> w) {
            if (const uint8_t* p = captured(a, static_cast<uint32_t>(w.size_bytes()))) {
                std::memcpy(w.data(), p, w.size_bytes());
                return;
            }
            for (size_t i = 0; i < w.size(); ++i) w[i] = swap32(read32(a + uint32_t(i * 4)));
        });
        const auto slot_with = [&](bool bulk_live) {
            Mirror m;
            return verify_stage(packed, 0, c.blocks, c.refs, c.fetch, false, [&](uint32_t b) {
                const auto& blk = c.blocks[b];
                const auto& s = m.use(blk.address, blk.size, 1, 0, [&](uint8_t* d, uint32_t n) {
                    if (bulk_live) {  // RenderMemory::read_bytes on a range the snapshot holds only part of
                        if (const uint8_t* p = captured(blk.address, n)) std::memcpy(d, p, n);
                        else live.read(blk.address, d, n);
                    } else {
                        read_block_like_packed(blk.address, n, d, captured, read32);
                    }
                });
                return std::span<const uint8_t>(s.data);
            });
        };
        test::require(slot_with(false).bad == 0, "partly captured block: slot read like the packed image matches");
        test::require(slot_with(true).bad == 2, "NEG partly captured block: bulk live read is caught (the b1 failure)");
        uint8_t whole[kWin];
        read_block_like_packed(kA, kWin, whole, captured, read32);
        test::require(std::memcmp(whole, snap_bytes.data(), kWin) == 0, "whole captured span is copied as is");
    }

    // ---- step 0b (fableublk spec): capture-time keys + whole captured blocks
    {
        constexpr uint32_t kA = 0x5000, kSize = 256;
        Guest live;
        for (uint32_t i = 0; i < kSize; ++i) live.bytes[kA + i] = static_cast<uint8_t>(0x30 + i);
        // the gen store: same generation = the retained copy, else a fresh copy of live
        struct Store {
            bool has{};
            uint32_t gen{};
            std::vector<uint8_t> copy;
            std::vector<uint8_t> capture(const Guest& g, uint32_t gen_now, bool force_fresh = false) {
                if (!has || gen != gen_now || force_fresh) {
                    copy.assign(kSize, 0);
                    g.read(kA, copy.data(), kSize);
                    has = true;
                    gen = gen_now;
                }
                return copy;
            }
        };
        Case c;
        c.blocks.resize(16);
        c.blocks[1] = {true, kA, kSize};
        const std::vector<LatteUniformBlockRef> refs_a{{1, 0}}, refs_b{{1, 8}};
        const auto packed_from = [&](const std::vector<uint8_t>& snap, const std::vector<LatteUniformBlockRef>& refs) {
            std::vector<uint32_t> out;
            unidirect::assemble(out, {}, c.blocks, refs, {}, 0, [&](uint32_t a, std::span<uint32_t> w) {
                std::memcpy(w.data(), snap.data() + (a - kA), w.size_bytes());
            });
            return out;
        };
        const auto check = [&](Mirror& m, const std::vector<uint8_t>& snap, uint32_t gen,
                               const std::vector<LatteUniformBlockRef>& refs, bool keyed = true) {
            const auto packed = packed_from(snap, refs);
            return check_stage(m, packed, 0, c.blocks, refs, {}, false, [&](uint32_t) {
                return Captured{keyed, gen, std::span<const uint8_t>(snap)};
            });
        };
        // T2 write-before-flush: A {0} and B {8} captured at gen 1; the guest writes vector 8 (bump comes later);
        // render A, then B.
        {
            Store st;
            Guest g = live;
            const auto cap_a = st.capture(g, 1), cap_b = st.capture(g, 1);
            for (uint32_t i = 0; i < 16; ++i) g.bytes[kA + 128 + i] ^= 0x5A;  // no bump yet
            Mirror m;
            const auto ra = check(m, cap_a, 1, refs_a), rb = check(m, cap_b, 1, refs_b);
            test::require(ra.v.bad == 0 && ra.stale == 0 && rb.v.bad == 0 && rb.stale == 0 && !rb.unkeyed,
                          "T2 write-before-flush: capture-time keys give stale=0 bad=0");
            // the f4245e3a model: render-time key (gen 1, not bumped yet), slot filled per word = captured runs
            // of the filling draw, live elsewhere; a mismatch fixed by re-reading through B's runs = stale
            const auto fill_runs = [&](uint8_t* d, uint32_t lo, uint32_t hi, const std::vector<uint8_t>& snap) {
                for (uint32_t o = 0; o < kSize; ++o) d[o] = o >= lo && o < hi ? snap[o] : g.at(kA + o);
            };
            Mirror old;
            old.use(kA, kSize, 1, 0, [&](uint8_t* d, uint32_t) { fill_runs(d, 0, 16, cap_a); });  // render A
            const auto pb = packed_from(cap_b, refs_b);
            const auto slot_old = [&](uint32_t) { return std::span<const uint8_t>(old.find(kA, kSize)->data); };
            const auto r1 = verify_stage(pb, 0, c.blocks, refs_b, {}, false, slot_old);
            old.refill(kA, kSize, [&](uint8_t* d, uint32_t) { fill_runs(d, 128, 144, cap_b); });
            const auto r2 = verify_stage(pb, 0, c.blocks, refs_b, {}, false, slot_old);
            const uint32_t old_stale = r1.bad != 0 && r2.bad == 0 ? 1 : 0;
            test::require(old_stale == 1, "T2 NEG: the f4245e3a model counts it stale (render-time key + live fill)");
        }
        // T3 control: a guest write with no bump between two whole captures (the second copy is fresh, same gen)
        {
            Store st;
            Guest g = live;
            const auto cap1 = st.capture(g, 1);
            g.bytes[kA + 40] ^= 0xFF;
            const auto cap2 = st.capture(g, 1, true);
            Mirror m;
            check(m, cap1, 1, refs_a);
            const auto r = check(m, cap2, 1, refs_a);
            test::require(r.stale == 1 && r.stale_blocks == 2u && r.stale_off == 40 && r.v.bad == 0,
                          "T3 NEG: same generation, other bytes = stale (a real generation miss)");
            const auto r3 = check(m, cap2, 1, refs_a);
            test::require(r3.stale == 0, "the stale slot is refreshed");
        }
        // bump: a new generation is a new slot, no stale
        {
            Store st;
            Guest g = live;
            Mirror m;
            check(m, st.capture(g, 1), 1, refs_a);
            g.bytes[kA] ^= 0xFF;
            const auto r = check(m, st.capture(g, 2), 2, refs_a);
            test::require(r.stale == 0 && r.v.bad == 0, "bumped generation: fresh slot, stale=0 bad=0");
        }
        // unkeyed: no capture-time key (gen store did not serve it) -> packed path, nothing compared
        {
            Mirror m;
            const auto r = check(m, live.bytes.empty() ? std::vector<uint8_t>{} : std::vector<uint8_t>(kSize, 0), 1,
                                 refs_a, false);
            test::require(r.unkeyed && r.v.checked == 0, "unkeyed block: the draw stays packed");
        }
        // bad: packed from other bytes than the capture (layout / order bug) is caught, first offset named
        {
            Store st;
            Mirror m;
            const auto cap = st.capture(live, 1);
            auto other = cap;
            other[128 + 3] ^= 1;
            const auto pb = packed_from(other, refs_b);
            const auto r = check_stage(m, pb, 0, c.blocks, refs_b, {}, false, [&](uint32_t) {
                return Captured{true, 1, std::span<const uint8_t>(cap)};
            });
            test::require(r.v.bad == 1 && r.v.first_bad_block == 1 && r.v.first_bad_off == 128, "bad named");
        }
    }

    // ---- T5 snap_plan: whole-block capture option
    {
        struct S {
            std::vector<Gx2UniformBlockState> vertex_uniform_blocks, pixel_uniform_blocks;
        } st;
        st.vertex_uniform_blocks.resize(16);
        st.pixel_uniform_blocks.resize(16);
        st.vertex_uniform_blocks[2] = {true, 0x10000, 200};
        st.pixel_uniform_blocks[2] = {true, 0x10000, 200};      // the same block from both stages
        st.pixel_uniform_blocks[3] = {true, 0x20000, 100000};   // big: capped at 64 KiB
        st.pixel_uniform_blocks[5] = {true, 0x30000, 40};       // fetch block with a partial vec4 (size % 16)
        nwii::runtime::rthread::DrawUse use;
        use.blocks = {{0, 2, 0, 1}, {1, 2, 8, 9}, {1, 3, 0, 2}};
        use.fetch_blocks[1] = 1u << 5;
        using R = std::tuple<uint32_t, uint32_t, uint64_t>;
        const auto plan = [&](bool whole, bool oor) {
            std::vector<R> out;
            nwii::runtime::rthread::PlanOptions o;
            o.ublock_whole = whole;
            o.ub_oor = oor;
            nwii::runtime::rthread::plan_blocks(st, use, o, [&](uint32_t k, uint32_t a, uint64_t n) { out.emplace_back(k, a, n); });
            return out;
        };
        const auto off = plan(false, false);
        const std::vector<R> today{{2, 0x10000, 16}, {2, 0x10000 + 128, 16}, {2, 0x20000, 32}, {2, 0x30000, 40}};
        test::require(off == today, "T5 word off: the plan is unchanged");
        const auto on = plan(true, false);
        const std::vector<R> want{{2, 0x10000, 192}, {2, 0x20000, 65536}, {2, 0x30000, 32}, {2, 0x30000, 40}};
        test::require(on == want, "T5 whole blocks: one range per block (dedup over stages, 64 KiB cap), longer fetch prefix kept");
        use.blocks.push_back({0, 2, 20, 21});  // vector 20 is past the 200-byte block: an OOR run
        const auto oor = plan(true, true);
        bool has_oor = false;
        for (const auto& [k, a, n] : oor) has_oor = has_oor || (a == 0x10000 + 320 && n == 16);
        test::require(has_oor, "T5 OOR run past the block is still added");
    }

    // ---- census: 10 blocks used by 50 draws a frame, one block rewritten per frame
    {
        Census census(300);
        push_counters().on = true;
        std::string line;
        std::vector<Use> uses(10);
        for (uint32_t f = 0; f < 300; ++f) {
            for (uint32_t d = 0; d < 50; ++d) {
                for (uint32_t b = 0; b < 10; ++b)
                    uses[b] = {0x10000000u + b * 0x1000u, 1024, b == f % 10 ? uint64_t{f} + 1000 : uint64_t{b}};
                DrawSample s;
                s.packed_bytes = 8192;
                s.regs = true;
                s.blocks = true;
                s.vs.count = 3;
                s.ps.count = 7;
                s.uses = uses;
                census.draw(s);
                census.add_assemble_ns(20000);  // 20 us per draw = 1 ms/f
                const PushScope p(4096);
            }
            line = census.end_frame(f + 1, Mode::Profile, "gen", nullptr);
            test::require(line.empty() == (f + 1 < 300), "one line per 300 swaps");
        }
        std::printf("%s\n", line.c_str());
        test::require(line.rfind("ublock: swap=300 mode=profile key=gen ", 0) == 0, "line head");
        test::require(field(line, "draws/f") == 50.0 && field(line, "binds/f") == 500.0, "draws, binds");
        test::require(field(line, "distinct/f") == 10.0, "10 distinct (address, size, key) per frame");
        // frame 0: all 10 new; after that 1 block changes per frame (it moves back to its old key the frame after,
        // which is a new key again for the mirror: 2 fresh per frame)
        test::require(field(line, "fresh/f") > 1.5 && field(line, "fresh/f") < 2.1, "fresh per frame");
        test::require(field(line, "pushes/f") == 50.0 && field(line, "push_kb/f") == 200.0, "push counters");
        test::require(field(line, "max_blocks") == 7.0 && field(line, "packed_fallback/f") == 0.0, "plan counters");
        test::require(field(line, "asm_ms/f") > 0.99 && field(line, "asm_ms/f") < 1.01, "assemble ms/f");
        test::require(line.find("go=N(fresh<=15%:Y path>=8ms:N)") != std::string::npos, "go rule: path too small");
        push_counters().on = false;
    }
    // ---------------------------------------------------------------- step 1: GLSL rewrite (ublock_glsl.h)
    {
        const std::string vs =
            "layout(std140, set=1, binding=0) uniform VsRegs { vec4 c[256]; vec4 b[3]; vec4 fb0[1536]; vec4 zm; };\n"
            "void main() { x = b[0].x + b[2].y * c[4].z; vec4 f = fb0[clamp(i + 2, 0, fb0.length() - 1)]; "
            "y = sb[1].x + R[1].x; }\n";
        const std::vector<LatteUniformBlockRef> refs{{3, 5}, {7, 1}, {3, 40}};
        const std::vector<uint32_t> fetch{7};
        const auto out = rewrite_glsl(vs, refs, fetch, 1);
        test::require(out.has_value(), "rewrite: fits");
        std::printf("%s", out->c_str());
        test::require(out->find("uniform VsRegs { vec4 c[256]; vec4 b[1]; vec4 zm; };\n") != std::string::npos,
                      "register block: b[1], no fb0, suffix kept in place");
        test::require(out->find("layout(std140, set=1, binding=1) uniform NuBlknuv0 { vec4 nuv0[41]; };") != std::string::npos &&
                          out->find("layout(std140, set=1, binding=2) uniform NuBlknuv1 { vec4 nuv1[1536]; };") != std::string::npos,
                      "block 3 -> binding 1 (41 vec4), block 7 -> binding 2 (fetch length)");
        test::require(out->find("x = nuv0[5].x + nuv0[40].y * c[4].z;") != std::string::npos, "b[k] -> block[vector]");
        test::require(out->find("vec4 f = nuv1[clamp(i + 2, 0, 1536 - 1)];") != std::string::npos, "fb0 -> fetched block, same clamp");
        test::require(out->find("sb[1].x + R[1].x") != std::string::npos, "other identifiers untouched");
        const std::string ps = "layout(std140, set=3, binding=0) uniform PsRegs { vec4 c[256]; vec4 b[1]; vec4 at; };\n"
                               "void main() { o = b[0]; }\n";
        const auto pout = rewrite_glsl(ps, std::vector<LatteUniformBlockRef>{{0, 0}}, {}, 3);
        test::require(pout && pout->find("layout(std140, set=3, binding=1) uniform NuBlknup0 { vec4 nup0[1]; };") != std::string::npos &&
                          pout->find("o = nup0[0];") != std::string::npos,
                      "pixel stage: set 3, nup names");
        // relative window
        std::vector<LatteUniformBlockRef> win;
        for (uint32_t v = 0; v < kLatteKcacheRelWindow; ++v) win.push_back({2, 10 + v});
        const std::string rel = "layout(std140, set=1, binding=0) uniform VsRegs { vec4 c[256]; vec4 b[32]; };\n"
                                "void main() { x = b[0 + clamp(3 + int(AR.x), 0, 31)].x; }\n";
        const auto rout = rewrite_glsl(rel, win, {}, 1);
        test::require(rout && rout->find("x = nuv0[10 + clamp(3 + int(AR.x), 0, 31)].x;") != std::string::npos &&
                          rout->find("vec4 nuv0[42];") != std::string::npos,
                      "relative window: base vector + clamp, declared to the window's end");
        // stays packed
        std::vector<LatteUniformBlockRef> r16;
        for (uint32_t b = 0; b < 16; ++b) r16.push_back({b, 0});
        test::require(!rewrite_glsl(vs, r16, {}, 1), "16 blocks: packed");
        test::require(!rewrite_glsl(vs, std::vector<LatteUniformBlockRef>{{3, 4096}, {7, 1}, {3, 40}}, fetch, 1),
                      "a read past 64 KiB: packed");
        test::require(!rewrite_glsl(vs, refs, fetch, 2), "unknown set: packed");
        test::require(!rewrite_glsl("void main() { x = b[0].x; }\n", refs, fetch, 1), "no register block: packed");
        test::require(!rewrite_glsl(vs, {}, {}, 1), "no blocks: nothing to do");
        const std::string odd = "layout(std140, set=1, binding=0) uniform VsRegs { vec4 c[256]; vec4 b[1]; };\n"
                                "void main() { x = b[i].x; }\n";
        test::require(!rewrite_glsl(odd, std::vector<LatteUniformBlockRef>{{1, 0}}, {}, 1), "unrecognised b[] use: packed");
        const std::string brokenwin = "layout(std140, set=1, binding=0) uniform VsRegs { vec4 c[256]; vec4 b[2]; };\n"
                                      "void main() { x = b[0 + clamp(int(AR.x), 0, 31)].x; }\n";
        test::require(!rewrite_glsl(brokenwin, std::vector<LatteUniformBlockRef>{{1, 0}, {1, 1}}, {}, 1),
                      "a window shorter than 32 refs: packed");
        // property: every b[k] maps to block(ref k)'s binding at vector(ref k)
        std::mt19937 rng(11);
        for (int trial = 0; trial < 500; ++trial) {
            std::vector<LatteUniformBlockRef> rr;
            const uint32_t n = 1 + rng() % 20;
            for (uint32_t i = 0; i < n; ++i) rr.push_back({static_cast<uint32_t>(rng() % 12), static_cast<uint32_t>(rng() % 300)});
            std::string text = "layout(std140, set=1, binding=0) uniform VsRegs { vec4 c[256]; vec4 b[" + std::to_string(n) + "]; };\nvoid main() {";
            for (uint32_t i = 0; i < n; ++i) text += " v" + std::to_string(i) + " = b[" + std::to_string(i) + "].x;";
            text += " }\n";
            const auto o = rewrite_glsl(text, rr, {}, 1);
            const auto plan = plan_stage(rr, {});
            test::require(o.has_value() == plan.fits, "rewrite exactly when the plan fits");
            if (!o) continue;
            for (uint32_t i = 0; i < n; ++i) {
                const std::string want = " v" + std::to_string(i) + " = nuv" + std::to_string(plan.binding_of(rr[i].block) - 1) +
                                         "[" + std::to_string(rr[i].vector) + "].x;";
                test::require(o->find(want) != std::string::npos, "use " + std::to_string(i) + " maps to its block/vector");
            }
            for (uint32_t j = 0; j < plan.count; ++j) {
                uint32_t want = 0;
                for (const auto& r : rr)
                    if (r.block == plan.blocks[j]) want = std::max(want, r.vector + 1);
                test::require(plan.vectors[j] == want, "declared length = longest read");
            }
        }
    }
    // ---------------------------------------------------------------- step 1: slot memory + GPU-backed mirror
    {
        struct Provider {
            std::vector<std::vector<uint8_t>> chunks;
            int fail_after = 1 << 30;
            static bool cb(void* ctx, uint32_t bytes, uint8_t*& cpu, uint64_t& gpu) {
                auto* p = static_cast<Provider*>(ctx);
                if (p->fail_after-- <= 0) return false;
                auto& c = p->chunks.emplace_back(bytes + 256);
                cpu = c.data() + ((256 - (reinterpret_cast<uintptr_t>(c.data()) & 255)) & 255);
                gpu = reinterpret_cast<uint64_t>(cpu);
                return true;
            }
        };
        {
            Provider pv;
            ChunkBacking cb(&Provider::cb, &pv);
            test::require(ChunkBacking::class_of(1) == 0 && ChunkBacking::class_of(256) == 0 && ChunkBacking::class_of(257) == 1 &&
                              ChunkBacking::class_of(0x10000) == 8, "size classes 256 .. 64 KiB");
            uint8_t* c1 = nullptr;
            uint64_t g1 = 0, h1 = 0, h2 = 0;
            test::require(cb.alloc(512, c1, g1, h1) && (g1 & 0xFF) == 0, "aligned piece");
            uint8_t* c2 = nullptr;
            uint64_t g2 = 0;
            test::require(cb.alloc(512, c2, g2, h2) && g2 != g1, "distinct pieces");
            cb.free(h1, 512);
            uint8_t* c3 = nullptr;
            uint64_t g3 = 0, h3 = 0;
            test::require(cb.alloc(400, c3, g3, h3) && g3 == g1, "a freed piece is reused (same class)");
            uint8_t* cx = nullptr;
            uint64_t gx = 0, hx = 0;
            test::require(!cb.alloc(0x10001, cx, gx, hx), "past 64 KiB: refused");
            // churn: steady state needs no new chunk
            std::vector<uint64_t> hs;
            for (int i = 0; i < 200; ++i) {
                uint8_t* c;
                uint64_t g, h;
                test::require(cb.alloc(1024 << (i % 3), c, g, h), "churn alloc");
                hs.push_back(h);
            }
            const auto chunks = cb.chunks();
            for (int round = 0; round < 50; ++round) {
                for (auto h : hs) cb.free(h, 0);
                hs.clear();
                for (int i = 0; i < 200; ++i) {
                    uint8_t* c;
                    uint64_t g, h;
                    test::require(cb.alloc(1024 << (i % 3), c, g, h), "churn alloc");
                    hs.push_back(h);
                }
            }
            test::require(cb.chunks() == chunks, "steady churn: no provider call");
        }
        {
            Provider pv;
            ChunkBacking cb(&Provider::cb, &pv);
            Guest g;
            for (uint32_t i = 0; i < 100; ++i) g.bytes[0x2000 + i] = static_cast<uint8_t>(0x40 + i);
            Mirror m(1u << 20, &cb, 4);
            const auto fill = [&](uint8_t* d, uint32_t n) { g.read(0x2000, d, n); };
            bool fresh = false;
            const auto* s = m.use_ptr(0x2000, 100, 5, 33 * 16, fill, &fresh);
            test::require(s && fresh && s->cpu && s->data.size() == 768, "slot covers the declared read (33 vec4 -> 768 B)");
            test::require(std::memcmp(s->cpu, s->data.data(), s->data.size()) == 0, "GPU copy = slot bytes");
            bool tail_zero = true;
            for (uint32_t i = 96; i < 768; ++i) tail_zero = tail_zero && s->cpu[i] == 0;
            test::require(tail_zero && s->cpu[0] == 0x40 && s->cpu[95] == 0x40 + 95, "block bytes (whole vec4) + zero tail in GPU memory");
            const uint8_t* old_cpu = s->cpu;
            const auto* r = m.use_ptr(0x2000, 100, 5, 33 * 16, fill, &fresh);
            test::require(r == s && !fresh, "same key: same slot, nothing written");
            g.bytes[0x2000] = 0x99;
            const auto* n = m.use_ptr(0x2000, 100, 6, 33 * 16, fill, &fresh);
            test::require(n && fresh && n->cpu != old_cpu && n->cpu[0] == 0x99, "generation bump: new GPU memory, new bytes");
            test::require(old_cpu[0] == 0x40, "the old copy is untouched (a submitted draw may still read it)");
            const uint64_t live = cb.live_bytes();
            for (int f = 0; f < 3; ++f) m.end_frame();
            test::require(cb.live_bytes() == live, "old copy kept for the retire swaps");
            m.end_frame();
            test::require(cb.live_bytes() < live, "freed after 4 swaps");
            // refill moves to new memory as well
            const uint8_t* before = n->cpu;
            g.bytes[0x2001] = 0x77;
            m.refill(0x2000, 100, fill);
            const auto* rf = m.find(0x2000, 100);
            test::require(rf && rf->cpu != before && rf->cpu[1] == 0x77 && before[1] != 0x77, "refill: new memory");
            // provider failure
            Provider dead;
            dead.fail_after = 0;
            ChunkBacking cbd(&Provider::cb, &dead);
            Mirror md(1u << 20, &cbd, 4);
            test::require(md.use_ptr(0x2000, 100, 1, 0, fill) == nullptr && md.take_stats().fail == 1, "no memory: nullptr + fail");
        }
        {  // negative control: a mirror that frees on the generation bump (no retire) lets a submitted copy change
            Provider pv;
            ChunkBacking cb(&Provider::cb, &pv);
            Guest g;
            for (uint32_t i = 0; i < 64; ++i) g.bytes[0x3000 + i] = 1;
            const auto fill = [&](uint8_t* d, uint32_t n) { g.read(0x3000, d, n); };
            Mirror m0(1u << 20, &cb, 0);  // retire after 0 swaps: freed at the next end_frame
            const uint8_t* first = m0.use_ptr(0x3000, 64, 1, 0, fill)->cpu;
            for (uint32_t i = 0; i < 64; ++i) g.bytes[0x3000 + i] = 2;
            m0.use_ptr(0x3000, 64, 2, 0, fill);
            m0.end_frame();
            for (uint32_t i = 0; i < 64; ++i) g.bytes[0x3000 + i] = 3;
            const auto* reuse = m0.use_ptr(0x3100, 64, 1, 0, [&](uint8_t* d, uint32_t n) { std::memset(d, 3, n); });
            test::require(reuse->cpu == first && first[0] == 3,
                          "NEG retire 0: the piece a frame-old draw bound is rewritten (why slots retire after swaps)");
        }
    }
    {  // census bind section
        Census census(2);
        Mirror m;
        census.add_bound_draw(3, 1);
        census.add_packed_draw();
        census.end_frame(1, Mode::On, "gen", &m);
        const std::string line = census.end_frame(2, Mode::On, "gen", &m);
        std::printf("%s\n", line.c_str());
        test::require(line.find(" | bind bound_draws/f=0.5 packed_draws/f=0.5 ranges/f=1.5 zero/f=0.5 ") != std::string::npos,
                      "bind section");
    }
    std::printf("ublock_bind_test: OK\n");
    return 0;
}
