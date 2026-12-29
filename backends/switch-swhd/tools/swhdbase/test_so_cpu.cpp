// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER. Unit tests of the CPU stream-out (runtime/src/yexp/yexp_so_cpu.h) on synthetic
// programs from a small Latte assembler (no game data). Run: tools/swhdbase/test_so_cpu.sh
#include "yexp_so_cpu.h"
#include "yexp_so_reuse.h"
#include "yexp_so_split.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <thread>
#include <cstring>
#include <string>
#include <vector>

using namespace yexp_so;

static int g_fail = 0, g_pass = 0;
static Engine g_engine = Engine::kReference;  // every suite runs once per engine (main)
static uint64_t g_verify_runs = 0, g_verify_diffs = 0;
#define REQ(c, ...)                                                    \
    do {                                                               \
        if (c) g_pass++;                                               \
        else {                                                         \
            g_fail++;                                                  \
            fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #c); \
            fprintf(stderr, __VA_ARGS__);                              \
            fprintf(stderr, "\n");                                     \
        }                                                              \
    } while (0)

// compiled-ahead kernels (test_so_cpu.sh runs the suites twice): the first build links the empty table and, with
// SO_AOT_EMIT=FILE, writes the kernels of every program the suites compiled (emit_aot_file); the second build links
// that file and, with SO_AOT=1, attaches them, so every fast / verify / split run above runs the generated code
static bool g_aot = false;
static uint64_t g_aot_attached = 0, g_aot_missing = 0;
// (base/p7) SO_WHOLE=1 (with SO_AOT=1): every attached kernel also runs its whole-program function (set_whole)
static bool g_whole = false;
static uint64_t g_whole_set = 0, g_whole_none = 0, g_whole_runs = 0, g_whole_misfit = 0;
static void note_whole(const Result& r) {
    g_whole_runs += r.whole == 1;
    g_whole_misfit += r.whole == 2;
}
static std::vector<std::vector<uint8_t>> g_programs;
static KernelPtr compile_t(const uint8_t* program, uint32_t bytes, std::string* why) {
    KernelPtr k = compile(program, bytes, why);
    if (k && program) g_programs.emplace_back(program, program + bytes);
    if (k && g_aot) {
        if (attach_aot(*k)) g_aot_attached++;
        else g_aot_missing++;
        if (g_whole) {
            if (set_whole(*k, true)) g_whole_set++;
            else g_whole_none++;
        }
    }
    return k;
}

static uint32_t fb(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }
static float bf(uint32_t b) { float f; memcpy(&f, &b, 4); return f; }

// ---------------------------------------------------------------- assembler
enum { kSelZero = 248, kSelOne = 249, kSelInt1 = 250, kSelIntM1 = 251, kSelHalf = 252, kSelLit = 253, kSelPV = 254, kSelPS = 255 };
struct Src { uint32_t sel = kSelZero, chan = 0, neg = 0, abs = 0; };
static Src G(uint32_t gpr, uint32_t chan) { return {gpr, chan, 0, 0}; }
static Src K(uint32_t sel, uint32_t chan = 0) { return {sel, chan, 0, 0}; }
static Src Neg(Src s) { s.neg = 1; return s; }
static Src Abs(Src s) { s.abs = 1; return s; }

struct Alu { uint32_t w0, w1; };
static Alu op2(uint32_t op, uint32_t dst, uint32_t elem, Src a, Src b = {}, bool last = false, bool write = true,
               uint32_t omod = 0, bool clamp = false) {
    Alu x;
    x.w0 = a.sel | a.chan << 10 | a.neg << 12 | b.sel << 13 | b.chan << 23 | b.neg << 25 | uint32_t(last) << 31;
    x.w1 = a.abs | b.abs << 1 | uint32_t(write) << 4 | omod << 5 | op << 7 | dst << 21 | elem << 29 | uint32_t(clamp) << 31;
    return x;
}
static Alu op3(uint32_t op, uint32_t dst, uint32_t elem, Src a, Src b, Src c, bool last = false) {
    Alu x;
    x.w0 = a.sel | a.chan << 10 | a.neg << 12 | b.sel << 13 | b.chan << 23 | b.neg << 25 | uint32_t(last) << 31;
    x.w1 = c.sel | c.chan << 10 | c.neg << 12 | op << 13 | dst << 21 | elem << 29;
    return x;
}
static Alu last(Alu a) { a.w0 |= 1u << 31; return a; }
static Alu lit(uint32_t a, uint32_t b) { return {a, b}; }

struct Prog {
    std::vector<uint32_t> cf;                     // CF words (pairs)
    std::vector<std::vector<uint32_t>> clauses;   // clause bodies, placed after the CF
    struct Fix { size_t cfWord; size_t clause; };
    std::vector<Fix> fixes;
    void call_fs() { cf.push_back(0); cf.push_back(0x13u << 23); }
    void alu(const std::vector<Alu>& body, uint32_t kmode0 = 0, uint32_t kbank0 = 0, uint32_t kaddr0 = 0,
             uint32_t kmode1 = 0, uint32_t kbank1 = 0, uint32_t kaddr1 = 0) {
        std::vector<uint32_t> w;
        for (auto& a : body) { w.push_back(a.w0); w.push_back(a.w1); }
        fixes.push_back({cf.size(), clauses.size()});
        clauses.push_back(w);
        cf.push_back(kbank0 << 22 | kbank1 << 26 | kmode0 << 30);
        cf.push_back(kmode1 | (kaddr0 / 16) << 2 | (kaddr1 / 16) << 10 | uint32_t(body.size() - 1) << 18 | 8u << 26);
    }
    // VFETCH from uniform block `block` indexed by R[src].comp into R[dst] (sel: 4 dest selects, 3 bits each)
    void vfetch(uint32_t block, uint32_t src, uint32_t comp, uint32_t dst, const uint32_t sel[4], uint32_t offset = 0) {
        std::vector<uint32_t> w = {(128 + block) << 8 | src << 16 | comp << 24,
                                   dst | sel[0] << 9 | sel[1] << 12 | sel[2] << 15 | sel[3] << 18, offset, 0};
        fixes.push_back({cf.size(), clauses.size()});
        clauses.push_back(w);
        cf.push_back(0);
        cf.push_back(0x01u << 23);
    }
    void stream(uint32_t buffer, uint32_t gpr, uint32_t arrayBase, uint32_t mask = 0xF, bool eop = false,
                uint32_t burst = 0, uint32_t type = 0) {
        cf.push_back(arrayBase | type << 13 | gpr << 15);
        cf.push_back(3 | mask << 12 | burst << 17 | uint32_t(eop) << 21 | (0x20u + buffer) << 23);
    }
    void raw(uint32_t w0, uint32_t w1) { cf.push_back(w0); cf.push_back(w1); }
    std::vector<uint8_t> bytes() {
        std::vector<uint32_t> w = cf;
        while (w.size() % 4) w.push_back(0);  // clauses on 128-bit boundaries (TEX needs it)
        for (auto& f : fixes) {
            const uint32_t at = uint32_t(w.size() / 2);
            if ((cf[f.cfWord + 1] >> 23 & 0x7F) >= 0x40) w[f.cfWord] |= at;
            else w[f.cfWord] = at;
            for (uint32_t x : clauses[f.clause]) w.push_back(x);
            while (w.size() % 4) w.push_back(0);
        }
        std::vector<uint8_t> b(w.size() * 4);
        memcpy(b.data(), w.data(), b.size());
        return b;
    }
};

// ---------------------------------------------------------------- fixture
struct Rig {
    std::vector<uint8_t> mem = std::vector<uint8_t>(1u << 20);
    std::vector<uint32_t> regs = std::vector<uint32_t>(0x10000);
    std::vector<Attr> attrs;
    static Rig* cur;
    static bool readable(uint32_t a, uint32_t n) { return a >= 0x100 && uint64_t(a) + n <= cur->mem.size(); }
    enum : uint32_t { kAttrBuf = 0x10000, kUbo = 0x40000, kOut = 0x80000 };
    Rig() {
        cur = this;
        for (uint32_t s = 0; s < 32; s++) regs[kRegVtxSemantic0 + s] = 0xFF;
        regs[kRegStrmoutEn] = 1;
        regs[0xA2C8] = 1;
        out(0, 4, 1024);
    }
    // attribute: float32x4 per vertex, semantic s -> GPR (index in table + 1)
    void attr_f4(uint32_t semantic, uint32_t table, const std::vector<float>& v, uint32_t endian = 0) {
        regs[kRegVtxSemantic0 + table] = semantic;
        Attr a;
        a.buffer = 0; a.semantic = uint8_t(semantic); a.format = 0x23; a.nfa = 2; a.endian = uint8_t(endian);
        a.offset = 0;
        attrs.push_back(a);
        std::vector<uint32_t> w(v.size());
        for (size_t i = 0; i < v.size(); i++) w[i] = endian == 2 ? __builtin_bswap32(fb(v[i])) : fb(v[i]);
        memcpy(mem.data() + kAttrBuf, w.data(), w.size() * 4);
        regs[kRegVtxAttribBlock0] = kAttrBuf;
        regs[kRegVtxAttribBlock0 + 1] = uint32_t(w.size() * 4 - 1);
        regs[kRegVtxAttribBlock0 + 2] = 16u << 11;
    }
    void ubo(uint32_t block, const std::vector<uint32_t>& w) {
        const uint32_t at = kUbo + block * 0x1000;
        memcpy(mem.data() + at, w.data(), w.size() * 4);
        regs[kRegVtxUniformBlock0 + block * 7] = at;
        regs[kRegVtxUniformBlock0 + block * 7 + 1] = uint32_t(w.size() * 4 - 1);
    }
    void out(uint32_t buffer, uint32_t strideWords, uint32_t sizeWords, uint32_t offsetBytes = 0) {
        regs[kRegStrmoutStride0 + 4 * buffer] = strideWords;
        regs[kRegStrmoutBase0 + 4 * buffer] = (kOut + buffer * 0x10000) >> 8;
        regs[kRegStrmoutSize0 + 4 * buffer] = sizeWords;
        regs[kRegStrmoutOffset0 + 4 * buffer] = offsetBytes;
    }
    uint32_t o(uint32_t word, uint32_t buffer = 0) {
        uint32_t v;
        memcpy(&v, mem.data() + kOut + buffer * 0x10000 + word * 4, 4);
        return v;
    }
    float of(uint32_t word, uint32_t buffer = 0) { return bf(o(word, buffer)); }
    bool go(Prog& p, uint32_t count, Result* r = nullptr, std::string* why = nullptr, uint32_t instances = 1,
            uint32_t baseVertex = 0) {
        auto b = p.bytes();
        std::string w;
        auto k = compile_t(b.data(), uint32_t(b.size()), &w);
        if (!k) {
            if (why) *why = w;
            return false;
        }
        Memory m{mem.data(), readable};
        Draw d;
        d.count = count; d.instances = instances; d.baseVertex = baseVertex;
        Result rr;
        const bool ok = run(*k, regs.data(), attrs.data(), uint32_t(attrs.size()), m, d, &rr, &w, g_engine);
        note_whole(rr);
        if (g_engine == Engine::kVerify) {
            g_verify_runs++;
            g_verify_diffs += rr.verifyDiffs;
        }
        if (r) *r = rr;
        if (why) *why = w;
        return ok;
    }
};
Rig* Rig::cur = nullptr;

