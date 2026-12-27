#include "runtime/rewrites.h"

#include "runtime/ppc_semantics.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace nwii::runtime::rewrites {
namespace {
// ---- patterns ----------------------------------------------------------------
// Instruction words of the library functions (no relocations inside, except
// the plane function's three rodata constants: lis/lfs pairs, low 16 bits
// masked). Loads/stores, registers and branch offsets are all compared.
constexpr uint32_t kCrc16Words[24] = {
    0x39400000, 0x7C0A2840, 0x4C800020, 0x39800000, 0x54690421, 0x41820020, 0x546B083C,
    0x398C0001, 0x69631021, 0x2C0C0008, 0x5463043E, 0x4180FFE4, 0x48000014, 0x398C0001,
    0x2C0C0008, 0x54630C3C, 0x4180FFD0, 0x88040000, 0x394A0001, 0x38840001, 0x7C0A2840,
    0x7C630278, 0x4180FFB4, 0x4E800020,
};
constexpr uint32_t kAabbWords[64] = {
    0x9421FFE0, 0x81440000, 0x80C40004, 0x91410014, 0x80E40008, 0x90C10018, 0x90E10010,
    0x91410008, 0x90E1001C, 0x2C050000, 0x90C1000C, 0x4081009C, 0x7CA903A6, 0x3924FFF4,
    0xC1210014, 0xC509000C, 0xC1410008, 0xEC094028, 0xED8A4028, 0xFCE04A2E, 0xFD2C42AE,
    0xFD003818, 0xC1610018, 0xFC004818, 0xD1010014, 0xD0010008, 0xC1490004, 0xC181000C,
    0xECEB5028, 0xEC0C5028, 0xFD075AAE, 0xFD60532E, 0xFD804018, 0xC1A1001C, 0xFD005818,
    0xD1810018, 0xC1810010, 0xD101000C, 0xC1290008, 0xFD606890, 0xEC0C4828, 0xECED4828,
    0xFDA04890, 0xFD275A6E, 0xFD606B2E, 0xFD404818, 0xFD005818, 0xD141001C, 0xD1010010,
    0x4200FF74, 0x81410010, 0x80E10014, 0x8121000C, 0x90E30000, 0x91230010, 0x8001001C,
    0x81010018, 0x90030008, 0x91030004, 0x81010008, 0x91430014, 0x9103000C, 0x38210020,
    0x4E800020,
};
constexpr uint32_t kSphereWords[31] = {
    0x7C6C1B78, 0x39600000, 0x812C0078, 0x38600001, 0x7C0B4800, 0x4C800020, 0x390C0018,
    0xE1A80000, 0xE0040000, 0x118D0032, 0xC0040008, 0x11AC6314, 0xC1880008, 0xEDAC683A,
    0xC008000C, 0xEDAD002A, 0xC004000C, 0xFC0D0000, 0x4081000C, 0x3860FFFF, 0x4E800020,
    0xFC000050, 0xFC0D0000, 0x800C0078, 0x41800008, 0x38600000, 0x396B0001, 0x7C0B0000,
    0x39080010, 0x4180FFA8, 0x4E800020,
};
constexpr uint32_t kPlaneWords[76] = {
    0x9421FFC8, 0xE1450000, 0xE0040000, 0xC0E60008, 0x112A0028, 0xC1040008, 0xE1A60000,
    0xF1210020, 0x118D0028, 0xC1650008, 0xECC74028, 0xC0010024, 0xECAB4028, 0xF1810014,
    0xC1610014, 0xEDA60032, 0xC1810018, 0xED0B0172, 0xC1410020, 0xECEC6978, 0xED2642B8,
    0xD0E10008, 0x81610008, 0xED4C02B2, 0xD121000C, 0x8001000C, 0x9161002C, 0xED6B5038,
    0x90010030, 0xE121002C, 0xD1610010, 0x80010010, 0x11490272, 0x3D401028, 0x90010034,
    0xC1010034, 0x116A5294, 0xC18AC8A0, 0xEDA85A3A, 0xD0A10028, 0xFC0D6000, 0xD0C1001C,
    0x4181002C, 0xE1430000, 0xE1840000, 0x112A0332, 0xC1630008, 0x11A94A54, 0xC0040008,
    0xED6B683A, 0xFD405850, 0xD143000C, 0x48000058, 0xFCE06834, 0x3D601028, 0xC00BCA90,
    0xFD603818, 0xED400372, 0x3D001028, 0xED8A02F2, 0xC1A8CA8C, 0xEC0C6AFC, 0xED6B0032,
    0x10E902D8, 0xED6802F2, 0xF0E30000, 0xD1630008, 0xE1840000, 0x11270332, 0x11A94A54,
    0xC0040008, 0xED6B683A, 0xFD405850, 0xD143000C, 0x38210038, 0x4E800020,
};
// The plane function's constant pairs: word index of the lis and of its lfs.
constexpr uint32_t kPlaneConst[3][2] = {{33, 37}, {54, 55}, {58, 60}};

// NW4F g3d ResDicPatricia::Find (56 words; `bl helper` at word 14) and its
// bit-test helper (10 words), and the two C-string wrappers (29 words each;
// `bl Find` at word 12 / 10). A `bl` is compared by opcode/AA/LK and its
// target by the callee's own pattern, so a re-linked copy matches anywhere.
constexpr uint32_t kResDicFindWords[56] = {
    0x7C0802A6, 0x90010004, 0x9421FFF8, 0xA183000C, 0x7C872378, 0x38C30008, 0x80030008,
    0x55892036, 0x7CA42B78, 0x7CA6482E, 0x7C002840, 0x7D664A14, 0x4081004C, 0x7CE33B78,
    0x48000001, 0x2C030000, 0x810B0000, 0x41820020, 0xA18B0006, 0x55802036, 0x7CA6002E,
    0x7C082840, 0x7D660214, 0x4181FFD8, 0x4800001C, 0xA18B0004, 0x55802036, 0x7CA6002E,
    0x7C082840, 0x7D660214, 0x4181FFBC, 0x800B0008, 0x2C000000, 0x38CB0008, 0x41820040,
    0x7D460214, 0x800AFFFC, 0x7C002040, 0x392AFFFC, 0x4082002C, 0x38E7FFFF, 0x39890003,
    0x8D0C0001, 0x8D270001, 0x7C084840, 0x4082000C, 0x28080000, 0x4082FFEC, 0x7D494051,
    0x41820008, 0x39600000, 0x8001000C, 0x7C0803A6, 0x38210008, 0x7D635B78, 0x4E800020,
};
constexpr uint32_t kResDicHelperWords[10] = {
    0x54A8E8FE, 0x54AA077E, 0x7C6C1B78, 0x7C082040, 0x38600000,
    0x4C800020, 0x7C0C40AE, 0x7C095630, 0x552307FE, 0x4E800020,
};
constexpr uint32_t kResDicIndexWords[29] = {
    0x7C0802A6, 0x9421FFF0, 0x93E1000C, 0x7C7F1B79, 0x90010014, 0x41820048, 0x3984FFFF, 0x8C0C0001,
    0x2C000000, 0x4082FFF8, 0x7CA46050, 0x7FE3FB78, 0x48000001, 0x2C030000, 0x41820024, 0x80010014,
    0x395F0018, 0x7C0803A6, 0x7D6A1850, 0x83E1000C, 0x7D632670, 0x38210010, 0x4E800020, 0x80010014,
    0x83E1000C, 0x7C0803A6, 0x38210010, 0x3860FFFF, 0x4E800020,
};
constexpr uint32_t kResDicDataWords[29] = {
    0x7C0802A6, 0x90010004, 0x2C030000, 0x9421FFF8, 0x41820050, 0x3984FFFF, 0x8D6C0001, 0x2C0B0000,
    0x4082FFF8, 0x7CA46050, 0x48000001, 0x2C030000, 0x41820030, 0x8183000C, 0x38000000, 0x2C0C0000,
    0x3943000C, 0x41820008, 0x7C0A6214, 0x7C030378, 0x8001000C, 0x7C0803A6, 0x38210008, 0x4E800020,
    0x8001000C, 0x7C0803A6, 0x38210008, 0x38600000, 0x4E800020,
};
constexpr uint32_t kResDicFindBl = 14;   // word index of Find's `bl helper`
constexpr uint32_t kResDicIndexBl = 12;  // FindIndex's `bl Find`
constexpr uint32_t kResDicDataBl = 10;   // FindData's `bl Find`

constexpr Info kInfo[kCount] = {
    {Id::crc16_ccitt, "crc16_ccitt", 0x0C, 24},
    {Id::g3d_aabb_points, "g3d_aabb_points", 0x38, 64},
    {Id::g3d_sphere_frustum, "g3d_sphere_frustum", 0x00, 31},
    {Id::g3d_plane_points, "g3d_plane_points", 0x00, 76},
    {Id::g3d_resdic_find, "g3d_resdic_find", 0x00, 56},
    {Id::g3d_resdic_find_index, "g3d_resdic_find_index", 0x00, 29},
    {Id::g3d_resdic_find_data, "g3d_resdic_find_data", 0x00, 29},
};

const uint32_t* pattern(Id id) {
    switch (id) {
    case Id::crc16_ccitt: return kCrc16Words;
    case Id::g3d_aabb_points: return kAabbWords;
    case Id::g3d_sphere_frustum: return kSphereWords;
    case Id::g3d_plane_points: return kPlaneWords;
    case Id::g3d_resdic_find: return kResDicFindWords;
    case Id::g3d_resdic_find_index: return kResDicIndexWords;
    case Id::g3d_resdic_find_data: return kResDicDataWords;
    default: return nullptr;
    }
}
// Word index of the pattern's `bl` (UINT32_MAX = none).
uint32_t bl_index(Id id) {
    switch (id) {
    case Id::g3d_resdic_find: return kResDicFindBl;
    case Id::g3d_resdic_find_index: return kResDicIndexBl;
    case Id::g3d_resdic_find_data: return kResDicDataBl;
    default: return UINT32_MAX;
    }
}
uint32_t mask_of(Id id, uint32_t index) {
    if (id == Id::g3d_plane_points) {
        for (const auto& c : kPlaneConst) {
            if (c[0] == index || c[1] == index) return 0xFFFF0000u;
        }
    }
    if (index == bl_index(id)) return 0xFC000003u;  // opcode 18, AA=0, LK=1; target checked apart
    return 0xFFFFFFFFu;
}
int32_t bl_disp(uint32_t w) { return static_cast<int32_t>((w & 0x03FFFFFCu) << 6) >> 6; }

// `word(byte offset from the function start, out)`; offsets may be negative
// (a callee placed before its caller).
template <class Fetch>
bool match_fetch_at(Id id, const Fetch& word, int64_t at, Params* out, int depth) {
    const Info& in = kInfo[static_cast<size_t>(id)];
    const uint32_t* pat = pattern(id);
    uint32_t w[80];
    for (uint32_t i = 0; i < in.words; ++i) {
        if (!word(at + 4 * int64_t{i}, w[i])) return false;
        const uint32_t m = mask_of(id, i);
        if ((w[i] & m) != (pat[i] & m)) return false;
    }
    if (out != nullptr && id == Id::g3d_plane_points) {
        for (int k = 0; k < 3; ++k) {
            out->const_hi[k] = (w[kPlaneConst[k][0]] & 0xFFFFu) << 16;
            out->const_lo[k] = static_cast<int16_t>(w[kPlaneConst[k][1]] & 0xFFFFu);
        }
    }
    const uint32_t bl = bl_index(id);
    if (bl != UINT32_MAX) {
        if (depth > 2) return false;
        const int64_t target = at + 4 * int64_t{bl} + bl_disp(w[bl]);
        if (id == Id::g3d_resdic_find) {
            for (uint32_t k = 0; k < 10; ++k) {
                uint32_t h = 0;
                if (!word(target + 4 * int64_t{k}, h) || h != kResDicHelperWords[k]) return false;
            }
            if (out != nullptr) out->helper = static_cast<uint32_t>(target);  // relative; rebased by the caller
        } else {
            Params inner;
            if (!match_fetch_at(Id::g3d_resdic_find, word, target, &inner, depth + 1)) return false;
            if (out != nullptr) {
                out->find = static_cast<uint32_t>(target);
                out->helper = inner.helper;
            }
        }
    }
    return true;
}
// Offsets in `out->find` / `out->helper` are relative to the function start:
// rebase them to addresses.
template <class Fetch>
bool match_fetch(Id id, const Fetch& word, Params* out, uint32_t function) {
    if (!match_fetch_at(id, word, 0, out, 0)) return false;
    if (out != nullptr) {
        if (id == Id::g3d_resdic_find) {
            out->find = function;
            out->helper = function + out->helper;
        } else if (id == Id::g3d_resdic_find_index || id == Id::g3d_resdic_find_data) {
            out->find = function + out->find;
            out->helper = function + out->helper;
        }
    }
    return true;
}

// ---- small helpers -----------------------------------------------------------
inline double dbl(uint64_t bits) { return std::bit_cast<double>(bits); }
inline uint64_t bits_of(double v) { return std::bit_cast<uint64_t>(v); }
inline uint8_t cr_cmp(bool lt, bool eq, uint32_t xer) {
    return static_cast<uint8_t>((lt ? 8u : eq ? 2u : 4u) | (xer >> 31));
}
constexpr uint32_t kXerCa = uint32_t{1} << 29;
bool range_ok(uint32_t address, uint64_t size) { return uint64_t{address} + size <= 0x100000000ull; }
bool overlap(uint32_t a, uint64_t an, uint32_t b, uint64_t bn) {
    return uint64_t{a} < uint64_t{b} + bn && uint64_t{b} < uint64_t{a} + an;
}

// ---- crc16_ccitt ---------------------------------------------------------------
// Loop head (function + 0x0C), per byte:
//   li r12,0
//   L: rlwinm. r9,r3,0,16,16; beq C
//      slwi r11,r3,1; addi r12,r12,1; xori r3,r11,0x1021; cmpwi r12,8; clrlwi r3,r3,16; blt L; b T
//   C: addi r12,r12,1; cmpwi r12,8; rlwinm r3,r3,1,16,30; blt L
//   T: lbz r0,0(r4); addi r10,r10,1; addi r4,r4,1; cmplw r10,r5; xor r3,r3,r0; blt HEAD
//   blr (function + 0x5C)
struct CrcByte {
    uint32_t crc = 0;    // after the 8 shifts (before the xor)
    uint32_t r9 = 0;     // the last bit test
    bool any_set = false;
    uint32_t r11 = 0;    // last `slwi r11,r3,1` (valid when any_set)
    uint32_t count = 0;  // li + the 8 steps (+ `b T`), without the tail
};
CrcByte crc_byte(uint32_t r3) {
    CrcByte o;
    o.count = 1;
    bool last_set = false;
    for (int k = 0; k < 8; ++k) {
        o.r9 = r3 & 0x8000u;
        last_set = o.r9 != 0;
        if (last_set) {
            o.r11 = r3 << 1;
            o.any_set = true;
            r3 = (o.r11 ^ 0x1021u) & 0xFFFFu;
            o.count += 8;
        } else {
            r3 = (r3 << 1) & 0xFFFEu;
            o.count += 6;
        }
    }
    if (last_set) o.count += 1;
    o.crc = r3;
    return o;
}
struct CrcTables {
    uint16_t xor_hi[256];
    uint8_t count[256];
    bool any_set[256];
    CrcTables() {
        for (uint32_t h = 0; h < 256; ++h) {
            const CrcByte b = crc_byte(h << 8);
            xor_hi[h] = static_cast<uint16_t>(b.crc);
            count[h] = static_cast<uint8_t>(b.count);
            any_set[h] = b.any_set;
        }
    }
};
const CrcTables& crc_tables() {
    static const CrcTables t;
    return t;
}

Run run_crc16(const Params& p, CPUContext& cpu, GuestMemory& m, uint64_t limit) {
    Run r;
    const CrcTables& t = crc_tables();
    const uint32_t hook = p.function + 0x0C;
    uint32_t r3 = cpu.gpr[3], r4 = cpu.gpr[4], r10 = cpu.gpr[10];
    const uint32_t r5 = cpu.gpr[5];
    uint64_t count = 0;
    uint64_t done = 0;
    uint32_t last_prev = 0, last_byte = 0, last_set_state = 0;
    bool have_set = false;
    for (;;) {
        // The cost of the next byte depends on the CRC only: stop before a
        // byte that would cross the slice end (the guest then runs it, and
        // the interpreter stops it exactly at the endpoint).
        CrcByte slow{};
        uint32_t cost = 0;
        if (r3 <= 0xFFFFu) {
            cost = t.count[r3 >> 8] + 6u;
        } else {
            slow = crc_byte(r3);  // only a caller's 32-bit start value
            cost = slow.count + 6u;
        }
        if (count + cost > limit) {
            if (done == 0) return Run{};
            break;
        }
        uint32_t byte = 0;
        try {
            byte = m.read8(r4, hook);
        } catch (const GuestFault&) {
            if (done == 0) return Run{};
            r.bypass = true;  // the guest runs (and faults in) this iteration
            break;
        }
        uint32_t next = 0;
        bool any_set = false;
        if (r3 <= 0xFFFFu) {
            const uint32_t h = r3 >> 8;
            next = ((r3 << 8) & 0xFFFFu) ^ t.xor_hi[h];
            any_set = t.any_set[h];
        } else {
            next = slow.crc;
            any_set = slow.any_set;
        }
        if (any_set) {
            have_set = true;
            last_set_state = r3;
        }
        last_prev = r3;
        last_byte = byte;
        r3 = next ^ byte;
        count += cost;
        ++r10;
        ++r4;
        ++done;
        if (!(r10 < r5)) break;
    }
    const CrcByte fin = crc_byte(last_prev);
    cpu.gpr[0] = last_byte;
    cpu.gpr[3] = r3;
    cpu.gpr[4] = r4;
    cpu.gpr[9] = fin.r9;
    cpu.gpr[10] = r10;
    if (have_set) cpu.gpr[11] = crc_byte(last_set_state).r11;
    cpu.gpr[12] = 8;
    cpu.cr[0] = cr_cmp(r10 < r5, r10 == r5, cpu.xer);
    const bool more = r10 < r5;
    cpu.pc = more ? hook : p.function + 0x5C;
    cpu.instruction_count += count;
    r.ok = true;
    r.partial = more && !r.bypass;  // stopped at the slice budget
    r.count = count;
    return r;
}

// ---- g3d_aabb_points ---------------------------------------------------------
// Loop head (function + 0x38), 36 instructions per point (see the listing in
// kAabbWords[14..49]): the running min (r1+0x14/18/1C) and max (r1+8/C/10)
// live in stack floats; ctr = points left, r9 = previous point.
struct Lane {
    uint64_t a, b;
};
// Every produced lane value passes an optimisation barrier: compilers fold
// fptrunc(fpext(x)) to x, which keeps a signalling NaN that the runtime's
// instruction helpers (one guest instruction at a time) quiet. The barrier
// makes the native code produce exactly the interpreter's bits.
template <class T>
inline T opaque(T v) {
#if defined(__GNUC__) || defined(__clang__)
    __asm__ volatile("" : "+r"(v));
#endif
    return v;
}
inline Lane lfs_word(uint32_t w) {
    const uint64_t v = opaque(bits_of(static_cast<double>(std::bit_cast<float>(w))));
    return {v, v};
}
inline Lane single(double v) {
    const uint64_t x = opaque(bits_of(static_cast<double>(static_cast<float>(v))));
    return {x, x};
}
inline Lane fsubs(const Lane& a, const Lane& b) { return single(dbl(a.a) - dbl(b.a)); }
inline Lane frsp(const Lane& b) { return single(dbl(b.a)); }
inline uint64_t sel(const Lane& a, const Lane& c, const Lane& b) {
    return dbl(a.a) >= 0.0 ? c.a : b.a;
}
inline uint32_t stfs_word(const Lane& s) {
    return opaque(std::bit_cast<uint32_t>(static_cast<float>(dbl(opaque(s.a)))));
}

Run run_aabb(const Params& p, CPUContext& cpu, GuestMemory& m, uint64_t limit) {
    const uint32_t hook = p.function + 0x38;
    const uint32_t ctr = cpu.ctr;
    if (ctr == 0) return Run{};  // bdnz would wrap: the guest runs
    // Whole iterations that fit the slice; none fits: the guest runs (and the
    // interpreter stops it exactly at the endpoint).
    const uint64_t k = std::min<uint64_t>(ctr, limit / 36);
    if (k == 0) return Run{};
    const uint32_t r1 = cpu.gpr[1], r9 = cpu.gpr[9];
    if (!range_ok(r1 + 8ull, 0x18) || uint64_t{r1} + 0x20 > 0xFFFFFFFFull) return Run{};
    const uint64_t first = uint64_t{r9} + 0xC;
    if (first > 0xFFFFFFFFull || !range_ok(static_cast<uint32_t>(first), 12 * k)) return Run{};
    const uint32_t pts = static_cast<uint32_t>(first);
    if (overlap(pts, 12 * k, r1 + 8, 0x18)) return Run{};
    try {
        m.validate_range(r1 + 8, 0x18, hook, MemoryAccess::write);
        m.validate_range(r1 + 8, 0x18, hook, MemoryAccess::read);
        m.validate_range(pts, static_cast<uint32_t>(12 * k), hook, MemoryAccess::read);
    } catch (const GuestFault&) {
        return Run{};
    }
    uint32_t sbx = m.read32(r1 + 0x08, hook), sby = m.read32(r1 + 0x0C, hook),
             sbz = m.read32(r1 + 0x10, hook), sax = m.read32(r1 + 0x14, hook),
             say = m.read32(r1 + 0x18, hook), saz = m.read32(r1 + 0x1C, hook);
    const auto F = [&](int n) { return Lane{cpu.fpr[n][0], cpu.fpr[n][1]}; };
    Lane f0 = F(0), f7 = F(7), f8 = F(8), f9 = F(9), f10 = F(10), f11 = F(11), f12 = F(12),
         f13 = F(13);
    uint32_t p9 = r9;
    for (uint64_t i = 0; i < k; ++i) {
        f9 = lfs_word(sax);
        p9 += 0xC;
        f8 = lfs_word(m.read32(p9, hook));
        f10 = lfs_word(sbx);
        f0 = fsubs(f9, f8);
        f12 = fsubs(f10, f8);
        f7.a = sel(f0, f8, f9);
        f9.a = sel(f12, f10, f8);
        f8 = frsp(f7);
        f11 = lfs_word(say);
        f0 = frsp(f9);
        sax = stfs_word(f8);
        sbx = stfs_word(f0);
        f10 = lfs_word(m.read32(p9 + 4, hook));
        f12 = lfs_word(sby);
        f7 = fsubs(f11, f10);
        f0 = fsubs(f12, f10);
        f8.a = sel(f7, f10, f11);
        f11.a = sel(f0, f12, f10);
        f12 = frsp(f8);
        f13 = lfs_word(saz);
        f8 = frsp(f11);
        say = stfs_word(f12);
        f12 = lfs_word(sbz);
        sby = stfs_word(f8);
        f9 = lfs_word(m.read32(p9 + 8, hook));
        f11.a = f13.a;
        f0 = fsubs(f12, f9);
        f7 = fsubs(f13, f9);
        f13.a = f9.a;
        f9.a = sel(f7, f9, f11);
        f11.a = sel(f0, f12, f13);
        f10 = frsp(f9);
        f8 = frsp(f11);
        saz = stfs_word(f10);
        sbz = stfs_word(f8);
    }
    m.write32(r1 + 0x08, sbx, hook);
    m.write32(r1 + 0x0C, sby, hook);
    m.write32(r1 + 0x10, sbz, hook);
    m.write32(r1 + 0x14, sax, hook);
    m.write32(r1 + 0x18, say, hook);
    m.write32(r1 + 0x1C, saz, hook);
    const auto S = [&](int n, const Lane& l) {
        cpu.fpr[n][0] = l.a;
        cpu.fpr[n][1] = l.b;
    };
    S(0, f0); S(7, f7); S(8, f8); S(9, f9); S(10, f10); S(11, f11); S(12, f12); S(13, f13);
    cpu.gpr[9] = p9;
    cpu.ctr = ctr - static_cast<uint32_t>(k);
    Run r;
    r.ok = true;
    r.count = 36 * k;
    r.partial = cpu.ctr != 0;
    cpu.pc = r.partial ? hook : p.function + 0xC8;
    cpu.instruction_count += r.count;
    return r;
}

// The fused ops run out of line, written exactly as the runtime's helpers
// (ppc_semantics_inl.h) write them: an inlined fma lets the compiler swap the
// two multiplicands or turn a - into a separate negate, and when two operands
// are NaN that changes which payload (and sign) survives. Out of line, the
// same expression compiles to the same instruction as in the interpreter
// (fmadd / fnmsub with fra, frc, frb in that order on AArch64).
#if defined(__GNUC__) || defined(__clang__)
#define NWII_RW_NOINLINE [[gnu::noinline]]
#else
#define NWII_RW_NOINLINE
#endif
NWII_RW_NOINLINE float fmadds_op(double a, double c, double b) {
    return static_cast<float>(std::fma(a, c, b));
}
NWII_RW_NOINLINE float fmsubs_op(double a, double c, double b) {
    return static_cast<float>(std::fma(a, c, -b));
}
NWII_RW_NOINLINE float fnmsubs_op(double a, double c, double b) {
    return static_cast<float>(-std::fma(a, c, -b));
}
// Commutative ops too: with two NaN operands the host returns the first one,
// and an inlined a*b may be emitted as b*a.
NWII_RW_NOINLINE float fmuls_op(double a, double c) { return static_cast<float>(a * c); }
NWII_RW_NOINLINE float fadds_op(double a, double b) { return static_cast<float>(a + b); }
NWII_RW_NOINLINE float mul_f(float a, float c) { return a * c; }
NWII_RW_NOINLINE float add_f(float a, float b) { return a + b; }
inline Lane from_single(float f) {
    const uint64_t x = opaque(bits_of(static_cast<double>(f)));
    return {x, x};
}

// ---- paired-single / scalar FP on lanes ------------------------------------
// The runtime's instruction semantics (ppc_semantics_inl.h), one function per
// instruction, on local lanes instead of cpu.fpr. Every result goes through
// opaque(), so the compiler can neither fold conversions nor reorder operands
// across instructions (which would change surviving NaN payloads).
inline uint64_t ld_single(uint32_t w) {  // lfs / psq_l (float GQR): double(float)
    return opaque(bits_of(static_cast<double>(std::bit_cast<float>(w))));
}
inline Lane ps_pair(uint32_t w0, uint32_t w1) { return {ld_single(w0), ld_single(w1)}; }
inline float as_f(uint64_t lane) { return static_cast<float>(dbl(lane)); }
inline uint64_t from_f(float f) { return opaque(bits_of(static_cast<double>(f))); }
inline Lane ps_mul(const Lane& a, const Lane& c) {
    return {from_f(mul_f(as_f(a.a), as_f(c.a))), from_f(mul_f(as_f(a.b), as_f(c.b)))};
}
inline Lane ps_sub(const Lane& a, const Lane& b) {
    return {from_f(as_f(a.a) - as_f(b.a)), from_f(as_f(a.b) - as_f(b.b))};
}
inline Lane ps_muls0(const Lane& a, const Lane& c) {
    const float k = as_f(c.a);
    return {from_f(mul_f(as_f(a.a), k)), from_f(mul_f(as_f(a.b), k))};
}
// ps_sum0 d,a,c,b: d0 = a0 + b1 (single), d1 = c1.
inline Lane ps_sum0(const Lane& a, const Lane& c, const Lane& b) {
    return {from_f(add_f(as_f(a.a), as_f(b.b))), c.b};
}
inline Lane fmuls(const Lane& a, const Lane& c) { return from_single(fmuls_op(dbl(a.a), dbl(c.a))); }
inline Lane fadds(const Lane& a, const Lane& b) { return from_single(fadds_op(dbl(a.a), dbl(b.a))); }
inline Lane fmadds(const Lane& a, const Lane& c, const Lane& b) {
    return from_single(fmadds_op(dbl(a.a), dbl(c.a), dbl(b.a)));
}
inline Lane fmsubs(const Lane& a, const Lane& c, const Lane& b) {
    return from_single(fmsubs_op(dbl(a.a), dbl(c.a), dbl(b.a)));
}
inline Lane fnmsubs(const Lane& a, const Lane& c, const Lane& b) {
    return from_single(fnmsubs_op(dbl(a.a), dbl(c.a), dbl(b.a)));
}
inline void fneg(Lane& d, const Lane& b) { d.a = b.a ^ (uint64_t{1} << 63); }
inline uint8_t fcmpu(const Lane& a, const Lane& b) {
    const double x = dbl(a.a), y = dbl(b.a);
    const bool un = std::isnan(x) || std::isnan(y);
    return static_cast<uint8_t>((!un && x < y ? 8 : 0) | (!un && x > y ? 4 : 0) |
                                (!un && x == y ? 2 : 0) | (un ? 1 : 0));
}
inline uint32_t st_single(uint64_t lane) {  // stfs / psq_st (float GQR)
    return opaque(std::bit_cast<uint32_t>(static_cast<float>(dbl(opaque(lane)))));
}
inline Lane get(const CPUContext& cpu, int n) { return {cpu.fpr[n][0], cpu.fpr[n][1]}; }
inline void put(CPUContext& cpu, int n, const Lane& l) {
    cpu.fpr[n][0] = l.a;
    cpu.fpr[n][1] = l.b;
}
bool gqr0_float(const CPUContext& cpu) {
    return ppc::psq_type(cpu.gqr[0], true) < 4 && ppc::psq_type(cpu.gqr[0], false) < 4;
}

// ---- g3d_sphere_frustum ------------------------------------------------------
//   mr r12,r3; li r11,0; lwz r9,0x78(r12); li r3,1; cmpw r11,r9; bgelr; addi r8,r12,0x18
//   L: psq_l f13,0(r8); psq_l f0,0(r4); ps_mul f12,f13,f0; lfs f0,8(r4); ps_sum0 f13,f12,f12,f12
//      lfs f12,8(r8); fmadds f13,f12,f0,f13; lfs f0,0xc(r8); fadds f13,f13,f0; lfs f0,0xc(r4)
//      fcmpu f13,f0; ble N; li r3,-1; blr
//   N: fneg f0,f0; fcmpu f13,f0; lwz r0,0x78(r12); blt +8; li r3,0
//      addi r11,r11,1; cmpw r11,r0; addi r8,r8,0x10; blt L; blr
// r3 = view volume (plane count +0x78, planes {nx,ny,nz,d} from +0x18), r4 =
// sphere {x,y,z,r}. Returns -1 outside, 0 crossing, 1 inside. All reads are
// validated first; the worst case (8 + 21 n) must fit the slice.
constexpr uint32_t kMaxPlanes = 4096;

Run run_sphere(const Params& p, CPUContext& cpu, GuestMemory& m, uint64_t limit) {
    const uint32_t hook = p.function;
    if (!gqr0_float(cpu)) return Run{};
    const uint32_t vol = cpu.gpr[3], sph = cpu.gpr[4];
    uint32_t n = 0;
    uint32_t s[4] = {};
    try {
        if (!range_ok(vol, 0x7C) || !range_ok(sph, 0x10)) return Run{};
        n = m.read32(vol + 0x78, hook);
        const int32_t sn = static_cast<int32_t>(n);
        if (sn > static_cast<int32_t>(kMaxPlanes)) return Run{};
        if (uint64_t{8} + 21ull * (sn > 0 ? n : 0) > limit) return Run{};
        if (sn > 0) {
            if (!range_ok(vol + 0x18, uint64_t{n} * 16)) return Run{};
            m.validate_range(vol + 0x18, n * 16, hook, MemoryAccess::read);
            for (uint32_t k = 0; k < 4; ++k) s[k] = m.read32(sph + 4 * k, hook);
        }
    } catch (const GuestFault&) {
        return Run{};
    }
    uint64_t c = 6;  // mr, li, lwz, li, cmpw, bgelr
    cpu.gpr[12] = vol;
    cpu.gpr[11] = 0;
    cpu.gpr[9] = n;
    cpu.gpr[3] = 1;
    cpu.cr[0] = cr_cmp(0 < static_cast<int32_t>(n), n == 0, cpu.xer);
    if (static_cast<int32_t>(n) > 0) {
        Lane f0 = get(cpu, 0), f12 = get(cpu, 12), f13 = get(cpu, 13);
        uint32_t r8 = vol + 0x18, r11 = 0, r3 = 1;
        uint8_t cr0 = 0;
        bool reached_lwz = false;
        c += 1;
        for (;;) {
            f13 = ps_pair(m.read32(r8, hook), m.read32(r8 + 4, hook));
            f0 = ps_pair(s[0], s[1]);
            f12 = ps_mul(f13, f0);
            f0 = lfs_word(s[2]);
            f13 = ps_sum0(f12, f12, f12);
            f12 = lfs_word(m.read32(r8 + 8, hook));
            f13 = fmadds(f12, f0, f13);
            f0 = lfs_word(m.read32(r8 + 12, hook));
            f13 = fadds(f13, f0);
            f0 = lfs_word(s[3]);
            cr0 = fcmpu(f13, f0);
            c += 12;
            if (cr0 & 4) {  // ble not taken: outside this plane
                r3 = 0xFFFFFFFFu;
                c += 2;
                break;
            }
            fneg(f0, f0);
            cr0 = fcmpu(f13, f0);
            reached_lwz = true;  // lwz r0,0x78(r12): no store in the loop
            c += 4;
            if (!(cr0 & 8)) {
                r3 = 0;
                c += 1;
            }
            ++r11;
            cr0 = cr_cmp(static_cast<int32_t>(r11) < static_cast<int32_t>(n), r11 == n, cpu.xer);
            r8 += 0x10;
            c += 4;
            if (!(static_cast<int32_t>(r11) < static_cast<int32_t>(n))) {
                c += 1;  // blr
                break;
            }
        }
        put(cpu, 0, f0);
        put(cpu, 12, f12);
        put(cpu, 13, f13);
        cpu.gpr[3] = r3;
        cpu.gpr[8] = r8;
        cpu.gpr[11] = r11;
        if (reached_lwz) cpu.gpr[0] = n;
        cpu.cr[0] = cr0;
    }
    cpu.pc = cpu.lr;
    cpu.instruction_count += c;
    Run r;
    r.ok = true;
    r.count = c;
    return r;
}

// ---- g3d_plane_points --------------------------------------------------------
// r3 = plane {nx,ny,nz,d}, r4/r5/r6 = points a/b/c: n = normalize((c-a) x
// (b-a)) via frsqrte + one Newton step, d = -n.a; when |n|^2 <= eps the
// normal is kept and only d is recomputed. Straight-line code with one
// branch (see kPlaneWords); the frame's stack words are produced in locals
// and stored once (no input may overlap the frame or the plane: declined).
Run run_plane(const Params& p, CPUContext& cpu, GuestMemory& m, uint64_t limit) {
    const uint32_t hook = p.function;
    if (limit < 66 || !gqr0_float(cpu)) return Run{};
    const uint32_t r1 = cpu.gpr[1];
    if (r1 < 0x38) return Run{};
    const uint32_t sp = r1 - 0x38;
    const uint32_t pl = cpu.gpr[3], pa = cpu.gpr[4], pb = cpu.gpr[5], pc = cpu.gpr[6];
    uint32_t a[3], b[3], cc[3], n0[3], k[3];
    try {
        if (!range_ok(pl, 0x10)) return Run{};
        for (const uint32_t q : {pa, pb, pc}) {
            if (!range_ok(q, 0xC) || overlap(q, 0xC, sp, 0x38) || overlap(q, 0xC, pl, 0x10)) return Run{};
        }
        if (overlap(pl, 0x10, sp, 0x38)) return Run{};
        m.validate_range(sp, 0x38, hook, MemoryAccess::write);
        m.validate_range(pl, 0x10, hook, MemoryAccess::write);
        for (int i = 0; i < 3; ++i) {
            a[i] = m.read32(pa + 4 * i, hook);
            b[i] = m.read32(pb + 4 * i, hook);
            cc[i] = m.read32(pc + 4 * i, hook);
            n0[i] = m.read32(pl + 4 * i, hook);
            k[i] = m.read32(p.const_hi[i] + static_cast<uint32_t>(p.const_lo[i]), hook);
        }
    } catch (const GuestFault&) {
        return Run{};
    }
    Lane f0 = get(cpu, 0), f5, f6, f7, f8, f9, f10 = get(cpu, 10), f11, f12, f13;
    uint32_t w[16];  // frame words at sp + 4*i
    f10 = ps_pair(b[0], b[1]);
    f0 = ps_pair(a[0], a[1]);
    f7 = lfs_word(cc[2]);
    f9 = ps_sub(f10, f0);
    f8 = lfs_word(a[2]);
    f13 = ps_pair(cc[0], cc[1]);
    w[8] = st_single(f9.a);
    w[9] = st_single(f9.b);
    f12 = ps_sub(f13, f0);
    f11 = lfs_word(b[2]);
    f6 = fsubs(f7, f8);
    f0 = lfs_word(w[9]);
    f5 = fsubs(f11, f8);
    w[5] = st_single(f12.a);
    w[6] = st_single(f12.b);
    f11 = lfs_word(w[5]);
    f13 = fmuls(f6, f0);
    f12 = lfs_word(w[6]);
    f8 = fmuls(f11, f5);
    f10 = lfs_word(w[8]);
    f7 = fmsubs(f12, f5, f13);
    f9 = fmsubs(f6, f10, f8);
    w[2] = st_single(f7.a);
    const uint32_t r11a = w[2];
    f10 = fmuls(f12, f10);
    w[3] = st_single(f9.a);
    uint32_t r0 = w[3];
    w[11] = r11a;
    f11 = fmsubs(f11, f0, f10);
    w[12] = r0;
    f9 = ps_pair(w[11], w[12]);
    w[4] = st_single(f11.a);
    r0 = w[4];
    f10 = ps_mul(f9, f9);
    w[13] = r0;
    f8 = lfs_word(w[13]);
    f11 = ps_sum0(f10, f10, f10);
    f12 = lfs_word(k[0]);
    f13 = fmadds(f8, f8, f11);
    w[10] = st_single(f5.a);
    const uint8_t cr0 = fcmpu(f13, f12);
    w[7] = st_single(f6.a);
    uint64_t c = 43;
    uint32_t out[4];
    int nout = 0;  // degenerate: word 3 only; normal: words 0..3
    uint32_t r8 = cpu.gpr[8], r11 = r11a;
    if (!(cr0 & 4)) {  // bgt not taken: degenerate, keep the normal
        f10 = ps_pair(n0[0], n0[1]);
        f12 = ps_pair(a[0], a[1]);
        f9 = ps_mul(f10, f12);
        f11 = lfs_word(n0[2]);
        f13 = ps_sum0(f9, f9, f9);
        f0 = lfs_word(a[2]);
        f11 = fmadds(f11, f0, f13);
        fneg(f10, f11);
        out[3] = st_single(f10.a);
        nout = 1;
        c += 10;
    } else {
        f7.a = opaque(bits_of(ppc::approximate_rsqrt(dbl(f13.a))));  // frsqrte (ps0 only)
        r11 = p.const_hi[1];
        f0 = lfs_word(k[1]);
        f11 = frsp(f7);
        f10 = fmuls(f0, f13);
        r8 = p.const_hi[2];
        f12 = fmuls(f10, f11);
        f13 = lfs_word(k[2]);
        f0 = fnmsubs(f12, f11, f13);
        f11 = fmuls(f11, f0);
        f7 = ps_muls0(f9, f11);
        f11 = fmuls(f8, f11);
        out[0] = st_single(f7.a);
        out[1] = st_single(f7.b);
        out[2] = st_single(f11.a);
        f12 = ps_pair(a[0], a[1]);
        f9 = ps_mul(f7, f12);
        f13 = ps_sum0(f9, f9, f9);
        f0 = lfs_word(a[2]);
        f11 = fmadds(f11, f0, f13);
        fneg(f10, f11);
        out[3] = st_single(f10.a);
        nout = 4;
        c += 21;
    }
    m.write32(sp, r1, hook);  // stwu r1,-0x38(r1)
    for (int i = 2; i <= 13; ++i) m.write32(sp + 4 * i, w[i], hook);
    if (nout == 4) {
        for (int i = 0; i < 4; ++i) m.write32(pl + 4 * i, out[i], hook);
    } else {
        m.write32(pl + 0xC, out[3], hook);
    }
    put(cpu, 0, f0); put(cpu, 5, f5); put(cpu, 6, f6); put(cpu, 7, f7); put(cpu, 8, f8);
    put(cpu, 9, f9); put(cpu, 10, f10); put(cpu, 11, f11); put(cpu, 12, f12); put(cpu, 13, f13);
    cpu.gpr[0] = r0;
    cpu.gpr[8] = r8;
    cpu.gpr[10] = p.const_hi[0];
    cpu.gpr[11] = r11;
    cpu.cr[0] = cr0;
    c += 2;  // addi r1,r1,0x38; blr
    cpu.pc = cpu.lr;
    cpu.instruction_count += c;
    Run r;
    r.ok = true;
    r.count = c;
    return r;
}

// ---- g3d_resdic_find / _find_index / _find_data ------------------------------
// The NW4F g3d resource dictionary (ResDicPatricia): header +0 size, +4 count,
// +8 root node; nodes of 16 bytes: +0 ref bit, +4 left u16, +6 right u16,
// +8 name offset (relative to +8; the name's u32 length sits before it),
// +C data offset (relative to +C). Find walks the trie while the child's ref
// bit grows (helper: bit (ref & 7) of name[ref >> 3], 0 past the length), then
// compares length + bytes of the entry it lands on.
//
// Native model of the exact guest path: every register the code writes, CR0,
// CA (the helper's `sraw` of a byte clears it; FindIndex's `srawi` sets it),
// LR, the stack words, and the instruction count of the path taken. The guest
// reads go through per-call host page views (no slow accessor per load); a
// read that touches the stack words the code writes, an unbounded walk or a
// fault declines (the guest runs). Nothing is written before the whole path
// is known, its count fits the slice and the stack words are writable.
constexpr uint32_t kResDicMaxSteps = 1u << 12;   // trie depth (ref bits only grow: <= 8 * name length)
constexpr uint32_t kResDicMaxBytes = 1u << 16;   // strlen / name compare
struct ResDicDeclined {};

// Read-only host views of up to four guest pages per call.
class PageReader {
public:
    PageReader(const GuestMemory& m, uint32_t pc, uint32_t guard_lo, uint32_t guard_hi)
        : m_(m), pc_(pc), lo_(guard_lo), hi_(guard_hi) {}
    uint32_t u8(uint32_t a) {
        guard(a, 1);
        if (const uint8_t* p = view(a)) return p[a & 0xFFFu];
        return m_.read8(a, pc_);
    }
    uint32_t u16(uint32_t a) {
        guard(a, 2);
        if ((a & 0xFFFu) <= 0xFFEu) {
            if (const uint8_t* p = view(a)) {
                const uint8_t* b = p + (a & 0xFFFu);
                return (uint32_t{b[0]} << 8) | b[1];
            }
        }
        return m_.read16(a, pc_);
    }
    uint32_t u32(uint32_t a) {
        guard(a, 4);
        if ((a & 0xFFFu) <= 0xFFCu) {
            if (const uint8_t* p = view(a)) {
                const uint8_t* b = p + (a & 0xFFFu);
                return (uint32_t{b[0]} << 24) | (uint32_t{b[1]} << 16) | (uint32_t{b[2]} << 8) | b[3];
            }
        }
        return m_.read32(a, pc_);
    }

private:
    void guard(uint32_t a, uint32_t n) const {
        if (overlap(a, n, lo_, uint64_t{hi_} - lo_)) throw ResDicDeclined{};
    }
    const uint8_t* view(uint32_t a) {
        const uint32_t page = a >> 12;
        for (const Slot& s : slots_) {
            if (s.used && s.page == page) return s.base;
        }
        Slot& s = slots_[next_++ & 3];
        s.used = true;
        s.page = page;
        s.base = nullptr;
        try {
            // One range check for the whole page; a partly mapped page (or a
            // callback-backed memory) keeps the per-access reads.
            m_.visit_bytes(page << 12, 0x1000, pc_, [&](const uint8_t* p, size_t n) {
                if (n == 0x1000) s.base = p;
            });
        } catch (const GuestFault&) {
            s.base = nullptr;
        }
        return s.base;
    }
    struct Slot {
        bool used = false;
        uint32_t page = 0;
        const uint8_t* base = nullptr;
    };
    const GuestMemory& m_;
    uint32_t pc_, lo_, hi_;
    Slot slots_[4];
    unsigned next_ = 0;
};

struct DicState {
    uint32_t r[32];
    uint8_t cr0 = 0;
    bool ca_known = false;  // the path wrote CA
    bool ca = false;
    uint64_t n = 0;
    uint32_t st_at[8]{}, st_val[8]{};
    int st_n = 0;
    uint64_t key = 0;  // census: FNV-1a of (dictionary, name bytes)
    void store(uint32_t at, uint32_t v) {
        st_at[st_n] = at;
        st_val[st_n] = v;
        ++st_n;
    }
};
inline uint8_t crs(uint32_t a, uint32_t b, uint32_t xer) {
    return cr_cmp(static_cast<int32_t>(a) < static_cast<int32_t>(b), a == b, xer);
}
inline uint8_t cru(uint32_t a, uint32_t b, uint32_t xer) { return cr_cmp(a < b, a == b, xer); }

// Find from its entry: r3 dic, r4 name, r5 length, r1 sp; `ret` = the LR at
// entry (stored at r1+4, reloaded at the tail). Leaves the state after `blr`.
void resdic_find_core(DicState& s, PageReader& rd, uint32_t xer, uint32_t ret) {
    uint32_t* r = s.r;
    r[0] = ret;                                   // mflr r0
    s.store(r[1] + 4, r[0]);                      // stw r0,4(r1)
    s.store(r[1] - 8, r[1]);                      // stwu r1,-8(r1)
    r[1] -= 8;
    r[12] = rd.u16(r[3] + 0xC);                   // lhz r12,0xc(r3)
    r[7] = r[4];                                  // mr r7,r4
    r[6] = r[3] + 8;                              // addi r6,r3,8
    r[0] = rd.u32(r[3] + 8);                      // lwz r0,8(r3)
    r[9] = r[12] << 4;                            // slwi r9,r12,4
    r[4] = r[5];                                  // mr r4,r5
    r[5] = rd.u32(r[6] + r[9]);                   // lwzx r5,r6,r9
    s.cr0 = cru(r[0], r[5], xer);                 // cmplw r0,r5
    r[11] = r[6] + r[9];                          // add r11,r6,r9
    s.n += 13;                                    // .. ble
    if (r[0] > r[5]) {
        for (uint32_t steps = 0;; ++steps) {
            if (steps >= kResDicMaxSteps) throw ResDicDeclined{};
            r[3] = r[7];                          // mr r3,r7; bl helper
            r[8] = r[5] >> 3;                     // srwi r8,r5,3
            r[10] = r[5] & 7;                     // clrlwi r10,r5,29
            r[12] = r[3];                         // mr r12,r3
            s.cr0 = cru(r[8], r[4], xer);         // cmplw r8,r4
            r[3] = 0;                             // li r3,0; bgelr
            s.n += 8;
            if (r[8] < r[4]) {
                r[0] = rd.u8(r[12] + r[8]);       // lbzx r0,r12,r8
                r[9] = r[0] >> r[10];             // sraw (a byte: no sign bits, CA = 0)
                s.ca_known = true;
                s.ca = false;
                r[3] = r[9] & 1;                  // clrlwi r3,r9,31; blr
                s.n += 4;
            }
            s.cr0 = crs(r[3], 0, xer);            // cmpwi r3,0
            r[8] = rd.u32(r[11]);                 // lwz r8,0(r11); beq
            r[12] = rd.u16(r[11] + (r[3] != 0 ? 6u : 4u));  // lhz r12,6/4(r11)
            r[0] = r[12] << 4;                    // slwi r0,r12,4
            r[5] = rd.u32(r[6] + r[0]);           // lwzx r5,r6,r0
            s.cr0 = cru(r[8], r[5], xer);         // cmplw r8,r5
            r[11] = r[6] + r[0];                  // add r11,r6,r0; bgt
            s.n += 9;
            if (r[8] > r[5]) continue;
            if (r[3] != 0) s.n += 1;              // b 498C (right branch)
            break;
        }
    }
    r[0] = rd.u32(r[11] + 8);                     // lwz r0,8(r11)
    s.cr0 = crs(r[0], 0, xer);                    // cmpwi r0,0
    r[6] = r[11] + 8;                             // addi r6,r11,8; beq
    s.n += 4;
    bool found = false;
    if (r[0] != 0) {
        r[10] = r[6] + r[0];                      // add r10,r6,r0
        r[0] = rd.u32(r[10] - 4);                 // lwz r0,-4(r10)
        s.cr0 = cru(r[0], r[4], xer);             // cmplw r0,r4
        r[9] = r[10] - 4;                         // addi r9,r10,-4; bne
        s.n += 5;
        if (r[0] == r[4]) {
            r[7] = r[7] - 1;                      // addi r7,r7,-1
            r[12] = r[9] + 3;                     // addi r12,r9,3
            s.n += 2;
            for (uint32_t bytes = 0;; ++bytes) {
                if (bytes >= kResDicMaxBytes) throw ResDicDeclined{};
                r[12] += 1;
                r[8] = rd.u8(r[12]);              // lbzu r8,1(r12)
                r[7] += 1;
                r[9] = rd.u8(r[7]);               // lbzu r9,1(r7)
                s.cr0 = cru(r[8], r[9], xer);     // cmplw r8,r9; bne
                s.n += 4;
                if (r[8] != r[9]) break;
                s.cr0 = cru(r[8], 0, xer);        // cmplwi r8,0; bne
                s.n += 2;
                if (r[8] == 0) break;
            }
            r[10] = r[8] - r[9];                  // subf. r10,r9,r8; beq
            s.cr0 = crs(r[10], 0, xer);
            s.n += 2;
            found = r[10] == 0;
        }
    }
    if (!found) {
        r[11] = 0;                                // li r11,0
        s.n += 1;
    }
    r[0] = ret;                                   // lwz r0,0xc(r1) (the word stored above)
    r[1] += 8;                                    // mtlr r0; addi r1,r1,8
    r[3] = r[11];                                 // mr r3,r11; blr
    s.n += 5;
}

// Wrapper strlen loop from `addi r12,r4,-1`: r12 ends on the NUL, `tmp` holds
// the last byte (0), cr0 = cmpwi tmp,0.
void resdic_strlen(DicState& s, PageReader& rd, uint32_t xer, int tmp) {
    uint32_t* r = s.r;
    r[12] = r[4] - 1;
    s.n += 1;
    for (uint32_t bytes = 0;; ++bytes) {
        if (bytes >= kResDicMaxBytes) throw ResDicDeclined{};
        r[12] += 1;
        r[tmp] = rd.u8(r[12]);                    // lbzu tmp,1(r12)
        s.key = (s.key ^ r[tmp]) * 0x100000001B3ull;
        s.cr0 = crs(r[tmp], 0, xer);              // cmpwi tmp,0; bne
        s.n += 3;
        if (r[tmp] == 0) break;
    }
}

Run run_resdic(const Params& p, CPUContext& cpu, GuestMemory& m, uint64_t limit) {
    const uint32_t xer = cpu.xer;
    const uint32_t lr0 = cpu.lr;
    const uint32_t r1 = cpu.gpr[1];
    DicState s;
    std::memcpy(s.r, cpu.gpr.data(), sizeof s.r);
    uint32_t* r = s.r;
    // Stack words the code writes: [lo, hi) (reads there decline).
    uint32_t lo = 0, hi = r1 + 8;
    switch (p.id) {
    case Id::g3d_resdic_find: lo = r1 - 8; break;
    case Id::g3d_resdic_find_index: lo = r1 - 0x18; break;
    default: lo = r1 - 0x10; break;
    }
    if (lo > r1 || hi < r1) return Run{};  // stack pointer at the address-space edge
    PageReader rd(m, p.function, lo, hi);
    const bool census = census_mode();
    s.key = (0xCBF29CE484222325ull ^ r[3]) * 0x100000001B3ull;
    if (p.id == Id::g3d_resdic_find) s.key = (s.key ^ (uint64_t{r[4]} << 32 | r[5])) * 0x100000001B3ull;
    try {
        if (p.id == Id::g3d_resdic_find) {
            resdic_find_core(s, rd, xer, lr0);
        } else if (p.id == Id::g3d_resdic_find_index) {
            const uint32_t r31 = r[31];
            r[0] = lr0;                           // mflr r0
            s.store(r1 - 0x10, r1);               // stwu r1,-0x10(r1)
            r[1] = r1 - 0x10;
            s.store(r[1] + 0xC, r31);             // stw r31,0xc(r1)
            r[31] = r[3];                         // or. r31,r3,r3
            s.cr0 = crs(r[31], 0, xer);
            s.store(r[1] + 0x14, r[0]);           // stw r0,0x14(r1); beq
            s.n += 6;
            bool miss = r[31] == 0;
            if (!miss) {
                resdic_strlen(s, rd, xer, 0);
                r[5] = r[12] - r[4];              // subf r5,r4,r12
                r[3] = r[31];                     // mr r3,r31; bl Find
                s.n += 3;
                resdic_find_core(s, rd, xer, p.function + 4 * (kResDicIndexBl + 1));
                s.cr0 = crs(r[3], 0, xer);        // cmpwi r3,0; beq
                s.n += 2;
                miss = r[3] == 0;
            }
            r[0] = lr0;                           // lwz r0,0x14(r1)
            if (miss) {
                r[31] = r31;                      // lwz r31,0xc(r1); mtlr; addi r1; li r3,-1; blr
                r[3] = 0xFFFFFFFFu;
                s.n += 6;
            } else {
                r[10] = r[31] + 0x18;             // addi r10,r31,0x18; mtlr r0
                r[11] = r[3] - r[10];             // subf r11,r10,r3
                r[31] = r31;                      // lwz r31,0xc(r1)
                const int32_t v = static_cast<int32_t>(r[11]);
                r[3] = static_cast<uint32_t>(v >> 4);  // srawi r3,r11,4
                s.ca_known = true;
                s.ca = v < 0 && (r[11] & 0xFu) != 0;
                s.n += 8;                         // .. addi r1; blr
            }
            r[1] = r1;
        } else {  // g3d_resdic_find_data
            r[0] = lr0;                           // mflr r0
            s.store(r1 + 4, r[0]);                // stw r0,4(r1)
            s.cr0 = crs(r[3], 0, xer);            // cmpwi r3,0
            s.store(r1 - 8, r1);                  // stwu r1,-8(r1); beq
            r[1] = r1 - 8;
            s.n += 5;
            bool miss = r[3] == 0;
            if (!miss) {
                resdic_strlen(s, rd, xer, 11);
                r[5] = r[12] - r[4];              // subf r5,r4,r12; bl Find
                s.n += 2;
                resdic_find_core(s, rd, xer, p.function + 4 * (kResDicDataBl + 1));
                s.cr0 = crs(r[3], 0, xer);        // cmpwi r3,0; beq
                s.n += 2;
                miss = r[3] == 0;
            }
            if (miss) {
                r[0] = lr0;                       // lwz r0,0xc(r1); mtlr; addi r1; li r3,0; blr
                r[3] = 0;
                s.n += 5;
            } else {
                r[12] = rd.u32(r[3] + 0xC);       // lwz r12,0xc(r3)
                r[0] = 0;                         // li r0,0
                s.cr0 = crs(r[12], 0, xer);       // cmpwi r12,0
                r[10] = r[3] + 0xC;               // addi r10,r3,0xc; beq
                s.n += 5;
                if (r[12] != 0) {
                    r[0] = r[10] + r[12];         // add r0,r10,r12
                    s.n += 1;
                }
                r[3] = r[0];                      // mr r3,r0
                r[0] = lr0;                       // lwz r0,0xc(r1); mtlr; addi r1; blr
                s.n += 5;
            }
            r[1] = r1;
        }
        if (s.n > limit) return Run{};  // the whole call must fit the slice
        for (int i = 0; i < s.st_n; ++i) m.validate_range(s.st_at[i], 4, p.function, MemoryAccess::write);
    } catch (const ResDicDeclined&) {
        return Run{};
    } catch (const GuestFault&) {
        return Run{};
    }
    for (int i = 0; i < s.st_n; ++i) m.write32(s.st_at[i], s.st_val[i], p.function);
    std::memcpy(cpu.gpr.data(), s.r, sizeof s.r);
    cpu.cr[0] = s.cr0;
    if (s.ca_known) cpu.xer = s.ca ? (cpu.xer | kXerCa) : (cpu.xer & ~kXerCa);
    cpu.lr = lr0;
    cpu.pc = lr0;
    cpu.instruction_count += s.n;
    if (census) detail::census(p.id, lr0, s.key | 1);
    Run out;
    out.ok = true;
    out.count = s.n;
    return out;
}

// ---- census (NWIIU_REWRITES_CENSUS=1, diagnostic) ------------------------------
struct Census {
    std::mutex mutex;
    std::unordered_map<uint32_t, uint64_t> callers;
    std::unordered_set<uint64_t> keys;
    uint64_t calls = 0;
};
Census g_census[kCount];
constexpr size_t kCensusMaxKeys = size_t{1} << 20;

struct Counters {
    std::atomic<uint64_t> calls{}, native{}, partial{}, declined{}, guest{}, verified{}, mismatches{};
};
Counters g_stats[kCount];

void log_summary(Id id, const char* why) {
    const Stats s = stats(id);
    std::fprintf(stderr,
                 "REWRITE %s %s calls=%llu native=%llu partial=%llu declined=%llu guest_instr=%llu "
                 "verified=%llu mismatches=%llu\n",
                 kInfo[static_cast<size_t>(id)].name, why, static_cast<unsigned long long>(s.calls),
                 static_cast<unsigned long long>(s.native), static_cast<unsigned long long>(s.partial),
                 static_cast<unsigned long long>(s.declined),
                 static_cast<unsigned long long>(s.guest_instructions),
                 static_cast<unsigned long long>(s.verified),
                 static_cast<unsigned long long>(s.mismatches));
    if (census_mode()) {
        const std::string line = detail::census_line(id);
        if (!line.empty()) std::fprintf(stderr, "%s\n", line.c_str());
    }
}
bool log_point(uint64_t n) { return (n & (n - 1)) == 0 ? n >= 1024 : (n & 0xFFFFF) == 0; }
} // namespace

