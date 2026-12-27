// heaphook (2026-12-22): leaf loop hooks (runtime/leaf_hooks.h) are bit-exact
// with the guest code they replace. Every case runs the same synthetic guest
// code twice — interpreted (hooks off, the reference) and hooked — on two
// identical images, and compares every GPR, CR field, XER, LR, CTR, the pc,
// the instruction count and the written memory at the loop exit. The loop
// hooks also stop at the instruction budget on an iteration boundary; that
// partial state must equal the interpreter's state after the same number of
// instructions. NWIIU_HLE_LEAF=verify must report 0 mismatches on matching
// guest code and catch a guest loop that differs.
#undef NDEBUG
#include "runtime/leaf_hooks.h"
#include "runtime/machine.h"
#include "runtime/native_hooks.h"
#include "support/ppc_asm.h"
#include "test_support.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace {
using namespace ppcasm;
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::GuestMemory;
using nwii::runtime::Machine;
namespace leaf = nwii::runtime::leaf;

constexpr uint32_t kCode = 0x02000000;  // loop under test
constexpr uint32_t kSink = 0x02100000;  // b . (the observer parks the cpu here)
constexpr uint32_t kRet = 0x02100100;   // ResDicFind return address (observer)
constexpr uint32_t kData = 0x10000000;  // heap nodes, strings, dictionary
constexpr uint32_t kDataSize = 0x40000;
constexpr uint32_t kHigh = 0x90000000;  // nodes with the sign bit set
constexpr uint32_t kStack = 0x0C000000;  // below the Machine heap arena (0x10520000+)
constexpr uint32_t kStackSize = 0x10000;
constexpr uint32_t kR1 = kStack + 0x8000;

struct Snap {
    bool valid = false;
    std::array<uint32_t, 32> gpr{};
    std::array<uint8_t, 8> cr{};
    uint32_t xer = 0, lr = 0, ctr = 0, pc = 0;
    uint64_t count = 0;
    std::array<std::array<uint64_t, 2>, 32> fpr{};  // pmcsmain: BiquadS32Loop writes FPRs
    bool operator==(const Snap&) const = default;
};
Snap g_snap;

Snap snap_of(const CPUContext& cpu) {
    Snap s;
    s.valid = true;
    s.gpr = cpu.gpr;
    s.cr = cpu.cr;
    s.xer = cpu.xer;
    s.lr = cpu.lr;
    s.ctr = cpu.ctr;
    s.pc = cpu.pc;
    s.count = cpu.instruction_count;
    s.fpr = cpu.fpr;
    return s;
}

void observe(CPUContext& cpu, GuestMemory&) {
    g_snap = snap_of(cpu);
    cpu.pc = kSink;
}

std::string describe(const Snap& a, const Snap& b) {
    char text[256];
    for (int i = 0; i < 32; ++i) {
        if (a.gpr[i] != b.gpr[i]) {
            std::snprintf(text, sizeof text, "r%d %08X vs %08X", i, a.gpr[i], b.gpr[i]);
            return text;
        }
    }
    for (int i = 0; i < 32; ++i) {
        for (int l = 0; l < 2; ++l) {
            if (a.fpr[i][l] != b.fpr[i][l]) {
                std::snprintf(text, sizeof text, "f%d.ps%d %016llX vs %016llX", i, l,
                              static_cast<unsigned long long>(a.fpr[i][l]),
                              static_cast<unsigned long long>(b.fpr[i][l]));
                return text;
            }
        }
    }
    std::snprintf(text, sizeof text,
                  "valid %d/%d pc %08X/%08X cr0 %X/%X xer %08X/%08X lr %08X/%08X count %llu/%llu",
                  a.valid, b.valid, a.pc, b.pc, a.cr[0], b.cr[0], a.xer, b.xer, a.lr, b.lr,
                  static_cast<unsigned long long>(a.count),
                  static_cast<unsigned long long>(b.count));
    return text;
}

// ---- guest code -------------------------------------------------------------
struct Layout {
    std::vector<uint8_t> code;
    uint32_t hook;
    std::vector<uint32_t> exits;
    std::string spec;
};

// ExpHeapFitLoop: H: lwz r0,4(r27); cmplw r0,r29; blt NEXT / FOUND /
// NEXT: lwz r27,0xC(r27); cmpwi r27,0; bne H / END. `signed_cmp` makes a
// guest loop that differs (cmpw) for the verify test.
Layout fit_code(bool signed_cmp = false) {
    Code c{kCode, {}};
    const uint32_t h = c.at(), found = h + 0x0C, next = h + 0x10, end = h + 0x1C;
    c.put(lwz(0, 27, 4));
    c.put(signed_cmp ? cmpw(0, 29) : cmplw(0, 29));
    c.put(blt(c.at(), next));
    c.put(b(c.at(), kSink));               // FOUND
    c.put(lwz(27, 27, 0xC));               // NEXT
    c.put(cmpwi(27, 0));
    c.put(bne(c.at(), h));
    c.put(b(c.at(), kSink));               // END
    char spec[128];
    std::snprintf(spec, sizeof spec,
                  "ExpHeapFitLoop(node=r27,req=r29,tmp=r0,found=%08X,end=%08X)", found, end);
    return {c.bytes(), h, {found, end}, spec};
}

// ExpHeapAddrLoop: H: cmplw r29,r7; bge X / BELOW / X: lwz r0,0xC(r7);
// cmpwi r0,0; beq END; mr r7,r0; b H / END.
Layout addr_code() {
    Code c{kCode, {}};
    const uint32_t h = c.at(), below = h + 0x08, x = h + 0x0C, end = h + 0x20;
    c.put(cmplw(29, 7));
    c.put(bge(c.at(), x));
    c.put(b(c.at(), kSink));               // BELOW
    c.put(lwz(0, 7, 0xC));                 // X
    c.put(cmpwi(0, 0));
    c.put(beq(c.at(), end));
    c.put(mr(7, 0));
    c.put(b(c.at(), h));
    c.put(b(c.at(), kSink));               // END
    char spec[128];
    std::snprintf(spec, sizeof spec,
                  "ExpHeapAddrLoop(node=r7,blk=r29,tmp=r0,below=%08X,end=%08X)", below, end);
    return {c.bytes(), h, {below, end}, spec};
}

// StrlenLoop: H: lbzu r11,1(r12); cmpwi r11,0; bne H / EXIT.
Layout strlen_code() {
    Code c{kCode, {}};
    const uint32_t h = c.at(), exit = h + 0x0C;
    c.put(lbzu(11, 12, 1));
    c.put(cmpwi(11, 0));
    c.put(bne(c.at(), h));
    c.put(b(c.at(), kSink));
    char spec[96];
    std::snprintf(spec, sizeof spec, "StrlenLoop(cur=r12,tmp=r11,exit=%08X)", exit);
    return {c.bytes(), h, {exit}, spec};
}


