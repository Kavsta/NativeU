// nxstage NWIIU_NX_GX2_STAGE: staging stream unit tests (synthetic records, no runtime).
#include "runtime/gx2_stage.h"

#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using namespace nwii::runtime::gx2stage;

namespace {
int g_fail = 0;
void require(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++g_fail;
    }
}

constexpr uint32_t kSame = 1, kUni = 2, kNone = 3;
Merge merge_of(uint32_t cmd) { return cmd == kSame ? Merge::same : cmd == kUni ? Merge::uniform : Merge::none; }

// Append a Ref to the stream as the recorder does (payload filled after append).
void push(Stream& s, Stats& st, const Ref& r) {
    In in;
    in.command = r.command;
    in.gpr = r.gpr.data();
    in.fpr = r.fpr.data();
    in.stack = r.stack.data();
    in.nstack = r.nstack;
    in.bytes = static_cast<uint32_t>(r.data.size());
    in.merge = merge_of(r.command);
    if (uint8_t* to = s.append(in, st)) std::memcpy(to, r.data.data(), r.data.size());
}

Ref rec(uint32_t cmd, std::initializer_list<uint32_t> g, std::vector<uint8_t> data = {}) {
    Ref r;
    r.command = cmd;
    size_t i = 0;
    for (auto v : g) r.gpr[i++] = v;
    r.data = std::move(data);
    return r;
}

std::vector<uint8_t> words(uint32_t n, uint32_t seed) {
    std::vector<uint8_t> d(n * 4);
    for (uint32_t i = 0; i < d.size(); ++i) d[i] = static_cast<uint8_t>(seed * 31 + i);
    return d;
}

std::vector<Ref> decode(const Stream& s) {
    std::vector<Ref> out;
    s.for_each([&](const View& v) {
        Ref r;
        r.command = v.command;
        r.gpr = v.gpr;
        r.fpr = v.fpr;
        r.stack = v.stack;
        r.nstack = v.nstack;
        r.data.assign(v.data, v.data + v.bytes);
        out.push_back(std::move(r));
    });
    return out;
}

bool eq(const Ref& a, const Ref& b) {
    return a.command == b.command && a.gpr == b.gpr && a.fpr == b.fpr && a.nstack == b.nstack &&
           a.stack == b.stack && a.data == b.data;
}

void test_roundtrip_and_trim() {
    Stream s;
    Stats st;
    Ref a = rec(kNone, {1, 0, 3, 0, 0, 0, 0, 0});
    a.fpr[2] = 0x3FF0000000000000ull;
    a.nstack = 5;
    a.stack = {9, 8, 7, 6, 5};
    Ref b = rec(kNone, {}, words(3, 1));  // payload, all registers zero
    Ref c = rec(kNone, {0xFFFFFFFFu, 0, 0, 0, 0, 0, 0, 0xAB});
    c.data = {1, 2, 3, 4, 5};  // odd size: padded, decoded exact
    push(s, st, a);
    push(s, st, b);
    push(s, st, c);
    const auto d = decode(s);
    require(d.size() == 3 && eq(d[0], a) && eq(d[1], b) && eq(d[2], c), "round trip incl. trimmed registers");
    require(st.words == (1 + 3 + 6 + 5) + (1 + 1 + 3) + (1 + 1 + 8 + 2), "trimmed word count");
    require(st.stored == 3 && st.calls == 3, "counts");
}

void test_merge_same() {
    Stream s;
    Stats st;
    push(s, st, rec(kSame, {0x100, 2}));
    push(s, st, rec(kSame, {0x100, 2}));  // dropped
    push(s, st, rec(kSame, {0x100, 3}));  // differs: kept
    push(s, st, rec(kNone, {7}));
    push(s, st, rec(kNone, {7}));          // not a mergeable command: kept
    push(s, st, rec(kSame, {0x100, 3}));  // not adjacent to the equal one: kept
    Ref p = rec(kSame, {0x100, 3}, words(2, 5));
    push(s, st, p);
    push(s, st, p);  // payload records are never dropped
    require(st.same == 1 && st.stored == 7, "same: only adjacent equal payload-less setters drop");
    std::vector<Ref> in{rec(kSame, {0x100, 2}), rec(kSame, {0x100, 2}), rec(kSame, {0x100, 3}), rec(kNone, {7}),
                        rec(kNone, {7}), rec(kSame, {0x100, 3}), p, p};
    require(same_records(s, reference_merge(in, merge_of)), "same: stream equals reference merge");
}