const Info& info(Id id) { return kInfo[static_cast<size_t>(id)]; }

bool find(std::string_view name, Id& out) {
    for (const Info& i : kInfo) {
        if (name == i.name) {
            out = i.id;
            return true;
        }
    }
    return false;
}

bool is_rewrite_hook(std::string_view name) { return name == "Rewrite"; }

Id parse(std::string_view spec) {
    constexpr std::string_view head = "Rewrite(name=";
    if (spec.substr(0, head.size()) != head || spec.empty() || spec.back() != ')') {
        throw std::runtime_error("HLE hook '" + std::string(spec) + "': expected Rewrite(name=<rewrite>)");
    }
    const std::string_view name = spec.substr(head.size(), spec.size() - head.size() - 1);
    Id id{};
    if (!find(name, id)) {
        throw std::runtime_error("HLE hook '" + std::string(spec) + "': unknown rewrite");
    }
    return id;
}

bool match(Id id, const GuestMemory& memory, uint32_t hook, Params& out) {
    const Info& in = info(id);
    if (hook < in.hook_offset) return false;
    const uint32_t f = hook - in.hook_offset;
    out = Params{};
    out.id = id;
    out.function = f;
    try {
        return match_fetch(
            id,
            [&](int64_t off, uint32_t& w) {
                w = memory.read32(static_cast<uint32_t>(f + off), hook);
                return true;
            },
            &out, f);
    } catch (const GuestFault&) {
        return false;
    }
}

