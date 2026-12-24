// yoshidraw NWIIU_SO_BATCH (so_batch.h): batched stream-out. Synthetic data:
// range tracking, the read / cap / idle flush rules, batch-absolute output
// bases, and a CPU model showing that a batched schedule leaves every reader
// and the final memory exactly as one-round-trip-per-draw does.
#include "runtime/so_batch.h"
#include "runtime/render_thread.h"
#include "test_support.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

namespace {
using namespace nwii::runtime;
using sobatch::Batch;
using sobatch::Job;

Job job_writing(uint32_t address, uint32_t bytes, uint32_t out_dword, uint32_t input_bytes = 64) {
    Job j;
    j.input.assign(input_bytes, 0);
    j.vertices = bytes / 4;
    j.writes[0] = {address, bytes, out_dword};
    j.write_count = 1;
    return j;
}

void test_parse() {
    test::require(sobatch::parse_mode(nullptr) == 0, "unset = off");
    test::require(sobatch::parse_mode("") == 0 && sobatch::parse_mode("0") == 0, "0 / empty = off");
    test::require(sobatch::parse_mode("1") == 1, "1 = on");
    test::require(sobatch::parse_mode("2") == 2, "2 = own queue");
    test::require(sobatch::parse_hoist(nullptr) == 0 && sobatch::parse_hoist("0") == 0, "hoist off");
    test::require(sobatch::parse_hoist("1") == 256 && sobatch::parse_hoist("64") == 64, "hoist depth");
    test::require(sobatch::parse_hoist("99999") == 2048, "hoist depth capped at the ring");
}

void test_ranges() {
    Batch b;
    test::require(!b.overlaps(0x1000, 0x100), "empty batch overlaps nothing");
    b.add(job_writing(0x1000, 0x100, 0));
    b.add(job_writing(0x1100, 0x80, 64));  // appends: merged
    b.add(job_writing(0x8000, 0x10, 96));
    test::require(b.size() == 3, "three jobs");
    test::require(b.overlaps(0x1000, 1) && b.overlaps(0x117F, 1), "inside the merged range");
    test::require(!b.overlaps(0x1180, 0x10), "just after the merged range");
    test::require(!b.overlaps(0x0F00, 0x100), "ends exactly where the range starts");
    test::require(b.overlaps(0x0F00, 0x101), "one byte into the range");
    test::require(b.overlaps(0x7FF0, 0x20), "straddles the second range");
    test::require(!b.overlaps(0x2000, 0x5000), "gap between the ranges");
    test::require(!b.overlaps(0x1000, 0), "empty read");
    b.clear();
    test::require(b.empty() && !b.overlaps(0x1000, 0x100) && b.out_dwords() == 0, "clear resets");
}

void test_reserve() {
    Batch b;
    test::require(b.reserve_out(30) == 0, "first job at 0");
    test::require(b.reserve_out(12) == 30, "next job after the first");
    test::require(b.out_dwords() == 42, "total");
}

void test_reads_pending() {
    Batch b;
    b.add(job_writing(0x20000000, 0x1000, 0));
    Gx2State s{};
    test::require(!b.reads_pending(s), "nothing bound");
    s.attribute_buffers[3] = {true, 0x20000800, 0x100, 24};
    test::require(b.reads_pending(s), "attribute buffer inside the output");
    s.attribute_buffers[3].valid = false;
    test::require(!b.reads_pending(s), "invalid attribute slot ignored");
    s.last_draw.indexed = true;
    s.last_draw.indices = 0x1FFFFFF0;
    s.last_draw.count = 8;  // 32 bytes conservatively: reaches 0x20000010
    test::require(b.reads_pending(s), "index buffer reaching into the output");
    s.last_draw.indexed = false;
    test::require(!b.reads_pending(s), "non-indexed draw ignores the index pointer");
    s.vertex_uniform_blocks[2] = {true, 0x20000F00, 0x200};
    test::require(b.reads_pending(s), "vertex uniform block");
    s.vertex_uniform_blocks[2].valid = false;
    s.pixel_uniform_blocks[0] = {true, 0x20000000, 0x10};
    test::require(b.reads_pending(s), "pixel uniform block");
    s.pixel_uniform_blocks[0].valid = false;
    s.pixel_texture_addresses[1] = 0x20000400;
    test::require(b.reads_pending(s), "texture base in the output");
    s.pixel_texture_addresses[1] = 0x30000000;
    s.vertex_texture_addresses[0] = 0x20000FFF;
    test::require(b.reads_pending(s), "vertex texture base");
    s.vertex_texture_addresses[0] = 0;
    test::require(!b.reads_pending(s), "unrelated texture");
}

void test_cap() {
    Batch b;
    sobatch::Limits lim{2, 1u << 20};
    test::require(!b.full_for(1u << 30, 1u << 28, lim), "empty batch always takes a job");
    b.add(job_writing(0x1000, 0x40, 0));
    test::require(!b.full_for(64, 16, lim), "room for a second job");
    b.add(job_writing(0x2000, 0x40, 16));
    test::require(b.full_for(64, 16, lim), "job cap");
    Batch c;
    c.add(job_writing(0x1000, 0x40, 0, 1000));
    test::require(c.full_for(1u << 20, 0, lim), "byte cap");
}

void test_idle_rule() {
    using sobatch::flush_before_complete;
    test::require(!flush_before_complete(false, 5, 4, 5), "nothing pending: no flush");
    test::require(flush_before_complete(true, 5, 4, 0), "last queued command: flush");
    test::require(!flush_before_complete(true, 9, 4, 0), "more queued, nobody waits: keep batching");
    test::require(flush_before_complete(true, 9, 4, 5), "the guest waits for this command: flush");
    test::require(!flush_before_complete(true, 9, 4, 7), "the guest waits for a later command");
}

// CPU model: a stream-out job writes value(seed, i) to its range; draws read
// ranges. Sequential = flush after each job. Batched = the renderer rules
// (read overlap, non-draw, idle at the end).
struct Op {
    enum Kind { So, Draw, Clear } kind;
    uint32_t address, words, seed;
};
using Mem = std::map<uint32_t, uint32_t>;

uint32_t value(uint32_t seed, uint32_t i) { return seed * 2654435761u + i * 40503u; }

void apply(Mem& m, const Op& op) {
    for (uint32_t i = 0; i < op.words; ++i) m[op.address + 4 * i] = value(op.seed, i);
}

std::vector<uint32_t> read(const Mem& m, const Op& op) {
    std::vector<uint32_t> r;
    for (uint32_t i = 0; i < op.words; ++i) {
        const auto it = m.find(op.address + 4 * i);
        r.push_back(it == m.end() ? 0 : it->second);
    }
    return r;
}

void run(const std::vector<Op>& ops, bool batched, Mem& mem, std::vector<std::vector<uint32_t>>& reads,
         uint32_t& waits) {
    Batch b;
    std::vector<Op> pending;
    waits = 0;
    const auto flush = [&] {
        if (b.empty()) return;
        ++waits;
        for (const auto& p : pending) apply(mem, p);
        pending.clear();
        b.clear();
    };
    for (const auto& op : ops) {
        if (op.kind == Op::Clear) {
            flush();
            continue;
        }
        Gx2State s{};
        if (op.kind == Op::Draw) s.attribute_buffers[0] = {true, op.address, op.words * 4, 16};
        if (b.reads_pending(s)) flush();
        if (op.kind == Op::So) {
            Job j = job_writing(op.address, op.words * 4, b.reserve_out(op.words));
            b.add(std::move(j));
            pending.push_back(op);
            if (!batched) flush();
        } else {
            reads.push_back(read(mem, op));
        }
    }
    flush();  // idle
}

void test_equivalence() {
    const std::vector<Op> ops{
        {Op::So, 0x1000, 16, 1}, {Op::So, 0x1040, 16, 2}, {Op::So, 0x2000, 8, 3},
        {Op::Draw, 0x5000, 4, 0},   // unrelated: no flush
        {Op::Draw, 0x1020, 16, 0},  // reads job 1 + 2 output
        {Op::So, 0x1000, 16, 4},    // overwrites job 1's range
        {Op::So, 0x1000, 4, 5},     // overlaps the pending job 4: later wins
        {Op::Draw, 0x1000, 16, 0},
        {Op::So, 0x3000, 8, 6}, {Op::Clear, 0, 0, 0},
        {Op::Draw, 0x3000, 8, 0},
        {Op::So, 0x4000, 8, 7},     // pending at the end: idle flush
    };
    Mem seq, bat;
    std::vector<std::vector<uint32_t>> rs, rb;
    uint32_t ws = 0, wb = 0;
    run(ops, false, seq, rs, ws);
    run(ops, true, bat, rb, wb);
    test::require(rs == rb, "every draw reads the same words batched and sequential");
    test::require(seq == bat, "final memory identical");
    test::require(ws == 7 && wb == 4, "7 round trips -> 4 (read, read, clear, idle)");
    test::require(rb[1][0] == value(1, 8) && rb[1][15] == value(2, 7), "read spans two jobs");
    test::require(rb[2][0] == value(5, 0) && rb[2][4] == value(4, 4), "overlapping later job wins");
}
// Ring::peek_ahead (hoist look-ahead) and waiting_ticket (Idle rule input).
void test_ring_peek_ahead() {
    rthread::Ring<int> ring(8, 0);
    test::require(ring.peek_ahead(0) == nullptr, "empty ring");
    for (int i = 0; i < 3; ++i) {
        ring.begin() = 10 + i;
        ring.commit();
    }
    test::require(ring.peek_ahead(0) == ring.peek() && *ring.peek_ahead(0) == 10, "0 = oldest");
    test::require(*ring.peek_ahead(2) == 12 && ring.peek_ahead(3) == nullptr, "newest published");
    ring.complete();
    test::require(*ring.peek_ahead(0) == 11 && *ring.peek_ahead(1) == 12 && ring.peek_ahead(2) == nullptr,
                  "moves with the tail");
    test::require(ring.waiting_ticket() == 0, "nobody parked");
    test::require(sobatch::flush_before_complete(true, ring.submitted(), ring.completed(),
                                                 ring.waiting_ticket()) == false,
                  "two commands queued: keep batching");
}
void test_hoist_war_guard() {
    std::vector<sobatch::Range> reads;
    Gx2State d{};
    d.attribute_buffers[2] = {true, 0x5000, 0x600, 24};  // the yarn draw reads the records
    d.pixel_texture_addresses[0] = 0x9000;
    sobatch::add_draw_reads(d, reads);
    test::require(reads.size() == 2, "attribute + texture reads");
    Gx2StreamOutState so{};
    so.draw_mask = 1;
    so.draw_address[0] = 0x5000;
    so.draw_bytes[0] = 0x600;
    test::require(sobatch::writes_overlap(so, reads), "next object's records reuse the read buffer: no hoist");
    so.draw_address[0] = 0x5600;
    test::require(!sobatch::writes_overlap(so, reads), "records after the read range: hoist ok");
    so.draw_address[0] = 0x8FFF;
    so.draw_bytes[0] = 2;
    test::require(sobatch::writes_overlap(so, reads), "touches a texture base");
    so.draw_mask = 0;
    test::require(!sobatch::writes_overlap(so, reads), "no buffer written");
}
}  // namespace

int main() {
    test_hoist_war_guard();
    test_ring_peek_ahead();
    test_parse();
    test_ranges();
    test_reserve();
    test_reads_pending();
    test_cap();
    test_idle_rule();
    test_equivalence();
    std::puts("so_batch_test: ok");
    return 0;
}