static bool refuses(Prog& p, const char* expect) {
    auto b = p.bytes();
    std::string why;
    auto k = compile_t(b.data(), uint32_t(b.size()), &why);
    if (k) return false;
    if (why.find(expect) == std::string::npos) {
        fprintf(stderr, "  (refused with \"%s\", expected \"%s\")\n", why.c_str(), expect);
        return false;
    }
    return true;
}

// opcodes
enum { ADD = 0x000, MUL = 0x001, MUL_IEEE = 0x002, MAX = 0x003, MIN = 0x004, MOV = 0x019, NOP = 0x01A,
       ADD_INT = 0x034, SUB_INT = 0x035, DOT4 = 0x050, DOT4_IEEE = 0x051, MULLO_INT = 0x073, FLT_TO_INT = 0x06B,
       MULADD = 0x10, MULADD_IEEE = 0x14, CNDE_INT = 0x1C };

// one-instruction test: R1 = attribute (semantic 0); R2.x = op(R1.x, R1.y[, R1.z]); stream R2 to buffer 0
static uint32_t one(uint32_t op, bool three, float a, float b, float c = 0.0f, bool ints = false) {
    Rig r;
    std::vector<float> v = {a, b, c, 0};
    if (ints) {
        uint32_t w[3] = {fb(a), fb(b), fb(c)};
        memcpy(&w, &w, 0);
    }
    r.attr_f4(0, 0, v);
    Prog p;
    p.call_fs();
    if (three) p.alu({last(op3(op, 2, 0, G(1, 0), G(1, 1), G(1, 2)))});
    else p.alu({last(op2(op, 2, 0, G(1, 0), G(1, 1)))});
    p.stream(0, 2, 0, 0xF, true);
    r.go(p, 1);
    return r.o(0);
}
static uint32_t one_int(uint32_t op, bool three, uint32_t a, uint32_t b, uint32_t c = 0) {
    return one(op, three, bf(a), bf(b), bf(c));
}

static void t_ops() {
    REQ(bf(one(ADD, false, 1.5f, 2.25f)) == 3.75f, "ADD");
    REQ(bf(one(MUL, false, 3.0f, -2.0f)) == -6.0f, "MUL");
    REQ(one(MUL, false, 0.0f, INFINITY) == 0, "MUL legacy: 0 * inf = 0");
    REQ(std::isnan(bf(one(MUL_IEEE, false, 0.0f, INFINITY))), "MUL_IEEE: 0 * inf = NaN");
    REQ(bf(one(MAX, false, -1.0f, 2.0f)) == 2.0f && bf(one(MAX, false, 5.0f, 2.0f)) == 5.0f, "MAX");
    REQ(bf(one(MIN, false, -1.0f, 2.0f)) == -1.0f && bf(one(MIN, false, 5.0f, 2.0f)) == 2.0f, "MIN");
    REQ(bf(one(MULADD, true, 2.0f, 3.0f, 1.0f)) == 7.0f, "MULADD");
    REQ(bf(one(MULADD, true, 0.0f, INFINITY, 1.0f)) == 1.0f, "MULADD legacy zero");
    REQ(std::isnan(bf(one(MULADD_IEEE, true, 0.0f, INFINITY, 1.0f))), "MULADD_IEEE");
    REQ(one_int(ADD_INT, false, 7, 0xFFFFFFFFu) == 6, "ADD_INT");
    REQ(one_int(SUB_INT, false, 7, 9) == 0xFFFFFFFEu, "SUB_INT");
    REQ(one_int(MULLO_INT, false, 0xFFFFFFFDu, 5) == uint32_t(-15), "MULLO_INT signed");
    REQ(one_int(MULLO_INT, false, 0x10000, 0x10001) == 0x10000, "MULLO_INT low word");
    REQ(one_int(CNDE_INT, true, 0, 11, 22) == 11 && one_int(CNDE_INT, true, 3, 11, 22) == 22, "CNDE_INT");
}

static void t_mods() {
    Rig r;
    r.attr_f4(0, 0, {1.5f, -2.0f, 0.25f, 3.0f});
    Prog p;
    p.call_fs();
    p.alu({op2(MOV, 2, 0, Neg(G(1, 0))), op2(MOV, 2, 1, Abs(G(1, 1))), op2(ADD, 2, 2, G(1, 2), K(kSelHalf), false, true, 1),
           last(op2(ADD, 2, 3, G(1, 3), K(kSelOne), false, true, 0, true))});
    p.stream(0, 2, 0, 0xF, true);
    std::string why;
    REQ(r.go(p, 1, nullptr, &why), "%s", why.c_str());
    REQ(r.of(0) == -1.5f && r.of(1) == 2.0f, "neg / abs: %f %f", r.of(0), r.of(1));
    REQ(r.of(2) == 1.5f, "omod x2: %f", r.of(2));
    REQ(r.of(3) == 1.0f, "clamp: %f", r.of(3));
}

static void t_group_semantics() {
    // swap R1.x and R1.y in one group: reads come before writes
    Rig r;
    r.attr_f4(0, 0, {1.0f, 2.0f, 3.0f, 4.0f});
    Prog p;
    p.call_fs();
    p.alu({op2(MOV, 1, 0, G(1, 1)), last(op2(MOV, 1, 1, G(1, 0))),
           // PV: the previous group's x / y; PS: trans unit result (MULLO_INT goes to unit 4)
           op2(MOV, 2, 0, K(kSelPV, 1)), op2(MOV, 2, 1, K(kSelPV, 0)), last(op2(MULLO_INT, 3, 0, K(kSelInt1), K(kSelIntM1))),
           op2(MOV, 2, 2, K(kSelPS)), last(op2(MOV, 2, 3, G(1, 0)))});
    p.stream(0, 2, 0, 0xF, true);
    std::string why;
    REQ(r.go(p, 1, nullptr, &why), "%s", why.c_str());
    REQ(r.of(0) == 1.0f && r.of(1) == 2.0f, "PV after swap: %f %f", r.of(0), r.of(1));
    REQ(r.o(2) == 0xFFFFFFFFu, "PS = trans result: %08X", r.o(2));
    REQ(r.of(3) == 2.0f, "swap in one group: %f", r.of(3));

    // masked write still fills PV
    Rig q;
    q.attr_f4(0, 0, {5.0f, 0, 0, 0});
    Prog m;
    m.call_fs();
    m.alu({last(op2(ADD, 4, 0, G(1, 0), K(kSelOne), false, false)), last(op2(MOV, 2, 0, K(kSelPV, 0))),
           last(op2(MOV, 2, 1, G(4, 0)))});
    m.stream(0, 2, 0, 0xF, true);
    REQ(q.go(m, 1, nullptr, &why), "%s", why.c_str());
    REQ(q.of(0) == 6.0f && q.o(1) == 0, "masked write: PV %f, R4 %08X", q.of(0), q.o(1));
}

static void t_dot4_literal_const() {
    Rig r;
    r.attr_f4(0, 0, {1.0f, 2.0f, 3.0f, 0.0f});
    r.ubo(1, {fb(10.0f), fb(20.0f), fb(30.0f), fb(INFINITY), fb(0.5f), 0, 0, 0});
    r.regs[kRegVsAluConst0 + 4 * 3 + 2] = fb(-8.0f);  // c[3].z
    Prog p;
    p.call_fs();
    // DOT4 R2 = R1 . kcache0[0] (bank 1); w: 0 * inf (legacy -> 0)
    std::vector<Alu> g = {op2(DOT4, 2, 0, G(1, 0), K(128, 0)), op2(DOT4, 2, 1, G(1, 1), K(128, 1)),
                          op2(DOT4, 2, 2, G(1, 2), K(128, 2)), last(op2(DOT4, 2, 3, G(1, 3), K(128, 3)))};
    g.push_back(op2(ADD, 3, 0, K(kSelLit, 0), K(kSelLit, 1)));
    g.push_back(op2(MOV, 3, 1, K(129, 0)));
    g.push_back(last(op2(MOV, 3, 2, K(256 + 3, 2))));
    g.push_back(lit(fb(1.25f), fb(2.0f)));
    p.alu(g, 1, 1, 0);
    p.stream(0, 2, 0, 0xF, false);
    p.stream(0, 3, 4, 0x7, true);
    r.out(0, 8, 64);
    std::string why;
    REQ(r.go(p, 1, nullptr, &why), "%s", why.c_str());
    REQ(r.of(0) == 140.0f && r.of(1) == 140.0f && r.of(3) == 140.0f, "DOT4 broadcast: %f %f", r.of(0), r.of(3));
    REQ(r.of(4) == 3.25f, "literal: %f", r.of(4));
    REQ(r.of(5) == 0.5f, "kcache vector 1: %f", r.of(5));
    REQ(r.of(6) == -8.0f, "cfile: %f", r.of(6));
    REQ(r.o(7) == 0, "mask: comp w not written");

    // zw literal: two literal slots
    Rig q;
    q.attr_f4(0, 0, {0, 0, 0, 0});
    Prog l;
    l.call_fs();
    l.alu({op2(MOV, 2, 0, K(kSelLit, 3)), last(op2(MOV, 2, 1, K(kSelLit, 0))), lit(fb(1.0f), 0), lit(0, fb(4.0f)),
           last(op2(MOV, 2, 2, K(kSelOne)))});
    l.stream(0, 2, 0, 0xF, true);
    REQ(q.go(l, 1, nullptr, &why), "%s", why.c_str());
    REQ(q.of(0) == 4.0f && q.of(1) == 1.0f && q.of(2) == 1.0f, "two literal slots: %f %f %f", q.of(0), q.of(1), q.of(2));
}