// U16CopyLoop: H: lhzx r0,r9,r12; sthx r0,r4,r12; addi r12,r12,2; bdnz H / EXIT.
// `wrong_step` makes a guest loop that differs (addi 4) for the verify test.
Layout u16copy_code(bool wrong_step = false) {
    Code c{kCode, {}};
    const uint32_t h = c.at(), exit = h + 0x10;
    c.put(x_form(0, 9, 12, 279));          // lhzx r0,r9,r12
    c.put(x_form(0, 4, 12, 407));          // sthx r0,r4,r12
    c.put(addi(12, 12, wrong_step ? 4 : 2));
    c.put(bc(16, 0, c.at(), h));           // bdnz H
    c.put(b(c.at(), kSink));
    char spec[128];
    std::snprintf(spec, sizeof spec, "U16CopyLoop(src=r9,dst=r4,i=r12,tmp=r0,exit=%08X)", exit);
    return {c.bytes(), h, {exit}, spec};
}

// BiquadS32Loop (pmcsmain): the in-place biquad over int32 samples with a clamp, word for word as the compiler
// emitted it in Color Splash (loop head 025BD28C). Words 0/1 (lis r5 / lfd f12) carry the address of the
// int->double magic constant; here it points at kConst. `variant` 1 = a guest loop that differs (fmadds operand
// order) for the pattern gate.
constexpr uint32_t kConst = kData + 0x3000;
Layout biquad_code(int variant = 0) {
    static const uint32_t body[41] = {
        0x3CA00000u, 0xC9850000u, 0x3C004330u, 0x84AC0004u, 0x90010008u, 0x6CA58000u, 0xED6506F2u, 0x90A1000Cu,
        0xC8E10008u, 0xFD276028u, 0xFD204818u, 0xECE35A7Au, 0xED663F3Au, 0xED9F5F7Cu, 0xED6167BCu, 0xFC0B1000u,
        0x40800030u, 0xFCE0101Eu, 0xFF80D890u, 0x38010008u, 0xFFC0E890u, 0x7CE007AEu, 0x80010008u, 0xFF604890u,
        0xFFA01090u, 0x900C0000u, 0x4200FF98u, 0x48000038u, 0xFC0B2000u, 0x40810008u, 0xFD602090u, 0xFCE0581Eu,
        0xFF80D890u, 0x38010008u, 0xFFC0E890u, 0x7CE007AEu, 0x80010008u, 0xFF604890u, 0xFFA05890u, 0x900C0000u,
        0x4200FF60u};
    Code c{kCode, {}};
    const uint32_t h = c.at(), exit = h + 0xA4;
    for (int i = 0; i < 41; ++i) {
        uint32_t w = body[i];
        if (i == 0) w |= (kConst + 0x8000) >> 16;  // lis r5,ha
        if (i == 1) w |= kConst & 0xFFFF;          // lfd f12,lo(r5)
        if (variant == 1 && i == 11) w = 0xECE3597Au;  // fmadds f7,f3,f5,f11 (another operand)
        c.put(w);
    }
    c.put(b(c.at(), kSink));
    char spec[64];
    std::snprintf(spec, sizeof spec, "BiquadS32Loop(exit=%08X)", exit);
    return {c.bytes(), h, {exit}, spec};
}

// ResDicFind: the trie lookup function (r3 dictionary, r4 name, r5 length)
// and its bit-test helper, as listed in the header / research doc.
Layout resdic_code() {
    Code c{kCode, {}};
    const uint32_t f = kCode, helper = kCode + 0x100;
    const auto L = [&](uint32_t off) { return f + off; };
    c.put(mflr(0));
    c.put(stw(0, 1, 4));
    c.put(stwu(1, 1, -8));
    c.put(lhz(12, 3, 0xC));
    c.put(mr(7, 4));
    c.put(addi(6, 3, 8));
    c.put(lwz(0, 3, 8));
    c.put(slwi(9, 12, 4));
    c.put(mr(4, 5));
    c.put(lwzx(5, 6, 9));
    c.put(cmplw(0, 5));
    c.put(add(11, 6, 9));
    c.put(ble(c.at(), L(0x7C)));
    c.put(mr(3, 7));                       // 0x34
    c.put(b(c.at(), helper, true));
    c.put(cmpwi(3, 0));                    // 0x3C
    c.put(lwz(8, 11, 0));
    c.put(beq(c.at(), L(0x64)));
    c.put(lhz(12, 11, 6));                 // 0x48
    c.put(slwi(0, 12, 4));
    c.put(lwzx(5, 6, 0));
    c.put(cmplw(8, 5));
    c.put(add(11, 6, 0));
    c.put(bgt(c.at(), L(0x34)));
    c.put(b(c.at(), L(0x7C)));
    c.put(lhz(12, 11, 4));                 // 0x64
    c.put(slwi(0, 12, 4));
    c.put(lwzx(5, 6, 0));
    c.put(cmplw(8, 5));
    c.put(add(11, 6, 0));
    c.put(bgt(c.at(), L(0x34)));
    c.put(lwz(0, 11, 8));                  // 0x7C
    c.put(cmpwi(0, 0));
    c.put(addi(6, 11, 8));
    c.put(beq(c.at(), L(0xC8)));
    c.put(add(10, 6, 0));
    c.put(lwz(0, 10, -4));
    c.put(cmplw(0, 4));
    c.put(addi(9, 10, -4));
    c.put(bne(c.at(), L(0xC8)));
    c.put(addi(7, 7, -1));
    c.put(addi(12, 9, 3));
    c.put(lbzu(8, 12, 1));                 // 0xA8
    c.put(lbzu(9, 7, 1));
    c.put(cmplw(8, 9));
    c.put(bne(c.at(), L(0xC0)));
    c.put(cmplwi(8, 0));
    c.put(bne(c.at(), L(0xA8)));
    c.put(subf_dot(10, 9, 8));             // 0xC0
    c.put(beq(c.at(), L(0xCC)));
    c.put(li(11, 0));                      // 0xC8
    c.put(lwz(0, 1, 0xC));                 // 0xCC tail
    c.put(mtlr(0));
    c.put(addi(1, 1, 8));
    c.put(mr(3, 11));
    c.put(kBlr);
    test::require(c.at() == L(0xE0), "ResDicFind listing is 0xE0 bytes");
    while (c.at() < helper) c.put(0x60000000u);
    c.put(srwi(8, 5, 3));
    c.put(clrlwi(10, 5, 29));
    c.put(mr(12, 3));
    c.put(cmplw(8, 4));
    c.put(li(3, 0));
    c.put(kBgelr);
    c.put(lbzx(0, 12, 8));
    c.put(sraw(9, 0, 10));
    c.put(clrlwi(3, 9, 31));
    c.put(kBlr);
    char spec[64];
    std::snprintf(spec, sizeof spec, "ResDicFind(tail=%08X)", L(0xCC));
    return {c.bytes(), f, {L(0xCC)}, spec};
}

// ---- images -------------------------------------------------------------------
using Setup = std::function<void(GuestMemory&, CPUContext&)>;

ExecutionImage make_image(const Layout& layout) {
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    image.memory.map(kCode, 0x1000, {true, false, true}, layout.code);
    Code sink{kSink, {}};
    sink.put(b(kSink, kSink));
    while (sink.at() < kRet + 0x20) sink.put(0x60000000u);
    const auto sink_bytes = sink.bytes();
    image.memory.map(kSink, 0x1000, {true, false, true}, sink_bytes);
    image.memory.map(kData, kDataSize, {true, true, false});
    image.memory.map(kHigh, 0x10000, {true, true, false});
    image.memory.map(kStack, kStackSize, {true, true, false});
    return image;
}