bool match_words(Id id, const uint8_t* text, size_t size, uint32_t base, uint32_t function,
                 Params* out) {
    if (function < base) return false;
    const uint64_t off = function - base;
    if (out != nullptr) {
        *out = Params{};
        out->id = id;
        out->function = function;
    }
    return match_fetch(
        id,
        [&](int64_t rel, uint32_t& w) {
            const int64_t o = static_cast<int64_t>(off) + rel;
            if (o < 0 || static_cast<uint64_t>(o) + 4 > size) return false;
            w = (uint32_t{text[o]} << 24) | (uint32_t{text[o + 1]} << 16) |
                (uint32_t{text[o + 2]} << 8) | text[o + 3];
            return true;
        },
        out, function);
}

std::vector<Hit> scan(const uint8_t* text, size_t size, uint32_t base) {
    std::vector<Hit> hits;
    char buf[96];
    for (uint64_t off = 0; off + 4 <= size; off += 4) {
        const uint32_t w0 = (uint32_t{text[off]} << 24) | (uint32_t{text[off + 1]} << 16) |
                            (uint32_t{text[off + 2]} << 8) | text[off + 3];
        for (const Info& in : kInfo) {
            if (w0 != pattern(in.id)[0]) continue;
            const uint32_t f = base + static_cast<uint32_t>(off);
            if (!match_words(in.id, text, size, base, f, nullptr)) continue;
            std::snprintf(buf, sizeof buf, "\"%08X\" = \"Rewrite(name=%s)\"", f + in.hook_offset, in.name);
            hits.push_back({f + in.hook_offset, in.id, buf});
        }
    }
    return hits;
}

