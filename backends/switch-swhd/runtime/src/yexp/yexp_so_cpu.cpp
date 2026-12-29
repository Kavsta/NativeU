// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER: new file of the Yoshi Switch base, not from SwitchWakerHD or Cemu.
// Stream-out on the CPU (yexp_so_cpu.h). Built with -ffp-contract=off (CMakeLists.txt): one rounding per operation,
// so the host tests and the Switch give the same bits.
#include "yexp_so_cpu.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "stream-out records are written in host (little-endian) order");

namespace yexp_so {

int parse_mode(const char* v) {
    if (!v || !*v || *v == '0') return 0;
    return *v == '2' ? 2 : 1;
}

Engine parse_engine(const char* v) {
    if (!v || !*v || *v == '1') return Engine::kFast;
    if (*v == '0') return Engine::kReference;
    if (*v == '2' || *v == 'v') return Engine::kVerify;
    return Engine::kFast;
}

uint64_t fnv(const void* data, size_t bytes, uint64_t h) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < bytes; i++) { h ^= p[i]; h *= 0x100000001b3ull; }
    return h;
}

namespace {
constexpr uint32_t kLanes = 32;  // vertices per chunk (16 slots x 4 comps x 32 x 4 B = 8 KiB: stays in L1)
static_assert(kLanes % 4 == 0, "the compiled-ahead kernels run 4 lanes at a time");

// Latte opcodes accepted (LatteDecompilerInstructions.h names)
enum : uint16_t {
    kAdd = 0x000, kMul = 0x001, kMulIeee = 0x002, kMax = 0x003, kMin = 0x004, kMov = 0x019, kNop = 0x01A,
    kAddInt = 0x034, kSubInt = 0x035, kDot4 = 0x050, kDot4Ieee = 0x051, kMulloInt = 0x073,
    // OP3 (stored with 0x100 added so they never meet an OP2 number)
    kMuladd = 0x110, kMuladdIeee = 0x114, kCndeInt = 0x11C,
};
bool float_op(uint16_t op) {
    switch (op) {
    case kAdd: case kMul: case kMulIeee: case kMax: case kMin: case kMov: case kDot4: case kDot4Ieee:
    case kMuladd: case kMuladdIeee: return true;
    default: return false;
    }
}
bool known_op(uint16_t op) {
    return float_op(op) || op == kNop || op == kAddInt || op == kSubInt || op == kMulloInt || op == kCndeInt;
}
bool trans_only(uint16_t op) { return op == kMulloInt; }
int source_count(uint16_t op) {
    switch (op) {
    case kMov: return 1;
    case kNop: return 0;
    case kMuladd: case kMuladdIeee: case kCndeInt: return 3;
    default: return 2;
    }
}

enum OperandKind : uint8_t { kGpr, kConst, kPv, kPs };
struct Operand {
    uint8_t kind = kConst, slot = 0, comp = 0, neg = 0, abs = 0;
    uint16_t cidx = 0;  // kConst: index into Kernel::consts
};
enum ConstKind : uint8_t { kValue, kKcache, kCfile };
struct ConstRef {
    uint8_t kind = kValue, block = 0, comp = 0;
    uint32_t value = 0;  // kValue: the bits; kKcache: vector index; kCfile: register number
    bool operator==(const ConstRef& o) const {
        return kind == o.kind && block == o.block && comp == o.comp && value == o.value;
    }
};
struct AluOp {
    uint16_t op = 0;
    uint8_t unit = 0, dstSlot = 0, dstComp = 0, write = 0, clamp = 0, omod = 0;
    Operand s[3];
};
struct Group { uint32_t first = 0, count = 0; bool dot4 = false; };
struct Fetch { uint8_t srcSlot = 0, srcComp = 0, dstSlot = 0, block = 0; uint8_t dstSel[4] = {7, 7, 7, 7}; };
struct Stream { uint8_t buffer = 0, srcSlot = 0, compMask = 0, comps = 4; uint32_t arrayBase = 0; };
enum StepKind : uint8_t { kInputs, kGroup, kFetch, kStream };
struct Step { uint8_t kind; uint32_t index; };

// ---- the fast engine's plan: every operand is a lane row (value = (row[l] & am) ^ xm)
// rows: [0, slots * 4) registers (slot * 4 + comp); then two PV / PS sets of 6 rows (x y z w PS, DOT4 sum), group g
// writes set g & 1 (build_plan); then one row per constant (broadcast once per draw).
struct PSrc { uint16_t row = 0; uint32_t am = ~0u, xm = 0; };
struct PAlu { uint16_t op = 0; uint8_t clamp = 0, omod = 0; uint16_t out = 0; PSrc s[3]; };
struct PCopy { uint16_t from = 0, to = 0; };
struct PGroup {
    uint32_t firstOp = 0, ops = 0, firstCopy = 0, copies = 0;
    bool dot4 = false, dot4Ieee = false;
    uint16_t dotOut = 0;
    PSrc dot[4][2];
};
}  // namespace

struct Kernel {
    std::vector<Step> steps;
    std::vector<AluOp> ops;
    std::vector<Group> groups;
    std::vector<Fetch> fetches;
    std::vector<Stream> streams;
    std::vector<ConstRef> consts;
    uint8_t gprSlot[128];
    uint8_t slotGpr[128];
    uint32_t slots = 0;
    uint32_t writeMask = 0;
    bool hasInputs = false;
    // fast engine plan (build_plan)
    std::vector<PAlu> palu;
    std::vector<PCopy> pcopy;
    std::vector<PGroup> pgroup;  // parallel to groups
    std::vector<uint16_t> zeroRows;  // register rows cleared per chunk
    std::vector<uint8_t> inputNeeded;  // per register row: an input value stored there can be read (build_plan)
    std::vector<uint8_t> readBeforeInputs;  // per register row: some step reads it before the CALL_FS step
    uint32_t pvBase[2] = {0, 0}, constBase = 0, rows = 0;
    // compiled-ahead kernels: the steps with every run of consecutive groups as one kGroup step (index = segment)
    std::vector<Step> asteps;
    uint32_t segments = 0;
    const AotKernel* aot = nullptr;
    bool useWhole = false;  // (base/p7) set_whole: run draws with aot->whole when they fit
};
void KernelDeleter::operator()(Kernel* k) const { delete k; }
uint32_t write_mask(const Kernel& k) { return k.writeMask; }
uint32_t instruction_count(const Kernel& k) { return uint32_t(k.ops.size() + k.fetches.size() + k.streams.size()); }

namespace {
struct Compiler {
    Kernel& k;
    const uint32_t* w;
    uint32_t words;
    std::string* why;
    bool fail(const char* what, uint32_t a = 0, uint32_t b = 0) {
        if (why) {
            char t[128];
            snprintf(t, sizeof t, "%s (%X %X)", what, a, b);
            *why = t;
        }
        return false;
    }
    uint8_t slot(uint32_t gpr) {
        if (k.gprSlot[gpr] == 0xFF) {
            k.gprSlot[gpr] = uint8_t(k.slots);
            k.slotGpr[k.slots] = uint8_t(gpr);
            k.slots++;
        }
        return k.gprSlot[gpr];
    }
    uint16_t constant(const ConstRef& c) {
        for (size_t i = 0; i < k.consts.size(); i++)
            if (k.consts[i] == c) return uint16_t(i);
        k.consts.push_back(c);
        return uint16_t(k.consts.size() - 1);
    }
    struct Kcache { uint32_t mode[2], bank[2], addr[2]; };
    // one source operand; literal: the group's literal words (filled after the group is read, see alu_clause)
    bool operand(uint32_t sel, uint32_t rel, uint32_t chan, uint32_t neg, uint32_t abs, const Kcache& kc,
                 uint32_t prevUnits, Operand& o, bool& literal) {
        if (rel) return fail("relative source");
        o.neg = uint8_t(neg);
        o.abs = uint8_t(abs);
        o.comp = uint8_t(chan);
        literal = false;
        if (sel < 128) {
            o.kind = kGpr;
            o.slot = slot(sel);
            return true;
        }
        if (sel < 192) {
            const uint32_t b = sel < 160 ? 0 : 1, idx = sel - (b ? 160 : 128);
            if (kc.mode[b] == 0 || kc.mode[b] == 3 || (kc.mode[b] == 1 && idx >= 16))
                return fail("kcache bank not locked", b, kc.mode[b]);
            o.kind = kConst;
            o.cidx = constant({kKcache, uint8_t(kc.bank[b]), uint8_t(chan), kc.addr[b] + idx});
            return true;
        }
        if (sel >= 256 && sel < 512) {
            o.kind = kConst;
            o.cidx = constant({kCfile, 0, uint8_t(chan), kRegVsAluConst0 + (sel - 256) * 4 + chan});
            return true;
        }
        uint32_t value;
        switch (sel) {
        case 248: value = 0; break;
        case 249: value = 0x3F800000u; break;
        case 250: value = 1; break;
        case 251: value = 0xFFFFFFFFu; break;
        case 252: value = 0x3F000000u; break;
        case 253: literal = true; o.kind = kConst; return true;  // cidx set once the literal words are known
        case 254:
            if (!(prevUnits >> chan & 1)) return fail("PV of a unit the previous group left empty", chan);
            o.kind = kPv;
            return true;
        case 255:
            if (!(prevUnits >> 4 & 1)) return fail("PS of an empty trans unit");
            o.kind = kPs;
            return true;
        default: return fail("source select", sel);
        }
        o.kind = kConst;
        o.cidx = constant({kValue, 0, 0, value});
        return true;
    }

    bool alu_clause(uint32_t w0, uint32_t w1) {
        const uint32_t addr = w0 & 0x3FFFFF, count = ((w1 >> 18) & 0x7F) + 1;
        Kcache kc;
        kc.mode[0] = (w0 >> 30) & 3;
        kc.mode[1] = w1 & 3;
        kc.bank[0] = (w0 >> 22) & 0xF;
        kc.bank[1] = (w0 >> 26) & 0xF;
        kc.addr[0] = ((w1 >> 2) & 0xFF) * 16;
        kc.addr[1] = ((w1 >> 10) & 0xFF) * 16;
        if (uint64_t(addr + count) * 2 > words) return fail("ALU clause outside the program", addr, count);
        uint32_t prevUnits = 0;  // units the previous group filled (bit 4: trans)
        uint32_t j = 0;
        while (j < count) {
            Group g;
            g.first = uint32_t(k.ops.size());
            uint32_t units = 0, literalMask = 0;
            std::vector<std::pair<size_t, int>> literals;  // (op, source) waiting for the literal words
            for (;;) {
                if (j >= count) return fail("ALU group runs past its clause");
                if (g.count >= 5) return fail("ALU group of more than 5 instructions");
                const uint32_t a0 = w[(addr + j) * 2], a1 = w[(addr + j) * 2 + 1];
                j++;
                if ((a0 >> 29) & 3) return fail("predicated ALU instruction");
                const bool op3 = ((a1 >> 13) & 0x1F) >= 8;
                AluOp op;
                uint32_t abs0 = 0, abs1 = 0;
                if (op3) {
                    op.op = uint16_t(0x100 | ((a1 >> 13) & 0x1F));
                    op.write = 1;
                } else {
                    op.op = uint16_t((a1 >> 7) & 0x7FF);
                    abs0 = a1 & 1;
                    abs1 = (a1 >> 1) & 1;
                    if ((a1 >> 2) & 3) return fail("ALU instruction updates the exec mask / predicate", op.op);
                    op.write = uint8_t((a1 >> 4) & 1);
                    op.omod = uint8_t((a1 >> 5) & 3);
                }
                if (!known_op(op.op)) return fail("ALU instruction not handled", op.op);
                if ((a1 >> 28) & 1) return fail("relative destination");
                op.dstComp = uint8_t((a1 >> 29) & 3);
                op.clamp = uint8_t(a1 >> 31);
                const uint32_t dst = (a1 >> 21) & 0x7F;
                const bool fop = float_op(op.op);
                if (!fop && (op.clamp || op.omod)) return fail("clamp / omod on an integer instruction", op.op);
                // unit: the destination element, the trans unit when that is taken or the op needs it (Cemu's rule)
                uint32_t unit = op.dstComp;
                if (trans_only(op.op) || (units >> unit & 1)) unit = 4;
                if (units >> unit & 1) return fail("two instructions on one ALU unit");
                units |= 1u << unit;
                op.unit = uint8_t(unit);
                const int n = source_count(op.op);
                const uint32_t sel[3] = {a0 & 0x1FF, (a0 >> 13) & 0x1FF, a1 & 0x1FF};
                const uint32_t rel[3] = {(a0 >> 9) & 1, (a0 >> 22) & 1, (a1 >> 9) & 1};
                const uint32_t chan[3] = {(a0 >> 10) & 3, (a0 >> 23) & 3, (a1 >> 10) & 3};
                const uint32_t neg[3] = {(a0 >> 12) & 1, (a0 >> 25) & 1, (a1 >> 12) & 1};
                const uint32_t abs[3] = {abs0, abs1, 0};
                const size_t at = k.ops.size();
                for (int s = 0; s < n; s++) {
                    if (s == 2 && !op3) break;
                    if (!fop && (neg[s] || abs[s])) return fail("neg / abs on an integer instruction", op.op);
                    bool literal = false;
                    if (!operand(sel[s], rel[s], chan[s], neg[s], abs[s], kc, prevUnits, op.s[s], literal)) return false;
                    if (literal) {
                        literalMask |= 1u << chan[s];
                        literals.push_back({at, s});
                    }
                }
                // NOP writes nothing; a masked write still fills PV / PS
                if (op.op != kNop && op.write) op.dstSlot = slot(dst);
                if (op.op == kNop) op.write = 0;
                k.ops.push_back(op);
                g.count++;
                if (a0 >> 31) break;  // last of the group
            }
            if (literalMask) {
                const uint32_t slots = literalMask & 0xC ? 2 : 1;
                if (j + slots > count) return fail("literal words past the clause");
                uint32_t lit[4] = {w[(addr + j) * 2], w[(addr + j) * 2 + 1], 0, 0};
                if (slots == 2) {
                    lit[2] = w[(addr + j + 1) * 2];
                    lit[3] = w[(addr + j + 1) * 2 + 1];
                }
                j += slots;
                for (auto [at, s] : literals)
                    k.ops[at].s[s].cidx = constant({kValue, 0, 0, lit[k.ops[at].s[s].comp]});
            }
            // a DOT4 fills units x, y, z, w with one sum: all four must be DOT4s of the same kind
            uint32_t dots = 0;
            for (uint32_t i = 0; i < g.count; i++) {
                const AluOp& op = k.ops[g.first + i];
                if (op.op == kDot4 || op.op == kDot4Ieee) {
                    if (op.unit > 3) return fail("DOT4 on the trans unit");
                    dots |= 1u << op.unit;
                    if (op.op != k.ops[g.first].op) return fail("mixed DOT4 kinds in one group");
                }
            }
            if (dots && dots != 0xF) return fail("DOT4 group without its four units", dots);
            g.dot4 = dots != 0;
            if (g.dot4) units |= 0xF;
            k.steps.push_back({kGroup, uint32_t(k.groups.size())});
            k.groups.push_back(g);
            prevUnits = units;
        }
        return true;
    }