CPUContext base_cpu() {
    CPUContext cpu;
    cpu.pc = kCode;
    cpu.lr = kRet;
    cpu.gpr[1] = kR1;
    for (uint32_t i = 2; i < 32; ++i) cpu.gpr[i] = 0xA5A50000u + i;  // poison
    cpu.ctr = 0x1234;
    return cpu;
}

struct Result {
    Snap snap;           // at the exit (observer)
    Snap end;            // cpu after the run returned
    std::vector<uint8_t> stack, data;
    bool faulted = false;
};

// mode "" = hooks off (the interpreter runs the guest code).
Result run_once(const Layout& layout, const Setup& setup, const char* mode, uint64_t budget,
                bool observers = true) {
    if (*mode == '\0') unsetenv("NWIIU_HLE_LEAF");
    else setenv("NWIIU_HLE_LEAF", mode, 1);
    auto image = make_image(layout);
    CPUContext cpu = base_cpu();
    setup(image.memory, cpu);
    const std::map<uint32_t, std::string> hooks{{layout.hook, layout.spec}};
    Machine machine(image, {}, std::nullopt, std::nullopt, hooks);
    if (observers) {
        const bool verify = std::string(mode) == "verify";
        if (!verify) {
            for (const uint32_t at : layout.exits) {
                if (layout.spec.rfind("ResDicFind", 0) != 0) {
                    machine.executor().register_patch(at, &observe);
                }
            }
        }
        if (layout.spec.rfind("ResDicFind", 0) == 0) {
            machine.executor().register_patch(kRet, &observe);
        }
    }
    g_snap = {};
    Result r;
    try {
        const auto stop = machine.executor().run(cpu, budget);
        r.faulted = stop.category == nwii::runtime::StopCategory::guest_fault;
    } catch (const nwii::runtime::GuestFault&) {
        r.faulted = true;
    }
    r.snap = g_snap;
    r.end = snap_of(cpu);
    r.stack.resize(kStackSize);
    image.memory.read_bytes(kStack, std::span<uint8_t>(r.stack), 0);
    r.data.resize(kDataSize);
    image.memory.read_bytes(kData, std::span<uint8_t>(r.data), 0);
    unsetenv("NWIIU_HLE_LEAF");
    return r;
}

int g_cases = 0;

// Reference (interpreter) vs hook (native) vs verify, one case.
void check_case(const Layout& layout, const Setup& setup, const std::string& name,
                uint64_t budget = 200000) {
    ++g_cases;
    const Result ref = run_once(layout, setup, "", budget);
    leaf::reset_stats();
    const Result nat = run_once(layout, setup, "1", budget);
    const auto ns = leaf::stats();
    test::require(ref.faulted == nat.faulted, name + ": fault parity");
    if (!ref.faulted) {
        test::require(ref.snap.valid, name + ": reference reached an exit");
        test::require(ref.snap == nat.snap, name + ": native == guest at the exit: " +
                                                describe(ref.snap, nat.snap));
    }
    test::require(ref.stack == nat.stack && ref.data == nat.data, name + ": memory identical");
    // nxsched NWIIU_NX_LEAF_FAST=1: same result as the reference (one call per run: the fill path; the cache of the
    // previous case, same hook address, other session, must never be used).
    setenv("NWIIU_NX_LEAF_FAST", "1", 1);
    leaf::reset_stats();
    const Result fast = run_once(layout, setup, "1", budget);
    unsetenv("NWIIU_NX_LEAF_FAST");
    test::require(ref.faulted == fast.faulted, name + ": fast fault parity");
    if (!ref.faulted)
        test::require(ref.snap == fast.snap, name + ": fast == guest at the exit: " + describe(ref.snap, fast.snap));
    test::require(ref.stack == fast.stack && ref.data == fast.data, name + ": fast memory identical");
    leaf::reset_stats();
    const Result ver = run_once(layout, setup, "verify", budget);
    const auto vs = leaf::stats();
    test::require(vs.mismatches == 0 && vs.count_mismatches == 0,
                  name + ": verify reports 0 mismatches");
    test::require(ver.stack == ref.stack && ver.data == ref.data, name + ": verify memory");
    if (!ref.faulted && ns.declined == 0) {
        test::require(ns.native >= 1, name + ": hook ran natively");
        test::require(vs.verified >= 1, name + ": verify compared at an exit");
    }
}

// Budget-bounded native run vs the interpreter after the same count.
void check_partial(const Layout& layout, const Setup& setup, const std::string& name,
                   uint64_t budget) {
    leaf::reset_stats();
    const Result nat = run_once(layout, setup, "1", budget, false);
    if (leaf::stats().partial == 0) return;  // finished inside the budget
    test::require(nat.end.pc == layout.hook, name + ": partial stops at the loop head");
    const Result ref = run_once(layout, setup, "", nat.end.count, false);
    test::require(ref.end == nat.end, name + ": partial == guest after the same count: " +
                                          describe(ref.end, nat.end));
    ++g_cases;
}

struct Rng {
    uint64_t s;
    uint32_t next() {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<uint32_t>(s >> 32);
    }
    uint32_t below(uint32_t n) { return n == 0 ? 0 : next() % n; }
};

// ---- ExpHeapFitLoop -----------------------------------------------------------
void test_fit() {
    const Layout layout = fit_code();
    Rng rng{1};
    for (int round = 0; round < 120; ++round) {
        const uint32_t n = 1 + rng.below(round < 60 ? 6 : 40);
        std::vector<uint32_t> nodes, sizes;
        for (uint32_t i = 0; i < n; ++i) {
            const bool high = rng.below(5) == 0;
            nodes.push_back(high ? kHigh + 0x10 * (i + 1) : kData + 0x100 + 0x40 * (i + 1));
            const uint32_t kind = rng.below(6);
            sizes.push_back(kind == 0 ? 0 : kind == 1 ? 0x80000000u + rng.below(64)
                                                     : 0x10 + rng.below(0x400));
        }
        const uint32_t pick = rng.below(6);
        const uint32_t req = pick == 0 ? sizes[rng.below(n)]
                             : pick == 1 ? 0xFFFFFFFFu
                             : pick == 2 ? 0
                                         : 0x10 + rng.below(0x400);
        const uint32_t xer = rng.below(2) ? 0x80000000u : 0;
        const Setup setup = [=](GuestMemory& m, CPUContext& cpu) {
            for (uint32_t i = 0; i < n; ++i) {
                m.write32(nodes[i] + 4, sizes[i], 0);
                m.write32(nodes[i] + 0xC, i + 1 < n ? nodes[i + 1] : 0, 0);
            }
            cpu.gpr[27] = nodes[0];
            cpu.gpr[29] = req;
            cpu.xer = xer;
            cpu.cr = {1, 2, 3, 4, 5, 6, 7, 8};
        };
        check_case(layout, setup, "fit round " + std::to_string(round));
        check_partial(layout, setup, "fit partial " + std::to_string(round), 1 + rng.below(40));
    }
    // A link into unmapped memory: the hook declines, the guest faults the same way.
    const Setup bad = [](GuestMemory& m, CPUContext& cpu) {
        m.write32(kData + 0x104, 1, 0);
        m.write32(kData + 0x10C, 0x0F000000, 0);
        cpu.gpr[27] = kData + 0x100;
        cpu.gpr[29] = 0x100;
    };
    leaf::reset_stats();
    check_case(layout, bad, "fit fault parity");
    // node == 0 at entry: decline (the guest reads address 4).
    const Setup zero = [](GuestMemory&, CPUContext& cpu) { cpu.gpr[27] = 0; cpu.gpr[29] = 4; };
    check_case(layout, zero, "fit null node");
}