Run run(const Params& p, CPUContext& cpu, GuestMemory& memory, uint64_t limit) {
    // Every guest access is proven valid before the first change, so no
    // GuestFault can escape after cpu / memory were touched.
    if (p.id < Id::g3d_resdic_find && census_mode()) detail::census(p.id, cpu.lr, 0);
    switch (p.id) {
    case Id::crc16_ccitt: return run_crc16(p, cpu, memory, limit);
    case Id::g3d_aabb_points: return run_aabb(p, cpu, memory, limit);
    case Id::g3d_sphere_frustum: return run_sphere(p, cpu, memory, limit);
    case Id::g3d_plane_points: return run_plane(p, cpu, memory, limit);
    case Id::g3d_resdic_find:
    case Id::g3d_resdic_find_index:
    case Id::g3d_resdic_find_data: return run_resdic(p, cpu, memory, limit);
    default: break;
    }
    return Run{};
}

std::vector<std::pair<uint32_t, uint32_t>> write_ranges(const Params& p, const CPUContext& cpu) {
    switch (p.id) {
    case Id::g3d_aabb_points: return {{cpu.gpr[1] + 8, 0x18}};
    case Id::g3d_plane_points: return {{cpu.gpr[1] - 0x38, 0x38}, {cpu.gpr[3], 0x10}};
    case Id::g3d_resdic_find: return {{cpu.gpr[1] - 8, 0x10}};
    case Id::g3d_resdic_find_index: return {{cpu.gpr[1] - 0x18, 0x20}};
    case Id::g3d_resdic_find_data: return {{cpu.gpr[1] - 0x10, 0x18}};
    default: return {};
    }
}

