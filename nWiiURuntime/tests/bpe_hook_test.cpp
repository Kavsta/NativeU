// nxboot (2026-12-23): BpeLoop (runtime/bpe_hook.h) expands byte-pair coded
// input exactly like the guest stack machine it replaces. Synthetic data: a
// small Gage-style pair compressor builds the tables and the coded stream;
// the hook decodes it through a guest-memory decoder object / stream object,
// with buffer refills, instruction-budget stops, a stream shorter than the
// chunk count, and the declines (stack index != 0, end of stream, empty
// buffer, a cyclic pair table) that must leave memory and registers untouched.
#undef NDEBUG
#include "runtime/bpe_hook.h"
#include "runtime/memory.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {
namespace bpe = nwii::runtime::bpe;
using nwii::runtime::CPUContext;
using nwii::runtime::GuestMemory;

constexpr uint32_t kBase = 0x10000000;
constexpr uint32_t kCtx = kBase + 0x0000;     // decoder object: +8 stream, +12 out
constexpr uint32_t kStream = kBase + 0x0100;  // +4 size, +24 rem, +28 ptr, +36 pos
constexpr uint32_t kSp = kBase + 0x1000;      // r1: left at +8, right at +264
constexpr uint32_t kIn = kBase + 0x4000;
constexpr uint32_t kOut = kBase + 0x20000;
constexpr uint32_t kSize = 0x40000;
constexpr uint32_t kHook = 0x02000000;

struct Coded {
    std::array<uint8_t, 256> left{}, right{};
    std::vector<uint8_t> data;
};

// Gage BPE: replace the most frequent pair by an unused byte until none is left.
Coded compress(const std::vector<uint8_t>& plain) {
    Coded c;
    for (int i = 0; i < 256; ++i) c.left[i] = static_cast<uint8_t>(i);
    c.data = plain;
    for (;;) {
        std::array<bool, 256> used{};
        for (uint8_t b : c.data) used[b] = true;
        for (int i = 0; i < 256; ++i) if (c.left[i] != i) used[i] = true;
        int code = -1;
        for (int i = 255; i >= 0; --i) if (!used[i]) { code = i; break; }
        if (code < 0) break;
        std::map<std::pair<uint8_t, uint8_t>, int> freq;
        for (size_t i = 0; i + 1 < c.data.size(); ++i) ++freq[{c.data[i], c.data[i + 1]}];
        std::pair<uint8_t, uint8_t> best{};
        int best_n = 2;
        for (const auto& [k, n] : freq) if (n > best_n) { best = k; best_n = n; }
        if (best_n <= 2) break;
        std::vector<uint8_t> next;
        for (size_t i = 0; i < c.data.size(); ++i) {
            if (i + 1 < c.data.size() && c.data[i] == best.first && c.data[i + 1] == best.second) {
                next.push_back(static_cast<uint8_t>(code));
                ++i;
            } else {
                next.push_back(c.data[i]);
            }
        }
        c.left[code] = best.first;
        c.right[code] = best.second;
        c.data = std::move(next);
    }
    return c;
}

struct Rig {
    GuestMemory m;
    CPUContext cpu{};
    Rig(const Coded& c, uint32_t size, uint32_t rem) {
        m.map(kBase, kSize, {true, true, false});
        m.write32(kCtx + 8, kStream, 0);
        m.write32(kCtx + 12, kOut, 0);
        m.write32(kStream + 4, size, 0);
        m.write32(kStream + 24, rem, 0);
        m.write32(kStream + 28, kIn, 0);
        m.write32(kStream + 36, 0, 0);
        m.write_bytes(kSp + 8, c.left, 0);
        m.write_bytes(kSp + 264, c.right, 0);
        m.write_bytes(kIn, c.data, 0);
        cpu.gpr[1] = kSp;
        cpu.gpr[27] = kCtx;
        cpu.gpr[30] = static_cast<uint32_t>(c.data.size());
        cpu.gpr[23] = 0;
        cpu.pc = kHook;
    }
    uint32_t out_len() const { return m.read32(kCtx + 12, 0) - kOut; }
    std::vector<uint8_t> output() const {
        std::vector<uint8_t> v(out_len());
        m.read_bytes(kOut, v, 0);
        return v;
    }
};