    bool tex_clause(uint32_t w0, uint32_t w1) {
        const uint32_t addr = w0, count = (((w1 >> 10) & 7) | (((w1 >> 19) & 1) << 3)) + 1;
        if (uint64_t(addr) * 2 + uint64_t(count) * 4 > words) return fail("TEX clause outside the program", addr, count);
        for (uint32_t i = 0; i < count; i++) {
            const uint32_t* t = w + addr * 2 + i * 4;
            if ((t[0] & 0x1F) != 0) return fail("TEX clause instruction other than VFETCH", t[0] & 0x1F);
            const uint32_t buffer = (t[0] >> 8) & 0xFF;
            if (buffer < 128 || buffer >= 128 + 16) return fail("VFETCH from a buffer other than a uniform block", buffer);
            if ((t[0] >> 23) & 1 || (t[1] >> 7) & 1) return fail("relative VFETCH");
            if (t[2] & 0xFFFF) return fail("VFETCH with an offset", t[2] & 0xFFFF);
            Fetch f;
            f.block = uint8_t(buffer - 128);
            f.srcSlot = slot((t[0] >> 16) & 0x7F);
            f.srcComp = uint8_t((t[0] >> 24) & 3);
            for (int c = 0; c < 4; c++) {
                f.dstSel[c] = uint8_t((t[1] >> (9 + 3 * c)) & 7);
                if (f.dstSel[c] > 5 && f.dstSel[c] != 7) return fail("VFETCH destination select", f.dstSel[c]);
            }
            f.dstSlot = slot(t[1] & 0x7F);
            k.steps.push_back({kFetch, uint32_t(k.fetches.size())});
            k.fetches.push_back(f);
        }
        return true;
    }