// ---- ExpHeapAddrLoop ----------------------------------------------------------
void test_addr() {
    const Layout layout = addr_code();
    Rng rng{2};
    for (int round = 0; round < 120; ++round) {
        const uint32_t n = 1 + rng.below(round < 60 ? 6 : 40);
        std::vector<uint32_t> nodes;
        const bool high = rng.below(4) == 0;
        for (uint32_t i = 0; i < n; ++i) {
            nodes.push_back((high ? kHigh : kData + 0x100) + 0x40 * (i + 1));
        }
        const uint32_t pick = rng.below(4);
        const uint32_t blk = pick == 0 ? nodes[0] - 0x20
                             : pick == 1 ? nodes[n - 1] + 0x20
                             : pick == 2 ? nodes[rng.below(n)]
                                         : nodes[rng.below(n)] + 0x10;
        const uint32_t xer = rng.below(2) ? 0x80000000u : 0;
        const Setup setup = [=](GuestMemory& m, CPUContext& cpu) {
            for (uint32_t i = 0; i < n; ++i) {
                m.write32(nodes[i] + 0xC, i + 1 < n ? nodes[i + 1] : 0, 0);
            }
            cpu.gpr[7] = nodes[0];
            cpu.gpr[29] = blk;
            cpu.gpr[0] = 0x0BADF00D;
            cpu.xer = xer;
        };
        check_case(layout, setup, "addr round " + std::to_string(round));
        check_partial(layout, setup, "addr partial " + std::to_string(round), 1 + rng.below(40));
    }
}

// ---- StrlenLoop ---------------------------------------------------------------
void test_strlen() {
    const Layout layout = strlen_code();
    Rng rng{3};
    for (int round = 0; round < 80; ++round) {
        const uint32_t len = round < 20 ? static_cast<uint32_t>(round) : rng.below(600);
        const uint32_t at = kData + 0x1000 + rng.below(64);
        const uint32_t xer = rng.below(2) ? 0x80000000u : 0;
        const Setup setup = [=](GuestMemory& m, CPUContext& cpu) {
            for (uint32_t i = 0; i < len; ++i) m.write8(at + i, static_cast<uint8_t>(1 + (i * 37) % 255), 0);
            m.write8(at + len, 0, 0);
            cpu.gpr[12] = at - 1;  // the caller's addi r12,r4,-1
            cpu.xer = xer;
        };
        check_case(layout, setup, "strlen " + std::to_string(len));
        check_partial(layout, setup, "strlen partial " + std::to_string(len), 1 + rng.below(90));
    }
}

// ---- ResDicFind ---------------------------------------------------------------
// Dictionary: header (8 bytes), entries of 16 bytes {ref u32, left u16,
// right u16, name offset (from entry+8) s32, data u32}; names are a length
// word followed by the NUL-terminated bytes.
constexpr uint32_t kDic = kData + 0x8000;
constexpr uint32_t kNames = kData + 0x20000;
constexpr uint32_t kKey = kData + 0x30000;

uint32_t ref_bit(const std::string& key, uint32_t len, uint32_t ref) {
    const uint32_t byte = ref >> 3;
    if (byte >= len) return 0;
    return (static_cast<uint8_t>(key[byte]) >> (ref & 7)) & 1;
}

struct Dict {
    std::vector<uint32_t> ref;
    std::vector<uint16_t> left, right;
    std::vector<int32_t> name_off;  // 0 = no name
};

// Independent model of the walk: the entry the lookup ends at.
uint32_t terminal(const Dict& d, const std::string& key, uint32_t len) {
    uint32_t cur = 0, next = d.left[0];
    if (!(d.ref[0] > d.ref[next])) return next;
    for (;;) {
        cur = next;
        next = ref_bit(key, len, d.ref[cur]) ? d.right[cur] : d.left[cur];
        if (!(d.ref[cur] > d.ref[next])) return next;
    }
}

void test_resdic() {
    const Layout layout = resdic_code();
    Rng rng{4};
    for (int round = 0; round < 160; ++round) {
        const uint32_t n = 1 + rng.below(round < 40 ? 4 : 30);
        Dict d;
        d.ref.push_back(0xFFFFFFFFu);
        d.left.push_back(static_cast<uint16_t>(rng.below(n + 1)));
        d.right.push_back(0);
        d.name_off.push_back(0);
        for (uint32_t i = 1; i <= n; ++i) {
            d.ref.push_back(rng.below(96));
            d.left.push_back(static_cast<uint16_t>(rng.below(n + 1)));
            d.right.push_back(static_cast<uint16_t>(rng.below(n + 1)));
            d.name_off.push_back(0);
        }
        std::string key;
        const uint32_t key_len = rng.below(13);
        for (uint32_t i = 0; i < key_len; ++i) key.push_back(static_cast<char>('a' + rng.below(26)));
        const uint32_t pick = rng.below(6);
        uint32_t len = key_len;
        if (pick == 5 && len > 0) len = rng.below(len);  // length shorter than the string
        // Names: random ones, and (pick 0-2) the walk's terminal entry gets the key.
        std::vector<std::pair<uint32_t, std::string>> names;  // entry -> name
        const uint32_t end_entry = terminal(d, key, len);
        for (uint32_t i = 0; i <= n; ++i) {
            if (rng.below(4) == 0) continue;
            std::string s;
            const uint32_t sl = rng.below(10);
            for (uint32_t k = 0; k < sl; ++k) s.push_back(static_cast<char>('a' + rng.below(26)));
            names.emplace_back(i, s);
        }
        if (pick <= 2) names.emplace_back(end_entry, key);
        if (pick == 3 && !key.empty()) {
            std::string near = key;
            near.back() = static_cast<char>(near.back() == 'z' ? 'a' : near.back() + 1);
            names.emplace_back(end_entry, near);  // same length, differs in the last byte
        }
        const uint32_t xer = rng.below(3) == 0 ? 0xA0000000u : rng.below(2) ? 0x20000000u : 0;
        const Setup setup = [=](GuestMemory& m, CPUContext& cpu) {
            Dict dd = d;
            uint32_t at = kNames;
            for (const auto& [entry, s] : names) {
                m.write32(at, static_cast<uint32_t>(s.size()), 0);
                for (size_t k = 0; k < s.size(); ++k) m.write8(at + 4 + static_cast<uint32_t>(k), static_cast<uint8_t>(s[k]), 0);
                m.write8(at + 4 + static_cast<uint32_t>(s.size()), 0, 0);
                const uint32_t entry_addr = kDic + 8 + entry * 16;
                dd.name_off[entry] = static_cast<int32_t>((at + 4) - (entry_addr + 8));
                at += (4 + static_cast<uint32_t>(s.size()) + 1 + 3) & ~3u;
            }
            m.write32(kDic, 0x44494331, 0);
            m.write32(kDic + 4, n, 0);
            for (uint32_t i = 0; i <= n; ++i) {
                const uint32_t e = kDic + 8 + i * 16;
                m.write32(e, dd.ref[i], 0);
                m.write16(e + 4, dd.left[i], 0);
                m.write16(e + 6, dd.right[i], 0);
                m.write32(e + 8, static_cast<uint32_t>(dd.name_off[i]), 0);
                m.write32(e + 12, 0xD0000000u + i, 0);
            }
            for (size_t k = 0; k < key.size(); ++k) m.write8(kKey + static_cast<uint32_t>(k), static_cast<uint8_t>(key[k]), 0);
            m.write8(kKey + static_cast<uint32_t>(key.size()), 0, 0);
            cpu.gpr[3] = kDic;
            cpu.gpr[4] = kKey;
            cpu.gpr[5] = len;
            cpu.xer = xer;
            cpu.cr[0] = 0xF;
        };
        check_case(layout, setup, "resdic round " + std::to_string(round));
    }
    // A dictionary that overlaps the prologue's stack stores: decline, guest runs.
    const Setup overlap = [](GuestMemory&, CPUContext& cpu) {
        cpu.gpr[3] = kR1 - 0x14;
        cpu.gpr[4] = kKey;
        cpu.gpr[5] = 0;
    };
    leaf::reset_stats();
    check_case(layout, overlap, "resdic stack overlap");
}