bool enabled(std::string_view name) {
    const char* raw = std::getenv("NWIIU_REWRITES");
    if (raw == nullptr) return false;
    std::string_view list(raw);
    while (!list.empty()) {
        const size_t comma = list.find(',');
        std::string_view item = list.substr(0, comma);
        while (!item.empty() && item.front() == ' ') item.remove_prefix(1);
        while (!item.empty() && item.back() == ' ') item.remove_suffix(1);
        if (item == name || item == "all") return true;
        if (comma == std::string_view::npos) break;
        list.remove_prefix(comma + 1);
    }
    return false;
}

bool census_mode() {
    static const bool on = [] {
        const char* raw = std::getenv("NWIIU_REWRITES_CENSUS");
        return raw != nullptr && raw[0] != '\0' && std::strcmp(raw, "0") != 0;
    }();
    return on;
}

bool verify_mode() {
    const char* raw = std::getenv("NWIIU_REWRITES_VERIFY");
    return raw != nullptr && raw[0] != '\0' && std::strcmp(raw, "0") != 0;
}

Stats stats(Id id) {
    const Counters& c = g_stats[static_cast<size_t>(id)];
    return {c.calls.load(), c.native.load(), c.partial.load(), c.declined.load(),
            c.guest.load(), c.verified.load(), c.mismatches.load()};
}