    bool run() {
        memset(k.gprSlot, 0xFF, sizeof k.gprSlot);
        for (uint32_t i = 0; uint64_t(i) * 2 + 1 < words; i++) {
            const uint32_t w0 = w[i * 2], w1 = w[i * 2 + 1];
            const uint32_t c = (w1 >> 23) & 0x7F;
            if (c >= 0x40) {
                const uint32_t alu = (w1 >> 26) & 0xF;
                if (alu != 0x8) return fail("ALU clause kind (push / pop / break / else)", alu);
                if (!alu_clause(w0, w1)) return false;
                continue;
            }
            const bool eop = (w1 >> 21) & 1;
            switch (c) {
            case 0x00: break;  // NOP
            case 0x13:          // CALL_FS: the fetch shader's inputs
                if (k.hasInputs) return fail("second CALL_FS");
                k.hasInputs = true;
                k.steps.push_back({kInputs, 0});
                break;
            case 0x01:
                if ((w1 >> 8) & 3) return fail("conditional TEX clause");
                if (!tex_clause(w0, w1)) return false;
                break;
            case 0x27: case 0x28: break;  // EXPORT / EXPORT_DONE: position and parameters (raster-kill draws)
            case 0x20: case 0x21: case 0x22: case 0x23: {  // MEM_STREAM0..3_WRITE
                if ((w0 >> 13) & 3) return fail("indexed stream-out write");
                if ((w1 >> 17) & 0xF) return fail("stream-out write with a burst", (w1 >> 17) & 0xF);
                if ((w0 >> 22) & 1) return fail("relative stream-out write");
                Stream s;
                s.buffer = uint8_t(c - 0x20);
                s.arrayBase = w0 & 0x1FFF;
                s.comps = uint8_t(std::min<uint32_t>((w1 & 0xFFF) + 1, 4));
                s.compMask = uint8_t((w1 >> 12) & 0xF);
                s.srcSlot = slot((w0 >> 15) & 0x7F);
                k.writeMask |= 1u << s.buffer;
                k.steps.push_back({kStream, uint32_t(k.streams.size())});
                k.streams.push_back(s);
                break;
            }
            default: return fail("control-flow instruction not handled", c);
            }
            if (eop) {
                if (!k.writeMask) return fail("no stream-out write");
                return true;
            }
        }
        return fail("no end of program");
    }
};

inline float f32(uint32_t b) { float f; memcpy(&f, &b, 4); return f; }
inline uint32_t b32(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }
inline float mulz(float a, float b) { return (a == 0.0f || b == 0.0f) ? 0.0f : a * b; }  // legacy multiply
// the same for the fast engine's loops: the product is always computed and then selected (GCC will not if-convert a
// multiply it must not speculate under -ftrapping-math, so mulz's loops stayed scalar on the Switch)
inline float mulzv(float a, float b) {
    const uint32_t p = b32(a * b);
    const uint32_t nzA = (b32(a) & 0x7FFFFFFFu) != 0, nzB = (b32(b) & 0x7FFFFFFFu) != 0;
    const uint32_t keep = 0u - (nzA & nzB);  // (a or b +-0: 0)
    return f32(p & keep);
}
inline uint32_t rd32le(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
inline uint16_t rd16le(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return v; }
inline uint32_t snorm(int32_t v, float scale) { return b32(std::max(float(v) / scale, -1.0f)); }

float half_to_float(uint16_t h) {
    const uint32_t s = uint32_t(h >> 15) << 31, e = (h >> 10) & 0x1F, m = h & 0x3FF;
    uint32_t bits;
    if (e == 0) {
        if (m == 0) bits = s;
        else {  // subnormal: m * 2^-24
            float f = float(m) * (1.0f / 16777216.0f);
            bits = b32(f) | s;
        }
    } else if (e == 31) bits = s | 0x7F800000u | (m << 13);
    else bits = s | ((e + 112) << 23) | (m << 13);
    return f32(bits);
}
uint32_t fmt_bytes(uint32_t fmt) {
    switch (fmt) {
    case 0x01: return 1;          // 8
    case 0x07: return 2;          // 8_8
    case 0x0D: case 0x0E: case 0x19: case 0x1A: return 4;  // 32, 32_FLOAT, 2_10_10_10, 8_8_8_8
    case 0x1D: case 0x1E: case 0x20: return 8;  // 32_32, 32_32_FLOAT, 16_16_16_16_FLOAT
    case 0x2F: case 0x30: return 12;  // 32_32_32, 32_32_32_FLOAT
    case 0x22: case 0x23: return 16;  // 32_32_32_32, 32_32_32_32_FLOAT
    default: return 0;
    }
}
}  // namespace

// Cemu's LatteDecompiler_emitAttributeDecodeGLSL for the formats Yoshi's stream-out fetch shaders use (census of the
// game's stream-out pipelines); everything else is refused (false).
// (base/p7) one function per format (decode_fmt<F>: the case of that format), so a loop over lanes can call the one of
// its attribute's format without the switch per lane (the whole-program path's inputs); decode_attr dispatches to them.
namespace {
template <uint32_t F> inline bool decode_fmt(const Attr& a, const uint8_t* p, uint32_t out[4]) {
    out[0] = out[1] = out[2] = out[3] = 0;
    constexpr uint32_t fmt = F;
    auto u32 = [&](int i) {
        const uint32_t v = rd32le(p + 4 * i);
        return a.endian == 2 ? __builtin_bswap32(v) : v;
    };
    if constexpr (F == 0x0E || F == 0x1E || F == 0x30 || F == 0x23 ||  // 32-bit float vectors (scaled): raw bits
                  F == 0x0D || F == 0x1D || F == 0x2F || F == 0x22) {   // 32-bit integer vectors (int): raw bits
        const bool isFloat = fmt == 0x0E || fmt == 0x1E || fmt == 0x30 || fmt == 0x23;
        if (a.endian == 1 || a.nfa != (isFloat ? 2 : 1)) return false;
        const int n = int(fmt_bytes(fmt) / 4);
        for (int i = 0; i < n; i++) out[i] = u32(i);
        return true;
    } else if constexpr (F == 0x19) {  // 2_10_10_10, normalized
        if (a.nfa != 0 || a.endian == 1) return false;
        const uint32_t v = u32(0);
        int32_t c[3] = {int32_t(v & 0x3FF), int32_t((v >> 10) & 0x3FF), int32_t((v >> 20) & 0x3FF)};
        for (int i = 0; i < 3; i++) {
            if (a.isSigned) {
                if (c[i] & 0x200) c[i] |= int32_t(0xFFFFFC00u);
                out[i] = snorm(c[i], 511.0f);
            } else
                out[i] = b32(std::max(float(c[i]) / 1023.0f, -1.0f));
        }
        out[3] = b32(float(v >> 30) * (1.0f / 3.0f));
        return true;
    } else if constexpr (F == 0x1A) {  // 8_8_8_8
        uint8_t b[4];
        if (a.endian == 2) for (int i = 0; i < 4; i++) b[i] = p[3 - i];  // (attrDataSem.wzyx)
        else if (a.endian == 0) memcpy(b, p, 4);
        else return false;
        for (int i = 0; i < 4; i++) {
            const int32_t s = int8_t(b[i]);
            if (a.nfa == 0) out[i] = a.isSigned ? snorm(s, 127.0f) : b32(float(b[i]) / 255.0f);
            else if (a.nfa == 1) out[i] = a.isSigned ? uint32_t(s) : b[i];
            else if (a.nfa == 2 && !a.isSigned) out[i] = b32(float(b[i]));
            else return false;
        }
        return true;
    } else if constexpr (F == 0x20) {  // 16_16_16_16_FLOAT
        if (a.nfa != 2 || a.endian == 2) return false;
        for (int i = 0; i < 4; i++) {
            uint16_t h = rd16le(p + 2 * i);
            if (a.endian == 1) h = __builtin_bswap16(h);
            out[i] = b32(half_to_float(h));
        }
        return true;
    } else if constexpr (F == 0x07) {  // 8_8 (no swap)
        if (a.endian != 0 || a.isSigned) return false;
        for (int i = 0; i < 2; i++) {
            if (a.nfa == 0) out[i] = b32(float(p[i]) / 255.0f);
            else if (a.nfa == 1) out[i] = p[i];
            else if (a.nfa == 2) out[i] = b32(float(p[i]));
        }
        return true;
    } else if constexpr (F == 0x01) {  // 8 (no swap)
        if (a.endian != 0 || a.isSigned) return false;
        if (a.nfa == 0) out[0] = b32(float(p[0]) / 255.0f);
        else if (a.nfa == 1) out[0] = p[0];
        else return false;
        return true;
    } else {
        (void)a;
        (void)p;
        (void)u32;
        return false;
    }
}
using DecodeFn = bool (*)(const Attr&, const uint8_t*, uint32_t*);
// the decoder of a format, null for a refused one
DecodeFn decoder_of(uint32_t fmt) {
    switch (fmt) {
    case 0x0E: return decode_fmt<0x0E>;
    case 0x1E: return decode_fmt<0x1E>;
    case 0x30: return decode_fmt<0x30>;
    case 0x23: return decode_fmt<0x23>;
    case 0x0D: return decode_fmt<0x0D>;
    case 0x1D: return decode_fmt<0x1D>;
    case 0x2F: return decode_fmt<0x2F>;
    case 0x22: return decode_fmt<0x22>;
    case 0x19: return decode_fmt<0x19>;
    case 0x1A: return decode_fmt<0x1A>;
    case 0x20: return decode_fmt<0x20>;
    case 0x07: return decode_fmt<0x07>;
    case 0x01: return decode_fmt<0x01>;
    default: return nullptr;
    }
}
// (base/p7) the whole-program path's inputs of one attribute whose element range is readable whole: one call of the
// format's decoder per lane, the selects as the engine's per-lane loop
template <uint32_t F>
void decode_lanes(const Attr& at, const uint8_t* base, uint32_t stride, const uint32_t* idx, uint32_t n, uint32_t* const dstc[4]) {
    const uint32_t one = at.nfa == 1 ? 1u : 0x3F800000u;
    for (uint32_t l = 0; l < n; l++) {
        uint32_t v[4];
        decode_fmt<F>(at, base + (uint64_t(idx[l]) * stride + at.offset), v);
        for (int c = 0; c < 4; c++) {
            const uint8_t s = at.ds[c];
            if (dstc[c]) dstc[c][l] = s < 4 ? v[s] : s == 4 ? 0u : s == 5 ? one : 0u;
        }
    }
}
using LanesFn = void (*)(const Attr&, const uint8_t*, uint32_t, const uint32_t*, uint32_t, uint32_t* const*);
LanesFn lanes_of(uint32_t fmt) {
    switch (fmt) {
    case 0x0E: return decode_lanes<0x0E>;
    case 0x1E: return decode_lanes<0x1E>;
    case 0x30: return decode_lanes<0x30>;
    case 0x23: return decode_lanes<0x23>;
    case 0x0D: return decode_lanes<0x0D>;
    case 0x1D: return decode_lanes<0x1D>;
    case 0x2F: return decode_lanes<0x2F>;
    case 0x22: return decode_lanes<0x22>;
    case 0x19: return decode_lanes<0x19>;
    case 0x1A: return decode_lanes<0x1A>;
    case 0x20: return decode_lanes<0x20>;
    case 0x07: return decode_lanes<0x07>;
    case 0x01: return decode_lanes<0x01>;
    default: return nullptr;
    }
}
}  // namespace

bool decode_attr(const Attr& a, const uint8_t* p, uint32_t out[4]) {
    const DecodeFn f = decoder_of(a.format);
    if (!f) {
        out[0] = out[1] = out[2] = out[3] = 0;
        return false;
    }
    return f(a, p, out);
}

namespace {
PSrc plan_src(const Kernel& k, const Operand& o, const uint16_t pvRow[5]) {
    PSrc p;
    switch (o.kind) {
    case kGpr: p.row = uint16_t(o.slot * 4 + o.comp); break;
    case kPv: p.row = pvRow[o.comp]; break;
    case kPs: p.row = pvRow[4]; break;
    default: p.row = uint16_t(k.constBase + o.cidx); break;
    }
    if (o.abs) p.am = 0x7FFFFFFFu;
    if (o.neg) p.xm = 0x80000000u;
    return p;
}

// Lowers the steps to rows. A unit's result goes straight into its destination register row when nothing in the
// same group reads that row and no other instruction of the group writes it (the group's reads-before-writes rule
// then holds without a copy); its PV / PS for the next group is that register row. Otherwise it goes to the PV / PS
// row of set g & 1 and is copied to the register after the group. zeroRows: the register rows some step reads before
// any instruction writes them (the CALL_FS inputs are not counted as writes, the attribute mapping is per draw);
// only those need clearing per chunk.
void build_plan(Kernel& k) {
    const uint32_t S = std::max<uint32_t>(k.slots, 1);
    k.pvBase[0] = S * 4;  // per set: x y z w PS, then the DOT4 sum
    k.pvBase[1] = S * 4 + 6;
    k.constBase = S * 4 + 12;
    k.rows = k.constBase + uint32_t(k.consts.size());
    std::vector<uint8_t> written(S * 4, 0), zero(S * 4, 0);
    // inputs: the rows some step reads after the CALL_FS step before anything else writes them (the only input
    // values a kernel can observe; the inputs step stores only those)
    std::vector<uint8_t> writtenSinceInputs(S * 4, 0);
    bool inputsSeen = false;
    k.inputNeeded.assign(S * 4, 0);
    k.readBeforeInputs.assign(S * 4, 0);
    auto read_row = [&](uint32_t row) {
        if (row < S * 4 && !written[row]) zero[row] = 1;
        if (row < S * 4 && !inputsSeen) k.readBeforeInputs[row] = 1;
        if (row < S * 4 && inputsSeen && !writtenSinceInputs[row]) k.inputNeeded[row] = 1;
    };
    auto write_row = [&](uint32_t row) {
        written[row] = 1;
        writtenSinceInputs[row] = 1;
    };
    uint16_t pvRow[5] = {0, 0, 0, 0, 0};
    for (const Step& st : k.steps) {
        if (st.kind == kFetch) {
            const Fetch& f = k.fetches[st.index];
            read_row(f.srcSlot * 4u + f.srcComp);
            for (int c = 0; c < 4; c++)
                if (f.dstSel[c] != 7) write_row(f.dstSlot * 4u + c);
            continue;
        }
        if (st.kind == kStream) {
            const Stream& sm = k.streams[st.index];
            for (uint32_t c = 0; c < sm.comps; c++)
                if (sm.compMask >> c & 1) read_row(sm.srcSlot * 4u + c);
            continue;
        }
        if (st.kind == kInputs) {  // (a row written before CALL_FS is overwritten by an input: not written since)
            inputsSeen = true;
            std::fill(writtenSinceInputs.begin(), writtenSinceInputs.end(), 0);
        }
        if (st.kind != kGroup) continue;
        const uint32_t gi = st.index;
        const Group& g = k.groups[gi];
        const uint32_t ws = gi & 1;
        PGroup pg;
        pg.firstOp = uint32_t(k.palu.size());
        pg.dot4 = g.dot4;
        // every row this group reads (sources resolved against the previous group's PV / PS rows)
        std::vector<uint16_t> reads;
        PSrc src[5][3];
        for (uint32_t i = 0; i < g.count; i++) {
            const AluOp& op = k.ops[g.first + i];
            for (int q = 0; q < source_count(op.op); q++) {
                src[i][q] = plan_src(k, op.s[q], pvRow);
                reads.push_back(src[i][q].row);
                read_row(src[i][q].row);
            }
        }
        uint16_t newPv[5] = {pvRow[0], pvRow[1], pvRow[2], pvRow[3], pvRow[4]};
        std::vector<PCopy> copies;
        if (g.dot4) {
            for (uint32_t i = 0; i < g.count; i++) {
                const AluOp& op = k.ops[g.first + i];
                if (op.unit > 3) continue;
                pg.dot[op.unit][0] = src[i][0];
                pg.dot[op.unit][1] = src[i][1];
                pg.dot4Ieee = op.op == kDot4Ieee;
            }
            pg.dotOut = uint16_t(k.pvBase[ws] + 5);
            for (int u = 0; u < 4; u++) newPv[u] = pg.dotOut;  // (one sum; a unit with omod / clamp: own row below)
        }
        for (uint32_t i = 0; i < g.count; i++) {
            const AluOp& op = k.ops[g.first + i];
            const bool dot = op.op == kDot4 || op.op == kDot4Ieee;
            const uint16_t gpr = uint16_t(op.dstSlot * 4 + op.dstComp);
            bool direct = false;
            if (op.write && !dot) {
                direct = std::find(reads.begin(), reads.end(), gpr) == reads.end();
                for (uint32_t j = 0; j < g.count && direct; j++) {
                    const AluOp& o2 = k.ops[g.first + j];
                    if (j != i && o2.write && o2.dstSlot == op.dstSlot && o2.dstComp == op.dstComp) direct = false;
                }
            }
            if (dot) {
                // the sum is in dotOut; a unit with omod / clamp gets its own row: MOV dotOut + the same modifiers
                // (MOV is exact, so the rounding is the reference's one omod / clamp step on the sum)
                uint16_t out = pg.dotOut;
                if (op.omod || op.clamp) {
                    out = uint16_t(k.pvBase[ws] + op.unit);
                    PAlu a;
                    a.op = kMov;
                    a.clamp = op.clamp;
                    a.omod = op.omod;
                    a.out = out;
                    a.s[0].row = pg.dotOut;
                    k.palu.push_back(a);
                }
                newPv[op.unit] = out;
                if (op.write) copies.push_back({out, gpr});
                continue;
            }
            const uint16_t out = direct ? gpr : uint16_t(k.pvBase[ws] + op.unit);
            newPv[op.unit] = out;
            if (op.write && !direct) copies.push_back({out, gpr});
            PAlu a;
            a.op = op.op;
            a.clamp = op.clamp;
            a.omod = op.omod;
            a.out = out;
            for (int q = 0; q < source_count(op.op); q++) a.s[q] = src[i][q];
            k.palu.push_back(a);
        }
        for (uint32_t i = 0; i < g.count; i++) {
            const AluOp& op = k.ops[g.first + i];
            if (op.write) write_row(op.dstSlot * 4u + op.dstComp);
        }
        pg.ops = uint32_t(k.palu.size()) - pg.firstOp;
        pg.firstCopy = uint32_t(k.pcopy.size());
        for (const PCopy& c : copies) k.pcopy.push_back(c);
        pg.copies = uint32_t(copies.size());
        k.pgroup.push_back(pg);
        memcpy(pvRow, newPv, sizeof pvRow);
    }
    for (uint32_t r = 0; r < S * 4; r++)
        if (zero[r]) k.zeroRows.push_back(uint16_t(r));
    for (size_t i = 0; i < k.steps.size(); i++) {
        if (k.steps[i].kind == kGroup && i && k.steps[i - 1].kind == kGroup) continue;
        k.asteps.push_back(k.steps[i].kind == kGroup ? Step{kGroup, k.segments++} : k.steps[i]);
    }
}
}  // namespace

KernelPtr compile(const uint8_t* program, uint32_t bytes, std::string* why) {
    if (!program || bytes < 8 || (bytes & 7)) {
        if (why) *why = "no program";
        return nullptr;
    }
    std::vector<uint32_t> words(bytes / 4);
    memcpy(words.data(), program, bytes);
    KernelPtr k(new Kernel());
    Compiler c{*k, words.data(), uint32_t(words.size()), why};
    if (!c.run()) return nullptr;
    if (!k->hasInputs) {
        if (why) *why = "no CALL_FS";
        return nullptr;
    }
    build_plan(*k);
    return k;
}

namespace {
bool run_reference(const Kernel& k, uint32_t* regs, const Attr* attrs, uint32_t attrCount, const Memory& mem,
                   const Draw& d, Result* res, std::string* why) {
    Result r;
    auto fail = [&](const char* t) {
        if (why) *why = t;
        return false;
    };
    const uint64_t total = uint64_t(d.count) * std::max<uint32_t>(d.instances, 1);
    if (total == 0 || total > (1u << 24)) return fail("vertex count");
    r.vertices = uint32_t(total);
    // ---- the per-draw constants
    std::vector<uint32_t> cval(k.consts.size());
    for (size_t i = 0; i < k.consts.size(); i++) {
        const ConstRef& c = k.consts[i];
        if (c.kind == kValue) cval[i] = c.value;
        else if (c.kind == kCfile) cval[i] = regs[c.value];
        else {
            const uint32_t base = regs[kRegVtxUniformBlock0 + c.block * 7], size = regs[kRegVtxUniformBlock0 + c.block * 7 + 1] + 1;
            const uint64_t at = uint64_t(c.value) * 16 + c.comp * 4;
            if (!base || at + 4 > size || !mem.readable(base + uint32_t(at), 4)) {
                cval[i] = 0;
                r.oobFetches++;
            } else
                cval[i] = rd32le(mem.base + base + at);
        }
    }
    // ---- the stream-out buffers: room, and the whole written range must be guest memory
    uint32_t cap[4] = {}, stride[4] = {}, dst[4] = {};
    const uint32_t enabled = regs[0xA2C8];  // VGT_STRMOUT_BUFFER_EN
    for (uint32_t b = 0; b < 4; b++) {
        if (!(k.writeMask >> b & 1) || !(enabled >> b & 1)) continue;
        stride[b] = regs[kRegStrmoutStride0 + 4 * b] * 4;
        const uint64_t size = uint64_t(regs[kRegStrmoutSize0 + 4 * b]) * 4, offset = regs[kRegStrmoutOffset0 + 4 * b];
        const uint32_t base = regs[kRegStrmoutBase0 + 4 * b] << 8;
        if (!stride[b] || !base || offset >= size) continue;
        cap[b] = uint32_t(std::min<uint64_t>((size - offset) / stride[b], total));
        dst[b] = base + uint32_t(offset);
        if (cap[b] && !mem.readable(dst[b], cap[b] * stride[b])) return fail("stream-out buffer outside guest memory");
    }
    // ---- attribute buffers (the inputs step)
    struct Buf { uint32_t addr, size, stride; };
    Buf bufs[16];
    for (uint32_t b = 0; b < 16; b++) {
        const uint32_t* q = regs + kRegVtxAttribBlock0 + b * 7;
        bufs[b] = {q[0], q[1] + 1, (q[2] >> 11) & 0xFFFF};
    }
    int8_t attrGpr[64];
    for (uint32_t i = 0; i < attrCount && i < 64; i++) {
        attrGpr[i] = -1;
        for (uint32_t f = 0; f < 32; f++)
            if ((regs[kRegVtxSemantic0 + f] & 0xFF) == attrs[i].semantic) {  // (SEMANTIC_ID: bits 0-7)
                const uint32_t gpr = f + 1;
                if (gpr < 128 && k.gprSlot[gpr] != 0xFF) attrGpr[i] = int8_t(k.gprSlot[gpr]);
                break;
            }
    }
    const uint8_t r0 = k.gprSlot[0];

    // ---- run, a chunk of vertices at a time (structure of arrays: R[slot][comp][lane])
    const uint32_t S = std::max<uint32_t>(k.slots, 1);
    std::vector<uint32_t> R(size_t(S) * 4 * kLanes), PV(4 * kLanes), PS(kLanes), T(5 * kLanes);
    auto lane = [&](uint32_t slot, uint32_t comp) { return R.data() + (size_t(slot) * 4 + comp) * kLanes; };
    for (uint64_t first = 0; first < total; first += kLanes) {
        const uint32_t n = uint32_t(std::min<uint64_t>(kLanes, total - first));
        std::fill(R.begin(), R.end(), 0u);
        for (const Step& st : k.steps) {
            if (st.kind == kInputs) {
                for (uint32_t l = 0; l < n; l++) {
                    const uint64_t i = first + l;
                    const uint32_t vid = d.baseVertex + uint32_t(i % d.count), inst = uint32_t(i / d.count);
                    if (r0 != 0xFF) {
                        lane(r0, 0)[l] = vid;
                        lane(r0, 3)[l] = inst;
                    }
                    for (uint32_t a = 0; a < attrCount && a < 64; a++) {
                        if (attrGpr[a] < 0) continue;
                        const Attr& at = attrs[a];
                        uint32_t v[4] = {0, 0, 0, 0};
                        if (at.buffer < 16) {
                            const Buf& b = bufs[at.buffer];
                            const uint32_t idx = at.perInstance ? inst / std::max<uint32_t>(at.divisor, 1) : vid;
                            const uint64_t off = uint64_t(idx) * b.stride + at.offset, nb = fmt_bytes(at.format);
                            if (b.addr && nb && off + nb <= b.size && mem.readable(b.addr + uint32_t(off), uint32_t(nb))) {
                                if (!decode_attr(at, mem.base + b.addr + off, v)) return fail("attribute format");
                            } else
                                r.oobFetches++;
                        }
                        const uint32_t one = at.nfa == 1 ? 1u : 0x3F800000u;
                        for (int c = 0; c < 4; c++) {
                            const uint8_t s = at.ds[c];
                            lane(uint32_t(attrGpr[a]), c)[l] = s < 4 ? v[s] : s == 4 ? 0u : s == 5 ? one : 0u;
                        }
                    }
                }
            } else if (st.kind == kFetch) {
                const Fetch& f = k.fetches[st.index];
                const uint32_t base = regs[kRegVtxUniformBlock0 + f.block * 7];
                const uint32_t size = regs[kRegVtxUniformBlock0 + f.block * 7 + 1] + 1;
                const uint32_t* src = lane(f.srcSlot, f.srcComp);
                uint32_t vec[4][kLanes];
                // the index is clamped to the block (as NativeU's kernel text, fb[clamp(i, 0, m - 1)]; its HW picture
                // of the yarn is right): a clamped fetch is counted in oobFetches
                const uint32_t last = size >= 16 ? size / 16 - 1 : 0;
                for (uint32_t l = 0; l < n; l++) {
                    int32_t idx = int32_t(src[l]);
                    if (idx < 0 || uint32_t(idx) > last) {
                        idx = idx < 0 ? 0 : int32_t(last);
                        r.oobFetches++;
                    }
                    const uint64_t at = uint64_t(uint32_t(idx)) * 16;
                    if (base && size >= 16 && mem.readable(base + uint32_t(at), 16)) {
                        for (int c = 0; c < 4; c++) vec[c][l] = rd32le(mem.base + base + at + 4 * c);
                    } else {
                        for (int c = 0; c < 4; c++) vec[c][l] = 0;
                        r.oobFetches++;
                    }
                }
                for (int c = 0; c < 4; c++) {
                    const uint8_t s = f.dstSel[c];
                    if (s == 7) continue;
                    uint32_t* o = lane(f.dstSlot, c);
                    for (uint32_t l = 0; l < n; l++) o[l] = s < 4 ? vec[s][l] : s == 4 ? 0u : 0x3F800000u;
                }
            } else if (st.kind == kGroup) {
                const Group& g = k.groups[st.index];
                // read every source of the group, compute into T[unit]
                auto src = [&](const Operand& o, uint32_t l) -> uint32_t {
                    uint32_t v;
                    switch (o.kind) {
                    case kGpr: v = lane(o.slot, o.comp)[l]; break;
                    case kPv: v = PV[o.comp * kLanes + l]; break;
                    case kPs: v = PS[l]; break;
                    default: v = cval[o.cidx]; break;
                    }
                    if (o.abs) v &= 0x7FFFFFFFu;
                    if (o.neg) v ^= 0x80000000u;
                    return v;
                };
                if (g.dot4) {
                    const AluOp* q[4];
                    for (uint32_t i = 0; i < g.count; i++) {
                        const AluOp& op = k.ops[g.first + i];
                        if (op.unit < 4) q[op.unit] = &op;
                    }
                    const bool ieee = q[0]->op == kDot4Ieee;
                    for (uint32_t l = 0; l < n; l++) {
                        float sum = 0.0f;
                        for (int u = 0; u < 4; u++) {
                            const float a = f32(src(q[u]->s[0], l)), b = f32(src(q[u]->s[1], l));
                            sum = u == 0 ? (ieee ? a * b : mulz(a, b)) : sum + (ieee ? a * b : mulz(a, b));
                        }
                        for (int u = 0; u < 4; u++) T[u * kLanes + l] = b32(sum);
                    }
                }
                for (uint32_t i = 0; i < g.count; i++) {
                    const AluOp& op = k.ops[g.first + i];
                    uint32_t* t = T.data() + op.unit * kLanes;
                    switch (op.op) {
                    case kDot4: case kDot4Ieee: break;  // done above
                    case kNop: for (uint32_t l = 0; l < n; l++) t[l] = 0; break;
                    case kMov: for (uint32_t l = 0; l < n; l++) t[l] = src(op.s[0], l); break;
                    case kAdd: for (uint32_t l = 0; l < n; l++) t[l] = b32(f32(src(op.s[0], l)) + f32(src(op.s[1], l))); break;
                    case kMul: for (uint32_t l = 0; l < n; l++) t[l] = b32(mulz(f32(src(op.s[0], l)), f32(src(op.s[1], l)))); break;
                    case kMulIeee: for (uint32_t l = 0; l < n; l++) t[l] = b32(f32(src(op.s[0], l)) * f32(src(op.s[1], l))); break;
                    case kMax:
                        for (uint32_t l = 0; l < n; l++) {
                            const float a = f32(src(op.s[0], l)), b = f32(src(op.s[1], l));
                            t[l] = b32(a >= b ? a : b);
                        }
                        break;
                    case kMin:
                        for (uint32_t l = 0; l < n; l++) {
                            const float a = f32(src(op.s[0], l)), b = f32(src(op.s[1], l));
                            t[l] = b32(a < b ? a : b);
                        }
                        break;
                    case kMuladd:
                        for (uint32_t l = 0; l < n; l++)
                            t[l] = b32(mulz(f32(src(op.s[0], l)), f32(src(op.s[1], l))) + f32(src(op.s[2], l)));
                        break;
                    case kMuladdIeee:
                        for (uint32_t l = 0; l < n; l++)
                            t[l] = b32(f32(src(op.s[0], l)) * f32(src(op.s[1], l)) + f32(src(op.s[2], l)));
                        break;
                    case kAddInt: for (uint32_t l = 0; l < n; l++) t[l] = src(op.s[0], l) + src(op.s[1], l); break;
                    case kSubInt: for (uint32_t l = 0; l < n; l++) t[l] = src(op.s[0], l) - src(op.s[1], l); break;
                    case kMulloInt:
                        for (uint32_t l = 0; l < n; l++)
                            t[l] = uint32_t(int64_t(int32_t(src(op.s[0], l))) * int64_t(int32_t(src(op.s[1], l))));
                        break;
                    case kCndeInt:
                        for (uint32_t l = 0; l < n; l++) t[l] = src(op.s[0], l) == 0 ? src(op.s[1], l) : src(op.s[2], l);
                        break;
                    }
                    if (float_op(op.op) && (op.omod || op.clamp)) {
                        const float m = op.omod == 1 ? 2.0f : op.omod == 2 ? 4.0f : op.omod == 3 ? 0.5f : 1.0f;
                        for (uint32_t l = 0; l < n; l++) {
                            float v = f32(t[l]);
                            if (op.omod) v = v * m;
                            if (op.clamp) v = v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;  // (NaN -> 0)
                            t[l] = b32(v);
                        }
                    }
                }
                // write back: GPRs (masked), then PV / PS from every unit
                for (uint32_t i = 0; i < g.count; i++) {
                    const AluOp& op = k.ops[g.first + i];
                    if (!op.write) continue;
                    memcpy(lane(op.dstSlot, op.dstComp), T.data() + op.unit * kLanes, n * 4);
                }
                uint32_t units = g.dot4 ? 0xF : 0;
                for (uint32_t i = 0; i < g.count; i++) units |= 1u << k.ops[g.first + i].unit;
                for (uint32_t u = 0; u < 4; u++)
                    if (units >> u & 1) memcpy(PV.data() + u * kLanes, T.data() + u * kLanes, n * 4);
                if (units >> 4 & 1) memcpy(PS.data(), T.data() + 4 * kLanes, n * 4);
            } else {  // kStream
                const Stream& s = k.streams[st.index];
                const uint32_t b = s.buffer;
                if (!cap[b]) continue;
                for (uint32_t l = 0; l < n; l++) {
                    const uint64_t i = first + l;
                    if (i >= cap[b]) break;
                    for (uint32_t c = 0; c < s.comps; c++) {
                        if (!(s.compMask >> c & 1)) continue;
                        const uint64_t at = uint64_t(s.arrayBase + c) * 4;
                        if (at + 4 > stride[b]) continue;  // (outside the record)
                        const uint32_t v = lane(s.srcSlot, c)[l];
                        memcpy(mem.base + dst[b] + i * stride[b] + at, &v, 4);
                    }
                }
            }
        }
    }
    for (uint32_t b = 0; b < 4; b++) {
        if (!cap[b]) continue;
        r.written[b] = cap[b];
        r.bytes[b] = cap[b] * stride[b];
        r.addr[b] = dst[b];
        regs[kRegStrmoutOffset0 + 4 * b] += r.bytes[b];
    }
    if (res) *res = r;
    return true;
}

// ---------------------------------------------------------------- the fast engine
// Same steps, same order of float operations (one rounding each: -ffp-contract=off) as run_reference. Lanes past n
// in the last chunk are computed on zeros / stale values and never stored or counted.
// vertices [lo, hi) of the draw; regs only read. 1: done; 0: refused, nothing written; -1: an attribute format the
// decoder refuses (the caller runs the reference, which fails at the same point it always did)
// the plan never makes an instruction's output row one of its sources: tell GCC so (no alias versioning, which made it
// give up on the 8-source legacy DOT4 loop); clang vectorises these without it
#if defined(__GNUC__) && !defined(__clang__)
#define YSO_IVDEP _Pragma("GCC ivdep")
#else
#define YSO_IVDEP
#endif

int run_fast_part(const Kernel& k, const uint32_t* regs, const Attr* attrs, uint32_t attrCount, const Memory& mem,
                  const Draw& d, uint64_t lo, uint64_t hi, Result* res, std::string* why) {
    constexpr uint32_t L = kLanes;
    Result r;
    auto fail = [&](const char* t) {
        if (why) *why = t;
        return 0;
    };
    const uint64_t total = uint64_t(d.count) * std::max<uint32_t>(d.instances, 1);
    if (total == 0 || total > (1u << 24)) return fail("vertex count");
    if (lo > hi || hi > total) return fail("vertex range");
    for (uint32_t i = 0; i < attrCount && i < 64; i++) {
        uint8_t zero[16] = {};
        uint32_t v[4];
        if (attrs[i].buffer < 16 && !decode_attr(attrs[i], zero, v)) {
            if (why) *why = "attribute format";
            return -1;
        }
    }
    r.vertices = uint32_t(total);
    // (base/p7) the whole-program kernel: asked for this kernel (set_whole) and generated (aot->whole); its scratch is
    // reused across draws (thread_local: the splitter's helper runs parts at the same time). No row is read before the
    // chunk wrote it (inputs, cleared rows, constants), so what a scratch row held before does not matter.
    const bool askWhole = k.useWhole && k.aot && k.aot->whole;
    std::vector<uint32_t> rowsBuf;
    uint32_t* rows;
    if (askWhole) {
        static thread_local std::vector<uint32_t> scratch;
        if (scratch.size() < size_t(k.rows) * L + 4 * L) scratch.resize(size_t(k.rows) * L + 4 * L);
        rows = scratch.data();
    } else {
        rowsBuf.assign(size_t(k.rows) * L + 4 * L, 0u);
        rows = rowsBuf.data();
    }
    auto row = [&](uint32_t i) { return rows + size_t(i) * L; };
    // ---- the per-draw constants, broadcast
    for (size_t i = 0; i < k.consts.size(); i++) {
        const ConstRef& c = k.consts[i];
        uint32_t v;
        if (c.kind == kValue) v = c.value;
        else if (c.kind == kCfile) v = regs[c.value];
        else {
            const uint32_t base = regs[kRegVtxUniformBlock0 + c.block * 7], size = regs[kRegVtxUniformBlock0 + c.block * 7 + 1] + 1;
            const uint64_t at = uint64_t(c.value) * 16 + c.comp * 4;
            if (!base || at + 4 > size || !mem.readable(base + uint32_t(at), 4)) {
                v = 0;
                if (lo == 0 && hi > 0) r.oobFetches++;  // (once per draw: counted by the part holding vertex 0)
            } else
                v = rd32le(mem.base + base + at);
        }
        std::fill_n(row(k.constBase + uint32_t(i)), L, v);
    }
    // ---- the stream-out buffers (as run_reference)
    uint32_t cap[4] = {}, stride[4] = {}, dst[4] = {};
    const uint32_t enabled = regs[0xA2C8];
    for (uint32_t b = 0; b < 4; b++) {
        if (!(k.writeMask >> b & 1) || !(enabled >> b & 1)) continue;
        stride[b] = regs[kRegStrmoutStride0 + 4 * b] * 4;
        const uint64_t size = uint64_t(regs[kRegStrmoutSize0 + 4 * b]) * 4, offset = regs[kRegStrmoutOffset0 + 4 * b];
        const uint32_t base = regs[kRegStrmoutBase0 + 4 * b] << 8;
        if (!stride[b] || !base || offset >= size) continue;
        cap[b] = uint32_t(std::min<uint64_t>((size - offset) / stride[b], total));
        dst[b] = base + uint32_t(offset);
        if (cap[b] && !mem.readable(dst[b], cap[b] * stride[b])) return fail("stream-out buffer outside guest memory");
    }
    // ---- attributes: register slot, and whether every element the draw can read is inside its buffer (then the
    // per-lane checks are skipped; readable() of a range covers its sub-ranges)
    struct In { int slot; const Attr* a; uint32_t addr, size, stride, nb; bool whole, raw; };
    In in[64];
    uint32_t nin = 0;
    for (uint32_t i = 0; i < attrCount && i < 64; i++) {
        int slot = -1;
        for (uint32_t f = 0; f < 32; f++)
            if ((regs[kRegVtxSemantic0 + f] & 0xFF) == attrs[i].semantic) {
                const uint32_t gpr = f + 1;
                if (gpr < 128 && k.gprSlot[gpr] != 0xFF) slot = k.gprSlot[gpr];
                break;
            }
        if (slot < 0) continue;
        const Attr& at = attrs[i];
        In x{slot, &at, 0, 0, 0, 0, false, false};
        if (at.buffer < 16) {
            const uint32_t* q = regs + kRegVtxAttribBlock0 + at.buffer * 7;
            x.addr = q[0];
            x.size = q[1] + 1;
            x.stride = (q[2] >> 11) & 0xFFFF;
            x.nb = fmt_bytes(at.format);
            const uint32_t insts = std::max<uint32_t>(d.instances, 1);
            uint64_t lo, hi;  // element indices the draw reads
            if (at.perInstance) {
                lo = 0;
                hi = (insts - 1) / std::max<uint32_t>(at.divisor, 1);
            } else {
                lo = d.baseVertex;
                hi = uint64_t(d.baseVertex) + d.count - 1;
            }
            if (x.addr && x.nb && hi <= 0xFFFFFFFFull) {
                const uint64_t first = lo * x.stride + at.offset, end = hi * x.stride + at.offset + x.nb;
                x.whole = end <= x.size && end - first <= 0xFFFFFFFFull && uint64_t(x.addr) + end <= 0xFFFFFFFFull &&
                          mem.readable(x.addr + uint32_t(first), uint32_t(end - first));
            }
            // 32-bit vectors with no swap / 8in32: plain word copies (decode_attr's first case)
            const uint32_t f = at.format;
            x.raw = (f == 0x0E || f == 0x1E || f == 0x30 || f == 0x23 || f == 0x0D || f == 0x1D || f == 0x2F || f == 0x22);
        }
        in[nin++] = x;
    }
    const uint8_t r0 = k.gprSlot[0];
    // ---- uniform-block fetches: whole block readable?
    // (base/p7: with the whole-program kernel asked, this and the row lists below reuse per-thread storage)
    static thread_local std::vector<uint8_t> tlFetchWhole, tlInputs;
    static thread_local std::vector<uint16_t> tlZrows;
    std::vector<uint8_t> ownFetchWhole, ownInputs;
    std::vector<uint16_t> ownZrows;
    std::vector<uint8_t>& fetchWhole = askWhole ? tlFetchWhole : ownFetchWhole;
    fetchWhole.assign(k.fetches.size(), 0);
    for (size_t i = 0; i < k.fetches.size(); i++) {
        const uint32_t base = regs[kRegVtxUniformBlock0 + k.fetches[i].block * 7];
        const uint32_t size = regs[kRegVtxUniformBlock0 + k.fetches[i].block * 7 + 1] + 1;
        const uint32_t last = size >= 16 ? size / 16 - 1 : 0;
        fetchWhole[i] = base && size >= 16 && uint64_t(base) + (uint64_t(last) + 1) * 16 <= 0xFFFFFFFFull &&
                        mem.readable(base, (last + 1) * 16);
    }
    const PAlu* const palu = k.palu.data();
    const PCopy* const pcopy = k.pcopy.data();
    const AotKernel* const aot = k.aot;
    const uint8_t* const need = k.inputNeeded.data();
    const std::vector<Step>& steps = aot ? k.asteps : k.steps;

    // rows to clear per chunk: zeroRows less those the inputs step stores in every lane of every chunk before anything
    // reads them (their zero is never seen)
    std::vector<uint16_t>& zrows = askWhole ? tlZrows : ownZrows;
    zrows.clear();
    {
        const uint32_t S4 = uint32_t(k.inputNeeded.size());
        std::vector<uint8_t>& inputs = askWhole ? tlInputs : ownInputs;
        inputs.assign(S4, 0);
        if (r0 != 0xFF) inputs[r0 * 4u] = inputs[r0 * 4u + 3] = 1;
        for (uint32_t ai = 0; ai < nin; ai++)
            for (uint32_t c = 0; c < 4; c++) inputs[in[ai].slot * 4u + c] = 1;
        for (uint16_t z : k.zeroRows)
            if (!(z < S4 && inputs[z] && need[z] && !k.readBeforeInputs[z])) zrows.push_back(z);
    }

    // the inputs step of one chunk (vertices [first, first + n)): the rows a later step can read
    auto inputs = [&](uint64_t first, uint32_t n) {
        uint32_t vid[L], inst[L];
        {  // (one division per chunk: i % count and i / count stepped along the lanes)
            uint64_t q = first / d.count;
            uint32_t rem = uint32_t(first % d.count);
            for (uint32_t l = 0; l < n; l++) {
                vid[l] = d.baseVertex + rem;
                inst[l] = uint32_t(q);
                if (++rem == d.count) {
                    rem = 0;
                    q++;
                }
            }
        }
        // (only the rows a later step can read: build_plan's inputNeeded)
        if (r0 != 0xFF && need[r0 * 4u + 0]) {
            uint32_t* x = row(r0 * 4u + 0);
            for (uint32_t l = 0; l < n; l++) x[l] = vid[l];
        }
        if (r0 != 0xFF && need[r0 * 4u + 3]) {
            uint32_t* w = row(r0 * 4u + 3);
            for (uint32_t l = 0; l < n; l++) w[l] = inst[l];
        }
        // the chunk's vertices are consecutive within one instance: vid = vid[0] + l
        const bool oneRun = (first / d.count) == ((first + n - 1) / d.count);
        for (uint32_t ai = 0; ai < nin; ai++) {
            const In& x = in[ai];
            const Attr& at = *x.a;
            const uint32_t one = at.nfa == 1 ? 1u : 0x3F800000u;
            uint32_t* dstc[4];
            for (int c = 0; c < 4; c++) dstc[c] = need[x.slot * 4u + c] ? row(uint32_t(x.slot) * 4 + c) : nullptr;
            if (x.whole && x.raw && !at.perInstance && oneRun) {
                // plain 32-bit words at a fixed stride: one strided copy per component
                const uint8_t* p = mem.base + x.addr + (uint64_t(vid[0]) * x.stride + at.offset);
                const uint32_t nw = x.nb / 4, st = x.stride;
                uint32_t l0 = 0;  // lanes [0, l0) already stored by the 4 x 4 transpose
#if defined(__aarch64__)
                // 4-word elements: 4 vertices' elements loaded whole and transposed into the 4 rows (the words
                // are only moved: the same bits as the per-component copies below)
                if (nw == 4) {
                    l0 = n & ~3u;
                    for (uint32_t l = 0; l < l0; l += 4) {
                        uint32x4_t v[4];
                        for (int j = 0; j < 4; j++) {
                            v[j] = vld1q_u32(reinterpret_cast<const uint32_t*>(p + size_t(l + j) * st));
                            if (at.endian == 2) v[j] = vreinterpretq_u32_u8(vrev32q_u8(vreinterpretq_u8_u32(v[j])));
                        }
                        const uint32x4_t t0 = vtrn1q_u32(v[0], v[1]), t1 = vtrn2q_u32(v[0], v[1]);
                        const uint32x4_t t2 = vtrn1q_u32(v[2], v[3]), t3 = vtrn2q_u32(v[2], v[3]);
                        uint32x4_t col[4];
                        col[0] = vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(t0), vreinterpretq_u64_u32(t2)));
                        col[1] = vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(t1), vreinterpretq_u64_u32(t3)));
                        col[2] = vreinterpretq_u32_u64(vtrn2q_u64(vreinterpretq_u64_u32(t0), vreinterpretq_u64_u32(t2)));
                        col[3] = vreinterpretq_u32_u64(vtrn2q_u64(vreinterpretq_u64_u32(t1), vreinterpretq_u64_u32(t3)));
                        for (int c = 0; c < 4; c++)
                            if (dstc[c] && at.ds[c] < 4) vst1q_u32(dstc[c] + l, col[at.ds[c]]);
                    }
                }
#endif
                for (int c = 0; c < 4; c++) {
                    const uint8_t sel = at.ds[c];
                    uint32_t* __restrict o = dstc[c];
                    if (!o) continue;
                    if (sel < nw) {
                        const uint8_t* q = p + 4u * sel;
                        if (at.endian == 2)
                            for (uint32_t l = l0; l < n; l++) o[l] = __builtin_bswap32(rd32le(q + size_t(l) * st));
                        else
                            for (uint32_t l = l0; l < n; l++) o[l] = rd32le(q + size_t(l) * st);
                    } else {
                        const uint32_t v = sel == 5 ? one : 0u;  // (a component past the format reads 0)
                        for (uint32_t l = 0; l < n; l++) o[l] = v;
                    }
                }
                continue;
            }
            if (askWhole && x.whole && at.buffer < 16) {  // (base/p7) one decoder per attribute, not a switch per lane
                uint32_t idx[L];
                for (uint32_t l = 0; l < n; l++) idx[l] = at.perInstance ? inst[l] / std::max<uint32_t>(at.divisor, 1) : vid[l];
                lanes_of(at.format)(at, mem.base + x.addr, x.stride, idx, n, dstc);
                continue;
            }
            for (uint32_t l = 0; l < n; l++) {
                uint32_t v[4] = {0, 0, 0, 0};
                if (at.buffer < 16) {
                    const uint32_t idx = at.perInstance ? inst[l] / std::max<uint32_t>(at.divisor, 1) : vid[l];
                    const uint64_t off = uint64_t(idx) * x.stride + at.offset;
                    if (x.whole) {
                        const uint8_t* p = mem.base + x.addr + off;
                        if (x.raw) {
                            const uint32_t nw = x.nb / 4;
                            for (uint32_t c = 0; c < nw; c++) {
                                const uint32_t w = rd32le(p + 4 * c);
                                v[c] = at.endian == 2 ? __builtin_bswap32(w) : w;
                            }
                        } else
                            decode_attr(at, p, v);
                    } else if (x.addr && x.nb && off + x.nb <= x.size &&
                               mem.readable(x.addr + uint32_t(off), x.nb)) {
                        decode_attr(at, mem.base + x.addr + off, v);
                    } else
                        r.oobFetches++;
                }
                for (int c = 0; c < 4; c++) {
                    const uint8_t s = at.ds[c];
                    if (dstc[c]) dstc[c][l] = s < 4 ? v[s] : s == 4 ? 0u : s == 5 ? one : 0u;
                }
            }
        }
    };
    // (base/p7) whole-program kernel for this draw: every uniform block it fetches from is readable whole (its loads then
    // need no check) and the draw is split_safe (no stream-out range overlaps another, an attribute buffer or a block it
    // reads: the kernel stores 4 lanes' records before the next lanes' fetches, the engine a chunk's step by step)
    bool whole = false;
    WholeCtx wc;
    if (askWhole) {
        whole = true;
        for (size_t i = 0; i < k.fetches.size(); i++) whole = whole && fetchWhole[i];
        whole = whole && split_safe(k, regs, attrs, attrCount, d);
        r.whole = whole ? 1 : 2;
        if (whole) {
            wc.rows = rows;
            for (size_t i = 0; i < k.fetches.size(); i++) {
                const uint32_t base = regs[kRegVtxUniformBlock0 + k.fetches[i].block * 7];
                const uint32_t size = regs[kRegVtxUniformBlock0 + k.fetches[i].block * 7 + 1] + 1;
                wc.fetchBase[i] = mem.base + base;
                wc.fetchLast[i] = size >= 16 ? size / 16 - 1 : 0;
            }
            for (uint32_t b = 0; b < 4; b++) wc.streamStride[b] = stride[b];
        }
    }

    for (uint64_t first = lo; first < hi; first += L) {
        const uint32_t n = uint32_t(std::min<uint64_t>(L, hi - first));
        for (uint16_t z : zrows) std::fill_n(row(z), L, 0u);
        if (whole) {
            inputs(first, n);
            wc.n = n;
            for (uint32_t b = 0; b < 4; b++) {
                const uint32_t m = cap[b] && first < cap[b] ? uint32_t(std::min<uint64_t>(n, cap[b] - first)) : 0;
                wc.streamRoom[b] = m;
                wc.streamDst[b] = m ? mem.base + dst[b] + first * stride[b] : nullptr;
            }
            aot->whole(wc);
            continue;
        }
        for (const Step& st : steps) {
            if (st.kind == kInputs) {
                inputs(first, n);
            } else if (st.kind == kFetch) {
                const Fetch& f = k.fetches[st.index];
                const uint32_t base = regs[kRegVtxUniformBlock0 + f.block * 7];
                const uint32_t size = regs[kRegVtxUniformBlock0 + f.block * 7 + 1] + 1;
                const uint32_t* src = row(f.srcSlot * 4u + f.srcComp);
                uint32_t vec[4][L];
                const uint32_t last = size >= 16 ? size / 16 - 1 : 0;
                const bool whole = fetchWhole[st.index];
                for (uint32_t l = 0; l < n; l++) {
                    int32_t idx = int32_t(src[l]);
                    if (idx < 0 || uint32_t(idx) > last) {
                        idx = idx < 0 ? 0 : int32_t(last);
                        r.oobFetches++;
                    }
                    const uint64_t at = uint64_t(uint32_t(idx)) * 16;
                    if (whole || (base && size >= 16 && mem.readable(base + uint32_t(at), 16))) {
                        const uint8_t* p = mem.base + base + at;
                        for (int c = 0; c < 4; c++) vec[c][l] = rd32le(p + 4 * c);
                    } else {
                        for (int c = 0; c < 4; c++) vec[c][l] = 0;
                        r.oobFetches++;
                    }
                }
                for (int c = 0; c < 4; c++) {
                    const uint8_t s = f.dstSel[c];
                    if (s == 7) continue;
                    uint32_t* o = row(f.dstSlot * 4u + c);
                    for (uint32_t l = 0; l < n; l++) o[l] = s < 4 ? vec[s][l] : s == 4 ? 0u : 0x3F800000u;
                }
            } else if (st.kind == kGroup && aot) {
                aot->seg[st.index](rows);  // (a whole run of groups, compiled ahead)
            } else if (st.kind == kGroup) {
                const PGroup& g = k.pgroup[st.index];
                if (g.dot4) {
                    const uint32_t* __restrict a0 = row(g.dot[0][0].row);
                    const uint32_t* __restrict a1 = row(g.dot[1][0].row);
                    const uint32_t* __restrict a2 = row(g.dot[2][0].row);
                    const uint32_t* __restrict a3 = row(g.dot[3][0].row);
                    const uint32_t* __restrict b0 = row(g.dot[0][1].row);
                    const uint32_t* __restrict b1 = row(g.dot[1][1].row);
                    const uint32_t* __restrict b2 = row(g.dot[2][1].row);
                    const uint32_t* __restrict b3 = row(g.dot[3][1].row);
                    const uint32_t am0 = g.dot[0][0].am, ax0 = g.dot[0][0].xm, bm0 = g.dot[0][1].am, bx0 = g.dot[0][1].xm;
                    const uint32_t am1 = g.dot[1][0].am, ax1 = g.dot[1][0].xm, bm1 = g.dot[1][1].am, bx1 = g.dot[1][1].xm;
                    const uint32_t am2 = g.dot[2][0].am, ax2 = g.dot[2][0].xm, bm2 = g.dot[2][1].am, bx2 = g.dot[2][1].xm;
                    const uint32_t am3 = g.dot[3][0].am, ax3 = g.dot[3][0].xm, bm3 = g.dot[3][1].am, bx3 = g.dot[3][1].xm;
                    uint32_t* __restrict o = row(g.dotOut);
                    // same order as run_reference: ((p0 + p1) + p2) + p3, each product rounded
                    if (g.dot4Ieee) {
                        YSO_IVDEP for (uint32_t l = 0; l < L; l++) {
                            const float p0 = f32((a0[l] & am0) ^ ax0) * f32((b0[l] & bm0) ^ bx0);
                            const float p1 = f32((a1[l] & am1) ^ ax1) * f32((b1[l] & bm1) ^ bx1);
                            const float p2 = f32((a2[l] & am2) ^ ax2) * f32((b2[l] & bm2) ^ bx2);
                            const float p3 = f32((a3[l] & am3) ^ ax3) * f32((b3[l] & bm3) ^ bx3);
                            o[l] = b32(((p0 + p1) + p2) + p3);
                        }
                    } else {
                        YSO_IVDEP for (uint32_t l = 0; l < L; l++) {
                            const float p0 = mulzv(f32((a0[l] & am0) ^ ax0), f32((b0[l] & bm0) ^ bx0));
                            const float p1 = mulzv(f32((a1[l] & am1) ^ ax1), f32((b1[l] & bm1) ^ bx1));
                            const float p2 = mulzv(f32((a2[l] & am2) ^ ax2), f32((b2[l] & bm2) ^ bx2));
                            const float p3 = mulzv(f32((a3[l] & am3) ^ ax3), f32((b3[l] & bm3) ^ bx3));
                            o[l] = b32(((p0 + p1) + p2) + p3);
                        }
                    }
                }
                for (uint32_t i = 0; i < g.ops; i++) {
                    const PAlu& op = palu[g.firstOp + i];
                    uint32_t* __restrict o = row(op.out);
                    const uint32_t* __restrict pa = row(op.s[0].row);
                    const uint32_t* __restrict pb = row(op.s[1].row);
                    const uint32_t* __restrict pc = row(op.s[2].row);
                    const uint32_t am = op.s[0].am, ax = op.s[0].xm, bm = op.s[1].am, bx = op.s[1].xm, cm = op.s[2].am,
                                   cx = op.s[2].xm;
#define YSO_A ((pa[l] & am) ^ ax)
#define YSO_B ((pb[l] & bm) ^ bx)
#define YSO_C ((pc[l] & cm) ^ cx)
                    switch (op.op) {
                    case kNop: YSO_IVDEP for (uint32_t l = 0; l < L; l++) o[l] = 0; break;
                    case kMov: YSO_IVDEP for (uint32_t l = 0; l < L; l++) o[l] = YSO_A; break;
                    case kAdd: YSO_IVDEP for (uint32_t l = 0; l < L; l++) o[l] = b32(f32(YSO_A) + f32(YSO_B)); break;
                    case kMul: YSO_IVDEP for (uint32_t l = 0; l < L; l++) o[l] = b32(mulzv(f32(YSO_A), f32(YSO_B))); break;
                    case kMulIeee: YSO_IVDEP for (uint32_t l = 0; l < L; l++) o[l] = b32(f32(YSO_A) * f32(YSO_B)); break;
                    case kMax:
                        YSO_IVDEP for (uint32_t l = 0; l < L; l++) {
                            const float a = f32(YSO_A), b = f32(YSO_B);
                            o[l] = b32(a >= b ? a : b);
                        }
                        break;
                    case kMin:
                        YSO_IVDEP for (uint32_t l = 0; l < L; l++) {
                            const float a = f32(YSO_A), b = f32(YSO_B);
                            o[l] = b32(a < b ? a : b);
                        }
                        break;
                    case kMuladd: YSO_IVDEP for (uint32_t l = 0; l < L; l++) o[l] = b32(mulzv(f32(YSO_A), f32(YSO_B)) + f32(YSO_C)); break;
                    case kMuladdIeee: YSO_IVDEP for (uint32_t l = 0; l < L; l++) o[l] = b32(f32(YSO_A) * f32(YSO_B) + f32(YSO_C)); break;
                    case kAddInt: YSO_IVDEP for (uint32_t l = 0; l < L; l++) o[l] = YSO_A + YSO_B; break;
                    case kSubInt: YSO_IVDEP for (uint32_t l = 0; l < L; l++) o[l] = YSO_A - YSO_B; break;
                    case kMulloInt: YSO_IVDEP for (uint32_t l = 0; l < L; l++) o[l] = YSO_A * YSO_B; break;  // (low word)
                    case kCndeInt:
                        YSO_IVDEP for (uint32_t l = 0; l < L; l++) {
                            const uint32_t x = YSO_A, y = YSO_B, z = YSO_C;  // (all loaded: the loop vectorises)
                            o[l] = x == 0 ? y : z;
                        }
                        break;
                    }
#undef YSO_A
#undef YSO_B
#undef YSO_C
                    if (float_op(op.op) && (op.omod || op.clamp)) {
                        const float m = op.omod == 1 ? 2.0f : op.omod == 2 ? 4.0f : op.omod == 3 ? 0.5f : 1.0f;
                        // (as run_reference: the omod multiply only when there is an omod, then the clamp)
                        if (op.omod)
                            YSO_IVDEP for (uint32_t l = 0; l < L; l++) o[l] = b32(f32(o[l]) * m);
                        if (op.clamp)
                            YSO_IVDEP for (uint32_t l = 0; l < L; l++) {
                                const float v = f32(o[l]);
                                o[l] = b32(v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f);
                            }
                    }
                }
                for (uint32_t i = 0; i < g.copies; i++) {
                    uint32_t* __restrict to = row(pcopy[g.firstCopy + i].to);
                    const uint32_t* __restrict from = row(pcopy[g.firstCopy + i].from);
                    YSO_IVDEP for (uint32_t l = 0; l < L; l++) to[l] = from[l];
                }
            } else {  // kStream
                const Stream& s = k.streams[st.index];
                const uint32_t b = s.buffer;
                if (!cap[b] || first >= cap[b]) continue;
                const uint32_t m = uint32_t(std::min<uint64_t>(n, cap[b] - first));
                for (uint32_t c = 0; c < s.comps; c++) {
                    if (!(s.compMask >> c & 1)) continue;
                    const uint64_t at = uint64_t(s.arrayBase + c) * 4;
                    if (at + 4 > stride[b]) continue;
                    const uint32_t* v = row(s.srcSlot * 4u + c);
                    uint8_t* q = mem.base + dst[b] + first * stride[b] + at;
                    for (uint32_t l = 0; l < m; l++) memcpy(q + size_t(l) * stride[b], &v[l], 4);
                }
            }
        }
    }
    r.oobFetches += wc.oob;
    for (uint32_t b = 0; b < 4; b++) {
        if (!cap[b]) continue;
        r.written[b] = cap[b];
        r.bytes[b] = cap[b] * stride[b];
        r.addr[b] = dst[b];
    }
    if (res) *res = r;
    return 1;
}