// ---- U16CopyLoop --------------------------------------------------------------
void test_u16copy() {
    const Layout layout = u16copy_code();
    Rng rng{7};
    for (int round = 0; round < 150; ++round) {
        const uint32_t n = 1 + rng.below(round < 60 ? 8 : 300);
        const uint32_t i0 = 2 * rng.below(round % 3 == 0 ? 16 : 1);
        const uint32_t src = kData + 0x1000 + (rng.below(4) == 0 ? 1 : 0) + 2 * rng.below(8);
        const uint32_t dst = kData + 0x8000 + (rng.below(4) == 0 ? 1 : 0) + 2 * rng.below(8);
        std::vector<uint16_t> vals(n);
        for (auto& v : vals) v = static_cast<uint16_t>(rng.next());
        const uint32_t xer = rng.below(2) ? 0xA0000000u : 0;
        const Setup setup = [=](GuestMemory& m, CPUContext& cpu) {
            for (uint32_t k = 0; k < n; ++k) m.write16(src + i0 + 2 * k, vals[k], 0);
            for (uint32_t k = 0; k < n; ++k) m.write16(dst + i0 + 2 * k, 0xBEEF, 0);
            cpu.gpr[9] = src;
            cpu.gpr[4] = dst;
            cpu.gpr[12] = i0;
            cpu.ctr = n;
            cpu.xer = xer;
            cpu.cr = {1, 2, 3, 4, 5, 6, 7, 8};
        };
        check_case(layout, setup, "u16copy round " + std::to_string(round));
        check_partial(layout, setup, "u16copy partial " + std::to_string(round),
                      1 + rng.below(4 * n + 8));
    }
    // Overlapping ranges, ctr 0, an unmapped source, an unmapped destination:
    // the hook declines and the guest does (or faults) exactly what it does.
    const Setup overlap = [](GuestMemory& m, CPUContext& cpu) {
        for (uint32_t k = 0; k < 8; ++k) m.write16(kData + 0x100 + 2 * k, 0x1000 + k, 0);
        cpu.gpr[9] = kData + 0x100;
        cpu.gpr[4] = kData + 0x102;
        cpu.gpr[12] = 0;
        cpu.ctr = 6;
    };
    check_case(layout, overlap, "u16copy overlap (guest smears)");
    const Setup zero = [](GuestMemory&, CPUContext& cpu) {
        cpu.gpr[9] = kData + 0x100;
        cpu.gpr[4] = kData + 0x200;
        cpu.ctr = 0;
    };
    check_case(layout, zero, "u16copy ctr 0", 3000);
    const Setup bad_src = [](GuestMemory&, CPUContext& cpu) {
        cpu.gpr[9] = kData + kDataSize - 4;  // runs off the mapping after 2 elements
        cpu.gpr[4] = kData + 0x200;
        cpu.ctr = 5;
    };
    check_case(layout, bad_src, "u16copy source fault parity");
    const Setup bad_dst = [](GuestMemory&, CPUContext& cpu) {
        cpu.gpr[9] = kData + 0x100;
        cpu.gpr[4] = kData + kDataSize - 4;
        cpu.ctr = 5;
    };
    check_case(layout, bad_dst, "u16copy destination fault parity");
    // The word-address wrap of the guest's modular arithmetic is declined.
    const Setup wrap = [](GuestMemory&, CPUContext& cpu) {
        cpu.gpr[9] = kData + 0x100;
        cpu.gpr[4] = kData + 0x200;
        cpu.gpr[12] = 0xFFFFFFFCu;
        cpu.ctr = 3;
    };
    check_case(layout, wrap, "u16copy index wrap parity");
    // verify catches a guest loop that differs from the hook's model.
    const Layout differing = u16copy_code(true);
    const Setup s = [](GuestMemory& m, CPUContext& cpu) {
        for (uint32_t k = 0; k < 8; ++k) m.write16(kData + 0x100 + 2 * k, 0x1000 + k, 0);
        cpu.gpr[9] = kData + 0x100;
        cpu.gpr[4] = kData + 0x200;
        cpu.ctr = 4;
    };
    leaf::reset_stats();
    // the differing loop's own pattern word (addi 4) is not the pattern: not installed.
    run_once(differing, s, "verify", 10000);
    test::require(leaf::stats().calls == 0, "U16CopyLoop is not installed over different guest words");
}