static void t_vfetch() {
    Rig r;
    // index per vertex in R1.x (int bits)
    std::vector<float> v;
    const int32_t idx[4] = {1, 0, 7, -2};
    for (int i = 0; i < 4; i++) { v.push_back(bf(uint32_t(idx[i]))); v.push_back(0); v.push_back(0); v.push_back(0); }
    r.attr_f4(0, 0, v);
    r.ubo(2, {fb(1), fb(2), fb(3), fb(4), fb(5), fb(6), fb(7), fb(8)});
    Prog p;
    p.call_fs();
    const uint32_t sel[4] = {0, 1, 5, 4};
    p.vfetch(2, 1, 0, 2, sel);
    p.stream(0, 2, 0, 0xF, true);
    Result res;
    std::string why;
    REQ(r.go(p, 4, &res, &why), "%s", why.c_str());
    REQ(r.of(0) == 5 && r.of(1) == 6 && r.of(2) == 1.0f && r.of(3) == 0.0f, "VFETCH v0 index 1 + selects");
    REQ(r.of(4) == 1 && r.of(5) == 2, "VFETCH v1 index 0");
    REQ(r.of(8) == 5 && r.of(12) == 1, "VFETCH out of range clamps: %f %f", r.of(8), r.of(12));
    REQ(res.oobFetches == 2, "clamped fetches counted: %u", res.oobFetches);
    Prog off;
    off.call_fs();
    off.vfetch(2, 1, 0, 2, sel, 16);
    off.stream(0, 2, 0, 0xF, true);
    REQ(refuses(off, "offset"), "VFETCH with offset refused");
}

static void t_stream_bounds() {
    Rig r;
    std::vector<float> v;
    for (int i = 0; i < 10; i++) for (int c = 0; c < 4; c++) v.push_back(float(i * 10 + c));
    r.attr_f4(0, 0, v);
    r.out(0, 4, 4 * 6, 16);  // 6 records, the first already used: room for 5
    Prog p;
    p.call_fs();
    p.stream(0, 1, 0, 0xF, true);
    Result res;
    std::string why;
    REQ(r.go(p, 10, &res, &why), "%s", why.c_str());
    REQ(res.written[0] == 5 && res.bytes[0] == 80, "room: %u %u", res.written[0], res.bytes[0]);
    REQ(r.o(0) == 0 && r.of(4) == 0.0f && r.of(5) == 1.0f && r.of(20) == 40.0f, "records from the offset");
    REQ(r.o(24) == 0, "nothing past the buffer");
    REQ(r.regs[kRegStrmoutOffset0] == 96, "offset advanced: %u", r.regs[kRegStrmoutOffset0]);
    // full: nothing written, still accepted
    REQ(r.go(p, 3, &res, &why) && res.written[0] == 0 && r.regs[kRegStrmoutOffset0] == 96, "full buffer");
    // buffer not enabled
    Rig q;
    q.attr_f4(0, 0, v);
    q.regs[0xA2C8] = 0;
    REQ(q.go(p, 2, &res, &why) && res.written[0] == 0 && q.o(0) == 0, "disabled buffer");
    // a buffer outside memory refuses the run
    Rig z;
    z.attr_f4(0, 0, v);
    z.regs[kRegStrmoutBase0] = 0x00F00000 >> 8;
    z.regs[kRegStrmoutSize0] = 0x100000;
    REQ(!z.go(p, 10, &res, &why), "buffer outside memory refused");
}

static void t_inputs() {
    // R0 = (vertex id, 0, 0, instance id); attribute reads by vertex, per-instance attribute by instance / divisor
    Rig r;
    std::vector<float> v;
    for (int i = 0; i < 8; i++) for (int c = 0; c < 4; c++) v.push_back(float(i * 4 + c));
    r.attr_f4(0, 0, v);
    Attr inst = r.attrs[0];
    inst.semantic = 1; inst.perInstance = true; inst.divisor = 2;
    r.attrs.push_back(inst);
    r.regs[kRegVtxSemantic0 + 1] = 1;
    Prog p;
    p.call_fs();
    p.alu({op2(MOV, 3, 0, G(0, 0)), op2(MOV, 3, 1, G(0, 3)), op2(MOV, 3, 2, G(1, 0)), last(op2(MOV, 3, 3, G(2, 0)))});
    p.stream(0, 3, 0, 0xF, true);
    Result res;
    std::string why;
    REQ(r.go(p, 2, &res, &why, 3, 4), "%s", why.c_str());
    REQ(res.vertices == 6, "vertices = count x instances");
    // record 5: vertex 4 + 5 % 2 = 5, instance 2 -> instance attribute row 1
    REQ(r.o(20) == 5 && r.o(21) == 2 && r.of(22) == 20.0f && r.of(23) == 4.0f, "record 5: %u %u %f %f", r.o(20), r.o(21),
        r.of(22), r.of(23));
    // endian 8in32 attribute
    Rig s;
    s.attr_f4(0, 0, {1.0f, -2.0f, 3.0f, 4.0f}, 2);
    Prog q;
    q.call_fs();
    q.stream(0, 1, 0, 0xF, true);
    REQ(s.go(q, 1, nullptr, &why) && s.of(0) == 1.0f && s.of(1) == -2.0f, "8in32 swap");
    // dest selects 4 / 5 and an attribute past its buffer (reads 0, counted)
    Rig t;
    t.attr_f4(0, 0, {1, 2, 3, 4});
    t.attrs[0].ds[0] = 2; t.attrs[0].ds[1] = 4; t.attrs[0].ds[2] = 5; t.attrs[0].ds[3] = 0;
    REQ(t.go(q, 2, &res, &why), "%s", why.c_str());
    REQ(t.of(0) == 3 && t.of(1) == 0 && t.of(2) == 1.0f && t.of(3) == 1, "dest selects");
    REQ(res.oobFetches == 1 && t.of(4) == 0 && t.of(6) == 1.0f, "attribute past its buffer: %u", res.oobFetches);
}

static void t_decode() {
    uint32_t o[4];
    Attr a;
    // 2_10_10_10 signed, 8in32: x = -1 (0x3FF), y = 511, z = -512, w = 3
    a.format = 0x19; a.nfa = 0; a.isSigned = 1; a.endian = 2;
    const uint32_t v = 0x3FFu | 511u << 10 | 0x200u << 20 | 3u << 30, be = __builtin_bswap32(v);
    REQ(decode_attr(a, reinterpret_cast<const uint8_t*>(&be), o), "2_10_10_10");
    REQ(bf(o[0]) == -1.0f / 511.0f && bf(o[1]) == 1.0f && bf(o[2]) == -1.0f && bf(o[3]) == 1.0f, "2_10_10_10 values %g %g %g %g",
        bf(o[0]), bf(o[1]), bf(o[2]), bf(o[3]));
    // 8_8_8_8 snorm / unorm / int, swap 8in32
    const uint8_t b[4] = {0x80, 0x7F, 0x00, 0xFF};
    a.format = 0x1A; a.endian = 2; a.isSigned = 1; a.nfa = 0;
    REQ(decode_attr(a, b, o) && bf(o[0]) == -1.0f / 127.0f && bf(o[1]) == 0.0f && bf(o[2]) == 1.0f && bf(o[3]) == -1.0f,
        "8888 snorm swapped: %g %g %g %g", bf(o[0]), bf(o[1]), bf(o[2]), bf(o[3]));
    a.endian = 0; a.isSigned = 0;
    REQ(decode_attr(a, b, o) && bf(o[0]) == 128.0f / 255.0f && bf(o[3]) == 1.0f, "8888 unorm");
    a.nfa = 1;
    REQ(decode_attr(a, b, o) && o[0] == 0x80 && o[3] == 0xFF, "8888 uint");
    a.isSigned = 1;
    REQ(decode_attr(a, b, o) && o[0] == 0xFFFFFF80u && o[1] == 0x7F, "8888 sint");
    // 16_16_16_16_FLOAT, 8in16
    a = Attr();
    a.format = 0x20; a.nfa = 2; a.endian = 1;
    const uint16_t h[4] = {0x003C, 0x00C0, 0x0100, 0x0000};  // 1.0, -2.0, subnormal 2^-24 (swapped bytes), 0
    REQ(decode_attr(a, reinterpret_cast<const uint8_t*>(h), o), "half");
    REQ(bf(o[0]) == 1.0f && bf(o[1]) == -2.0f && bf(o[2]) == std::ldexp(1.0f, -24) && o[3] == 0, "half values %g %g %g",
        bf(o[0]), bf(o[1]), bf(o[2]));
    // 32_32_32_FLOAT 8in32
    a.format = 0x30; a.endian = 2;
    const uint32_t f3[3] = {__builtin_bswap32(fb(1.5f)), __builtin_bswap32(fb(-3.0f)), __builtin_bswap32(fb(8.0f))};
    REQ(decode_attr(a, reinterpret_cast<const uint8_t*>(f3), o) && bf(o[0]) == 1.5f && bf(o[2]) == 8.0f && o[3] == 0, "f32x3");
    // 8 and 8_8
    a = Attr();
    a.format = 0x01; a.nfa = 1;
    REQ(decode_attr(a, b, o) && o[0] == 0x80, "8 int");
    a.format = 0x07; a.nfa = 0;
    REQ(decode_attr(a, b, o) && bf(o[1]) == 127.0f / 255.0f, "8_8 norm");
    // refusals
    a.format = 0x30; a.nfa = 0;
    REQ(!decode_attr(a, b, o), "float format with norm refused");
    a.format = 0x3F;
    REQ(!decode_attr(a, b, o), "unknown format refused");
}