bool run_fast(const Kernel& k, uint32_t* regs, const Attr* attrs, uint32_t attrCount, const Memory& mem, const Draw& d,
              Result* res, std::string* why) {
    Result r;
    const int got = run_fast_part(k, regs, attrs, attrCount, mem, d, 0, vertex_total(d), &r, why);
    if (got < 0) return run_reference(k, regs, attrs, attrCount, mem, d, res, why);
    if (!got) return false;
    finish(k, regs, r);
    if (res) *res = r;
    return true;
}
}  // namespace

uint64_t vertex_total(const Draw& d) { return uint64_t(d.count) * std::max<uint32_t>(d.instances, 1); }

bool run_part(const Kernel& k, const uint32_t* regs, const Attr* attrs, uint32_t attrCount, const Memory& mem,
              const Draw& d, uint64_t lo, uint64_t hi, Result* res, std::string* why) {
    return run_fast_part(k, regs, attrs, attrCount, mem, d, lo, hi, res, why) == 1;
}

bool split_safe(const Kernel& k, const uint32_t* regs, const Attr* attrs, uint32_t attrCount, const Draw& d) {
    struct R { uint64_t lo, hi; };
    R out[4];
    uint32_t nout = 0;
    const uint64_t total = vertex_total(d);
    const uint32_t enabled = regs[0xA2C8];
    for (uint32_t b = 0; b < 4; b++) {
        if (!(k.writeMask >> b & 1) || !(enabled >> b & 1)) continue;
        const uint64_t stride = uint64_t(regs[kRegStrmoutStride0 + 4 * b]) * 4;
        const uint64_t size = uint64_t(regs[kRegStrmoutSize0 + 4 * b]) * 4, offset = regs[kRegStrmoutOffset0 + 4 * b];
        const uint64_t base = uint64_t(regs[kRegStrmoutBase0 + 4 * b]) << 8;
        if (!stride || !base || offset >= size) continue;
        const uint64_t cap = std::min<uint64_t>((size - offset) / stride, total);
        if (cap) out[nout++] = {base + offset, base + offset + cap * stride};
    }
    auto hits = [&](uint64_t lo, uint64_t hi) {
        for (uint32_t i = 0; i < nout; i++)
            if (lo < out[i].hi && out[i].lo < hi) return true;
        return false;
    };
    for (uint32_t i = 0; i < nout; i++)
        for (uint32_t j = i + 1; j < nout; j++)
            if (out[i].lo < out[j].hi && out[j].lo < out[i].hi) return false;
    for (uint32_t i = 0; i < attrCount; i++) {
        if (attrs[i].buffer >= 16) continue;
        const uint32_t* q = regs + kRegVtxAttribBlock0 + attrs[i].buffer * 7;
        if (q[0] && hits(q[0], uint64_t(q[0]) + q[1] + 1)) return false;
    }
    uint32_t blocks = 0;  // uniform blocks the kernel reads (kcache constants, VFETCH)
    for (const ConstRef& c : k.consts)
        if (c.kind == kKcache) blocks |= 1u << c.block;
    for (const Fetch& f : k.fetches) blocks |= 1u << f.block;
    for (uint32_t b = 0; b < 16; b++) {
        if (!(blocks >> b & 1)) continue;
        const uint32_t base = regs[kRegVtxUniformBlock0 + b * 7];
        if (base && hits(base, uint64_t(base) + regs[kRegVtxUniformBlock0 + b * 7 + 1] + 1)) return false;
    }
    return true;
}