// ---- BiquadS32Loop --------------------------------------------------------------
void set_fpr(CPUContext& cpu, int r, double v, uint64_t ps1) {
    cpu.fpr[r][0] = std::bit_cast<uint64_t>(v);
    cpu.fpr[r][1] = ps1;
}
void test_biquad() {
    const Layout layout = biquad_code();
    Rng rng{21};
    const auto frand = [&](double lo, double hi) {
        return lo + (hi - lo) * (static_cast<double>(rng.next()) / 4294967296.0);
    };
    const auto single = [](double v) { return static_cast<double>(static_cast<float>(v)); };
    for (int round = 0; round < 160; ++round) {
        const uint32_t n = 1 + rng.below(round < 40 ? 6 : 200);
        const uint32_t arr = kData + 0x1000 + 4 * rng.below(16);
        std::vector<uint32_t> samples(n);
        const uint32_t amp = round % 4 == 0 ? 0x7FFFFFFFu : round % 4 == 1 ? 40000u : 0x00FFFFFFu;
        for (auto& v : samples) v = static_cast<uint32_t>(static_cast<int32_t>(rng.next() % (2ull * amp + 1)) - static_cast<int32_t>(amp));
        if (round % 9 == 3) samples[0] = 0x80000000u;
        const bool silent = round % 10 == 7;  // all-zero samples and state: the signs of exact zeros (rig PMM_V3)
        if (silent) for (auto& v : samples) v = 0;
        // coefficients (single values as the game's lfs leaves them), states, clamp range
        double co[5];
        for (double& x : co) x = single(frand(-2.0, 2.0));
        double st[4];
        for (double& x : st) x = single(frand(-40000.0, 40000.0));
        double lo = -32768.0, hi = 32767.0;
        if (round % 5 == 1) { lo = -8388608.0; hi = 8388607.0; }
        if (round % 7 == 2) { lo = -3e9; hi = 3e9; }  // results beyond int32: fctiwz saturates
        if (silent) for (double& x : st) x = round % 20 == 7 ? -0.0 : 0.0;
        if (round % 11 == 4) st[2] = std::numeric_limits<double>::quiet_NaN();  // NaN state: the unordered paths
        if (round % 13 == 5) co[0] = std::numeric_limits<double>::infinity();
        const uint64_t magic = round % 17 == 6 ? 0x4330000000000000ull : 0x4330000080000000ull;  // another constant
        const uint32_t xer = rng.below(2) ? 0x80000000u : 0;
        const uint64_t ps1 = 0x1111222233334444ull + static_cast<uint64_t>(round);
        const Setup setup = [=](GuestMemory& m, CPUContext& cpu) {
            for (uint32_t k = 0; k < n; ++k) m.write32(arr + 4 * k, samples[k], 0);
            m.write64(kConst, magic, 0);
            m.write32(kR1 + 8, 0xDEADBEEF, 0);
            m.write32(kR1 + 12, 0xFEEDFACE, 0);
            cpu.gpr[12] = arr - 4;
            cpu.ctr = n;
            cpu.xer = xer;
            cpu.cr = {1, 2, 3, 4, 5, 6, 7, 8};
            for (int r = 0; r < 32; ++r) cpu.fpr[r] = {0xC0DE000000000000ull + static_cast<uint64_t>(r), ps1 + static_cast<uint64_t>(r)};
            set_fpr(cpu, 3, co[0], ps1);   // b0
            set_fpr(cpu, 5, co[1], ps1);   // b1
            set_fpr(cpu, 6, co[2], ps1);   // b2
            set_fpr(cpu, 31, co[3], ps1);  // a1
            set_fpr(cpu, 1, co[4], ps1);   // a2
            set_fpr(cpu, 27, st[0], ps1);  // x[n-1]
            set_fpr(cpu, 28, st[1], ps1);  // x[n-2]
            set_fpr(cpu, 29, st[2], ps1);  // y[n-1]
            set_fpr(cpu, 30, st[3], ps1);  // y[n-2]
            set_fpr(cpu, 2, lo, ps1);
            set_fpr(cpu, 4, hi, ps1);
        };
        check_case(layout, setup, "biquad round " + std::to_string(round));
        check_partial(layout, setup, "biquad partial " + std::to_string(round), 1 + rng.below(30 * n + 8));
    }
    // ctr 0 (bdnz would wrap), the sample array over the stack scratch words, over the constant, an unmapped
    // array, a read-only array: the hook declines and the guest does (or faults) exactly what it does.
    const auto base = [](GuestMemory& m, CPUContext& cpu) {
        m.write64(kConst, 0x4330000080000000ull, 0);
        for (int r = 0; r < 32; ++r) cpu.fpr[r] = {std::bit_cast<uint64_t>(0.5 * r), 7};
        cpu.fpr[2][0] = std::bit_cast<uint64_t>(-32768.0);
        cpu.fpr[4][0] = std::bit_cast<uint64_t>(32767.0);
    };
    check_case(layout, [=](GuestMemory& m, CPUContext& cpu) { base(m, cpu); cpu.gpr[12] = kData + kDataSize - 0x40; cpu.ctr = 0; },
               "biquad ctr 0 (guest wraps, runs off the mapping)", 3000);
    check_case(layout, [=](GuestMemory& m, CPUContext& cpu) { base(m, cpu); cpu.gpr[12] = kR1; cpu.ctr = 4; },
               "biquad array over the stack scratch");
    check_case(layout, [=](GuestMemory& m, CPUContext& cpu) { base(m, cpu); cpu.gpr[12] = kConst - 12; cpu.ctr = 6; },
               "biquad array over the constant");
    check_case(layout, [=](GuestMemory& m, CPUContext& cpu) { base(m, cpu); cpu.gpr[12] = kData + kDataSize - 12; cpu.ctr = 6; },
               "biquad array runs off the mapping (fault parity)");
    check_case(layout, [=](GuestMemory& m, CPUContext& cpu) { base(m, cpu); cpu.gpr[12] = kCode - 4; cpu.ctr = 3; },
               "biquad read-only array (fault parity)");
    // The pattern gate: a differing guest loop is not installed; scan finds the loop by its words.
    leaf::reset_stats();
    run_once(biquad_code(1), base, "1", 10000);
    test::require(leaf::stats().calls == 0, "BiquadS32Loop is not installed over different guest words");
    std::vector<uint8_t> text(0x400, 0);
    std::copy(layout.code.begin(), layout.code.begin() + 0xA4, text.begin() + 0x40);
    const auto hits = leaf::scan(text.data(), text.size(), 0x025BD000);
    test::require(hits.size() == 1 && hits[0].address == 0x025BD040 &&
                      hits[0].spec == "BiquadS32Loop(exit=025BD0E4)",
                  "scan finds the biquad loop by its words");
    test::require_throws([] { leaf::parse("BiquadS32Loop(exit=025BD0E4,x=r1)"); }, "unknown parameter",
                         "biquad: unknown parameter rejected");
    test::require(nwii::runtime::native_hook_addresses(layout.hook, layout.spec) ==
                      std::vector<uint32_t>{layout.hook, layout.exits[0]},
                  "BiquadS32Loop covers the loop head and its exit");
    // NWIIU_HLE_LEAF_OFF names one hook: that row is not installed, the others are.
    test::require(leaf::name_off("BiquadS32Loop", "U16CopyLoop,BiquadS32Loop") && !leaf::name_off("BiquadS32Loop", "U16CopyLoop") &&
                      leaf::name_off("ResDicFind", "all") && !leaf::name_off("BiquadS32Loop", nullptr) &&
                      !leaf::name_off("BiquadS32Loop", ""),
                  "name_off list parse");
    setenv("NWIIU_HLE_LEAF", "1", 1);
    setenv("NWIIU_HLE_LEAF_OFF", "BiquadS32Loop", 1);
    {
        auto image = make_image(layout);
        const std::map<uint32_t, std::string> hooks{{layout.hook, layout.spec}};
        Machine machine(image, {}, std::nullopt, std::nullopt, hooks);
        test::require(!machine.executor().is_patched(layout.hook), "NWIIU_HLE_LEAF_OFF=BiquadS32Loop: not installed");
    }
    unsetenv("NWIIU_HLE_LEAF_OFF");
    {
        auto image = make_image(layout);
        const std::map<uint32_t, std::string> hooks{{layout.hook, layout.spec}};
        Machine machine(image, {}, std::nullopt, std::nullopt, hooks);
        test::require(machine.executor().is_patched(layout.hook), "BiquadS32Loop installs over its words");
    }
    unsetenv("NWIIU_HLE_LEAF");
}

