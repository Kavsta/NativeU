// nxdelta1 (draw_delta_state.h): chunk delta of the queued Gx2State. The render-side shadow rebuilt from the chunk
// stream must equal, byte for byte, the object the guest queued, for every command: odd sizes (partial last
// chunk), random byte edits, real Gx2State member edits (every draw_delta group), slot reuse in a FIFO ring with a
// lagging consumer, and a real two-thread rthread::Ring (TSan). Negative controls that must fail: a dropped chunk,
// a skipped command, two deltas applied out of order. A decoder that starts from other bytes must still be exact.
#include "runtime/draw_delta.h"
#include "runtime/draw_delta_state.h"
#include "runtime/render_thread.h"
#include "test_support.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <random>
#include <thread>
#include <vector>

using namespace nwii::runtime;

namespace {

template <size_t N> struct Blob {
    alignas(64) uint8_t b[N];
};

void test_layout() {
    using P1 = dstate::StatePlan;
    test::require(P1::kChunks * dstate::kChunk >= sizeof(Gx2State) && (P1::kChunks - 1) * dstate::kChunk < sizeof(Gx2State),
                  "Gx2State chunk count covers the object");
    const auto& sp = dstate::state_plan();
    test::require(sp.copied_bytes() == sizeof(Gx2State) - sizeof(RecorderSlots) - 2 * sizeof(Gx2TextureBindings),
                  "state plan: every byte but the three holes is copied");
    dstate::Plan<1000> p2({});
    test::require(p2.kChunks == 16 && p2.bytes(15) == 1000 - 15 * 64 && p2.bytes(0) == 64 && p2.whole(0) && !p2.whole(15),
                  "partial last chunk");
    dstate::Plan<64 * 64 + 1> p3({});
    test::require(p3.kWords == 2 && p3.bytes(64) == 1, "mask spills to a second word");
    dstate::Plan<256> p4({{10, 4}, {20, 4}, {64, 64}, {200, 100 - 44}});
    test::require(p4.segs(0) == 3 && p4.bytes(0) == 56 && p4.segs(1) == 0 && p4.bytes(1) == 0 && p4.bytes(3) == 8,
                  "holes split chunks into segments; a chunk inside a hole has none");
    test::require(dstate::parse(nullptr) == dstate::Mode::off && dstate::parse("") == dstate::Mode::off &&
                      dstate::parse("0") == dstate::Mode::off && dstate::parse("1") == dstate::Mode::on &&
                      dstate::parse("verify") == dstate::Mode::verify && dstate::parse("profile") == dstate::Mode::off,
                  "word parse");
    test::require(dstate::parse_fault("dropchunk") && !dstate::parse_fault(nullptr) && !dstate::parse_fault("x"),
                  "fault parse");
}

// Random byte streams over a FIFO ring of `slots` reusable deltas; the consumer lags by up to `slots` commands.
// Returns the number of commands whose rebuilt bytes differ from the queued ones.
template <size_t N>
uint64_t run_stream(uint32_t seed, size_t slots, size_t commands, bool drop, int order_fault, int skip_fault,
                    bool decoder_start_differs, uint64_t* sent_bytes = nullptr) {
    std::mt19937 rng(seed);
    auto cur = std::make_unique<Blob<N>>();
    for (auto& x : cur->b) x = static_cast<uint8_t>(rng());
    auto dec = std::make_unique<Blob<N>>();
    if (decoder_start_differs) dec->b[N / 2] ^= 1;
    // holes: none for small objects; three for the bigger ones (their bytes change every command and must not matter)
    static const dstate::Plan<N> plan = N >= 4096 ? dstate::Plan<N>({{100, 40}, {1024, 384}, {N - 70, 20}})
                                                  : dstate::Plan<N>({});
    auto enc = std::make_unique<dstate::Encoder<N>>(plan);
    std::vector<dstate::Delta<N>> ring(slots);
    std::vector<std::vector<uint8_t>> truth(slots, std::vector<uint8_t>(N));
    std::deque<size_t> queued;  // tickets in flight
    uint64_t produced = 0, consumed = 0, bad = 0;
    bool skipped = false, reordered = false;
    const auto consume_one = [&] {
        const size_t t = queued.front();
        queued.pop_front();
        size_t slot = t % slots;
        const auto next_adds = [&] {  // the next delta touches a chunk this one does not
            if (queued.empty()) return false;
            const auto& a = ring[slot].mask;
            const auto& b = ring[queued.front() % slots].mask;
            for (size_t w = 0; w < a.size(); ++w)
                if ((b[w] & ~a[w]) != 0) return true;
            return false;
        };
        if (order_fault > 0 && !reordered && consumed >= static_cast<uint64_t>(order_fault) && next_adds()) {
            reordered = true;  // apply the next command's delta first, then this one (out of order)
            const size_t next = queued.front() % slots;
            dstate::apply(plan, dec->b, ring[next]);
            dstate::apply(plan, dec->b, ring[slot]);
        } else if (skip_fault > 0 && !skipped && consumed >= static_cast<uint64_t>(skip_fault) && ring[slot].len > 0) {
            skipped = true;  // consumer skips this (non-empty) command's delta
        } else {
            dstate::apply(plan, dec->b, ring[slot]);
        }
        bad += !dstate::equal(plan, dec->b, truth[slot].data());
        ++consumed;
    };
    for (size_t c = 0; c < commands; ++c) {
        // edits: none (identical command), a few bytes, a run, every chunk, or a chunk boundary straddle
        const uint32_t kind = rng() % 6;
        if (kind == 1) {
            for (uint32_t k = rng() % 4 + 1; k-- > 0;) cur->b[rng() % N] ^= static_cast<uint8_t>(rng() | 1);
        } else if (kind == 2) {
            const size_t at = rng() % N, len = std::min<size_t>(N - at, rng() % 300 + 1);
            for (size_t i = 0; i < len; ++i) cur->b[at + i] = static_cast<uint8_t>(rng());
        } else if (kind == 3 && rng() % 20 == 0) {
            for (size_t i = 0; i < N; i += 64) cur->b[i] ^= 0xFF;
        } else if (kind == 4) {
            const size_t at = (rng() % (N / 64 + 1)) * 64;
            if (at > 0 && at < N) cur->b[at - 1] ^= 0x80, cur->b[at] ^= 0x40;
        } else if (kind == 5) {
            cur->b[N - 1] ^= static_cast<uint8_t>(rng() | 1);  // last (partial) chunk
        }
        if (N >= 4096) cur->b[1024 + rng() % 384] = static_cast<uint8_t>(rng());  // hole bytes move, never sent
        if (queued.size() == slots) consume_one();  // ring full: the producer waits for one slot
        const size_t slot = produced % slots;
        enc->encode(cur->b, ring[slot], drop);
        std::memcpy(truth[slot].data(), cur->b, N);
        queued.push_back(produced++);
        while (!queued.empty() && rng() % 3 == 0) consume_one();
    }
    while (!queued.empty()) consume_one();
    if (sent_bytes) *sent_bytes = enc->take().bytes;
    return bad;
}

void test_streams() {
    for (uint32_t seed = 1; seed <= 20; ++seed) {
        test::require(run_stream<1000>(seed, 1 + seed % 9, 4000, false, 0, 0, false) == 0, "N=1000: rebuilt bytes equal");
        test::require(run_stream<sizeof(Gx2State)>(seed, 2 + seed % 30, 1500, false, 0, 0, false) == 0,
                      "Gx2State size: rebuilt bytes equal");
        test::require(run_stream<64>(seed, 3, 2000, false, 0, 0, false) == 0, "one chunk object");
        test::require(run_stream<65>(seed, 5, 2000, false, 0, 0, false) == 0, "one byte past a chunk");
    }
    uint64_t sent = 0;
    run_stream<sizeof(Gx2State)>(3, 16, 1500, false, 0, 0, false, &sent);
    test::require(sent < 1500ull * sizeof(Gx2State) / 4, "sparse edits send far less than the whole object");
    // negative controls: each must produce mismatches
    uint64_t caught = 0;
    for (uint32_t seed = 1; seed <= 5; ++seed) {
        const uint64_t d = run_stream<sizeof(Gx2State)>(seed, 8, 1500, true, 0, 0, false);
        const uint64_t o = run_stream<sizeof(Gx2State)>(seed, 8, 1500, false, 100, 0, false);
        const uint64_t s = run_stream<sizeof(Gx2State)>(seed, 8, 1500, false, 0, 100, false);
        const uint64_t z = run_stream<sizeof(Gx2State)>(seed, 8, 1500, false, 0, 0, true);
        test::require(d > 0, "NEG dropped chunk is caught");
        test::require(o > 0, "NEG out-of-order apply is caught");
        test::require(s > 0, "NEG skipped command is caught");
        test::require(z == 0, "the first command sends every chunk: the decoder's start bytes do not matter");
        caught += d + o + s;
    }
    std::printf("streams ok, negative controls caught %llu mismatching commands\n", static_cast<unsigned long long>(caught));
}

// Real Gx2State edits through its members (one draw_delta group at a time and in random sets), compared with
// operator== and bytes after the rebuild.
bool mutate(Gx2State& s, uint32_t g, std::mt19937& rng, GuestMemory& memory) {
    using namespace drawdelta;
    const uint32_t r = rng();
    switch (g) {
    case kShaders: (r & 1 ? s.pixel_shader_address : s.vertex_shader_address) = 0x1000 + (r % 7) * 0x100; break;
    case kVtex: s.vertex_texture_addresses[r % 32] = (r >> 8) % 3 ? 0x2000 + (r % 5) * 0x100 : 0; break;
    case kPtex: s.pixel_texture_addresses[r % 32] = (r >> 8) % 3 ? 0x3000 + (r % 5) * 0x100 : 0; break;
    case kTexCopy: {
        Gx2DescriptorCopy c;
        c.address = 0x3000 + (r % 5) * 0x100;
        c.size = 0x9C;
        c.bytes[r % 0x9C] = static_cast<uint8_t>(r >> 8);
        s.pixel_bindings.set(r % 4, c);
        break;
    }
    case kSamplers: s.pixel_sampler_addresses[r % 18] = (r >> 8) % 3 ? 0x4000 + (r % 4) * 0x10 : 0; break;
    case kVBlocks: s.vertex_uniform_blocks[r % 16] = {true, 0x5000 + (r % 9) * 0x100, 0x40}; break;
    case kPBlocks: s.pixel_uniform_blocks[r % 16] = {true, 0x6000 + (r % 9) * 0x100, 0x40}; break;
    case kAttribs: s.attribute_buffers[r % 16] = {true, 0x7000 + (r % 9) * 0x100, 0x80, 16}; break;
    case kTargets: s.color_buffers[r % 8].args[0] = 0x8000 + (r % 4) * 0x100; break;
    case kRaster: s.viewport.args[r % 6] = r >> 4; break;
    case kDraw: s.last_draw.count = r % 300; break;
    case kRegs: {
        memory.fill(0x10000000, 16, std::array<uint8_t, 1>{static_cast<uint8_t>(r)}, 0);
        s.uniforms.set(r & 1, memory, (r >> 4) % 64, 1, 0x10000000, 0);
        break;
    }
    case kSetup: s.tv_scale.args[r % 2] = r; break;
    case kInval: ++s.invalidate_seq; break;
    case kCounters: ++s.draw_count; break;
    }
    return true;
}

void test_real_state() {
    GuestMemory memory;
    memory.map(0x10000000, 0x10000, {true, true, false});
    std::mt19937 rng(42);
    auto cur = std::make_unique<Gx2State>();
    auto dec = std::make_unique<Gx2State>();
    auto enc = std::make_unique<dstate::StateEncoder>(dstate::state_plan());
    // a ring of 4 slots (refs kept per slot as the live ring does)
    std::array<dstate::StateDelta, 4> d;
    std::array<dstate::StateRefs, 4> refs;
    for (int round = 0; round < 6000; ++round) {
        if (round < drawdelta::kGroups * 20) {
            mutate(*cur, static_cast<uint32_t>(round % drawdelta::kGroups), rng, memory);
        } else {
            for (uint32_t g = 0; g < drawdelta::kGroups; ++g)
                if (rng() % 4 == 0) mutate(*cur, g, rng, memory);
        }
        (*cur).display_lists[rng() % 3].size = rng();  // another core's recorder: a hole, never copied
        const size_t k = static_cast<size_t>(round) % 4;
        dstate::encode_state(*enc, *cur, d[k], refs[k]);
        dstate::apply_state(*dec, d[k], refs[k]);
        test::require(*dec == *cur, "real state: operator== equal");
        test::require(dstate::equal(dstate::state_plan(), reinterpret_cast<const uint8_t*>(dec.get()),
                                    reinterpret_cast<const uint8_t*>(cur.get())),
                      "real state: bytes outside the holes equal");
        test::require(dec->pixel_bindings.table() == cur->pixel_bindings.table() &&
                          dec->vertex_bindings.table() == cur->vertex_bindings.table(),
                      "real state: the shadow shares the bound tables");
        test::require(dec->display_lists[0].size == 0 && dec->display_lists[1].size == 0 && dec->display_lists[2].size == 0,
                      "real state: recorders stay value-initialised (copy-assign no-op)");
    }
    // copy-on-write: a table referenced by a queued slot is not edited in place by the guest
    Gx2DescriptorCopy c;
    c.address = 0x3000;
    c.size = 0x9C;
    cur->pixel_bindings.set(0, c);
    dstate::encode_state(*enc, *cur, d[0], refs[0]);
    const auto* queued = refs[0].pixel_bindings.table();
    c.bytes[0] = 0x77;
    cur->pixel_bindings.set(0, c);
    test::require(cur->pixel_bindings.table() != queued && (*queued)[0].bytes[0] != 0x77,
                  "the slot's reference makes the guest copy the table before its edit");
    const auto st = enc->take();
    std::printf("real state: %llu cmds, %.1f chunks/cmd of %zu, %.0f B/cmd of %zu\n",
                static_cast<unsigned long long>(st.cmds), double(st.chunks) / double(st.cmds),
                dstate::StatePlan::kChunks, double(st.bytes) / double(st.cmds), sizeof(Gx2State));
    test::require(st.full == 1, "only the first command sends every chunk");
}

// Two threads over the real SPSC ring (TSan): the producer encodes into the slot, the consumer applies in ticket
// order and compares with the bytes the producer queued (kept in a side table indexed by ticket).
void test_threads() {
    constexpr size_t N = 2048, kCmds = 20000;
    struct Slot {
        dstate::Delta<N> d;
        uint32_t check{};
    };
    static const dstate::Plan<N> plan({{512, 128}});
    rthread::Ring<Slot> ring(16, 50);
    // a third thread keeps writing the hole (as another core writes its recorder): TSan proves the codec never reads it
    auto cur = std::make_unique<Blob<N>>();
    std::memset(cur->b, 0, N);
    std::atomic<bool> stop{false};
    std::thread hole_writer([&] {
        uint8_t v = 0;
        while (!stop.load(std::memory_order_relaxed)) {
            for (size_t i = 512; i < 640; ++i) cur->b[i] = v;
            ++v;
        }
    });
    auto truth = std::make_unique<std::vector<uint32_t>>(kCmds);
    std::thread producer([&] {
        std::mt19937 rng(77);
        auto enc = std::make_unique<dstate::Encoder<N>>(plan);
        for (size_t c = 0; c < kCmds; ++c) {
            for (uint32_t k = rng() % 5; k-- > 0;) {
                size_t at = rng() % N;
                if (at >= 512 && at < 640) at += 128;
                cur->b[at] = static_cast<uint8_t>(rng());
            }
            uint32_t h = 2166136261u;
            for (size_t i = 0; i < N; ++i)
                if (i < 512 || i >= 640) h = (h ^ cur->b[i]) * 16777619u;
            Slot& s = ring.begin();
            enc->encode(cur->b, s.d);
            s.check = h;
            ring.commit();
        }
    });
    auto dec = std::make_unique<Blob<N>>();
    std::memset(dec->b, 0xEE, N);
    uint64_t bad = 0;
    for (size_t c = 0; c < kCmds;) {
        Slot* s = ring.peek();
        if (s == nullptr) {
            std::this_thread::yield();
            continue;
        }
        dstate::apply(plan, dec->b, s->d);
        uint32_t h = 2166136261u;
        for (size_t i = 0; i < N; ++i)
            if (i < 512 || i >= 640) h = (h ^ dec->b[i]) * 16777619u;
        bad += h != s->check;
        ring.complete();
        ++c;
    }
    producer.join();
    stop.store(true);
    hole_writer.join();
    for (size_t i = 512; i < 640; ++i) bad += dec->b[i] != 0xEE;  // the decoder never wrote the hole
    test::require(bad == 0, "two threads: every rebuilt command equals the queued one");
}

// pmcsmain: dstate::diff_mask (the encoder's dirty-chunk scan: whole-chunk runs compared 64 bytes at a time with
// prefetch, split chunks by segment) must give exactly the chunks chunk_equal calls different, for objects with
// and without holes, odd sizes, and edits in hole bytes (never a difference). The encoder built on it must keep
// its stream (same chunks, same bytes, same order) against a reference encoder that uses chunk_equal per chunk.
template <size_t N> void diff_case(const dstate::Plan<N>& plan, uint32_t seed) {
    std::mt19937 rng(seed);
    auto a = std::make_unique<Blob<N>>(), b = std::make_unique<Blob<N>>();
    for (int round = 0; round < 400; ++round) {
        for (auto& x : a->b) x = static_cast<uint8_t>(rng());
        std::memcpy(b->b, a->b, N);
        const int edits = round % 7 == 0 ? 0 : static_cast<int>(rng() % 24);
        for (int e = 0; e < edits; ++e) b->b[rng() % N] ^= static_cast<uint8_t>(1u << (rng() % 8));
        if (round % 5 == 0) b->b[N - 1] ^= 0x80;  // the last (partial) chunk
        typename dstate::Plan<N>::Mask want{}, got{};
        for (size_t c = 0; c < dstate::Plan<N>::kChunks; ++c)
            if (plan.bytes(c) != 0 && !dstate::chunk_equal(plan, c, a->b, b->b)) want[c / 64] |= uint64_t{1} << (c % 64);
        dstate::diff_mask(plan, a->b, b->b, got);
        test::require(got == want, "diff_mask: exactly the chunks chunk_equal calls different");
    }
}

void test_diff_mask() {
    diff_case(dstate::Plan<1000>({}), 1);
    diff_case(dstate::Plan<64 * 64 + 1>({}), 2);
    diff_case(dstate::Plan<4096>({{100, 40}, {1024, 384}, {4096 - 70, 20}}), 3);
    diff_case(dstate::Plan<256>({{10, 4}, {20, 4}, {64, 64}, {200, 100 - 44}}), 4);
    diff_case(dstate::state_plan(), 5);
    // hole bytes never count
    constexpr size_t N = 4096;
    static const dstate::Plan<N> plan({{100, 40}, {1024, 384}});
    auto a = std::make_unique<Blob<N>>(), b = std::make_unique<Blob<N>>();
    std::memset(a->b, 1, N);
    std::memcpy(b->b, a->b, N);
    for (size_t i = 1024; i < 1024 + 384; ++i) b->b[i] = 9;
    for (size_t i = 100; i < 140; ++i) b->b[i] = 9;
    dstate::Plan<N>::Mask m{};
    m[0] = 77;
    dstate::diff_mask(plan, a->b, b->b, m);
    test::require(m == dstate::Plan<N>::Mask{}, "diff_mask: edits inside holes are no difference (mask cleared)");

    // encoder stream against a reference encoder (chunk_equal per chunk), real Gx2State plan, drop fault on and off
    for (const bool drop : {false, true}) {
        constexpr size_t S = sizeof(Gx2State);
        const auto& sp = dstate::state_plan();
        std::mt19937 rng(drop ? 11 : 12);
        auto cur = std::make_unique<Blob<S>>();
        for (auto& x : cur->b) x = static_cast<uint8_t>(rng());
        auto enc = std::make_unique<dstate::Encoder<S>>(sp);
        auto ref_shadow = std::make_unique<Blob<S>>();
        bool ref_valid = false;
        uint64_t ref_fault = 0;
        dstate::Delta<S> d;
        for (int cmd = 0; cmd < 3000; ++cmd) {
            for (uint32_t k = rng() % 12; k-- > 0;) cur->b[rng() % S] = static_cast<uint8_t>(rng());
            enc->encode(cur->b, d, drop);
            // reference
            typename dstate::Plan<S>::Mask rmask{};
            std::vector<uint8_t> rbytes;
            for (size_t c = 0; c < dstate::Plan<S>::kChunks; ++c) {
                if (sp.bytes(c) == 0) continue;
                if (ref_valid && dstate::chunk_equal(sp, c, cur->b, ref_shadow->b)) continue;
                const bool dropped = drop && ++ref_fault % 7 == 0;
                for (size_t i = 0; i < sp.segs(c); ++i) {
                    const auto& sg = sp.seg(c, i);
                    std::memcpy(ref_shadow->b + sg.off, cur->b + sg.off, sg.len);
                    if (!dropped) rbytes.insert(rbytes.end(), cur->b + sg.off, cur->b + sg.off + sg.len);
                }
                if (!dropped) rmask[c / 64] |= uint64_t{1} << (c % 64);
            }
            ref_valid = true;
            test::require(d.mask == rmask && d.len == rbytes.size() &&
                              std::memcmp(d.bytes.data(), rbytes.data(), rbytes.size()) == 0,
                          "encoder on diff_mask: same chunks, bytes and order as the per-chunk reference");
            test::require(dstate::equal(sp, enc->shadow(), ref_shadow->b), "encoder shadow = reference shadow");
        }
    }
    // speed note (host): full-object scans per second, unchanged object (the common case: ~4 % of chunks change)
    {
        constexpr size_t S = sizeof(Gx2State);
        const auto& sp = dstate::state_plan();
        auto a = std::make_unique<Blob<S>>(), b = std::make_unique<Blob<S>>();
        std::memset(a->b, 3, S);
        std::memcpy(b->b, a->b, S);
        constexpr int kIter = 20000;
        uint64_t sink = 0;
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < kIter; ++i) {
            a->b[(i * 64) % S] ^= 1;
            for (size_t c = 0; c < dstate::Plan<S>::kChunks; ++c) sink += sp.bytes(c) != 0 && !dstate::chunk_equal(sp, c, a->b, b->b);
        }
        auto t1 = std::chrono::steady_clock::now();
        for (int i = 0; i < kIter; ++i) {
            a->b[(i * 64) % S] ^= 1;
            dstate::Plan<S>::Mask m;
            dstate::diff_mask(sp, a->b, b->b, m);
            sink += m[0] & 1;
        }
        auto t2 = std::chrono::steady_clock::now();
        const double per_old = std::chrono::duration<double, std::nano>(t1 - t0).count() / kIter;
        const double per_new = std::chrono::duration<double, std::nano>(t2 - t1).count() / kIter;
        std::printf("diff_mask: %zu B object, per-chunk %.0f ns, diff_mask %.0f ns per scan (sink %llu)\n", S, per_old,
                    per_new, static_cast<unsigned long long>(sink));
    }
}

}  // namespace

int main() {
    test_layout();
    test_streams();
    test_real_state();
    test_threads();
    test_diff_mask();
    std::printf("draw_delta_state_test: ok\n");
    return 0;
}