static void t_refusals() {
    {
        Prog p; p.call_fs();
        Alu a = last(op2(MOV, 2, 0, G(1, 0)));
        a.w0 |= 1u << 29;  // pred_sel
        p.alu({a}); p.stream(0, 2, 0, 0xF, true);
        REQ(refuses(p, "predicated"), "predicated");
    }
    {
        Prog p; p.call_fs(); p.alu({last(op2(FLT_TO_INT, 2, 0, G(1, 0)))}); p.stream(0, 2, 0, 0xF, true);
        REQ(refuses(p, "not handled"), "unknown ALU op");
    }
    {
        Prog p; p.call_fs(); p.alu({last(op2(ADD_INT, 2, 0, Neg(G(1, 0)), G(1, 1)))}); p.stream(0, 2, 0, 0xF, true);
        REQ(refuses(p, "integer"), "neg on int op");
    }
    {
        Prog p; p.call_fs(); p.alu({last(op2(MOV, 2, 0, K(kSelPV, 2)))}); p.stream(0, 2, 0, 0xF, true);
        REQ(refuses(p, "PV"), "PV in the first group");
    }
    {
        Prog p; p.call_fs(); p.alu({last(op2(MOV, 2, 0, K(128, 0)))}); p.stream(0, 2, 0, 0xF, true);
        REQ(refuses(p, "kcache"), "kcache bank not locked");
    }
    {
        Prog p; p.call_fs(); p.alu({last(op2(MOV, 2, 0, K(128 + 20, 0)))}, 1, 0, 0); p.stream(0, 2, 0, 0xF, true);
        REQ(refuses(p, "kcache"), "kcache index past a 16-entry lock");
    }
    {
        Prog p; p.call_fs(); p.alu({op2(DOT4, 2, 0, G(1, 0), G(1, 0)), last(op2(DOT4, 2, 1, G(1, 1), G(1, 1)))});
        p.stream(0, 2, 0, 0xF, true);
        REQ(refuses(p, "DOT4"), "DOT4 without four units");
    }
    {
        Prog p; p.call_fs(); p.alu({op2(MOV, 2, 0, G(1, 0)), last(op2(MOV, 3, 0, G(1, 1))), }); p.stream(0, 2, 0, 0xF, true);
        auto b = p.bytes();
        REQ(compile_t(b.data(), uint32_t(b.size()), nullptr) != nullptr, "second x goes to the trans unit");
        Prog q; q.call_fs(); q.alu({op2(MOV, 2, 0, G(1, 0)), op2(MOV, 3, 0, G(1, 1)), last(op2(MOV, 4, 0, G(1, 1)))});
        q.stream(0, 2, 0, 0xF, true);
        REQ(refuses(q, "unit"), "three on one element");
    }
    {
        Prog p; p.call_fs(); p.raw(0, 0x06u << 23); p.stream(0, 1, 0, 0xF, true);  // LOOP_START
        REQ(refuses(p, "control-flow"), "loop");
    }
    {
        Prog p; p.call_fs(); p.stream(0, 1, 0, 0xF, true, 1);
        REQ(refuses(p, "burst"), "burst");
        Prog q; q.call_fs(); q.stream(0, 1, 0, 0xF, true, 0, 1);
        REQ(refuses(q, "indexed"), "indexed write");
    }
    {
        Prog p; p.call_fs(); p.raw(0, 0x28u << 23 | 1u << 21);  // EXPORT_DONE, end: no stream write
        REQ(refuses(p, "no stream-out"), "no stream-out write");
        Prog q; q.stream(0, 1, 0, 0xF, true);
        REQ(refuses(q, "CALL_FS"), "no CALL_FS");
        Prog e; e.call_fs(); e.stream(0, 1, 0, 0xF, false);
        REQ(refuses(e, "end of program"), "no end of program");
    }
    {
        const uint8_t junk[6] = {};
        REQ(compile_t(junk, 6, nullptr) == nullptr && compile_t(nullptr, 0, nullptr) == nullptr, "no program");
    }
}

static void t_misc() {
    REQ(parse_mode(nullptr) == 0 && parse_mode("") == 0 && parse_mode("0") == 0, "mode off");
    REQ(parse_mode("1") == 1 && parse_mode("2") == 2 && parse_mode("yes") == 1, "mode on");
    REQ(fnv("a", 1) != fnv("b", 1) && fnv("ab", 2) == fnv("b", 1, fnv("a", 1)), "fnv chains");
    // two stream buffers, write mask, chunk boundary (70 vertices: three chunks)
    Rig r;
    std::vector<float> v;
    for (int i = 0; i < 70; i++) for (int c = 0; c < 4; c++) v.push_back(float(i) + c * 0.25f);
    r.attr_f4(0, 0, v);
    r.out(1, 2, 2 * 70);
    r.regs[0xA2C8] = 3;
    Prog p;
    p.call_fs();
    p.stream(0, 1, 0, 0xF, false);
    p.stream(1, 1, 0, 0x3, true);
    auto b = p.bytes();
    auto k = compile_t(b.data(), uint32_t(b.size()), nullptr);
    REQ(k && write_mask(*k) == 3 && instruction_count(*k) == 2, "write mask");
    Result res;
    std::string why;
    REQ(r.go(p, 70, &res, &why), "%s", why.c_str());
    REQ(res.written[0] == 70 && res.written[1] == 70 && r.of(69 * 4 + 1) == 69.25f && r.of(69 * 2 + 1, 1) == 69.25f,
        "chunks and two buffers");
}

// ---------------------------------------------------------------- fast engine vs reference
// Runs one program on two copies of the same rig with each engine; true when every output byte, the offsets and the
// result fields agree.
// split > 0: the fast side runs as run_part over split + 1 ranges (cut at split points from `cuts`, run last range
// first) + finish, as the glue's helper core does
static bool same_both(Rig& base, Prog& p, uint32_t count, uint32_t instances, uint32_t baseVertex, std::string* note,
                      uint32_t split = 0, uint32_t cutSeed = 0) {
    auto b = p.bytes();
    std::string w;
    auto k = compile_t(b.data(), uint32_t(b.size()), &w);
    if (!k) {
        if (note) *note = "refused: " + w;
        return false;
    }
    Rig a = base, f = base;
    Draw d;
    d.count = count; d.instances = instances; d.baseVertex = baseVertex;
    Result ra, rf;
    std::string wa, wf;
    Rig::cur = &a;
    Memory ma{a.mem.data(), Rig::readable};
    const bool oka = run(*k, a.regs.data(), a.attrs.data(), uint32_t(a.attrs.size()), ma, d, &ra, &wa, Engine::kReference);
    Rig::cur = &f;
    Memory mf{f.mem.data(), Rig::readable};
    bool okf;
    if (!split) okf = run(*k, f.regs.data(), f.attrs.data(), uint32_t(f.attrs.size()), mf, d, &rf, &wf, Engine::kFast);
    else {
        const uint64_t total = vertex_total(d);
        std::vector<uint64_t> cut = {0, total};
        uint32_t x = cutSeed;
        for (uint32_t i = 0; i < split; i++) { x = x * 1103515245u + 12345u; cut.push_back((x >> 8) % (total + 1)); }
        std::sort(cut.begin(), cut.end());
        okf = true;
        uint32_t oob = 0;
        Result part;
        for (size_t i = cut.size() - 1; i > 0 && okf; i--) {
            okf = run_part(*k, f.regs.data(), f.attrs.data(), uint32_t(f.attrs.size()), mf, d, cut[i - 1], cut[i], &part, &wf);
            oob += part.oobFetches;
        }
        if (okf) {
            finish(*k, f.regs.data(), part);
            rf = part;
            rf.oobFetches = oob;
        } else if (wf == "attribute format")  // (the glue then calls run)
            okf = run(*k, f.regs.data(), f.attrs.data(), uint32_t(f.attrs.size()), mf, d, &rf, &wf, Engine::kFast);
    }
    note_whole(rf);
    Rig::cur = &base;
    bool same = oka == okf && wa == wf && a.mem == f.mem && a.regs == f.regs && ra.vertices == rf.vertices &&
                ra.oobFetches == rf.oobFetches;
    for (int i = 0; i < 4; i++) same = same && ra.written[i] == rf.written[i] && ra.bytes[i] == rf.bytes[i] && ra.addr[i] == rf.addr[i];
    if (note) {
        char t[200];
        size_t at = 0;
        while (at + 4 <= a.mem.size() && !memcmp(a.mem.data() + at, f.mem.data() + at, 4)) at += 4;
        uint32_t va = 0, vf = 0;
        if (at + 4 <= a.mem.size()) {
            memcpy(&va, a.mem.data() + at, 4);
            memcpy(&vf, f.mem.data() + at, 4);
        }
        snprintf(t, sizeof t, "ok %d/%d oob %u/%u why '%s'/'%s' mem %s (first at %zX: %08X / %08X)", oka, okf, ra.oobFetches,
                 rf.oobFetches, wa.c_str(), wf.c_str(), a.mem == f.mem ? "same" : "DIFF", at, va, vf);
        *note = t;
    }
    return same;
}