// The byte-pattern gate and the scanner.
void test_patterns() {
    const Layout rd = resdic_code();
    const Layout cp = u16copy_code();
    // Scan a buffer holding both (and filler): addresses found by content alone.
    std::vector<uint8_t> text(0x400, 0);
    std::copy(cp.code.begin(), cp.code.begin() + 0x14, text.begin() + 0x20);
    const auto hits = leaf::scan(text.data(), text.size(), 0x02C00000);
    test::require(hits.size() == 1 && hits[0].address == 0x02C00020, "scan finds the copy loop by bytes");
    test::require(hits[0].spec == "U16CopyLoop(src=r9,dst=r4,i=r12,tmp=r0,exit=02C00030)",
                  "scan emits the row: " + hits[0].spec);
    std::vector<uint8_t> big(0x600, 0);
    std::copy(rd.code.begin(), rd.code.begin() + 0xE0, big.begin() + 0x40);
    std::copy(rd.code.begin() + 0x100, rd.code.begin() + 0x128, big.begin() + 0x40 + 0x100);
    const auto h2 = leaf::scan(big.data(), big.size(), 0x02C44000);
    test::require(h2.size() == 1 && h2[0].address == 0x02C44040 &&
                      h2[0].spec == "ResDicFind(tail=02C4410C)",
                  "scan finds ResDicFind by bytes (bl target checked)");
    big[0x40 + 0x100 + 8] ^= 1;  // a different helper: no match
    test::require(leaf::scan(big.data(), big.size(), 0x02C44000).empty(),
                  "scan rejects a different bit-test helper");
    // A different guest word at the ResDicFind hook: not installed.
    Layout changed = rd;
    changed.code[0x28 + 3] ^= 0x10;  // alters a word of the function body
    setenv("NWIIU_HLE_LEAF", "1", 1);
    {
        auto image = make_image(changed);
        const std::map<uint32_t, std::string> hooks{{changed.hook, changed.spec}};
        Machine machine(image, {}, std::nullopt, std::nullopt, hooks);
        test::require(!machine.executor().is_patched(changed.hook),
                      "ResDicFind is not installed over different words");
    }
    {
        auto image = make_image(rd);
        const std::map<uint32_t, std::string> hooks{{rd.hook, rd.spec}};
        Machine machine(image, {}, std::nullopt, std::nullopt, hooks);
        test::require(machine.executor().is_patched(rd.hook), "ResDicFind installs over the pattern");
    }
    unsetenv("NWIIU_HLE_LEAF");
    test::require_throws(
        [] { leaf::parse("U16CopyLoop(src=r9,dst=r9,i=r12,tmp=r0,exit=02000010)"); },
        "registers must differ", "u16copy registers must differ");
}

// ---- verify catches a differing guest loop -------------------------------------
void test_verify_catches_difference() {
    const Layout differing = fit_code(true);  // the guest compares signed
    const Setup setup = [](GuestMemory& m, CPUContext& cpu) {
        m.write32(kData + 0x104, 0x80000010u, 0);  // huge unsigned, negative signed
        m.write32(kData + 0x10C, kData + 0x200, 0);
        m.write32(kData + 0x204, 0x100, 0);
        m.write32(kData + 0x20C, 0, 0);
        cpu.gpr[27] = kData + 0x100;
        cpu.gpr[29] = 0x80;
    };
    leaf::reset_stats();
    run_once(differing, setup, "verify", 10000);
    const auto s = leaf::stats();
    test::require(s.verified == 1 && s.mismatches == 1,
                  "verify reports a guest loop that ends elsewhere");
}

void test_addresses_and_parse() {
    const Layout fit = fit_code();
    test::require(nwii::runtime::native_hook_addresses(fit.hook, fit.spec) ==
                      std::vector<uint32_t>{fit.hook, fit.exits[0], fit.exits[1]},
                  "ExpHeapFitLoop covers the hook and both exits in every mode");
    const Layout rd = resdic_code();
    test::require(nwii::runtime::native_hook_addresses(rd.hook, rd.spec) ==
                      std::vector<uint32_t>{rd.hook, rd.exits[0]},
                  "ResDicFind covers the entry and the tail");
    test::require_throws(
        [] { nwii::runtime::native_hook_addresses(0x02000000, "StrlenLoop(cur=r12,tmp=r12,exit=02000010)"); },
        "cur != tmp", "lbzu with rD == rA is rejected");
    test::require_throws(
        [] { nwii::runtime::native_hook_addresses(0x02000000, "ExpHeapFitLoop(node=r27,req=r29,tmp=r0,found=02000013,end=02000020)"); },
        "word-aligned", "unaligned exits are rejected");
    test::require_throws(
        [] { nwii::runtime::native_hook_addresses(0x02000000, "ResDicFind(tail=020000CC,x=1)"); },
        "unknown parameter", "unknown parameters are rejected");
    // Off: nothing installed, the guest code runs.
    unsetenv("NWIIU_HLE_LEAF");
    auto image = make_image(fit);
    const std::map<uint32_t, std::string> hooks{{fit.hook, fit.spec}};
    Machine machine(image, {}, std::nullopt, std::nullopt, hooks);
    test::require(!machine.executor().is_patched(fit.hook), "NWIIU_HLE_LEAF unset installs nothing");
}
// ---- nxsched NWIIU_NX_LEAF_FAST: repeated calls on one host thread -------------------------------------------
// OUTER: addi r12,r4,-1 / H: lbzu r11,1(r12); cmpwi r11,0; bne H / EXIT: bdnz OUTER / b sink. The StrlenLoop hook
// at H runs CTR times; the end state (registers + count after the whole budget) must be identical with the word
// off / 1 / verify, and the word must serve every call after the first from the per-thread copy.
Layout strlen_repeat_code() {
    Code c{kCode, {}};
    const uint32_t outer = c.at();
    c.put(addi(12, 4, -1));
    const uint32_t h = c.at(), exit = h + 0x0C;
    c.put(lbzu(11, 12, 1));
    c.put(cmpwi(11, 0));
    c.put(bne(c.at(), h));
    c.put(bc(16, 0, c.at(), outer));  // bdnz OUTER
    c.put(b(c.at(), kSink));
    char spec[96];
    std::snprintf(spec, sizeof spec, "StrlenLoop(cur=r12,tmp=r11,exit=%08X)", exit);
    return {c.bytes(), h, {exit}, spec};
}