void finish(const Kernel& k, uint32_t* regs, const Result& r) {
    (void)k;
    for (uint32_t b = 0; b < 4; b++) regs[kRegStrmoutOffset0 + 4 * b] += r.bytes[b];
}

bool run(const Kernel& k, uint32_t* regs, const Attr* attrs, uint32_t attrCount, const Memory& mem, const Draw& d,
         Result* res, std::string* why, Engine engine) {
    if (engine == Engine::kReference) return run_reference(k, regs, attrs, attrCount, mem, d, res, why);
    if (engine == Engine::kFast) return run_fast(k, regs, attrs, attrCount, mem, d, res, why);
    // kVerify: fast first into the real buffers, keep its bytes, put the old bytes back, then the reference
    uint32_t span[4] = {}, at[4] = {}, off0[4];
    for (uint32_t b = 0; b < 4; b++) off0[b] = regs[kRegStrmoutOffset0 + 4 * b];
    {
        // the range either engine may write: base + offset .. base + size (checked readable by the engines)
        const uint32_t enabled = regs[0xA2C8];
        for (uint32_t b = 0; b < 4; b++) {
            if (!(k.writeMask >> b & 1) || !(enabled >> b & 1)) continue;
            const uint64_t size = uint64_t(regs[kRegStrmoutSize0 + 4 * b]) * 4, offset = regs[kRegStrmoutOffset0 + 4 * b];
            const uint32_t base = regs[kRegStrmoutBase0 + 4 * b] << 8;
            if (!base || offset >= size || size - offset > (64u << 20)) continue;
            at[b] = base + uint32_t(offset);
            span[b] = uint32_t(size - offset);
            if (!mem.readable(at[b], span[b])) span[b] = 0;
        }
    }
    std::vector<uint8_t> before[4], fast[4];
    for (uint32_t b = 0; b < 4; b++)
        if (span[b]) before[b].assign(mem.base + at[b], mem.base + at[b] + span[b]);
    Result rf, rr;
    std::string wf, wr;
    const bool okf = run_fast(k, regs, attrs, attrCount, mem, d, &rf, &wf);
    uint32_t offF[4];
    for (uint32_t b = 0; b < 4; b++) {
        offF[b] = regs[kRegStrmoutOffset0 + 4 * b];
        regs[kRegStrmoutOffset0 + 4 * b] = off0[b];
        if (span[b]) {
            fast[b].assign(mem.base + at[b], mem.base + at[b] + span[b]);
            memcpy(mem.base + at[b], before[b].data(), span[b]);
        }
    }
    const bool okr = run_reference(k, regs, attrs, attrCount, mem, d, &rr, &wr);
    uint32_t diffs = okf != okr;
    for (uint32_t b = 0; b < 4; b++) {
        diffs += offF[b] != regs[kRegStrmoutOffset0 + 4 * b];
        diffs += rf.written[b] != rr.written[b] || rf.bytes[b] != rr.bytes[b] || rf.addr[b] != rr.addr[b];
        for (uint32_t i = 0; i + 4 <= span[b]; i += 4) diffs += memcmp(fast[b].data() + i, mem.base + at[b] + i, 4) != 0;
    }
    diffs += rf.vertices != rr.vertices || rf.oobFetches != rr.oobFetches;
    rr.verifyDiffs = diffs;
    rr.whole = rf.whole;  // (base/p7: the fast side's path, for the counters)
    if (res) *res = rr;
    if (why) *why = wr;
    return okr;
}