struct Rng {
    uint64_t s;
    uint32_t next() { s = s * 6364136223846793005ull + 1442695040888963407ull; return uint32_t(s >> 33); }
    uint32_t below(uint32_t n) { return next() % n; }
};
// awkward float bits: zeros of both signs, inf, NaN (two payloads), subnormal, small ints, ordinary values
static uint32_t odd_word(Rng& g) {
    static const uint32_t pick[] = {0, 0x80000000u, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0x7FA12345u, 0x00000001u,
                                    0x00400000u, 3, 7, 0xFFFFFFFFu, 0x3F800000u, 0xBF000000u, 0x4B000000u};
    const uint32_t c = g.below(8);
    if (c == 0) return pick[g.below(sizeof pick / 4)];
    if (c == 1) return g.below(40);  // index-like
    float f = float(int32_t(g.below(20001)) - 10000) / float(1 + g.below(97));
    return fb(f);
}

// a random accepted program: inputs R1-R4 (semantics 0-3), ALU clauses over R1-R9 with literals, inline constants,
// c-file and kcache constants, PV / PS, neg / abs, omod / clamp, DOT4 groups, trans-unit ops, VFETCHes in between;
// R5-R9 streamed to buffers 0 and 1
static Prog fuzz_prog(Rng& g) {
    static const uint32_t f2[] = {ADD, MUL, MUL_IEEE, MAX, MIN, MOV};
    static const uint32_t i2[] = {ADD_INT, SUB_INT};
    Prog p;
    p.call_fs();
    const uint32_t clauses = 1 + g.below(4);
    for (uint32_t c = 0; c < clauses; c++) {
        if (c && g.below(2)) {
            const uint32_t sel[4] = {g.below(6), g.below(6), g.below(8), g.below(6)};
            const uint32_t fixed[4] = {sel[0] == 6 ? 7u : sel[0], sel[1] == 6 ? 7u : sel[1], sel[2] == 6 ? 7u : sel[2], sel[3] == 6 ? 7u : sel[3]};
            p.vfetch(g.below(2), 1 + g.below(9), g.below(4), 1 + g.below(9), fixed);
        }
        std::vector<Alu> body;
        uint32_t prevUnits = 0;
        const uint32_t groups = 1 + g.below(6);
        for (uint32_t gi = 0; gi < groups && body.size() < 100; gi++) {
            uint32_t units = 0, litMask = 0;
            std::vector<Alu> grp;
            auto src = [&](bool isInt) -> Src {
                Src s;
                const uint32_t k = g.below(10);
                if (k < 5) s = G(1 + g.below(9), g.below(4));
                else if (k == 5) s = K(kSelZero + g.below(5));
                else if (k == 6) { s = K(kSelLit, g.below(4)); litMask |= 1u << s.chan; }
                else if (k == 7) s = K(256 + g.below(4), g.below(4));
                else if (k == 8) s = K(128 + g.below(4), g.below(4));
                else {
                    uint32_t avail[5], n = 0;
                    for (uint32_t u = 0; u < 5; u++) if (prevUnits >> u & 1) avail[n++] = u;
                    if (!n) s = G(1 + g.below(9), g.below(4));
                    else {
                        const uint32_t u = avail[g.below(n)];
                        s = u == 4 ? K(kSelPS) : K(kSelPV, u);
                    }
                }
                if (!isInt) { s.neg = g.below(4) == 0; s.abs = g.below(5) == 0; }
                return s;
            };
            if (g.below(5) == 0) {  // DOT4 group
                const uint32_t op = g.below(2) ? DOT4 : DOT4_IEEE;
                for (uint32_t e = 0; e < 4; e++)
                    grp.push_back(op2(op, 1 + g.below(9), e, src(false), src(false), false, g.below(3) != 0, g.below(4) == 0 ? g.below(4) : 0, g.below(5) == 0));
                units = 0xF;
                if (g.below(2)) {  // a fifth instruction on the trans unit (its element is taken: x)
                    grp.push_back(op2(g.below(2) ? ADD : MUL, 1 + g.below(9), g.below(4), src(false), src(false)));
                    units |= 16;
                }
            } else {
                const uint32_t n = 1 + g.below(4);
                for (uint32_t i = 0; i < n; i++) {
                    uint32_t e = g.below(4);
                    if (units >> e & 1) { if (units >> 4 & 1) continue; }
                    const uint32_t kind = g.below(10);
                    if (kind == 9 && !(units >> 4 & 1)) {  // MULLO_INT: trans only
                        grp.push_back(op2(MULLO_INT, 1 + g.below(9), e, src(true), src(true)));
                        units |= 16;
                        continue;
                    }
                    const uint32_t unit = (units >> e & 1) ? 4 : e;
                    if (kind < 5) {
                        const uint32_t op = f2[g.below(6)];
                        const Src s0 = src(false), s1 = op == MOV ? Src{} : src(false);  // (MOV reads one source)
                        grp.push_back(op2(op, 1 + g.below(9), e, s0, s1, false, g.below(4) != 0, g.below(4) == 0 ? g.below(4) : 0, g.below(5) == 0));
                    }
                    else if (kind < 7) grp.push_back(op2(i2[g.below(2)], 1 + g.below(9), e, src(true), src(true)));
                    else if (kind == 7) grp.push_back(op2(NOP, 0, e, {}, {}, false, false));
                    else {
                        const uint32_t op = g.below(3) == 0 ? CNDE_INT : g.below(2) ? MULADD : MULADD_IEEE;
                        const bool isInt = op == CNDE_INT;
                        grp.push_back(op3(op, 1 + g.below(9), e, src(isInt), src(isInt), src(isInt)));
                    }
                    units |= 1u << unit;
                }
                if (grp.empty()) grp.push_back(op2(MOV, 9, 0, G(1, 0)));
                if (grp.size() == 1 && !(units & 0x1F)) units |= 1;
            }
            grp.back() = last(grp.back());
            for (auto& a : grp) body.push_back(a);
            if (litMask) {
                body.push_back(lit(odd_word(g), odd_word(g)));
                if (litMask & 0xC) body.push_back(lit(odd_word(g), odd_word(g)));
            }
            prevUnits = units;
        }
        p.alu(body, 1, 0, 16 * g.below(2));
    }
    p.stream(0, 5, 0, 0xF, false);
    p.stream(0, 6, 4, 0xF, false);
    p.stream(1, 7, 0, 1 + g.below(15), false);
    p.stream(0, 8 + g.below(2), 8, 0xF, true);
    return p;
}

static void t_fast_paths() {
    std::string note;
    // DOT4 with its own omod / clamp per unit, PV.y of a DOT4 read next group
    {
        Rig r;
        r.attr_f4(0, 0, {0.25f, -2.0f, 3.0f, 0.5f});
        Prog p;
        p.call_fs();
        p.alu({op2(DOT4, 2, 0, G(1, 0), G(1, 1), false, true, 1), op2(DOT4, 2, 1, G(1, 2), G(1, 2), false, true, 0, true),
               op2(DOT4, 2, 2, G(1, 1), G(1, 3)), last(op2(DOT4, 2, 3, G(1, 3), G(1, 3), false, true, 3)),
               last(op2(MOV, 3, 0, K(kSelPV, 1)))});
        p.stream(0, 2, 0, 0xF, false);
        p.stream(0, 3, 4, 0x1, true);
        r.out(0, 8, 64);
        std::string why;
        REQ(r.go(p, 1, nullptr, &why), "%s", why.c_str());
        // sum = -0.5 + 9 - 1 + 0.25 = 7.75: x omod*2 = 15.5, y clamp = 1, z 7.75, w omod/2 = 3.875
        REQ(r.of(0) == 15.5f && r.of(1) == 1.0f && r.of(2) == 7.75f && r.of(3) == 3.875f && r.of(4) == 1.0f,
            "DOT4 per-unit omod / clamp: %f %f %f %f pv %f", r.of(0), r.of(1), r.of(2), r.of(3), r.of(4));
    }
    // random programs on awkward data, the vertex counts around the chunk size, instances, base vertex, partial
    // buffers / blocks (the per-lane checks) and a small output buffer
    Rng g{0x5EEDu + uint64_t(g_engine)};
    int programs = 0, ran = 0, refusedBoth = 0;
    for (int it = 0; it < 400; it++) {
        Prog p = fuzz_prog(g);
        auto b = p.bytes();
        std::string why;
        auto k = compile_t(b.data(), uint32_t(b.size()), &why);
        if (!k) { REQ(false, "fuzz program %d refused: %s", it, why.c_str()); continue; }
        programs++;
        Rig r;
        const uint32_t counts[] = {1, 31, 32, 33, 64, 97, 300};
        const uint32_t count = counts[g.below(7)], instances = 1 + (g.below(4) == 0) * g.below(3),
                       baseVertex = g.below(3) == 0 ? g.below(20) : 0;
        const uint32_t verts = baseVertex + count + 8;
        std::vector<float> dummy;
        for (uint32_t s = 0; s < 4; s++) {
            Attr a;
            a.buffer = 0; a.semantic = uint8_t(s); a.format = 0x23; a.nfa = 2; a.offset = s * 16;
            a.endian = g.below(3) == 0 ? 2 : 0;
            if (s == 3 && g.below(2)) { a.perInstance = 1; a.divisor = 1 + g.below(3); }
            if (s == 2 && g.below(3) == 0) { a.format = 0x1A; a.nfa = uint8_t(g.below(2)); a.isSigned = uint8_t(g.below(2)); }
            if (s == 1 && g.below(4) == 0) { for (int c = 0; c < 4; c++) a.ds[c] = uint8_t(g.below(6)); }
            r.attrs.push_back(a);
            r.regs[kRegVtxSemantic0 + s] = s;
        }
        std::vector<uint32_t> w(size_t(verts) * 16);
        for (auto& x : w) x = odd_word(g);
        memcpy(r.mem.data() + Rig::kAttrBuf, w.data(), w.size() * 4);
        r.regs[kRegVtxAttribBlock0] = Rig::kAttrBuf;
        // sometimes the buffer ends early: the last vertices read past it (per-lane path)
        const uint32_t bufBytes = g.below(4) == 0 ? uint32_t(w.size() * 4) / 2 : uint32_t(w.size() * 4);
        r.regs[kRegVtxAttribBlock0 + 1] = bufBytes - 1;
        r.regs[kRegVtxAttribBlock0 + 2] = 64u << 11;
        for (uint32_t blk = 0; blk < 2; blk++) {
            std::vector<uint32_t> u(4 * (1 + g.below(40)));
            for (auto& x : u) x = odd_word(g);
            r.ubo(blk, u);
        }
        if (g.below(6) == 0) r.regs[kRegVtxUniformBlock0 + 7] = uint32_t(r.mem.size()) - 32;  // block 1 runs off memory
        for (uint32_t c = 0; c < 16; c++) r.regs[kRegVsAluConst0 + c] = odd_word(g);
        r.out(0, 12, g.below(3) == 0 ? 12 * (1 + g.below(40)) : 12 * 2048, g.below(4) == 0 ? 48 : 0);
        r.out(1, 4, 4 * 2048);
        ran++;
        if (!same_both(r, p, count, instances, baseVertex, &note, it % 3, g.next())) {
            REQ(false, "fuzz %d (count %u inst %u base %u): %s", it, count, instances, baseVertex, note.c_str());
            if (g_fail > 20) return;
        } else if (note.rfind("ok 0/0", 0) == 0)
            refusedBoth++;
    }
    REQ(programs == 400 && ran == 400 && refusedBoth < 40, "fuzz coverage: %d programs, %d ran, %d refused by both",
        programs, ran, refusedBoth);
    // an attribute the decoder refuses: the fast engine hands the draw to the reference (same failure, same bytes)
    {
        Rig r;
        r.attr_f4(0, 0, std::vector<float>(64 * 4, 1.0f));
        r.attrs[0].format = 0x1A; r.attrs[0].nfa = 2; r.attrs[0].isSigned = 1;  // 8_8_8_8 scaled signed: refused
        Prog p;
        p.call_fs();
        p.stream(0, 1, 0, 0xF, true);
        REQ(same_both(r, p, 40, 1, 0, &note) && note.rfind("ok 0/0", 0) == 0, "undecodable attribute: %s", note.c_str());
    }
}