void test_merge_uniform() {
    Stream s;
    Stats st;
    std::vector<Ref> in{rec(kUni, {0, 4, 0xA000}, words(4, 1)), rec(kUni, {4, 2, 0xB000}, words(2, 2)),
                        rec(kUni, {6, 1, 0xC000}, words(1, 3)),  // chain of three
                        rec(kUni, {20, 4, 0xD000}, words(4, 4)),  // gap: new record
                        rec(kNone, {1}), rec(kUni, {24, 4, 0xE000}, words(4, 5)),  // other command between: new
                        rec(kUni, {28, 0, 0xF000})};  // zero count: new record, no payload
    for (const auto& r : in) push(s, st, r);
    const auto d = decode(s);
    require(st.uniform == 2 && d.size() == 5, "uniform: contiguous writes merge, gaps / others do not");
    require(d[0].gpr[0] == 0 && d[0].gpr[1] == 7 && d[0].gpr[2] == 0xA000 && d[0].data.size() == 28,
            "uniform: merged range and payload");
    std::vector<uint8_t> cat = words(4, 1);
    for (auto x : words(2, 2)) cat.push_back(x);
    for (auto x : words(1, 3)) cat.push_back(x);
    require(d[0].data == cat, "uniform: payloads back to back");
    require(same_records(s, reference_merge(in, merge_of)), "uniform: stream equals reference merge");
}

void test_chain_overflow_and_reuse() {
    Stream s;
    Stats st;
    std::vector<Ref> in;
    for (uint32_t i = 0; i < 900; ++i) in.push_back(rec(kNone, {i + 1, i * 3 + 1, 5}, words(i % 7, i)));
    in.push_back(rec(kNone, {1}, words(3000, 9)));  // oversize: own block
    for (uint32_t i = 0; i < 50; ++i) in.push_back(rec(kNone, {i + 7}));
    for (const auto& r : in) push(s, st, r);
    require(s.block_count() >= 4, "chained blocks");
    auto d = decode(s);
    bool ok = d.size() == in.size();
    for (size_t i = 0; ok && i < in.size(); ++i) ok = eq(d[i], in[i]);
    require(ok, "order kept across blocks incl. oversize");
    const uint64_t blocks = st.blocks;
    s.reset();
    require(s.empty(), "reset empties");
    for (const auto& r : in) push(s, st, r);
    require(st.blocks == blocks, "blocks reused after a flush (no new allocation)");
    d = decode(s);
    ok = d.size() == in.size();
    for (size_t i = 0; ok && i < in.size(); ++i) ok = eq(d[i], in[i]);
    require(ok, "second fill identical");
}

void test_flush_boundary_and_handoff_order() {
    // Merges never cross a flush; records come out per flush in append order.
    Stream s;
    Stats st;
    std::vector<Ref> got;
    push(s, st, rec(kUni, {0, 4, 1}, words(4, 1)));
    push(s, st, rec(kSame, {3}));
    for (auto& r : decode(s)) got.push_back(r);
    s.reset();
    push(s, st, rec(kSame, {3}));                    // equal to the last before the flush: kept
    push(s, st, rec(kUni, {4, 4, 1}, words(4, 2)));  // contiguous with the pre-flush record: kept
    for (auto& r : decode(s)) got.push_back(r);
    require(got.size() == 4 && st.same == 0 && st.uniform == 0, "no merge across a flush");
    require(got[0].command == kUni && got[1].command == kSame && got[2].command == kSame && got[3].command == kUni,
            "hand-off order");
}

void test_rollback() {
    Stream s;
    Stats st;
    push(s, st, rec(kUni, {0, 4, 1}, words(4, 1)));
    const auto before = decode(s);
    In in;
    Ref r = rec(kUni, {4, 4, 2}, words(4, 2));
    in.command = r.command, in.gpr = r.gpr.data(), in.fpr = r.fpr.data(), in.stack = r.stack.data();
    in.bytes = 16, in.merge = Merge::uniform;
    require(s.append(in, st) != nullptr, "merge append returns payload");
    s.rollback(st);
    auto after = decode(s);
    require(after.size() == 1 && eq(after[0], before[0]) && st.uniform == 0, "rollback of a merge");
    Ref n = rec(kNone, {1}, words(2000, 3));  // forces a new block, then rolled back
    in.command = n.command, in.gpr = n.gpr.data(), in.bytes = 8000, in.merge = Merge::none;
    require(s.append(in, st) != nullptr, "append");
    s.rollback(st);
    after = decode(s);
    require(after.size() == 1 && eq(after[0], before[0]) && st.stored == 1, "rollback of a new block record");
    push(s, st, rec(kUni, {4, 4, 2}, words(4, 2)));
    require(st.uniform == 1, "merge still works after rollbacks");
}