// ---------------------------------------------------------------- compiled-ahead kernels
int parse_aot(const char* v) {
    if (!v || !*v || *v == '0') return 0;
    return *v == '2' ? 2 : 1;
}

uint64_t kernel_hash(const Kernel& k) {
    // (2: the generator's version; bump it when emit_kernel changes, so an older local file never attaches)
    // (3, base/p7: the table entries carry the whole-program function)
    std::vector<uint32_t> w = {3u /* layout of this list + generator version */, k.slots, k.writeMask, uint32_t(k.hasInputs)};
    for (uint32_t i = 0; i < k.slots; i++) w.push_back(k.slotGpr[i]);
    for (const Step& st : k.steps) w.insert(w.end(), {uint32_t(st.kind), st.index});
    for (const AluOp& op : k.ops) {
        w.insert(w.end(), {op.op, op.unit, op.dstSlot, op.dstComp, op.write, op.clamp, op.omod});
        for (const Operand& o : op.s) w.insert(w.end(), {o.kind, o.slot, o.comp, o.neg, o.abs, o.cidx});
    }
    for (const Group& g : k.groups) w.insert(w.end(), {g.first, g.count, uint32_t(g.dot4)});
    for (const Fetch& f : k.fetches)
        w.insert(w.end(), {f.srcSlot, f.srcComp, f.dstSlot, f.block, f.dstSel[0], f.dstSel[1], f.dstSel[2], f.dstSel[3]});
    for (const Stream& sm : k.streams) w.insert(w.end(), {sm.buffer, sm.srcSlot, sm.compMask, sm.comps, sm.arrayBase});
    for (const ConstRef& c : k.consts) w.insert(w.end(), {c.kind, c.block, c.comp, c.value});
    return fnv(w.data(), w.size() * 4);
}