void reset_stats() {
    for (Counters& c : g_stats) {
        c.calls = 0;
        c.native = 0;
        c.partial = 0;
        c.declined = 0;
        c.guest = 0;
        c.verified = 0;
        c.mismatches = 0;
    }
}

namespace detail {
void count(Id id, const Run& r) {
    Counters& c = g_stats[static_cast<size_t>(id)];
    c.calls.fetch_add(1, std::memory_order_relaxed);
    if (r.partial) c.partial.fetch_add(1, std::memory_order_relaxed);
    c.guest.fetch_add(r.count, std::memory_order_relaxed);
    const uint64_t n = c.native.fetch_add(1, std::memory_order_relaxed) + 1;
    if (log_point(n)) log_summary(id, "summary");
}
void count_declined(Id id) {
    Counters& c = g_stats[static_cast<size_t>(id)];
    c.calls.fetch_add(1, std::memory_order_relaxed);
    const uint64_t d = c.declined.fetch_add(1, std::memory_order_relaxed) + 1;
    if (d <= 4 || (d & (d - 1)) == 0) {
        std::fprintf(stderr, "REWRITE %s declined #%llu\n", info(id).name, static_cast<unsigned long long>(d));
    }
}
void census(Id id, uint32_t lr, uint64_t key) {
    Census& c = g_census[static_cast<size_t>(id)];
    std::lock_guard lock(c.mutex);
    ++c.calls;
    ++c.callers[lr];
    if (key != 0 && c.keys.size() < kCensusMaxKeys) c.keys.insert(key);
}
std::string census_line(Id id) {
    Census& c = g_census[static_cast<size_t>(id)];
    std::vector<std::pair<uint64_t, uint32_t>> top;
    uint64_t calls = 0;
    size_t keys = 0;
    {
        std::lock_guard lock(c.mutex);
        if (c.calls == 0) return {};
        calls = c.calls;
        keys = c.keys.size();
        top.reserve(c.callers.size());
        for (const auto& [lr, n] : c.callers) top.emplace_back(n, lr);
    }
    std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.first > b.first || (a.first == b.first && a.second < b.second); });
    std::string out = "REWRITE-CENSUS " + std::string(info(id).name) + " calls=" + std::to_string(calls) +
                      " callers=" + std::to_string(top.size()) + " keys=" + std::to_string(keys) + " top=";
    char buf[40];
    for (size_t i = 0; i < top.size() && i < 16; ++i) {
        std::snprintf(buf, sizeof buf, "%s%08X:%llu", i ? "," : "", top[i].second,
                      static_cast<unsigned long long>(top[i].first));
        out += buf;
    }
    return out;
}
void count_verify(Id id, bool ok) {
    Counters& c = g_stats[static_cast<size_t>(id)];
    c.verified.fetch_add(1, std::memory_order_relaxed);
    if (!ok) c.mismatches.fetch_add(1, std::memory_order_relaxed);
}
} // namespace detail

uint32_t crc16_step8_reference(uint32_t crc) { return crc_byte(crc).crc; }
} // namespace nwii::runtime::rewrites