void test_big_uniform_merge() {
    for (int lead = 0; lead < 2; ++lead) {  // 0: the record fills its block alone (grow), 1: relocate
        Stream s;
        Stats st;
        std::vector<Ref> in;
        if (lead) in.push_back(rec(kNone, {5}));
        in.push_back(rec(kUni, {0, 1000, 1}, words(1000, 1)));
        for (auto& r : in) push(s, st, r);
        const auto before = decode(s);
        Ref add = rec(kUni, {1000, 100, 2}, words(100, 2));
        In x;
        x.command = add.command, x.gpr = add.gpr.data(), x.fpr = add.fpr.data(), x.stack = add.stack.data();
        x.bytes = 400, x.merge = Merge::uniform;
        uint8_t* to = s.append(x, st);
        require(to != nullptr, "big merge returns payload");
        s.rollback(st);
        auto d = decode(s);
        bool ok = d.size() == before.size();
        for (size_t i = 0; ok && i < d.size(); ++i) ok = eq(d[i], before[i]);
        require(ok, lead ? "rollback of a relocated merge" : "rollback of a grown merge");
        push(s, st, add);
        in.push_back(add);
        push(s, st, rec(kNone, {6}));
        in.push_back(rec(kNone, {6}));
        require(same_records(s, reference_merge(in, merge_of)), lead ? "relocated merge" : "grown merge");
    }
}

void test_random_vs_reference() {
    std::mt19937 rng(1226);
    for (int round = 0; round < 300; ++round) {
        Stream s;
        Stats st;
        std::vector<Ref> in;
        const int n = 1 + static_cast<int>(rng() % 400);
        for (int i = 0; i < n; ++i) {
            const uint32_t k = rng() % 3;
            Ref r;
            r.command = k == 0 ? kSame : k == 1 ? kUni : kNone;
            if (r.command == kUni) {
                const uint32_t off = in.empty() || rng() % 2 ? rng() % 64
                                                             : in.back().gpr[0] + in.back().gpr[1];
                const uint32_t cnt = rng() % 9;
                r.gpr[0] = off, r.gpr[1] = cnt, r.gpr[2] = 0x1000 + rng() % 4;
                r.data = words(cnt, rng());
            } else {
                for (uint32_t g = 0; g < rng() % 9; ++g) r.gpr[g] = rng() % 3;
                if (rng() % 5 == 0) r.fpr[rng() % 8] = rng() % 2;
                if (rng() % 4 == 0) r.data = words(rng() % 300, rng());
                r.nstack = rng() % 2 ? 0 : rng() % 6;
                for (uint32_t w = 0; w < r.nstack; ++w) r.stack[w] = rng();
            }
            if (!in.empty() && rng() % 3 == 0 && in.back().command == r.command && r.command != kUni) r = in.back();
            in.push_back(r);
            push(s, st, r);
        }
        if (!same_records(s, reference_merge(in, merge_of))) {
            require(false, "random stream equals the reference merge");
            return;
        }
    }
    // Negative control: a corrupted reference is detected (check mode must be able to fail).
    Stream s;
    Stats st;
    std::vector<Ref> in{rec(kNone, {1, 2}), rec(kNone, {3}, words(2, 1))};
    for (auto& r : in) push(s, st, r);
    auto bad = in;
    bad[1].data[3] ^= 1;
    require(!same_records(s, bad), "payload difference detected");
    bad = in;
    bad.pop_back();
    require(!same_records(s, bad), "count difference detected");
}

void test_mode_parse() {
    require(parse(nullptr) == Mode::off && parse("0") == Mode::off && parse("1") == Mode::on &&
                parse("check") == Mode::check && parse("x") == Mode::off,
            "word values");
#if !defined(NWIIU_PLATFORM_SWITCH)
    setenv("NWIIU_NX_GX2_STAGE", "1", 1);
    require(mode_from_env() == Mode::off, "off outside a Switch build unless a test allows it");
    host_allowed_for_test() = true;
    require(mode_from_env() == Mode::on, "test override");
    host_allowed_for_test() = false;
    unsetenv("NWIIU_NX_GX2_STAGE");
#endif
    require(merge_class("GX2SetPixelUniformReg") == Merge::uniform && merge_class("GX2SetPixelTexture") == Merge::same &&
                merge_class("GX2DrawIndexedEx") == Merge::none && merge_class("GX2Invalidate") == Merge::none,
            "merge classes");
    char line[512];
    Stats d;
    d.calls = 600, d.check_bad = 0;
    format_line(line, sizeof line, 300, Mode::check, d, 300);
    require(std::strstr(line, "nxstage: swap=300 mode=check calls/f=2.0") != nullptr &&
                std::strstr(line, "mismatches=0") != nullptr,
            "line format");
}
}  // namespace

int main() {
    test_roundtrip_and_trim();
    test_merge_same();
    test_merge_uniform();
    test_chain_overflow_and_reuse();
    test_flush_boundary_and_handoff_order();
    test_rollback();
    test_big_uniform_merge();
    test_random_vs_reference();
    test_mode_parse();
    if (g_fail) {
        std::fprintf(stderr, "gx2_stage_test: %d failures\n", g_fail);
        return 1;
    }
    std::puts("gx2_stage_test: ok");
    return 0;
}