bool has_aot(const Kernel& k) { return k.aot != nullptr; }

int parse_whole(const char* v) {
    if (!v || !*v || *v == '0') return 0;
    return *v == '2' ? 2 : 1;
}
bool set_whole(Kernel& k, bool on) {
    k.useWhole = on && k.aot && k.aot->whole;
    return k.useWhole || !on;
}
bool has_whole(const Kernel& k) { return k.aot && k.aot->whole; }

bool attach_aot(Kernel& k, const AotKernel* table, size_t count) {
    if (!table) table = aot_table(&count);
    if (!table) return false;
    const uint64_t h = kernel_hash(k);
    for (size_t i = 0; i < count; i++) {
        const AotKernel& a = table[i];
        if (a.hash != h) continue;
        if (a.lanes != kLanes || a.rows != k.rows || a.constBase != k.constBase || a.consts != k.consts.size() ||
            a.segments != k.segments || (a.segments && !a.seg))
            return false;  // (generated from another plan layout: never mixed)
        k.aot = &a;
        return true;
    }
    return false;
}

namespace {
// the register rows a step reads
void step_reads(const Kernel& k, const Step& st, std::vector<uint8_t>& out) {
    if (st.kind == kFetch) {
        const Fetch& f = k.fetches[st.index];
        out[f.srcSlot * 4u + f.srcComp] = 1;
    } else if (st.kind == kStream) {
        const Stream& sm = k.streams[st.index];
        for (uint32_t c = 0; c < sm.comps; c++)
            if (sm.compMask >> c & 1) out[sm.srcSlot * 4u + c] = 1;
    } else if (st.kind == kGroup) {
        const Group& g = k.groups[st.index];
        for (uint32_t i = 0; i < g.count; i++) {
            const AluOp& op = k.ops[g.first + i];
            for (int q = 0; q < source_count(op.op); q++)
                if (op.s[q].kind == kGpr) out[op.s[q].slot * 4u + op.s[q].comp] = 1;
        }
    }
}

std::string hex64(uint64_t h) {
    char t[24];
    snprintf(t, sizeof t, "%016llx", (unsigned long long)h);
    return t;
}

// The text of a run of steps with the registers in locals (yso_v, 4 lanes): `cur` names the local holding each register
// row ("": not read or written yet: loaded from the row at its first read), pv the previous group's unit results.
struct Emit {
    const Kernel& k;
    std::vector<std::string> cur;
    std::vector<uint8_t> written, constUsed;
    std::string pv[5], body;
    bool ok = true;
    Emit(const Kernel& kk, uint32_t NR) : k(kk), cur(NR), written(NR, 0), constUsed(kk.consts.size(), 0) {}
    static std::string u(uint64_t v) { return std::to_string(v); }
    std::string reg(uint32_t r) {
        if (cur[r].empty()) {
            cur[r] = "i" + u(r);
            body += "        const yso_v i" + u(r) + " = yso_ld(R + " + u(r * kLanes) + " + l);\n";
        }
        return cur[r];
    }
    std::string src(const Operand& o) {
        std::string v;
        if (o.kind == kGpr) {
            v = reg(o.slot * 4u + o.comp);
        } else if (o.kind == kPv || o.kind == kPs) {
            v = pv[o.kind == kPs ? 4 : o.comp];
            if (v.empty()) ok = false;  // (PV / PS across a segment start: the compiler refuses those)
        } else {
            constUsed[o.cidx] = 1;
            v = "c" + u(o.cidx);
        }
        if (o.abs) v = "yso_abs(" + v + ")";
        if (o.neg) v = "yso_neg(" + v + ")";
        return v;
    }
    // one ALU group; false + why on a refusal
    bool group(uint32_t gi, std::string* why) {
        const Group& g = k.groups[gi];
        std::string e[5][3];
        for (uint32_t x = 0; x < g.count; x++) {
            const AluOp& op = k.ops[g.first + x];
            for (int q = 0; q < source_count(op.op); q++) e[x][q] = src(op.s[q]);
        }
        if (!ok) {
            if (why) *why = "PV / PS read at a segment start";
            return false;
        }
        const std::string gn = u(gi);
        if (g.dot4) {
            int at[4] = {-1, -1, -1, -1};
            for (uint32_t x = 0; x < g.count; x++)
                if (k.ops[g.first + x].unit < 4) at[k.ops[g.first + x].unit] = int(x);
            const char* mul = k.ops[g.first + uint32_t(at[0])].op == kDot4Ieee ? "yso_mul" : "yso_mulz";
            auto p = [&](int unit) { return std::string(mul) + "(" + e[at[unit]][0] + ", " + e[at[unit]][1] + ")"; };
            body += "        const yso_v d" + gn + " = yso_add(yso_add(yso_add(" + p(0) + ", " + p(1) + "), " + p(2) +
                    "), " + p(3) + ");\n";
        }
        std::string t[5], npv[5];
        for (uint32_t x = 0; x < g.count; x++) {
            const AluOp& op = k.ops[g.first + x];
            const std::string a = e[x][0], b = e[x][1], c = e[x][2];
            std::string v;
            switch (op.op) {
            case kDot4: case kDot4Ieee: v = "d" + gn; break;
            case kNop: v = "yso_dup(0u)"; break;
            case kMov: v = a; break;
            case kAdd: v = "yso_add(" + a + ", " + b + ")"; break;
            case kMul: v = "yso_mulz(" + a + ", " + b + ")"; break;
            case kMulIeee: v = "yso_mul(" + a + ", " + b + ")"; break;
            case kMax: v = "yso_max(" + a + ", " + b + ")"; break;
            case kMin: v = "yso_min(" + a + ", " + b + ")"; break;
            case kMuladd: v = "yso_add(yso_mulz(" + a + ", " + b + "), " + c + ")"; break;
            case kMuladdIeee: v = "yso_add(yso_mul(" + a + ", " + b + "), " + c + ")"; break;
            case kAddInt: v = "yso_iadd(" + a + ", " + b + ")"; break;
            case kSubInt: v = "yso_isub(" + a + ", " + b + ")"; break;
            case kMulloInt: v = "yso_imul(" + a + ", " + b + ")"; break;
            case kCndeInt: v = "yso_cnde(" + a + ", " + b + ", " + c + ")"; break;
            default:
                if (why) *why = "instruction without a generator";
                return false;
            }
            if (float_op(op.op) && op.omod) v = "yso_omod" + u(op.omod) + "(" + v + ")";
            if (float_op(op.op) && op.clamp) v = "yso_clamp(" + v + ")";
            t[x] = "t" + gn + "_" + u(op.unit);
            body += "        [[maybe_unused]] const yso_v " + t[x] + " = " + v + ";\n";
            npv[op.unit] = t[x];
        }
        // reads before writes: every source above was resolved before these renames; a later writer of the same
        // register wins (the reference's write-back order)
        for (uint32_t x = 0; x < g.count; x++) {
            const AluOp& op = k.ops[g.first + x];
            if (!op.write) continue;
            const uint32_t r = op.dstSlot * 4u + op.dstComp;
            cur[r] = t[x];
            written[r] = 1;
        }
        for (int q = 0; q < 5; q++) pv[q] = npv[q];
        return true;
    }
    // the used constants, loaded from the rows the engine broadcast (never a literal the compiler could fold)
    std::string consts() const {
        std::string out;
        for (size_t c = 0; c < k.consts.size(); c++)
            if (constUsed[c]) out += "    const yso_v c" + u(c) + " = yso_dup(R[" + u((k.constBase + c) * kLanes) + "]);\n";
        return out;
    }
};

// one kernel's segment functions (yso_<hash>_s<n>) and its segment table (yso_<hash>_seg)
bool emit_kernel(const Kernel& k, const std::string& pre, std::string& code, std::string* why) {
    const uint32_t S = std::max<uint32_t>(k.slots, 1), NR = S * 4;
    auto u = [](uint64_t v) { return std::to_string(v); };
    std::string out;
    uint32_t seg = 0;
    for (size_t i = 0; i < k.steps.size();) {
        if (k.steps[i].kind != kGroup) {
            i++;
            continue;
        }
        size_t j = i;
        while (j < k.steps.size() && k.steps[j].kind == kGroup) j++;
        std::vector<uint8_t> after(NR, 0);
        for (size_t q = j; q < k.steps.size(); q++) step_reads(k, k.steps[q], after);
        Emit em(k, NR);
        for (size_t gs = i; gs < j; gs++)
            if (!em.group(k.steps[gs].index, why)) return false;
        for (uint32_t r = 0; r < NR; r++)
            if (em.written[r] && after[r]) em.body += "        yso_st(R + " + u(r * kLanes) + " + l, " + em.cur[r] + ");\n";
        out += "static void " + pre + "_s" + u(seg) + "(uint32_t* __restrict R) {\n    (void)R;\n";
        out += em.consts();
        out += "    for (uint32_t l = 0; l < " + u(kLanes) + "; l += 4) {\n" + em.body + "    }\n}\n";
        seg++;
        i = j;
    }
    if (seg != k.segments) {
        if (why) *why = "segment count";
        return false;
    }
    if (seg) {
        out += "const yexp_so::AotSegment " + pre + "_seg[] = {";
        for (uint32_t q = 0; q < seg; q++) out += (q ? ", " : "") + pre + "_s" + u(q);
        out += "};\n";
    }
    code += out;
    return true;
}

// (base/p7) the whole-program function yso_<hash>_w (yexp_so::WholeCtx): every step after the inputs (the engine's) in
// order, for one chunk, 4 lanes at a time, the values in locals throughout. False + why: not generated (the kernel's
// segments are unaffected).
bool emit_whole(const Kernel& k, const std::string& pre, std::string& code, std::string* why) {
    auto fail = [&](const char* t) {
        if (why) *why = t;
        return false;
    };
    if (k.steps.empty() || k.steps[0].kind != kInputs) return fail("CALL_FS not the first step");
    if (k.fetches.size() > 16) return fail("more than 16 fetches");
    const uint32_t S = std::max<uint32_t>(k.slots, 1), NR = S * 4;
    auto u = [](uint64_t v) { return std::to_string(v); };
    Emit em(k, NR);
    for (size_t i = 1; i < k.steps.size(); i++) {
        const Step& st = k.steps[i];
        if (st.kind == kInputs) return fail("a second CALL_FS");
        if (st.kind == kGroup) {
            if (!em.group(st.index, why)) return false;
        } else if (st.kind == kFetch) {
            const Fetch& f = k.fetches[st.index];
            const std::string idx = em.reg(f.srcSlot * 4u + f.srcComp);  // (read before the writes below)
            const std::string fn = "f" + u(st.index);
            em.body += "        yso_v " + fn + "[4];\n        yso_fetch(c.fetchBase[" + u(st.index) + "], c.fetchLast[" +
                       u(st.index) + "], " + idx + ", valid, oob, " + fn + ");\n";
            for (uint32_t cc = 0; cc < 4; cc++) {
                const uint8_t sel = f.dstSel[cc];
                if (sel == 7) continue;
                const uint32_t r = f.dstSlot * 4u + cc;
                const std::string v = fn + "_" + u(cc);
                em.body += "        [[maybe_unused]] const yso_v " + v + " = " +
                           (sel < 4 ? fn + "[" + u(sel) + "]" : sel == 4 ? std::string("yso_dup(0u)") : std::string("yso_one()")) + ";\n";
                em.cur[r] = v;
                em.written[r] = 1;
            }
        } else {  // kStream
            const Stream& sm = k.streams[st.index];
            for (uint32_t cc = 0; cc < sm.comps; cc++) {
                if (!(sm.compMask >> cc & 1)) continue;
                const std::string v = em.reg(sm.srcSlot * 4u + cc);
                em.body += "        yso_stream(c.streamDst[" + u(sm.buffer) + "], " + u((uint64_t(sm.arrayBase) + cc) * 4) +
                           "ull, c.streamStride[" + u(sm.buffer) + "], c.streamRoom[" + u(sm.buffer) + "], l, " + v + ");\n";
            }
        }
    }
    std::string out = "static void " + pre + "_w(yexp_so::WholeCtx& c) {\n    uint32_t* __restrict R = c.rows;\n    (void)R;\n";
    out += em.consts();
    out += "    uint32_t oob = 0;\n    for (uint32_t l = 0; l < " + u(kLanes) +
           "; l += 4) {\n        [[maybe_unused]] const uint32_t valid = c.n > l ? c.n - l : 0;\n" + em.body +
           "    }\n    c.oob += oob;\n}\n";
    code += out;
    return true;
}
}  // namespace

