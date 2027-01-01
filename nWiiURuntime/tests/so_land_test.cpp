// nusoport2 (2026-12-29): so_land.h. Synthetic data only.
// 1. soland::merge = the union of its input (bitmap reference), sorted, disjoint, no empty spans.
// 2. soreuse::input_span covers every byte a decode of [first, first + vertices) can read (elements <= 16 bytes,
//    offsets in [min_off, max_off], stride 0 = one element) and refuses ranges crossing 2^32.
// 3. soreuse::Table on a model guest (4 KiB-page write generations, a render-thread capture epoch, record
//    buffers sharing pages with inputs): a hit is only ever returned when recomputing gives the stored records
//    byte for byte, over random sequences of input / uniform / output / shape changes, late writes and
//    unreadable outputs; and every single-cause change misses with its own reason.
#include "runtime/so_land.h"
#include "test_support.h"

#include <cstdio>
#include <random>
#include <string>
#include <vector>

namespace {
using namespace nwii::runtime;

void test_merge() {
    std::mt19937 rng(7);
    for (int round = 0; round < 4000; ++round) {
        std::vector<soland::Span> in;
        const int n = rng() % 7;
        std::vector<bool> ref(600, false);
        for (int i = 0; i < n; ++i) {
            const uint64_t b = rng() % 500, e = b + (rng() % 5 == 0 ? 0 : rng() % 40);  // some empty
            in.push_back({b, e});
            for (uint64_t x = b; x < e; ++x) ref[x] = true;
        }
        const auto out = soland::merge(in);
        std::vector<bool> got(600, false);
        for (size_t i = 0; i < out.size(); ++i) {
            test::require(out[i].end > out[i].begin, "merge: no empty span");
            if (i) test::require(out[i].begin > out[i - 1].end, "merge: sorted, disjoint, not touching");
            for (uint64_t x = out[i].begin; x < out[i].end; ++x) got[x] = true;
        }
        test::require(got == ref, "merge: union kept");
    }
    test::require(soland::merge({{10, 20}, {20, 30}}) == std::vector<soland::Span>{{10, 30}}, "merge: touching joined");
    test::require(soland::merge({{10, 20}, {21, 30}}).size() == 2, "merge: gap kept");
    test::require(soland::merge({}).empty(), "merge: empty");
}

void test_input_span() {
    std::mt19937 rng(11);
    for (int round = 0; round < 20000; ++round) {
        const uint32_t address = (rng() % 4 == 0) ? 0xFFFF0000u + rng() % 0x10000 : rng() % 0x40000000u;
        const uint32_t stride = (rng() % 5 == 0) ? 0 : 4 * (1 + rng() % 32);
        const uint32_t a = rng() % 64, b = rng() % 64;
        const uint32_t lo = std::min(a, b), hi = std::max(a, b);
        const uint32_t first = rng() % 300, vertices = 1 + rng() % 200;
        const auto r = soreuse::input_span(address, stride, lo, hi, first, vertices);
        // every byte a decode may read
        const uint64_t min_byte = uint64_t{address} + lo + (stride ? uint64_t{first} * stride : 0);
        const uint64_t max_end = uint64_t{address} + hi + (stride ? uint64_t{first + vertices - 1} * stride : 0) + 16;
        if (!r) {
            test::require(uint64_t{address} + hi + (stride ? (uint64_t{first} + vertices) * stride : 0) + 16 >
                              (uint64_t{1} << 32),
                          "input_span: refusal = crosses 2^32");
            continue;
        }
        test::require(r->address <= min_byte, "input_span: starts at or before the first byte read");
        test::require(uint64_t{r->address} + r->size >= max_end, "input_span: ends at or after the last byte read");
        test::require(uint64_t{r->address} + r->size <= (uint64_t{1} << 32), "input_span: inside 2^32");
    }
    test::require(!soreuse::input_span(0xFFFFFFF8u, 0, 0, 0, 0, 1).has_value(), "input_span: crossing refused");
    test::require(soreuse::input_span(0xFFFFFFF0u, 0, 0, 0, 0, 1).has_value(), "input_span: ending at 2^32 kept");
    test::require(!soreuse::input_span(0, 0xFFFFFFFCu, 0, 0, 0xFFFFFFFFu, 0xFFFFFFFFu).has_value(),
                  "input_span: first + vertices past 2^32 refused (no uint64 wrap)");
    test::require(soreuse::input_span(0x1000, 0, 8, 8, 5, 100)->address == 0x1008, "input_span: stride 0 ignores first");
    test::require(soreuse::input_span(0x1000, 0, 8, 8, 5, 100)->size == 16, "input_span: stride 0 = one element");
}

// ---- model guest for the table
constexpr uint32_t kPage = 4096, kMem = 16 * kPage;
struct Guest {
    std::vector<uint8_t> mem = std::vector<uint8_t>(kMem, 0);
    std::vector<uint32_t> page_gen = std::vector<uint32_t>(kMem / kPage, 0);
    uint32_t clock = 1;
    std::vector<bool> unreadable = std::vector<bool>(kMem / kPage, false);
    void write(uint32_t a, const std::vector<uint8_t>& bytes) {  // bytes first, then the bump (GenNoteWrite)
        for (size_t i = 0; i < bytes.size(); ++i) mem[a + i] = bytes[i];
        bump(a, static_cast<uint32_t>(bytes.size()));
    }
    void bump(uint32_t a, uint32_t n) {
        if (n == 0) return;
        const uint32_t g = ++clock;
        for (uint32_t p = a / kPage; p <= (a + n - 1) / kPage; ++p) page_gen[p] = std::max(page_gen[p], g);
    }
    uint32_t gen(uint32_t a, uint32_t n) const {
        uint32_t g = 0;
        for (uint32_t p = a / kPage; p <= (a + n - 1) / kPage && p < page_gen.size(); ++p) g = std::max(g, page_gen[p]);
        return g;
    }
    bool read(uint32_t a, uint32_t n, uint8_t* dst) const {
        for (uint32_t p = a / kPage; p <= (a + n - 1) / kPage; ++p)
            if (unreadable[p]) return false;
        std::memcpy(dst, mem.data() + a, n);
        return true;
    }
};

// A job: records = f(kernel, params, uniforms, input bytes, previous target bytes for the uncovered words).
struct Job {
    soreuse::Shape shape;
    std::vector<uint32_t> uni;
    std::vector<soreuse::Range> inputs;
};
std::vector<uint8_t> compute(const Guest& g, const Job& j, bool partial) {
    uint64_t h = j.shape.kernel * 0x9E3779B97F4A7C15ull;
    for (uint32_t u : j.uni) h = (h ^ u) * 0x100000001b3ull;
    for (const auto& r : j.inputs)
        for (uint32_t i = 0; i < r.size; ++i) h = (h ^ g.mem[r.address + i]) * 0x100000001b3ull;
    for (uint32_t p : j.shape.params) h = (h ^ p) * 0x100000001b3ull;
    std::vector<uint8_t> out;
    for (uint32_t b = 0; b < 4; ++b) {
        if ((j.shape.out_mask & (1u << b)) == 0 || j.shape.out_bytes[b] == 0) continue;
        for (uint32_t i = 0; i < j.shape.out_bytes[b]; ++i) {
            // partial kernels keep every 4th byte of the target (words the kernel does not export)
            if (partial && i % 4 == 3) out.push_back(g.mem[j.shape.out_address[b] + i]);
            else out.push_back(static_cast<uint8_t>((h >> ((i % 8) * 8)) + i * 31 + b));
        }
    }
    return out;
}
void land(Guest& g, const Job& j, const std::vector<uint8_t>& out) {
    size_t at = 0;
    for (uint32_t b = 0; b < 4; ++b) {
        if ((j.shape.out_mask & (1u << b)) == 0 || j.shape.out_bytes[b] == 0) continue;
        g.write(j.shape.out_address[b], std::vector<uint8_t>(out.begin() + at, out.begin() + at + j.shape.out_bytes[b]));
        at += j.shape.out_bytes[b];
    }
}
Job make_job(std::mt19937& rng, int id) {
    Job j;
    j.shape.kernel = 0x1000 + id % 3;
    j.shape.params = {static_cast<uint32_t>(8 + id), 2, static_cast<uint32_t>(id), 0, 0, 0, 0, 0, 4, 0, 0, 0};
    j.shape.out_mask = 1u | (id % 2 ? 4u : 0u);
    // records of different jobs share pages with each other and with inputs (page 8..11)
    j.shape.out_address[0] = 8 * kPage + id * 200;
    j.shape.out_bytes[0] = 64 + id * 8;
    if (j.shape.out_mask & 4u) {
        j.shape.out_address[2] = 12 * kPage + id * 120;
        j.shape.out_bytes[2] = 32;
    }
    j.shape.attrs = {0, 1, static_cast<uint32_t>(id) * 512, 16, 4096};
    j.uni.resize(4 + rng() % 4);
    for (auto& u : j.uni) u = rng() % 3;
    j.inputs = {{static_cast<uint32_t>(id) * 512, 300}, {static_cast<uint32_t>(10 * kPage + id * 64), 48}};
    return j;
}

void test_table_model(uint32_t seed, bool partial) {
    std::mt19937 rng(seed);
    Guest g;
    for (auto& b : g.mem) b = static_cast<uint8_t>(rng());
    std::vector<Job> jobs;
    for (int i = 0; i < 8; ++i) jobs.push_back(make_job(rng, i));
    soreuse::Table t(6);  // smaller than the job count: overflow clears are exercised
    uint64_t hits = 0, checked = 0;
    uint32_t epoch = g.clock;
    for (int step = 0; step < 30000; ++step) {
        const uint32_t what = rng() % 40;
        if (what == 0) {  // guest writes an input range (notified)
            const auto& r = jobs[rng() % jobs.size()].inputs[rng() % 2];
            std::vector<uint8_t> v(1 + rng() % 8);
            for (auto& b : v) b = static_cast<uint8_t>(rng() % 2);  // often the same bytes again
            g.write(r.address + rng() % (r.size - v.size()), v);
        } else if (what == 1) {  // somebody writes a record buffer
            const auto& s = jobs[rng() % jobs.size()].shape;
            g.write(s.out_address[0] + rng() % s.out_bytes[0], {static_cast<uint8_t>(rng())});
        } else if (what == 2) {  // a uniform word changes
            auto& j = jobs[rng() % jobs.size()];
            j.uni[rng() % j.uni.size()] = rng() % 3;
        } else if (what == 3) {  // the render thread catches up to a newer capture
            epoch = g.clock;
        } else if (what == 4) {  // a page flips readability
            const uint32_t p = rng() % g.unreadable.size();
            g.unreadable[p] = !g.unreadable[p];
        } else if (what == 5) {  // a bump with no byte change (DCFlush of unchanged data)
            g.bump(rng() % (kMem - 64), 1 + rng() % 64);
        } else if (what == 6) {  // shape: the draw moves its first vertex
            auto& j = jobs[rng() % jobs.size()];
            j.shape.params[2] ^= 1;
        } else {
            const auto& j = jobs[rng() % jobs.size()];
            // the bytes this command reads = live memory only if nothing moved after its capture
            const auto p = t.probe(j.shape, j.uni, j.inputs, true, epoch,
                                   [&](uint32_t a, uint32_t n) { return g.gen(a, n); },
                                   [&](uint32_t a, uint32_t n, uint8_t* d) { return g.read(a, n, d); }, step);
            const auto fresh = compute(g, j, partial);
            if (p.hit) {
                ++hits;
                ++checked;
                test::require(t.hit_output() != nullptr && *t.hit_output() == fresh,
                              "table: a hit names exactly the records a recompute gives");
                continue;  // skipped: nothing lands
            }
            land(g, j, fresh);
            t.store(j.shape, j.uni, j.inputs, p, fresh, step);
        }
    }
    test::require(hits > 1000, "table model: reuse happens (" + std::to_string(hits) + " hits)");
    test::require(t.stats().dropped > 0, "table model: overflow clears exercised");
    test::require(t.stats().misses[soreuse::kInputLate] > 0 && t.stats().misses[soreuse::kOutput] > 0 &&
                      t.stats().misses[soreuse::kInputGen] > 0 && t.stats().misses[soreuse::kUniforms] > 0,
                  "table model: every miss kind seen");
    std::printf("  table model seed %u partial %d: %llu hits checked\n", seed, partial ? 1 : 0,
                static_cast<unsigned long long>(checked));
}

// One cause at a time: each miss reason, then a clean hit.
void test_table_reasons() {
    std::mt19937 rng(3);
    Guest g;
    for (auto& b : g.mem) b = static_cast<uint8_t>(rng());
    Job j = make_job(rng, 1);
    soreuse::Table t;
    uint32_t epoch = g.clock;
    const auto gen = [&](uint32_t a, uint32_t n) { return g.gen(a, n); };
    const auto rd = [&](uint32_t a, uint32_t n, uint8_t* d) { return g.read(a, n, d); };
    const auto run = [&](uint64_t swap) {
        const auto p = t.probe(j.shape, j.uni, j.inputs, true, epoch, gen, rd, swap);
        if (!p.hit) {
            const auto out = compute(g, j, false);
            land(g, j, out);
            t.store(j.shape, j.uni, j.inputs, p, out, swap);
        }
        return p;
    };
    test::require(run(1).why == soreuse::kNew, "reason: new");
    test::require(run(2).hit, "reason: unchanged job hits");
    test::require(!t.probe(j.shape, j.uni, j.inputs, false, epoch, gen, rd, 3).hit, "reason: no gen map never hits");
    test::require(t.stats().misses[soreuse::kNoGen] == 1, "reason: nogen counted");
    j.uni[0] ^= 1;
    test::require(run(3).why == soreuse::kUniforms, "reason: uniform word");
    test::require(run(4).hit, "reason: hit again");
    g.write(j.inputs[0].address + 5, {g.mem[j.inputs[0].address + 5]});  // same byte, bumped: gen moved
    epoch = g.clock;
    test::require(run(5).why == soreuse::kInputGen, "reason: input generation");
    test::require(run(6).hit, "reason: hit again 2");
    g.write(j.inputs[1].address, {1, 2, 3});  // after the command's capture epoch
    test::require(run(7).why == soreuse::kInputLate, "reason: input written after the capture");
    test::require(t.stats().store_refused == 1, "reason: late inputs are not stored");
    test::require(run(8).why == soreuse::kNew, "reason: refused store removed the entry");
    epoch = g.clock;
    test::require(run(9).why == soreuse::kNew, "reason: stored again once caught up");
    test::require(run(12).hit, "reason: hit after catching up");
    g.mem[j.shape.out_address[0] + 3] ^= 0xFF;  // record bytes changed (even without a bump)
    test::require(run(13).why == soreuse::kOutput, "reason: records changed in guest memory");
    test::require(run(14).hit, "reason: hit after relanding");
    g.unreadable[j.shape.out_address[0] / kPage] = true;
    test::require(run(15).why == soreuse::kOutput, "reason: unreadable records");
    g.unreadable[j.shape.out_address[0] / kPage] = false;
    run(16);
    auto s2 = j.shape;
    j.shape.attrs[3] = 32;  // stride differs, same identity
    test::require(run(17).why == soreuse::kNew, "reason: attribute binding = its own entry");
    j.shape = s2;
    j.inputs[0].size += 4;
    test::require(run(18).why == soreuse::kShape, "reason: input range");
    test::require(run(19).hit, "reason: final hit");
    j.inputs[1].size -= 4;  // input range alone (shape unchanged)
    test::require(run(20).why == soreuse::kShape, "reason: input range alone");
    test::require(t.hit_output() == nullptr, "reason: no hit output after a miss");
    test::require(run(21).hit, "reason: hit after input range");
    test::require(t.hit_output() != nullptr, "reason: hit output after a hit");
    t.sweep(21, 600);
    test::require(run(19).hit, "reason: hit before sweep test");
    // sweep
    t.sweep(19 + 600, 600);
    test::require(t.size() == 1, "sweep: recent entry kept");
    t.sweep(19 + 601, 600);
    test::require(t.size() == 0, "sweep: idle entry dropped");
    test::require(t.hit_output() == nullptr, "sweep: no dangling hit");
}

// A single-buffer job: an unreadable record page misses even right after a hit read the same bytes.
void test_unreadable_after_hit() {
    std::mt19937 rng(5);
    Guest g;
    for (auto& b : g.mem) b = static_cast<uint8_t>(rng());
    Job j = make_job(rng, 0);
    test::require(j.shape.out_mask == 1u, "unreadable: one buffer");
    soreuse::Table t;
    const auto gen = [&](uint32_t a, uint32_t n) { return g.gen(a, n); };
    const auto rd = [&](uint32_t a, uint32_t n, uint8_t* d) { return g.read(a, n, d); };
    auto p = t.probe(j.shape, j.uni, j.inputs, true, g.clock, gen, rd, 1);
    const auto out = compute(g, j, false);
    land(g, j, out);
    t.store(j.shape, j.uni, j.inputs, p, out, 1);
    test::require(t.probe(j.shape, j.uni, j.inputs, true, g.clock, gen, rd, 2).hit, "unreadable: hit first");
    g.unreadable[j.shape.out_address[0] / kPage] = true;
    p = t.probe(j.shape, j.uni, j.inputs, true, g.clock, gen, rd, 3);
    test::require(!p.hit && p.why == soreuse::kOutput, "unreadable: miss");
}

// Age: an unchanged job is recomputed at least every max_age swaps; byte budget: the table clears past it.
void test_age_and_budget() {
    std::mt19937 rng(9);
    Guest g;
    for (auto& b : g.mem) b = static_cast<uint8_t>(rng());
    Job j = make_job(rng, 2);
    const auto gen = [&](uint32_t a, uint32_t n) { return g.gen(a, n); };
    const auto rd = [&](uint32_t a, uint32_t n, uint8_t* d) { return g.read(a, n, d); };
    soreuse::Table t(4096, size_t{32} << 20, 8);
    uint64_t last_store = 0, max_gap = 0, ages = 0;
    for (uint64_t swap = 1; swap < 400; ++swap) {
        const auto p = t.probe(j.shape, j.uni, j.inputs, true, g.clock, gen, rd, swap);
        if (p.hit) continue;
        if (p.why == soreuse::kAge) ++ages;
        if (last_store) max_gap = std::max(max_gap, swap - last_store);
        last_store = swap;
        const auto out = compute(g, j, false);
        land(g, j, out);
        t.store(j.shape, j.uni, j.inputs, p, out, swap);
    }
    test::require(ages > 30, "age: recomputes happen");
    test::require(max_gap <= 8 && max_gap >= 4, "age: at most max_age swaps between recomputes");
    test::require(t.stats().hits > 200, "age: still mostly hits");
    // budget: entries of ~ (uni + records) bytes; a 1 KiB budget holds only a few
    soreuse::Table small(4096, 1024, 32);
    for (int i = 0; i < 40; ++i) {
        Job k = make_job(rng, i % 8);
        k.shape.params[2] = 1000 + i;  // a new identity each time
        const auto p = small.probe(k.shape, k.uni, k.inputs, true, g.clock, gen, rd, 1);
        small.store(k.shape, k.uni, k.inputs, p, compute(g, k, false), 1);
        test::require(small.bytes() <= 1024 || small.size() == 1, "budget: bytes kept within the budget");
    }
    test::require(small.stats().dropped > 0, "budget: clears happen");
    size_t before = small.bytes();
    small.sweep(10000, 1);
    test::require(small.size() == 0 && small.bytes() == 0 && before > 0, "budget: sweep returns the bytes");
}

void test_verify_counts() {
    soreuse::Table t;
    std::vector<uint8_t> a(64, 1), b = a;
    t.verify(a, b);
    test::require(t.stats().verify_jobs == 1 && t.stats().verify_bad_jobs == 0, "verify: equal");
    b[5] ^= 1;
    b[63] ^= 1;
    t.verify(a, b);
    test::require(t.stats().verify_bad_jobs == 1 && t.stats().verify_bad_words == 2, "verify: two words");
    std::vector<uint8_t> c(10, 1), d(10, 1);
    d[9] = 0;
    t.verify(c, d);
    test::require(t.stats().verify_bad_words == 3, "verify: tail bytes");
    t.verify(c, a);
    test::require(t.stats().verify_bad_jobs == 3, "verify: size differs");
}

void test_parse() {
    test::require(soland::parse_mode(nullptr) == 0 && soland::parse_mode("") == 0 && soland::parse_mode("0") == 0,
                  "parse: off");
    test::require(soland::parse_mode("1") == 1 && soreuse::parse_mode("2") == 2 && soreuse::parse_mode("x") == 1,
                  "parse: on / verify");
}
}  // namespace

int main() {
    test_parse();
    test_merge();
    test_input_span();
    test_verify_counts();
    test_table_reasons();
    test_unreadable_after_hit();
    test_age_and_budget();
    for (uint32_t seed : {1u, 2u, 3u})
        for (bool partial : {false, true}) test_table_model(seed, partial);
    std::puts("so_land_test ok");
    return 0;
}