// the helper split: every fuzz program on many vertices, through one Splitter (grains 32..96), equals the
// reference; also tiny draws (run here alone) and a refused draw (nothing written, run()'s answer)
static void t_splitter() {
    // (base/p8) the plain helper and a spinning one (YEXP_SO_HELPER_SPIN_US) take turns; with SO_WHOLE the parts run the
    // whole-program kernels
    static yexp_so::Splitter plain;
    static yexp_so::Splitter spinner(nullptr, 200'000'000);  // (long: the reference runs between its draws)
    static yexp_so::Splitter shortSpin(nullptr, 20'000);     // 20 us, 3 ms between its draws: it parks, posts wake it
    Rng g{0xC0FFEEu};
    int same = 0, total = 0, wholeParts = 0;
    for (int it = 0; it < 180; it++) {
        yexp_so::Splitter& sp = it % 3 == 1 ? spinner : it % 3 == 2 ? shortSpin : plain;
        if (&sp == &shortSpin) std::this_thread::sleep_for(std::chrono::milliseconds(3));
        Prog p = fuzz_prog(g);
        Rig r;
        r.attr_f4(0, 0, {});
        r.attrs.clear();
        for (uint32_t s = 0; s < 4; s++) {
            Attr a;
            a.buffer = 0; a.semantic = uint8_t(s); a.format = 0x23; a.nfa = 2; a.offset = s * 16;
            r.attrs.push_back(a);
            r.regs[kRegVtxSemantic0 + s] = s;
        }
        const uint32_t count = 1 + g.below(700);
        std::vector<uint32_t> w(size_t(count + 4) * 16);
        for (auto& x : w) x = odd_word(g);
        memcpy(r.mem.data() + Rig::kAttrBuf, w.data(), w.size() * 4);
        r.regs[kRegVtxAttribBlock0] = Rig::kAttrBuf;
        r.regs[kRegVtxAttribBlock0 + 1] = uint32_t(w.size() * 4) - 1;
        r.regs[kRegVtxAttribBlock0 + 2] = 64u << 11;
        for (uint32_t blk = 0; blk < 2; blk++) {
            std::vector<uint32_t> u(4 * (1 + g.below(40)));
            for (auto& x : u) x = odd_word(g);
            r.ubo(blk, u);
        }
        r.ubo(0, {0, 0});  // (block 0 shorter than the kcache reads: oob counted once per draw)
        for (uint32_t c = 0; c < 16; c++) r.regs[kRegVsAluConst0 + c] = odd_word(g);
        r.out(0, 12, 12 * (count / 2 + 1), 0);
        r.out(1, 4, 4 * 1024);
        auto b = p.bytes();
        std::string why;
        auto k = compile_t(b.data(), uint32_t(b.size()), &why);
        if (!k) continue;
        Rig a = r, f = r;
        Draw d;
        d.count = count;
        Result ra, rf;
        std::string wa, wf;
        Rig::cur = &a;
        Memory ma{a.mem.data(), Rig::readable};
        const bool oka = run(*k, a.regs.data(), a.attrs.data(), 4, ma, d, &ra, &wa, Engine::kReference);
        Rig::cur = &f;  // (both threads read it: set before the split starts)
        Memory mf{f.mem.data(), Rig::readable};
        const bool okf = sp.run(*k, f.regs.data(), f.attrs.data(), 4, mf, d, 32 + 32 * g.below(3), &rf, &wf);
        total++;
        wholeParts += rf.whole == 1;
        const bool eq = oka == okf && a.mem == f.mem && a.regs == f.regs && ra.oobFetches == rf.oobFetches &&
                        ra.bytes[0] == rf.bytes[0] && ra.written[1] == rf.written[1];
        same += eq;
        if (!eq) REQ(false, "split %d (count %u): ok %d/%d oob %u/%u", it, count, oka, okf, ra.oobFetches, rf.oobFetches);
    }
    yexp_so::Splitter& sp = plain;
    printf("splitter: %d of %d draws equal; helper took %llu + %llu vertices in %llu + %llu draws (spinning one: %llu found "
           "while spinning, %llu woken); whole-program parts %d\n", same, total,
           (unsigned long long)plain.helper_vertices(), (unsigned long long)spinner.helper_vertices(),
           (unsigned long long)plain.helper_jobs(), (unsigned long long)spinner.helper_jobs(),
           (unsigned long long)spinner.spin_hits(), (unsigned long long)spinner.wakes(), wholeParts);
    REQ(total > 100 && same == total && plain.helper_jobs() > 0 && spinner.helper_jobs() > 0,
        "splitter: %d of %d equal, helper took %llu vertices in %llu draws", same, total,
        (unsigned long long)sp.helper_vertices(), (unsigned long long)sp.helper_jobs());
    REQ(plain.spin_hits() == 0 && plain.wakes() > 0, "no spin without the word");
    REQ(spinner.spin_hits() > 0, "the spinning helper found draws while spinning (%llu)", (unsigned long long)spinner.spin_hits());
    // (a post the render thread takes back before the helper starts counts a wake and no job: wakes >= jobs)
    REQ(shortSpin.helper_jobs() > 0 && shortSpin.wakes() >= shortSpin.helper_jobs() && shortSpin.spin_hits() == 0,
        "a short spin ends: every post woke it (%llu wakes, %llu jobs, %llu hits)", (unsigned long long)shortSpin.wakes(),
        (unsigned long long)shortSpin.helper_jobs(), (unsigned long long)shortSpin.spin_hits());
    REQ(!g_whole || wholeParts > 0, "SO_WHOLE: the split draws ran whole-program kernels (%d)", wholeParts);
    // stream-out over the kcache block it reads: not split_safe, run whole (a split re-reads the constants per range)
    {
        Rig r;
        std::vector<float> v(600 * 4);
        for (size_t i = 0; i < v.size(); i++) v[i] = float(i % 13);
        r.attr_f4(0, 0, v);
        Prog p;
        p.call_fs();
        p.alu({op2(ADD, 2, 0, G(1, 0), K(128, 0)), last(op2(MOV, 2, 1, K(128, 0)))}, 1, 0, 0);
        p.stream(0, 2, 0, 0x3, true);
        r.out(0, 4, 4 * 600);
        std::vector<uint32_t> ub(64, fb(1.0f));
        r.ubo(0, ub);
        r.regs[kRegVtxUniformBlock0] = Rig::kOut + 64;  // block 0 inside the output (vertex 4 onwards)
        r.regs[kRegVtxUniformBlock0 + 1] = 4 * 64 - 1;
        memcpy(r.mem.data() + Rig::kOut + 64, ub.data(), ub.size() * 4);
        auto b = p.bytes();
        auto k = compile_t(b.data(), uint32_t(b.size()), nullptr);
        Draw d;
        d.count = 600;
        REQ(k && !split_safe(*k, r.regs.data(), r.attrs.data(), 1, d), "overlap: not split_safe");
        Rig a = r, f = r;
        Result ra, rf;
        std::string wa, wf;
        Rig::cur = &a;
        Memory ma{a.mem.data(), Rig::readable};
        run(*k, a.regs.data(), a.attrs.data(), 1, ma, d, &ra, &wa, Engine::kReference);
        Rig::cur = &f;
        Memory mf{f.mem.data(), Rig::readable};
        const uint64_t before = sp.unsplit();
        sp.run(*k, f.regs.data(), f.attrs.data(), 1, mf, d, 32, &rf, &wf);
        REQ(a.mem == f.mem && sp.unsplit() == before + 1, "overlap: run whole, same bytes");
        // (base/p7) the whole-program kernel refuses the overlapping draw (the segment path runs it), same bytes
        {
            Rig w = r;
            Rig::cur = &w;
            Memory mw{w.mem.data(), Rig::readable};
            Result rw;
            std::string ww;
            run(*k, w.regs.data(), w.attrs.data(), 1, mw, d, &rw, &ww, Engine::kFast);
            REQ(a.mem == w.mem && (!g_whole || rw.whole == 2), "overlap: whole-program kernel not run (%u), same bytes", rw.whole);
        }
        // apart, the same draw is split_safe
        r.regs[kRegVtxUniformBlock0] = Rig::kUbo;
        REQ(split_safe(*k, r.regs.data(), r.attrs.data(), 1, d), "no overlap: split_safe");
        r.regs[kRegVtxAttribBlock0] = Rig::kOut + 0x100;  // attribute buffer inside the output
        REQ(!split_safe(*k, r.regs.data(), r.attrs.data(), 1, d), "attribute overlap: not split_safe");
        r.regs[kRegVtxAttribBlock0] = Rig::kAttrBuf;
        r.out(1, 4, 4 * 600);
        r.regs[kRegStrmoutBase0 + 4] = (Rig::kOut + 0x100) >> 8;  // buffer 1 inside buffer 0 (written only if the kernel writes it)
        REQ(split_safe(*k, r.regs.data(), r.attrs.data(), 1, d), "unwritten buffer ignored");
    }
    // (base/p7) a stream component past the stride is not written (engine and whole-program kernel alike)
    {
        Rig r;
        std::vector<float> v(200 * 4);
        for (size_t i = 0; i < v.size(); i++) v[i] = float(i % 11) - 3.0f;
        r.attr_f4(0, 0, v);
        Prog p;
        p.call_fs();
        p.alu({op2(ADD, 2, 0, G(1, 0), G(1, 1)), last(op2(MUL, 2, 1, G(1, 2), G(1, 3)))}, 0, 0, 0);
        p.stream(0, 2, 3, 0x3, true);  // components at words 3 and 4 of a 4-word stride: the second is past it
        r.out(0, 4, 4 * 200);
        auto b = p.bytes();
        auto k = compile_t(b.data(), uint32_t(b.size()), nullptr);
        Draw d;
        d.count = 200;
        Rig a = r, f = r;
        Result ra, rf;
        std::string wa, wf;
        Rig::cur = &a;
        Memory ma{a.mem.data(), Rig::readable};
        const bool oka = k && run(*k, a.regs.data(), a.attrs.data(), 1, ma, d, &ra, &wa, Engine::kReference);
        Rig::cur = &f;
        Memory mf{f.mem.data(), Rig::readable};
        const bool okf = k && run(*k, f.regs.data(), f.attrs.data(), 1, mf, d, &rf, &wf, Engine::kFast);
        note_whole(rf);
        REQ(oka && okf && a.mem == f.mem && (!g_whole || rf.whole == 1), "stream past the stride: same bytes (whole %u)", rf.whole);
    }
    // a refused draw (undecodable attribute): the splitter answers as run() does
    Rig r;
    r.attr_f4(0, 0, std::vector<float>(400 * 4, 1.0f));
    r.attrs[0].format = 0x1A; r.attrs[0].nfa = 2; r.attrs[0].isSigned = 1;
    Prog p;
    p.call_fs();
    p.stream(0, 1, 0, 0xF, true);
    auto b = p.bytes();
    auto k = compile_t(b.data(), uint32_t(b.size()), nullptr);
    Draw d;
    d.count = 400;
    Memory m{r.mem.data(), Rig::readable};
    std::string why;
    Result res;
    const uint32_t off = r.regs[kRegStrmoutOffset0];
    REQ(!sp.run(*k, r.regs.data(), r.attrs.data(), 1, m, d, 32, &res, &why) && why == "attribute format" &&
            r.regs[kRegStrmoutOffset0] == off,
        "splitter refusal: %s", why.c_str());
}

// output reuse: a draw run through a ReuseCache leaves memory, registers and the result exactly as running it every
// time does, while its inputs, uniforms, constants and output bytes change (or not) between frames
static void t_reuse() {
    Rng g{0xBEEF1234u + uint64_t(g_engine)};
    ReuseCache cache(1u << 20, 64);
    int bad = 0, rounds = 0, fuzz = 0;
    for (int it = 0; it < 150; it++) {
        Prog p = fuzz_prog(g);
        auto b = p.bytes();
        auto k = compile_t(b.data(), uint32_t(b.size()), nullptr);
        if (!k) continue;
        fuzz++;
        Rig base;
        const uint32_t counts[] = {1, 31, 33, 64, 97};
        const uint32_t count = counts[g.below(5)], instances = 1 + (g.below(4) == 0) * g.below(3),
                       baseVertex = g.below(3) == 0 ? g.below(20) : 0;
        for (uint32_t sem = 0; sem < 4; sem++) {
            Attr a;
            a.buffer = 0; a.semantic = uint8_t(sem); a.format = 0x23; a.nfa = 2; a.offset = sem * 16;
            a.endian = g.below(3) == 0 ? 2 : 0;
            if (sem == 3 && g.below(2)) { a.perInstance = 1; a.divisor = 1 + g.below(3); }
            base.attrs.push_back(a);
            base.regs[kRegVtxSemantic0 + sem] = sem;
        }
        const uint32_t verts = baseVertex + count + 8;
        std::vector<uint32_t> w(size_t(verts) * 16);
        for (auto& x : w) x = odd_word(g);
        memcpy(base.mem.data() + Rig::kAttrBuf, w.data(), w.size() * 4);
        base.regs[kRegVtxAttribBlock0] = Rig::kAttrBuf;
        base.regs[kRegVtxAttribBlock0 + 1] = uint32_t(w.size() * 4) - 1;
        base.regs[kRegVtxAttribBlock0 + 2] = 64u << 11;
        for (uint32_t blk = 0; blk < 2; blk++) {
            std::vector<uint32_t> u(4 * (1 + g.below(40)));
            for (auto& x : u) x = odd_word(g);
            base.ubo(blk, u);
        }
        for (uint32_t c = 0; c < 16; c++) base.regs[kRegVsAluConst0 + c] = odd_word(g);
        base.out(0, 12, 12 * 400);
        base.out(1, 4, 4 * 400);
        Rig a = base, c = base;
        Draw d;
        d.count = count; d.instances = instances; d.baseVertex = baseVertex;
        for (int round = 0; round < 8; round++) {
            // between frames: nothing, an attribute word the draw reads, one past what it reads, a uniform word, a
            // c-file constant, an output word (the game reused the buffer), the offsets left advanced
            const uint32_t m = round == 0 ? 7 : g.below(8);
            const uint32_t pick = g.next(), val = odd_word(g);
            for (Rig* x : {&a, &c}) {
                if (m == 1) memcpy(x->mem.data() + Rig::kAttrBuf + 4 * (pick % (w.size() - 8 * 16)), &val, 4);
                if (m == 2) memcpy(x->mem.data() + Rig::kAttrBuf + 4 * (w.size() - 1 - pick % 32), &val, 4);
                if (m == 3) memcpy(x->mem.data() + Rig::kUbo + 4 * (pick % 16), &val, 4);
                if (m == 4) x->regs[kRegVsAluConst0 + pick % 16] = val;
                if (m == 5) memcpy(x->mem.data() + Rig::kOut + 4 * (pick % (count * 12)), &val, 4);
                if (m != 6)
                    for (uint32_t q = 0; q < 4; q++) x->regs[kRegStrmoutOffset0 + 4 * q] = 0;
            }
            Result ra, rc;
            std::string wa, wc;
            Rig::cur = &a;
            Memory ma{a.mem.data(), Rig::readable};
            const bool oka = run(*k, a.regs.data(), a.attrs.data(), 4, ma, d, &ra, &wa, g_engine);
            Rig::cur = &c;
            Memory mc{c.mem.data(), Rig::readable};
            bool okc = true;
            if (!cache.lookup(kernel_hash(*k), *k, c.regs.data(), c.attrs.data(), 4, mc, d, &rc)) {
                okc = run(*k, c.regs.data(), c.attrs.data(), 4, mc, d, &rc, &wc, g_engine);
                if (okc) cache.store(mc, rc);
            }
            Rig::cur = &base;
            bool same = oka == okc && a.mem == c.mem && a.regs == c.regs && ra.vertices == rc.vertices &&
                        ra.oobFetches == rc.oobFetches;
            for (int q = 0; q < 4; q++)
                same = same && ra.written[q] == rc.written[q] && ra.bytes[q] == rc.bytes[q] && ra.addr[q] == rc.addr[q];
            rounds++;
            if (!same && bad++ < 5) REQ(false, "reuse fuzz %d round %d (change %u): results differ", it, round, m);
        }
    }
    const ReuseCache::Stats& st = cache.stats();
    REQ(bad == 0 && fuzz > 140 && rounds == fuzz * 8, "reuse: %d of %d rounds differ", bad, rounds);
    REQ(st.hits > 150 && st.misses > 150 && st.stored > 150, "reuse coverage: hits %llu misses %llu stored %llu",
        (unsigned long long)st.hits, (unsigned long long)st.misses, (unsigned long long)st.stored);
    // never reused: an output range over an input (the run reads what it writes), a draw past the limits
    {
        Rig r;
        r.attr_f4(0, 0, std::vector<float>(64 * 4, 1.0f));
        r.regs[kRegStrmoutBase0] = Rig::kAttrBuf >> 8;  // buffer 0 writes over the attributes
        Prog p;
        p.call_fs();
        p.stream(0, 1, 0, 0xF, true);
        auto bp = p.bytes();
        auto k = compile_t(bp.data(), uint32_t(bp.size()), nullptr);
        Memory m{r.mem.data(), Rig::readable};
        Draw d;
        d.count = 40;
        ReuseCache rc;
        Result res;
        REQ(k && !draw_deps(*k, r.regs.data(), r.attrs.data(), 1, m, d, nullptr), "overlap not describable");
        REQ(k && !rc.lookup(1, *k, r.regs.data(), r.attrs.data(), 1, m, d, &res) && rc.stats().unfit == 1, "overlap: run");
        r.regs[kRegStrmoutBase0] = Rig::kOut >> 8;
        REQ(k && !draw_deps(*k, r.regs.data(), r.attrs.data(), 1, m, d, nullptr, 64), "range over the limit");
        // a slot that keeps missing is left alone for its next 120 draws, then compared again
        Deps dp;
        REQ(k && draw_deps(*k, r.regs.data(), r.attrs.data(), 1, m, d, &dp) && dp.in.size() == 1 && dp.out.size() == 1 &&
                dp.in[0].addr == Rig::kAttrBuf && dp.in[0].size == 40 * 16 && dp.out[0].size == 40 * 16,
            "ranges: in %zu out %zu", dp.in.size(), dp.out.size());
        uint32_t cold = 0;
        for (int i = 0; i < 9 + 120 + 1 && k; i++) {
            const float v = float(i);
            memcpy(r.mem.data() + Rig::kAttrBuf, &v, 4);
            r.regs[kRegStrmoutOffset0] = 0;
            if (!rc.lookup(7, *k, r.regs.data(), r.attrs.data(), 1, m, d, &res)) {
                if (run(*k, r.regs.data(), r.attrs.data(), 1, m, d, &res, nullptr, g_engine)) rc.store(m, res);
            }
            cold = uint32_t(rc.stats().cold);
        }
        REQ(cold == 120, "cold slot skipped %u lookups", cold);
    }
}

// a CALL_FS that is not the first step: the rows read before it are zero in every chunk (also those the inputs then
// overwrite), the rows read after it hold the inputs
static void t_inputs_order() {
    Rig r;
    std::vector<float> v;
    for (int i = 0; i < 70 * 4; i++) v.push_back(float(i % 13) - 6.0f);
    r.attr_f4(0, 0, v);
    Prog p;
    p.alu({op2(ADD, 2, 0, G(1, 0), K(kSelOne)), op2(ADD, 2, 1, G(1, 1), K(kSelOne)), last(op2(MOV, 2, 2, G(0, 0)))});
    p.call_fs();
    p.alu({op2(ADD, 3, 0, G(1, 0), G(2, 0)), op2(MUL, 3, 1, G(1, 2), G(2, 1)), op2(MOV, 3, 2, G(0, 0)),
           last(op2(MOV, 3, 3, G(1, 3)))});
    p.stream(0, 3, 0, 0xF, true);
    r.out(0, 4, 4 * 70);
    std::string note;
    REQ(same_both(r, p, 70, 1, 0, &note), "CALL_FS second: %s", note.c_str());
    REQ(same_both(r, p, 70, 1, 0, &note, 2, 77), "CALL_FS second, split: %s", note.c_str());
    Result res;
    // a row written before CALL_FS and then by an input holds the input (the reviewer's case)
    {
        Rig q;
        q.attr_f4(0, 0, {7.0f, 2.0f, 3.0f, 4.0f});
        Prog pq;
        pq.alu({last(op2(MOV, 1, 0, K(kSelOne)))});
        pq.call_fs();
        pq.stream(0, 1, 0, 0xF, true);
        REQ(same_both(q, pq, 1, 1, 0, &note), "written before CALL_FS: %s", note.c_str());
        REQ(q.go(pq, 1) && q.of(0) == 7.0f, "input after an ALU write: %f", q.of(0));
    }
    Rig::cur = &r;
    REQ(r.go(p, 70, &res) && r.of(0) == 1.0f - 6.0f && r.of(4 * 33) == float(33 % 13 * 4 % 13) - 6.0f + 1.0f,
        "CALL_FS second: R1 zero before it (%f %f)", r.of(0), r.of(4 * 33));
}

// the compiled-ahead kernels' own rules (either build)
static void t_aot() {
    Prog p;
    p.call_fs();
    p.alu({op2(ADD, 2, 0, G(1, 0), K(kSelLit)), last(op2(MUL, 2, 1, G(1, 1), G(1, 2))), lit(0x3F800000u, 0),
           last(op2(MAX, 2, 2, K(kSelPV, 0), G(2, 1)))});
    p.stream(0, 2, 0, 0xF, true);
    auto b = p.bytes();
    auto k = compile(b.data(), uint32_t(b.size()), nullptr);
    std::vector<uint8_t> padded = b;
    padded.resize(b.size() + 64, 0);
    auto k2 = compile(padded.data(), uint32_t(padded.size()), nullptr);
    if (!k || !k2) {
        REQ(false, "t_aot program refused");
        return;
    }
    REQ(kernel_hash(*k) == kernel_hash(*k2), "kernel hash ignores padding");
    Prog q = p;
    q.clauses[0][1] ^= 1u << 7;  // ADD -> MUL
    auto bq = q.bytes();
    auto kq = compile(bq.data(), uint32_t(bq.size()), nullptr);
    REQ(kq && kernel_hash(*kq) != kernel_hash(*k), "kernel hash sees the opcode");
    // a table entry for this program with another plan shape is never attached
    const std::string code = emit_aot_file({k.get(), k.get()});
    REQ(code.find("// kernel ") == code.rfind("// kernel "), "a kernel given twice is generated once");
    REQ(code.find("0x3f800000") == std::string::npos && code.find("1065353216") == std::string::npos,
        "no float literal in the generated code (constants come from their rows)");
    static const AotSegment none[1] = {nullptr};
    const AotKernel bad[2] = {{kernel_hash(*k), 32, 1, 0, 0, 1, none, nullptr}, {kernel_hash(*k) ^ 1, 32, 0, 0, 0, 0, nullptr, nullptr}};
    REQ(!attach_aot(*k, bad, 2) && !has_aot(*k), "shape mismatch refused");
    size_t n = 0;
    const AotKernel* t = aot_table(&n);
    REQ((n == 0) == (t == nullptr), "table / count agree");
    REQ(parse_aot(nullptr) == 0 && parse_aot("0") == 0 && parse_aot("1") == 1 && parse_aot("2") == 2, "YEXP_SO_AOT words");
    std::string skipped;
    emit_aot_file({nullptr, k.get()}, &skipped);
    REQ(skipped.empty(), "generated: %s", skipped.c_str());
}

int main() {
    g_aot = getenv("SO_AOT") && *getenv("SO_AOT") == '1';
    g_whole = g_aot && getenv("SO_WHOLE") && *getenv("SO_WHOLE") == '1';
    t_aot();
    const Engine engines[3] = {Engine::kReference, Engine::kFast, Engine::kVerify};
    for (Engine e : engines) {
        g_engine = e;
        const int failBefore = g_fail;
        t_ops();
        t_mods();
        t_group_semantics();
        t_dot4_literal_const();
        t_vfetch();
        t_stream_bounds();
        t_inputs();
        t_decode();
        t_refusals();
        t_misc();
        t_fast_paths();
        t_reuse();
        t_inputs_order();
        if (e == Engine::kFast) t_splitter();
        if (g_fail != failBefore) fprintf(stderr, "  (engine %d)\n", int(e));
    }
    REQ(g_verify_runs > 20 && g_verify_diffs == 0, "verify engine: %llu runs, %llu diffs",
        (unsigned long long)g_verify_runs, (unsigned long long)g_verify_diffs);
    REQ(parse_engine(nullptr) == Engine::kFast && parse_engine("0") == Engine::kReference &&
            parse_engine("1") == Engine::kFast && parse_engine("2") == Engine::kVerify &&
            parse_engine("verify") == Engine::kVerify,
        "YEXP_SO_FAST words");
    if (g_aot)
        REQ(g_aot_attached > 1000 && g_aot_missing == 0, "compiled-ahead kernels attached %llu, missing %llu",
            (unsigned long long)g_aot_attached, (unsigned long long)g_aot_missing);
    if (g_whole)  // (the programs whose CALL_FS is not first have none: t_inputs_order)
        REQ(g_whole_set > 1000 && g_whole_none > 0 && g_whole_none * 50 < g_whole_set && g_whole_runs > 1000 && g_whole_misfit > 0,
            "whole-program kernels: set %llu, none %llu, runs %llu, misfit %llu", (unsigned long long)g_whole_set,
            (unsigned long long)g_whole_none, (unsigned long long)g_whole_runs, (unsigned long long)g_whole_misfit);
    else
        REQ(g_whole_runs == 0 && g_whole_misfit == 0, "no whole-program run without SO_WHOLE");
    if (const char* path = getenv("SO_AOT_EMIT")) {
        std::vector<KernelPtr> keep;
        std::vector<const Kernel*> ks;
        for (const auto& b : g_programs) {
            keep.push_back(compile(b.data(), uint32_t(b.size()), nullptr));
            ks.push_back(keep.back().get());
        }
        std::string skipped;
        const std::string code = emit_aot_file(ks, &skipped);
        // (base/p7) the only programs without a whole-program kernel: CALL_FS not first (t_inputs_order)
        bool onlyOrder = true;
        for (size_t at = 0; at < skipped.size();) {
            const size_t e = skipped.find('\n', at);
            const std::string line = skipped.substr(at, e - at);
            onlyOrder = onlyOrder && line.find("no whole-program kernel: CALL_FS not the first step") != std::string::npos;
            at = e == std::string::npos ? skipped.size() : e + 1;
        }
        REQ(onlyOrder, "not generated: %s", skipped.c_str());
        FILE* f = fopen(path, "wb");
        REQ(f && fwrite(code.data(), 1, code.size(), f) == code.size() && fclose(f) == 0, "write %s", path);
        printf("so_cpu tests: %zu programs -> %s\n", g_programs.size(), path);
    }
    printf("so_cpu tests%s: %d passed, %d failed\n", g_whole ? " (compiled-ahead, whole-program)" : g_aot ? " (compiled-ahead)" : "",
           g_pass, g_fail);
    return g_fail ? 1 : 0;
}