std::string emit_aot_file(const std::vector<const Kernel*>& kernels, std::string* skipped) {
    std::string out =
        "// Generated by tools/swhdbase/gen_so_aot (yexp_so::emit_aot_file). Game-derived: keep it out of the repository.\n"
        "// Build with -O3 -ffp-contract=off (CMakeLists.txt sets both for local/so_aot).\n"
        "#include \"yexp_so_aot_rt.h\"\n\nnamespace {\nusing namespace yexp_so_aot;\n";
    std::vector<uint64_t> done;
    std::string table;
    for (const Kernel* kp : kernels) {
        if (!kp) continue;
        const uint64_t h = kernel_hash(*kp);
        if (std::find(done.begin(), done.end(), h) != done.end()) continue;
        done.push_back(h);
        const std::string pre = "yso_" + hex64(h);
        std::string code, why;
        if (!emit_kernel(*kp, pre, code, &why)) {
            if (skipped) *skipped += hex64(h) + ": " + why + "\n";
            continue;
        }
        std::string wcode, wwhy;
        const bool whole = emit_whole(*kp, pre, wcode, &wwhy);
        if (!whole && skipped) *skipped += hex64(h) + ": no whole-program kernel: " + wwhy + "\n";
        out += "\n// kernel " + hex64(h) + "\n" + code + wcode;
        char t[320];
        snprintf(t, sizeof t, "        {0x%sull, %u, %u, %u, %zu, %u, %s, %s},\n", hex64(h).c_str(), kLanes, kp->rows,
                 kp->constBase, kp->consts.size(), kp->segments, kp->segments ? (pre + "_seg").c_str() : "nullptr",
                 whole ? (pre + "_w").c_str() : "nullptr");
        table += t;
    }
    out += "}  // namespace\n\nnamespace yexp_so {\nconst AotKernel* aot_table(size_t* count) {\n";
    if (table.empty()) out += "    *count = 0;\n    return nullptr;\n";
    else
        out += "    static const AotKernel t[] = {\n" + table + "    };\n    *count = sizeof t / sizeof t[0];\n    return t;\n";
    out += "}\n}  // namespace yexp_so\n";
    return out;
}


// ---------------------------------------------------------------- output reuse: a draw's dependencies
bool draw_deps(const Kernel& k, const uint32_t* regs, const Attr* attrs, uint32_t attrCount, const Memory& mem,
               const Draw& d, Deps* out, uint32_t maxRange) {
    Deps dp;
    const uint64_t total = vertex_total(d);
    if (total == 0 || total > (1u << 24)) return false;
    auto add_in = [&](uint64_t a, uint64_t n) {
        if (!n) return true;
        if (n > maxRange || a + n > 0xFFFFFFFFull || !mem.readable(uint32_t(a), uint32_t(n))) return false;
        const Range r{uint32_t(a), uint32_t(n)};
        if (std::find(dp.in.begin(), dp.in.end(), r) == dp.in.end()) dp.in.push_back(r);
        return true;
    };
    dp.sig.insert(dp.sig.end(), {d.count, d.instances, d.baseVertex, attrCount, regs[0xA2C8]});
    for (uint32_t s = 0; s < 32; s++) dp.sig.push_back(regs[kRegVtxSemantic0 + s]);
    // outputs (as run: room per enabled buffer the kernel writes)
    const uint32_t enabled = regs[0xA2C8];
    for (uint32_t b = 0; b < 4; b++) {
        if (!(k.writeMask >> b & 1)) continue;
        for (uint32_t r : {kRegStrmoutStride0, kRegStrmoutSize0, kRegStrmoutBase0, kRegStrmoutOffset0})
            dp.sig.push_back(regs[r + 4 * b]);
        if (!(enabled >> b & 1)) continue;
        const uint64_t stride = uint64_t(regs[kRegStrmoutStride0 + 4 * b]) * 4;
        const uint64_t size = uint64_t(regs[kRegStrmoutSize0 + 4 * b]) * 4, offset = regs[kRegStrmoutOffset0 + 4 * b];
        const uint64_t base = uint64_t(regs[kRegStrmoutBase0 + 4 * b]) << 8;
        if (!stride || !base || offset >= size) continue;
        const uint64_t cap = std::min<uint64_t>((size - offset) / stride, total);
        if (!cap) continue;
        if (cap * stride > maxRange || base + offset + cap * stride > 0xFFFFFFFFull ||
            !mem.readable(uint32_t(base + offset), uint32_t(cap * stride)))
            return false;
        dp.out.push_back({uint32_t(base + offset), uint32_t(cap * stride)});
    }
    // attributes: the element range each one can read, clipped to its buffer (past the size it reads 0)
    for (uint32_t i = 0; i < attrCount; i++) {
        const Attr& at = attrs[i];
        dp.sig.insert(dp.sig.end(), {at.buffer, at.semantic, at.format, at.nfa, at.isSigned, at.endian, at.ds[0], at.ds[1],
                                     at.ds[2], at.ds[3], at.perInstance, at.divisor, at.offset});
        if (at.buffer >= 16) continue;
        const uint32_t* q = regs + kRegVtxAttribBlock0 + at.buffer * 7;
        dp.sig.insert(dp.sig.end(), {q[0], q[1], q[2]});
        const uint64_t addr = q[0], size = uint64_t(q[1]) + 1, stride = (q[2] >> 11) & 0xFFFF, nb = fmt_bytes(at.format);
        if (!addr || !nb) continue;
        uint64_t lo, hi;
        if (at.perInstance) {
            lo = 0;
            hi = (std::max<uint32_t>(d.instances, 1) - 1) / std::max<uint32_t>(at.divisor, 1);
        } else {
            lo = d.baseVertex;
            hi = uint64_t(d.baseVertex) + d.count - 1;
        }
        // (vertex ids are 32-bit: baseVertex + i % count wraps exactly as run computes it; a wrapping draw is not described)
        if (hi > 0xFFFFFFFFull) return false;
        const uint64_t first = lo * stride + at.offset, end = std::min<uint64_t>(hi * stride + at.offset + nb, size);
        if (first < end && !add_in(addr + first, end - first)) return false;
    }
    // uniform blocks read (kcache constants, VFETCH): the whole block
    uint32_t blocks = 0;
    for (const ConstRef& c : k.consts) {
        if (c.kind == kKcache) blocks |= 1u << c.block;
        if (c.kind == kCfile) dp.sig.push_back(regs[c.value]);
    }
    for (const Fetch& f : k.fetches) blocks |= 1u << f.block;
    for (uint32_t b = 0; b < 16; b++) {
        if (!(blocks >> b & 1)) continue;
        const uint32_t base = regs[kRegVtxUniformBlock0 + b * 7], size = regs[kRegVtxUniformBlock0 + b * 7 + 1];
        dp.sig.insert(dp.sig.end(), {base, size});
        if (base && !add_in(base, uint64_t(size) + 1)) return false;
    }
    // an output that overlaps an input or another output: the run reads what it writes (always run)
    for (size_t i = 0; i < dp.out.size(); i++) {
        const uint64_t lo = dp.out[i].addr, hi = lo + dp.out[i].size;
        for (const Range& r : dp.in)
            if (lo < uint64_t(r.addr) + r.size && r.addr < hi) return false;
        for (size_t j = i + 1; j < dp.out.size(); j++)
            if (lo < uint64_t(dp.out[j].addr) + dp.out[j].size && dp.out[j].addr < hi) return false;
    }
    if (out) *out = std::move(dp);
    return true;
}

}  // namespace yexp_so