std::vector<uint8_t> sample(size_t n, uint32_t seed) {
    std::vector<uint8_t> v;
    const std::string words[] = {"yarn ", "wool ", "button ", "bead ", "knit ", "loop "};
    while (v.size() < n) {
        seed = seed * 1103515245u + 12345u;
        const std::string& w = words[(seed >> 16) % 6];
        v.insert(v.end(), w.begin(), w.end());
        if (((seed >> 8) & 7) == 0) v.push_back(static_cast<uint8_t>(seed >> 24));
    }
    v.resize(n);
    return v;
}

int g_failures = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++g_failures; } } while (0)

void test_whole_buffer() {
    const auto plain = sample(3000, 1);
    const Coded c = compress(plain);
    CHECK(c.data.size() < plain.size());
    Rig r(c, static_cast<uint32_t>(c.data.size()), static_cast<uint32_t>(c.data.size()));
    const auto o = bpe::run({}, r.cpu, r.m, kHook, uint64_t{1} << 40);
    CHECK(o.ok);
    CHECK(o.inputs == c.data.size());
    CHECK(r.cpu.gpr[30] == 0);
    CHECK(r.output() == plain);
    CHECK(r.m.read32(kStream + 24, 0) == 0);
    CHECK(r.m.read32(kStream + 36, 0) == c.data.size());
    CHECK(r.m.read32(kStream + 28, 0) == kIn + c.data.size());
    CHECK(r.cpu.instruction_count > 0);
}

// Buffer of 7 bytes: the hook stops at every empty buffer ("refill"); the test
// plays the guest's refill call (next 7 bytes) and re-enters.
void test_refills_and_budget(uint64_t limit) {
    const auto plain = sample(2000, 7);
    const Coded c = compress(plain);
    const uint32_t n = static_cast<uint32_t>(c.data.size());
    Rig r(c, n, std::min<uint32_t>(7, n));
    int guard = 0;
    while (r.cpu.gpr[30] != 0 && ++guard < 100000) {
        if (r.m.read32(kStream + 24, 0) == 0) {
            const uint32_t pos = r.m.read32(kStream + 36, 0);
            const auto before = r.output().size();
            const auto o = bpe::run({}, r.cpu, r.m, kHook, limit);
            CHECK(!o.ok);
            CHECK(std::string(o.why) == "refill");
            CHECK(r.output().size() == before);
            r.m.write32(kStream + 24, std::min<uint32_t>(7, n - pos), 0);
            continue;
        }
        const auto o = bpe::run({}, r.cpu, r.m, kHook, limit);
        CHECK(o.ok);
        if (limit == 1) CHECK(o.count == 1);  // charge capped to the quantum
    }
    CHECK(r.cpu.gpr[30] == 0);
    CHECK(r.output() == plain);
}