struct RepeatRun {
    Result r;
    leaf::Stats stats;
    leaf::FastStats fast;
    double ns_per_call = 0;
};
RepeatRun run_repeat(const char* fast_word, uint32_t calls, uint32_t len, uint64_t budget) {
    if (fast_word == nullptr) unsetenv("NWIIU_NX_LEAF_FAST");
    else setenv("NWIIU_NX_LEAF_FAST", fast_word, 1);
    const Layout layout = strlen_repeat_code();
    const Setup setup = [=](GuestMemory& m, CPUContext& cpu) {
        for (uint32_t i = 0; i < len; ++i) m.write8(kData + 0x2000 + i, static_cast<uint8_t>(0x41 + i % 26), 0);
        m.write8(kData + 0x2000 + len, 0, 0);
        cpu.pc = kCode;
        cpu.gpr[4] = kData + 0x2000;
        cpu.ctr = calls;
    };
    leaf::reset_stats();
    leaf::reset_fast_stats();
    const auto t0 = std::chrono::steady_clock::now();
    RepeatRun out;
    out.r = run_once(layout, setup, "1", budget, false);
    const auto t1 = std::chrono::steady_clock::now();
    out.stats = leaf::stats();
    out.fast = leaf::fast_stats();
    out.ns_per_call = std::chrono::duration<double, std::nano>(t1 - t0).count() / calls;
    unsetenv("NWIIU_NX_LEAF_FAST");
    return out;
}

void test_fast_repeat() {
    for (const uint32_t len : {0u, 3u, 40u}) {
        const uint32_t calls = 200;
        const uint64_t budget = 100000;
        const RepeatRun off = run_repeat(nullptr, calls, len, budget);
        const RepeatRun on = run_repeat("1", calls, len, budget);
        const RepeatRun ver = run_repeat("verify", calls, len, budget);
        const std::string name = "fast repeat len " + std::to_string(len);
        test::require(off.stats.native == calls, name + ": every call native (word off)");
        test::require(on.stats.native == calls && ver.stats.native == calls, name + ": every call native (word on)");
        test::require(off.fast.hits == 0 && off.fast.fills == 0, name + ": word off never caches");
        test::require(on.fast.fills == 1, name + ": one fill per thread and hook");
        test::require(on.fast.hits == calls - 1, name + ": every later call is a hit");
        test::require(ver.fast.verified == calls - 1 && ver.fast.mismatches == 0, name + ": verify compared every hit");
        test::require(off.r.end == on.r.end && off.r.end == ver.r.end,
                      name + ": end state identical: " + describe(off.r.end, on.r.end));
        test::require(off.r.stack == on.r.stack && off.r.data == on.r.data, name + ": memory identical");
        ++g_cases;
    }
    // Interpreter reference for the same program (hooks off): the whole run, not only the hooked parts.
    {
        const Layout layout = strlen_repeat_code();
        const Setup setup = [](GuestMemory& m, CPUContext& cpu) {
            for (uint32_t i = 0; i < 5; ++i) m.write8(kData + 0x2000 + i, 0x41, 0);
            m.write8(kData + 0x2005, 0, 0);
            cpu.pc = kCode;
            cpu.gpr[4] = kData + 0x2000;
            cpu.ctr = 50;
        };
        const Result ref = run_once(layout, setup, "", 20000, false);
        setenv("NWIIU_NX_LEAF_FAST", "1", 1);
        const Result fast = run_once(layout, setup, "1", 20000, false);
        unsetenv("NWIIU_NX_LEAF_FAST");
        test::require(ref.end == fast.end, "fast repeat == interpreter: " + describe(ref.end, fast.end));
        ++g_cases;
    }
}

// A cached copy must not outlive its session: same thread, same hook address, same GuestMemory slot, other
// parameters (StrlenLoop registers -> ExpHeapFitLoop). Without the epoch test the fit run reads the strlen
// parameters and diverges from the reference.
void test_fast_stale() {
    (void)run_repeat("1", 20, 3, 20000);  // leaves a strlen copy for kCode + 4 on this thread
    const Layout fit = fit_code();
    for (const uint32_t shift : {0u, 4u}) {
        // fit_code's hook is kCode; the repeat program's hook is kCode + 4: try both slots with a shifted fit loop.
        Layout l = fit;
        if (shift != 0) {
            Code c{kCode, {}};
            c.put(0x60000000u);
            const uint32_t h = c.at(), found = h + 0x0C, next = h + 0x10, end = h + 0x1C;
            c.put(lwz(0, 27, 4));
            c.put(cmplw(0, 29));
            c.put(blt(c.at(), next));
            c.put(b(c.at(), kSink));
            c.put(lwz(27, 27, 0xC));
            c.put(cmpwi(27, 0));
            c.put(bne(c.at(), h));
            c.put(b(c.at(), kSink));
            char spec[128];
            std::snprintf(spec, sizeof spec, "ExpHeapFitLoop(node=r27,req=r29,tmp=r0,found=%08X,end=%08X)", found,
                          end);
            l = {c.bytes(), h, {found, end}, spec};
        }
        const Setup setup = [](GuestMemory& m, CPUContext& cpu) {
            m.write32(kData + 0x104, 0x10, 0);
            m.write32(kData + 0x10C, kData + 0x140, 0);
            m.write32(kData + 0x144, 0x80, 0);
            m.write32(kData + 0x14C, 0, 0);
            cpu.pc = kCode;
            cpu.gpr[27] = kData + 0x100;
            cpu.gpr[29] = 0x40;
            cpu.gpr[12] = kData + 0x2000 - 1;
        };
        const Result ref = run_once(l, setup, "", 20000, false);
        (void)run_repeat("1", 20, 3, 20000);
        setenv("NWIIU_NX_LEAF_FAST", "1", 1);
        leaf::reset_stats();
        const Result fast = run_once(l, setup, "1", 20000, false);
        unsetenv("NWIIU_NX_LEAF_FAST");
        test::require(leaf::stats().native == 1, "stale: the fit hook ran natively");
        test::require(ref.end == fast.end, "stale copy never used (shift " + std::to_string(shift) +
                                               "): " + describe(ref.end, fast.end));
        ++g_cases;
    }
}

// Host cost per hooked call (len 0 = glue dominated). Printed, not asserted.
void bench_fast() {
    const uint32_t calls = 20000;
    double off = 1e30, on = 1e30;
    for (int i = 0; i < 3; ++i) {
        off = std::min(off, run_repeat(nullptr, calls, 0, uint64_t{calls} * 8 + 64).ns_per_call);
        on = std::min(on, run_repeat("1", calls, 0, uint64_t{calls} * 8 + 64).ns_per_call);
    }
    std::printf("leaf_hooks_test: bench strlen(0) per outer iteration: word off %.1f ns, word on %.1f ns\n", off, on);
}
} // namespace

int main() {
    test_addresses_and_parse();
    test_fit();
    test_addr();
    test_strlen();
    test_resdic();
    test_u16copy();
    test_biquad();
    test_patterns();
    test_verify_catches_difference();
    test_fast_repeat();
    test_fast_stale();
    if (std::getenv("LEAF_BENCH") != nullptr) bench_fast();
    std::printf("leaf_hooks_test: %d cases ok\n", g_cases);
    return 0;
}