void test_declines() {
    const auto plain = sample(500, 3);
    const Coded c = compress(plain);
    const uint32_t n = static_cast<uint32_t>(c.data.size());
    {   // guest stack index not zero: not the loop head state the hook knows
        Rig r(c, n, n);
        r.cpu.gpr[23] = 2;
        const auto o = bpe::run({}, r.cpu, r.m, kHook, 1000000);
        CHECK(!o.ok && std::string(o.why) == "stack");
        CHECK(r.out_len() == 0 && r.cpu.gpr[30] == n && r.cpu.instruction_count == 0);
    }
    {   // end of stream: the guest runs its own EOF path
        Rig r(c, n, n);
        r.m.write32(kStream + 36, n, 0);
        const auto o = bpe::run({}, r.cpu, r.m, kHook, 1000000);
        CHECK(!o.ok && std::string(o.why) == "eof");
        CHECK(r.out_len() == 0);
    }
    {   // stream shorter than the chunk count: stop at the stream end
        Rig r(c, n / 2, n);
        const auto o = bpe::run({}, r.cpu, r.m, kHook, uint64_t{1} << 40);
        CHECK(o.ok && o.inputs == n / 2);
        CHECK(r.cpu.gpr[30] == n - n / 2);
        CHECK(r.m.read32(kStream + 36, 0) == n / 2);
        const auto o2 = bpe::run({}, r.cpu, r.m, kHook, 1000000);
        CHECK(!o2.ok && std::string(o2.why) == "eof");
    }
    {   // cyclic table (corrupt data): the guest would overflow its stack; decline
        Coded bad = c;
        bad.left[0xFE] = 0xFD; bad.right[0xFE] = 0x41;
        bad.left[0xFD] = 0xFE; bad.right[0xFD] = 0x42;
        bad.left[0x41] = 0x41; bad.left[0x42] = 0x42;
        bad.data = {0x41, 0xFE, 0x42};
        Rig r(bad, 3, 3);
        const auto o = bpe::run({}, r.cpu, r.m, kHook, uint64_t{1} << 40);
        CHECK(o.ok && o.inputs == 1);  // 'A' expands, the cyclic code stops the run
        CHECK(r.output() == std::vector<uint8_t>{0x41});
        CHECK(r.cpu.gpr[30] == 2);
        const auto o2 = bpe::run({}, r.cpu, r.m, kHook, uint64_t{1} << 40);
        CHECK(!o2.ok && std::string(o2.why) == "depth");
        CHECK(r.out_len() == 1 && r.cpu.gpr[30] == 2);
    }
}

// Same output and end state whatever the quantum; one call drains the buffer.
void test_quantum_independent() {
    const auto plain = sample(4000, 11);
    const Coded c = compress(plain);
    const uint32_t n = static_cast<uint32_t>(c.data.size());
    Rig r(c, n, n);
    const auto o = bpe::run({}, r.cpu, r.m, kHook, 10000);
    CHECK(o.ok && o.inputs == n);
    CHECK(r.output() == plain);
    CHECK(r.cpu.instruction_count == 10000);  // min(instr, limit)
    CHECK(r.cpu.gpr[30] == 0);
}

void test_parse() {
    const auto p = bpe::parse("BpeLoop(ctx=r27,count=r30,stack=r23,left=8,right=264)");
    CHECK(p.ctx == 27 && p.count == 30 && p.stack == 23 && p.left == 8 && p.right == 264);
    CHECK(p.stream == 8 && p.out == 12 && p.size == 4 && p.rem == 24 && p.ptr == 28 && p.pos == 36);
    const auto q = bpe::parse("BpeLoop(ctx=r3,count=r4,stack=r5,left=0x10,right=0x110,stream=0,out=4,size=8,rem=12,ptr=16,pos=20)");
    CHECK(q.ctx == 3 && q.left == 0x10 && q.right == 0x110 && q.stream == 0 && q.pos == 20);
    bool threw = false;
    try { bpe::parse("BpeLoop(ctx=r27,count=r30,stack=r23,left=8)"); } catch (const std::exception&) { threw = true; }
    CHECK(threw);
    threw = false;
    try { bpe::parse("BpeLoop(ctx=r27,count=r30,stack=r23,left=8,right=264,bogus=1)"); } catch (const std::exception&) { threw = true; }
    CHECK(threw);
    CHECK(bpe::is_bpe_hook("BpeLoop(ctx=r1)") && !bpe::is_bpe_hook("StrlenLoop"));
}
}  // namespace

int main() {
    test_parse();
    test_whole_buffer();
    test_refills_and_budget(uint64_t{1} << 40);
    test_refills_and_budget(1);
    test_declines();
    test_quantum_independent();
    if (g_failures != 0) {
        std::fprintf(stderr, "bpe_hook_test: %d failures\n", g_failures);
        return 1;
    }
    std::printf("bpe_hook_test: ok\n");
    return 0;
}
