// nxrw (2026-12-23): the rewrite library (runtime/rewrites.h) is bit-exact
// with the guest code it replaces. Each rewrite's function (its pattern
// words, as the runtime matches them; the plane function's rodata constants
// relocated to a synthetic data page) runs on synthetic, randomised inputs
// three ways on identical images: interpreted (rewrites off, the reference),
// native (NWIIU_REWRITES=<name>) and verify (+NWIIU_REWRITES_VERIFY=1). The
// cpu at the return address (every GPR, both lanes of every FPR, CR, XER,
// LR, CTR, pc, instruction count) and all written guest memory must be
// identical; so must the stop state for random instruction budgets (a
// rewrite never crosses the slice end). The matcher is tested on positive and
// negative synthetic code, and scan() on an image with several copies.
#undef NDEBUG
#include "runtime/machine.h"
#include "runtime/native_hooks.h"
#include "runtime/rewrites.h"
#include "test_support.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::GuestMemory;
using nwii::runtime::Machine;
namespace rw = nwii::runtime::rewrites;

constexpr uint32_t kCode = 0x02000000;   // function under test
constexpr uint32_t kRet = 0x02100000;    // return address: observer, then b .
constexpr uint32_t kData = 0x10000000;   // inputs
constexpr uint32_t kDataSize = 0x40000;
constexpr uint32_t kConst = kData + 0x3F000;  // plane constants (rodata stand-in)
constexpr uint32_t kStack = 0x0C000000;
constexpr uint32_t kStackSize = 0x10000;
constexpr uint32_t kR1 = kStack + 0x8000;

struct Rng {
    uint64_t s;
    uint32_t next() {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<uint32_t>(s >> 32);
    }
    uint32_t below(uint32_t n) { return n == 0 ? 0 : next() % n; }
    // Floats biased to the interesting classes.
    uint32_t fbits() {
        switch (below(16)) {
        case 0: return 0x7FC00000u | below(0x400000);          // qNaN (payload)
        case 1: return 0x7F800001u + below(0x3FFFFF);           // sNaN
        case 2: return below(2) ? 0x7F800000u : 0xFF800000u;    // inf
        case 3: return below(2) ? 0x80000000u : 0;              // +-0
        case 4: return below(0x800000) | (below(2) << 31);      // denormal
        case 5: return std::bit_cast<uint32_t>(static_cast<float>(static_cast<int>(below(9)) - 4));
        default: {
            const float f = (static_cast<float>(next()) / 4294967296.0f - 0.5f) * 200.0f;
            return std::bit_cast<uint32_t>(f);
        }
        }
    }
};

struct Snap {
    bool valid = false;
    std::array<uint32_t, 32> gpr{};
    std::array<std::array<uint64_t, 2>, 32> fpr{};
    std::array<uint8_t, 8> cr{};
    uint32_t xer = 0, lr = 0, ctr = 0, pc = 0;
    uint64_t count = 0;
    bool operator==(const Snap&) const = default;
};
Snap snap_of(const CPUContext& c) {
    Snap s;
    s.valid = true;
    s.gpr = c.gpr;
    s.fpr = c.fpr;
    s.cr = c.cr;
    s.xer = c.xer;
    s.lr = c.lr;
    s.ctr = c.ctr;
    s.pc = c.pc;
    s.count = c.instruction_count;
    return s;
}
Snap g_snap;
void observe(CPUContext& cpu, GuestMemory&) {
    g_snap = snap_of(cpu);
    cpu.pc = kRet + 4;  // b .
    cpu.running = false;  // stop the run here
}
std::string describe(const Snap& a, const Snap& b) {
    char t[200];
    for (int i = 0; i < 32; ++i) {
        if (a.gpr[i] != b.gpr[i]) {
            std::snprintf(t, sizeof t, "r%d %08X vs %08X", i, a.gpr[i], b.gpr[i]);
            return t;
        }
        for (int l = 0; l < 2; ++l) {
            if (a.fpr[i][l] != b.fpr[i][l]) {
                std::snprintf(t, sizeof t, "f%d.%d %016llX vs %016llX", i, l,
                              static_cast<unsigned long long>(a.fpr[i][l]),
                              static_cast<unsigned long long>(b.fpr[i][l]));
                return t;
            }
        }
    }
    std::snprintf(t, sizeof t, "valid %d/%d pc %08X/%08X cr0 %X/%X ctr %08X/%08X count %llu/%llu",
                  a.valid, b.valid, a.pc, b.pc, a.cr[0], b.cr[0], a.ctr, b.ctr,
                  static_cast<unsigned long long>(a.count), static_cast<unsigned long long>(b.count));
    return t;
}

// ---- code images ---------------------------------------------------------------
// The library listings (the same words the runtime's patterns hold; scan()
// finding them in test_patterns keeps the two copies in step).
constexpr uint32_t kCrc16[24] = {
    0x39400000, 0x7C0A2840, 0x4C800020, 0x39800000, 0x54690421, 0x41820020, 0x546B083C,
    0x398C0001, 0x69631021, 0x2C0C0008, 0x5463043E, 0x4180FFE4, 0x48000014, 0x398C0001,
    0x2C0C0008, 0x54630C3C, 0x4180FFD0, 0x88040000, 0x394A0001, 0x38840001, 0x7C0A2840,
    0x7C630278, 0x4180FFB4, 0x4E800020,
};
constexpr uint32_t kAabb[64] = {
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
constexpr uint32_t kSphere[31] = {
    0x7C6C1B78, 0x39600000, 0x812C0078, 0x38600001, 0x7C0B4800, 0x4C800020, 0x390C0018,
    0xE1A80000, 0xE0040000, 0x118D0032, 0xC0040008, 0x11AC6314, 0xC1880008, 0xEDAC683A,
    0xC008000C, 0xEDAD002A, 0xC004000C, 0xFC0D0000, 0x4081000C, 0x3860FFFF, 0x4E800020,
    0xFC000050, 0xFC0D0000, 0x800C0078, 0x41800008, 0x38600000, 0x396B0001, 0x7C0B0000,
    0x39080010, 0x4180FFA8, 0x4E800020,
};
constexpr uint32_t kPlane[76] = {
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

// NW4F g3d ResDicPatricia: the bit-test helper, Find, FindIndex and FindData
// at their relative placement in the Yoshi EU v16 text (helper 02C43CC8, Find
// 02C44910, FindIndex 02C449F0, FindData 02C44A64), with the real `bl` words.
constexpr uint32_t kDicHelperOff = 0x000, kDicFindOff = 0xC48, kDicIndexOff = 0xD28, kDicDataOff = 0xD9C;
constexpr uint32_t kDicHelper[10] = {0x54A8E8FE, 0x54AA077E, 0x7C6C1B78, 0x7C082040, 0x38600000,
                                     0x4C800020, 0x7C0C40AE, 0x7C095630, 0x552307FE, 0x4E800020};
constexpr uint32_t kDicFind[56] = {
    0x7C0802A6, 0x90010004, 0x9421FFF8, 0xA183000C, 0x7C872378, 0x38C30008, 0x80030008,
    0x55892036, 0x7CA42B78, 0x7CA6482E, 0x7C002840, 0x7D664A14, 0x4081004C, 0x7CE33B78,
    0x4BFFF381, 0x2C030000, 0x810B0000, 0x41820020, 0xA18B0006, 0x55802036, 0x7CA6002E,
    0x7C082840, 0x7D660214, 0x4181FFD8, 0x4800001C, 0xA18B0004, 0x55802036, 0x7CA6002E,
    0x7C082840, 0x7D660214, 0x4181FFBC, 0x800B0008, 0x2C000000, 0x38CB0008, 0x41820040,
    0x7D460214, 0x800AFFFC, 0x7C002040, 0x392AFFFC, 0x4082002C, 0x38E7FFFF, 0x39890003,
    0x8D0C0001, 0x8D270001, 0x7C084840, 0x4082000C, 0x28080000, 0x4082FFEC, 0x7D494051,
    0x41820008, 0x39600000, 0x8001000C, 0x7C0803A6, 0x38210008, 0x7D635B78, 0x4E800020,
};
constexpr uint32_t kDicIndex[29] = {
    0x7C0802A6, 0x9421FFF0, 0x93E1000C, 0x7C7F1B79, 0x90010014, 0x41820048, 0x3984FFFF, 0x8C0C0001,
    0x2C000000, 0x4082FFF8, 0x7CA46050, 0x7FE3FB78, 0x4BFFFEF1, 0x2C030000, 0x41820024, 0x80010014,
    0x395F0018, 0x7C0803A6, 0x7D6A1850, 0x83E1000C, 0x7D632670, 0x38210010, 0x4E800020, 0x80010014,
    0x83E1000C, 0x7C0803A6, 0x38210010, 0x3860FFFF, 0x4E800020,
};
constexpr uint32_t kDicData[29] = {
    0x7C0802A6, 0x90010004, 0x2C030000, 0x9421FFF8, 0x41820050, 0x3984FFFF, 0x8D6C0001, 0x2C0B0000,
    0x4082FFF8, 0x7CA46050, 0x4BFFFE85, 0x2C030000, 0x41820030, 0x8183000C, 0x38000000, 0x2C0C0000,
    0x3943000C, 0x41820008, 0x7C0A6214, 0x7C030378, 0x8001000C, 0x7C0803A6, 0x38210008, 0x4E800020,
    0x8001000C, 0x7C0803A6, 0x38210008, 0x38600000, 0x4E800020,
};
bool is_dic(rw::Id id) {
    return id == rw::Id::g3d_resdic_find || id == rw::Id::g3d_resdic_find_index ||
           id == rw::Id::g3d_resdic_find_data;
}
std::vector<uint32_t> dic_image() {
    std::vector<uint32_t> w(0x1000 / 4, 0x60000000u);
    const auto put = [&](uint32_t off, const uint32_t* src, size_t n) {
        for (size_t i = 0; i < n; ++i) w[off / 4 + i] = src[i];
    };
    put(kDicHelperOff, kDicHelper, 10);
    put(kDicFindOff, kDicFind, 56);
    put(kDicIndexOff, kDicIndex, 29);
    put(kDicDataOff, kDicData, 29);
    return w;
}
// Function start of the rewrite's code in its test image.
uint32_t entry_of(rw::Id id) {
    switch (id) {
    case rw::Id::g3d_resdic_find: return kCode + kDicFindOff;
    case rw::Id::g3d_resdic_find_index: return kCode + kDicIndexOff;
    case rw::Id::g3d_resdic_find_data: return kCode + kDicDataOff;
    default: return kCode;
    }
}
// Dict tests: also hook Find itself (a wrapper that declines still runs Find natively).
bool g_hook_find_too = false;

std::vector<uint32_t> words_of(rw::Id id) {
    switch (id) {
    case rw::Id::g3d_resdic_find:
    case rw::Id::g3d_resdic_find_index:
    case rw::Id::g3d_resdic_find_data: return dic_image();
    case rw::Id::crc16_ccitt: return {std::begin(kCrc16), std::end(kCrc16)};
    case rw::Id::g3d_aabb_points: return {std::begin(kAabb), std::end(kAabb)};
    case rw::Id::g3d_sphere_frustum: return {std::begin(kSphere), std::end(kSphere)};
    default: {
        std::vector<uint32_t> w(std::begin(kPlane), std::end(kPlane));
        // Relocate the 3 constants (lis rX,ha; lfs fY,lo(rX)) into kConst.
        const uint32_t pairs[3][2] = {{33, 37}, {54, 55}, {58, 60}};
        for (int k = 0; k < 3; ++k) {
            const uint32_t a = kConst + 4 * k;
            const uint32_t ha = (a + 0x8000u) >> 16, lo = a & 0xFFFFu;
            w[pairs[k][0]] = (w[pairs[k][0]] & 0xFFFF0000u) | ha;
            w[pairs[k][1]] = (w[pairs[k][1]] & 0xFFFF0000u) | lo;
        }
        return w;
    }
    }
}

std::vector<uint8_t> bytes_of(const std::vector<uint32_t>& w) {
    std::vector<uint8_t> out;
    for (const uint32_t x : w) {
        for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>(x >> s));
    }
    return out;
}

using Setup = std::function<void(GuestMemory&, CPUContext&)>;

struct Result {
    Snap snap, end;
    std::vector<uint8_t> stack, data;
    bool faulted = false;
};

Result run_once(rw::Id id, const Setup& setup, const char* mode, uint64_t budget, bool observer = true) {
    if (*mode == '\0') {
        unsetenv("NWIIU_REWRITES");
    } else {
        setenv("NWIIU_REWRITES", g_hook_find_too ? "all" : rw::info(id).name, 1);
    }
    if (std::strcmp(mode, "verify") == 0) setenv("NWIIU_REWRITES_VERIFY", "1", 1);
    else unsetenv("NWIIU_REWRITES_VERIFY");
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    image.memory.map(kCode, 0x1000, {true, false, true}, bytes_of(words_of(id)));
    image.memory.map(kRet, 0x1000, {true, false, true},
                     bytes_of({0x60000000u, 0x48000000u}));  // nop; b .
    image.memory.map(kData, kDataSize, {true, true, false});
    image.memory.map(kStack, kStackSize, {true, true, false});
    const float consts[3] = {1.0e-6f, 0.5f, 1.5f};  // eps, 0.5, 1.5 (values of the real build)
    for (int k = 0; k < 3; ++k) image.memory.write32(kConst + 4 * k, std::bit_cast<uint32_t>(consts[k]), 0);
    CPUContext cpu;
    cpu.pc = entry_of(id);
    cpu.lr = kRet;
    cpu.gpr[1] = kR1;
    Rng poison{0x5EED};
    for (uint32_t i = 2; i < 32; ++i) cpu.gpr[i] = 0xA5A50000u + i;
    for (auto& f : cpu.fpr) {
        f[0] = (uint64_t{poison.next()} << 32) | poison.next();
        f[1] = (uint64_t{poison.next()} << 32) | poison.next();
    }
    cpu.ctr = 0x1234;
    setup(image.memory, cpu);
    std::map<uint32_t, std::string> hooks{
        {entry_of(id) + rw::info(id).hook_offset, std::string("Rewrite(name=") + rw::info(id).name + ")"}};
    if (g_hook_find_too && is_dic(id)) hooks[kCode + kDicFindOff] = "Rewrite(name=g3d_resdic_find)";
    Machine machine(image, {}, std::nullopt, std::nullopt, hooks);
    if (observer) machine.executor().register_patch(kRet, &observe);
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
    unsetenv("NWIIU_REWRITES");
    unsetenv("NWIIU_REWRITES_VERIFY");
    return r;
}

int g_cases = 0;
uint64_t g_native = 0;

void check_case(rw::Id id, const Setup& setup, const std::string& name, bool expect_native = true,
                uint64_t budget = 50'000'000) {
    ++g_cases;
    const Result ref = run_once(id, setup, "", budget);
    rw::reset_stats();
    const Result nat = run_once(id, setup, "1", budget);
    const rw::Stats ns = rw::stats(id);
    test::require(ref.faulted == nat.faulted, name + ": fault parity");
    if (!ref.faulted) test::require(ref.snap.valid, name + ": reference returned");
    test::require(ref.snap == nat.snap, name + ": native == guest at the return: " + describe(ref.snap, nat.snap));
    if (ref.stack != nat.stack) {
        for (size_t i = 0; i + 4 <= ref.stack.size(); i += 4) {
            if (std::memcmp(&ref.stack[i], &nat.stack[i], 4) != 0) {
                std::printf("stack +%zX (r1%+d): %02X%02X%02X%02X vs %02X%02X%02X%02X\n", i,
                            static_cast<int>(kStack + i) - static_cast<int>(kR1), ref.stack[i], ref.stack[i + 1],
                            ref.stack[i + 2], ref.stack[i + 3], nat.stack[i], nat.stack[i + 1], nat.stack[i + 2],
                            nat.stack[i + 3]);
            }
        }
    }
    test::require(ref.stack == nat.stack, name + ": stack memory identical");
    test::require(ref.data == nat.data, name + ": data memory identical");
    if (expect_native && !ref.faulted) test::require(ns.native >= 1, name + ": rewrite ran natively");
    g_native += ns.native;
    rw::reset_stats();
    const Result ver = run_once(id, setup, "verify", budget);
    const rw::Stats vs = rw::stats(id);
    test::require(vs.mismatches == 0, name + ": verify reports 0 mismatches");
    test::require(ver.snap == ref.snap && ver.stack == ref.stack && ver.data == ref.data,
                  name + ": verify keeps the guest result");
    if (expect_native && !ref.faulted) test::require(vs.verified >= 1, name + ": verify compared");
}

// A rewrite never crosses the slice end: for any budget, native and guest stop
// at the same instruction in the same state.
void check_budget(rw::Id id, const Setup& setup, const std::string& name, uint64_t budget) {
    ++g_cases;
    const Result ref = run_once(id, setup, "", budget, false);
    const Result nat = run_once(id, setup, "1", budget, false);
    test::require(ref.faulted == nat.faulted, name + ": fault parity (budget)");
    test::require(ref.end == nat.end, name + ": same stop state at budget " + std::to_string(budget) + ": " +
                                          describe(ref.end, nat.end));
    test::require(ref.stack == nat.stack && ref.data == nat.data, name + ": same memory at the budget");
}

// ---- crc16_ccitt -------------------------------------------------------------
uint32_t crc_model(uint32_t crc, const std::vector<uint8_t>& data) {
    for (const uint8_t b : data) crc = rw::crc16_step8_reference(crc) ^ b;
    return crc;
}

void test_crc16() {
    Rng rng{11};
    // The native table equals the bitwise step for every 16-bit value.
    for (uint32_t c = 0; c <= 0xFFFF; c += 1 + (c & 7)) {
        uint32_t x = c;
        for (int k = 0; k < 8; ++k) x = (x & 0x8000) ? ((x << 1) ^ 0x1021) & 0xFFFF : (x << 1) & 0xFFFE;
        test::require(rw::crc16_step8_reference(c) == x, "crc step8 reference");
    }
    for (int round = 0; round < 90; ++round) {
        const uint32_t len = round < 6 ? static_cast<uint32_t>(round) : 1 + rng.below(round < 60 ? 64 : 3000);
        const uint32_t at = kData + 0x100 + rng.below(64);
        std::vector<uint8_t> buf(len);
        for (auto& b : buf) b = static_cast<uint8_t>(rng.below(4) == 0 ? (rng.below(2) ? 0xFF : 0) : rng.next());
        const uint32_t start = round % 7 == 3 ? rng.next() : rng.below(0x10000);  // 32-bit starts too
        const uint32_t xer = rng.below(2) ? 0x80000000u : 0;
        const Setup setup = [=](GuestMemory& m, CPUContext& cpu) {
            for (uint32_t i = 0; i < len; ++i) m.write8(at + i, buf[i], 0);
            cpu.gpr[3] = start;
            cpu.gpr[4] = at;
            cpu.gpr[5] = len;
            cpu.xer = xer;
        };
        const std::string name = "crc16 len " + std::to_string(len);
        check_case(rw::Id::crc16_ccitt, setup, name, len > 0);
        if (len > 0 && start <= 0xFFFF) {
            const Result ref = run_once(rw::Id::crc16_ccitt, setup, "1", 50'000'000);
            test::require(ref.snap.gpr[3] == crc_model(start, buf), name + ": crc model");
        }
        check_budget(rw::Id::crc16_ccitt, setup, name, 1 + rng.below(len * 40 + 80));
    }
    // A buffer that runs into unmapped memory: the guest faults at the same byte.
    const Setup off_end = [](GuestMemory&, CPUContext& cpu) {
        cpu.gpr[3] = 0x1234;
        cpu.gpr[4] = kData + kDataSize - 40;
        cpu.gpr[5] = 100;
    };
    check_case(rw::Id::crc16_ccitt, off_end, "crc16 runs off the mapping", false);
}

// ---- g3d_aabb_points -----------------------------------------------------------
void test_aabb() {
    Rng rng{12};
    for (int round = 0; round < 90; ++round) {
        const uint32_t n = round < 3 ? static_cast<uint32_t>(round) : 1 + rng.below(round < 60 ? 12 : 400);
        const uint32_t at = kData + 0x400 + 4 * rng.below(16);
        std::vector<uint32_t> pts(3 * std::max<uint32_t>(n, 1));
        for (auto& p : pts) p = rng.fbits();
        const Setup setup = [=](GuestMemory& m, CPUContext& cpu) {
            for (size_t i = 0; i < pts.size(); ++i) m.write32(at + 4 * static_cast<uint32_t>(i), pts[i], 0);
            cpu.gpr[3] = kData + 0x100;  // the box
            cpu.gpr[4] = at;
            cpu.gpr[5] = n;
        };
        const std::string name = "aabb n " + std::to_string(n);
        check_case(rw::Id::g3d_aabb_points, setup, name, n > 0);
        if (n > 0) check_budget(rw::Id::g3d_aabb_points, setup, name, 1 + rng.below(n * 36 + 60));
    }
    // Points that overlap the function's stack floats: declined, guest result.
    const Setup alias = [](GuestMemory& m, CPUContext& cpu) {
        for (uint32_t i = 0; i < 12; ++i) m.write32(kR1 - 0x20 + 4 * i, 0x3F800000u + i, 0);
        cpu.gpr[3] = kData + 0x100;
        cpu.gpr[4] = kR1 - 0x20;  // frame r1 = kR1 - 0x20: points overlap r1+8..r1+0x20
        cpu.gpr[5] = 4;
    };
    check_case(rw::Id::g3d_aabb_points, alias, "aabb points alias the frame", false);
}

// ---- g3d_sphere_frustum --------------------------------------------------------
void test_sphere() {
    Rng rng{13};
    for (int round = 0; round < 120; ++round) {
        // The count (+0x78) follows the planes (+0x18): a view volume holds at
        // most 6; larger counts read the count word itself as plane 7 (the
        // function's own memory layout), covered by the last rounds.
        const int32_t n = round < 3 ? -round : static_cast<int32_t>(1 + rng.below(round < 100 ? 6 : 40));
        const uint32_t vol = kData + 0x200;
        const uint32_t sph = kData + 0x100 + 16 * rng.below(4);
        const bool easy = rng.below(2) == 0;  // ordinary numbers: all three outcomes
        std::vector<uint32_t> planes(4 * std::max(n, 0)), s(4);
        for (auto& p : planes) p = easy ? std::bit_cast<uint32_t>(static_cast<float>(static_cast<int>(rng.below(21)) - 10) / 4.0f) : rng.fbits();
        for (auto& x : s) x = easy ? std::bit_cast<uint32_t>(static_cast<float>(rng.below(16)) / 2.0f) : rng.fbits();
        const uint32_t gqr0 = round % 17 == 5 ? 0x00040004u : 0;  // quantised GQR0: declined
        const uint32_t xer = rng.below(2) ? 0x80000000u : 0;
        const Setup setup = [=](GuestMemory& m, CPUContext& cpu) {
            for (size_t i = 0; i < planes.size(); ++i) m.write32(vol + 0x18 + 4 * static_cast<uint32_t>(i), planes[i], 0);
            m.write32(vol + 0x78, static_cast<uint32_t>(n), 0);
            for (uint32_t i = 0; i < 4; ++i) m.write32(sph + 4 * i, s[i], 0);
            cpu.gpr[3] = vol;
            cpu.gpr[4] = sph;
            cpu.gqr[0] = gqr0;
            cpu.xer = xer;
        };
        const std::string name = "sphere n " + std::to_string(n) + " round " + std::to_string(round);
        check_case(rw::Id::g3d_sphere_frustum, setup, name, gqr0 == 0 && n <= 6);
        check_budget(rw::Id::g3d_sphere_frustum, setup, name, 1 + rng.below(40 + 21 * std::max(n, 0)));
    }
    const Setup bad = [](GuestMemory& m, CPUContext& cpu) {
        m.write32(kData + 0x200 + 0x78, 2, 0);
        cpu.gpr[3] = kData + 0x200;
        cpu.gpr[4] = 0x30000000;  // unmapped sphere: the guest faults
    };
    check_case(rw::Id::g3d_sphere_frustum, bad, "sphere unmapped", false);
}

// ---- g3d_plane_points ----------------------------------------------------------
void test_plane() {
    Rng rng{14};
    for (int round = 0; round < 150; ++round) {
        const uint32_t pl = kData + 0x100, a = kData + 0x200, b = kData + 0x300, c = kData + 0x400;
        std::vector<uint32_t> v(9), n0(4);
        const int kind = round % 5;
        for (int i = 0; i < 9; ++i) {
            v[i] = kind == 4 ? rng.fbits()
                             : std::bit_cast<uint32_t>(static_cast<float>(static_cast<int>(rng.below(2001)) - 1000) / 37.0f);
        }
        if (kind == 3) {  // colinear points: the degenerate branch
            for (int i = 0; i < 3; ++i) {
                const float p0 = std::bit_cast<float>(v[i]), d = std::bit_cast<float>(v[3 + i]) - p0;
                v[6 + i] = std::bit_cast<uint32_t>(p0 + 2.0f * d);
            }
        }
        for (auto& x : n0) x = rng.fbits();
        const bool alias = round % 13 == 7;  // the plane object is point a
        const uint32_t gqr0 = round % 19 == 9 ? 0x00050000u : 0;
        const Setup setup = [=](GuestMemory& m, CPUContext& cpu) {
            for (int i = 0; i < 3; ++i) {
                m.write32(a + 4 * i, v[i], 0);
                m.write32(b + 4 * i, v[3 + i], 0);
                m.write32(c + 4 * i, v[6 + i], 0);
            }
            for (int i = 0; i < 4; ++i) m.write32(pl + 4 * i, n0[i], 0);
            cpu.gpr[3] = alias ? a : pl;
            cpu.gpr[4] = a;
            cpu.gpr[5] = b;
            cpu.gpr[6] = c;
            cpu.gqr[0] = gqr0;
        };
        const std::string name = "plane round " + std::to_string(round);
        check_case(rw::Id::g3d_plane_points, setup, name, gqr0 == 0 && !alias);
        check_budget(rw::Id::g3d_plane_points, setup, name, 1 + rng.below(90));
    }
}

// ---- patterns ------------------------------------------------------------------
void test_patterns() {
    // One image with every function twice (the plane with two different
    // constant addresses) plus a mutated copy of each: scan finds exactly the
    // intact ones at the right hook addresses, with the plane constants.
    std::vector<uint32_t> img;
    std::vector<std::pair<uint32_t, rw::Id>> want;
    const uint32_t base = 0x02000000;
    for (int copy = 0; copy < 3; ++copy) {
        for (const rw::Id id : {rw::Id::crc16_ccitt, rw::Id::g3d_aabb_points, rw::Id::g3d_sphere_frustum,
                                rw::Id::g3d_plane_points}) {
            std::vector<uint32_t> w = words_of(id);
            if (id == rw::Id::g3d_plane_points && copy == 1) {
                w[33] = (w[33] & 0xFFFF0000u) | 0x1234;
                w[37] = (w[37] & 0xFFFF0000u) | 0x8000;
            }
            if (copy == 2) w[w.size() / 2] ^= 0x00200000u;  // a register field changed
            const uint32_t f = base + 4 * static_cast<uint32_t>(img.size());
            if (copy < 2) want.push_back({f + rw::info(id).hook_offset, id});
            img.insert(img.end(), w.begin(), w.end());
            img.push_back(0x60000000u);
        }
    }
    const std::vector<uint8_t> bytes = bytes_of(img);
    const auto hits = rw::scan(bytes.data(), bytes.size(), base);
    test::require(hits.size() == want.size(), "scan finds exactly the intact copies");
    for (size_t i = 0; i < hits.size(); ++i) {
        test::require(hits[i].hook == want[i].first && hits[i].id == want[i].second, "scan hook address + id");
        test::require(hits[i].row.find(rw::info(want[i].second).name) != std::string::npos, "scan row names it");
    }
    rw::Params p;
    const uint32_t plane2 = want[7].first;
    test::require(rw::match_words(rw::Id::g3d_plane_points, bytes.data(), bytes.size(), base, plane2, &p),
                  "plane copy 2 matches");
    test::require(p.const_hi[0] == 0x12340000u && p.const_lo[0] == -0x8000, "plane constants decoded (ha/lo)");
    // Negative: the wrong rewrite at an address, a truncated image, a hook
    // offset that does not land on the function.
    test::require(!rw::match_words(rw::Id::g3d_sphere_frustum, bytes.data(), bytes.size(), base, want[0].first, nullptr),
                  "crc is not the sphere");
    test::require(!rw::match_words(rw::Id::crc16_ccitt, bytes.data(), 40, base, base, nullptr), "truncated");
    // match() on guest memory and parse().
    ExecutionImage image;
    image.memory.map(kCode, 0x1000, {true, false, true}, bytes_of(words_of(rw::Id::crc16_ccitt)));
    test::require(rw::match(rw::Id::crc16_ccitt, image.memory, kCode + 0xC, p) && p.function == kCode,
                  "match at the loop head");
    test::require(!rw::match(rw::Id::crc16_ccitt, image.memory, kCode, p), "match at the wrong hook");
    test::require(!rw::match(rw::Id::g3d_aabb_points, image.memory, kCode + 0x38, p), "other function");
    test::require(rw::parse("Rewrite(name=g3d_plane_points)") == rw::Id::g3d_plane_points, "parse");
    bool threw = false;
    try {
        (void)rw::parse("Rewrite(name=nope)");
    } catch (const std::runtime_error&) {
        threw = true;
    }
    test::require(threw, "unknown rewrite rejected");
    // The gate: off unless named, "all", list items.
    unsetenv("NWIIU_REWRITES");
    test::require(!rw::enabled("crc16_ccitt"), "off by default");
    setenv("NWIIU_REWRITES", "taskmgr_wait, crc16_ccitt", 1);
    test::require(rw::enabled("crc16_ccitt") && !rw::enabled("g3d_plane_points"), "list");
    setenv("NWIIU_REWRITES", "all", 1);
    test::require(rw::enabled("g3d_plane_points"), "all");
    unsetenv("NWIIU_REWRITES");
}

// A row whose guest code is not the pattern installs nothing.
void test_not_installed() {
    setenv("NWIIU_REWRITES", "all", 1);
    ExecutionImage image;
    std::vector<uint32_t> w = words_of(rw::Id::g3d_sphere_frustum);
    w[9] ^= 0x00200000u;
    image.memory.map(kCode, 0x1000, {true, false, true}, bytes_of(w));
    const std::map<uint32_t, std::string> hooks{{kCode, "Rewrite(name=g3d_sphere_frustum)"}};
    Machine machine(image, {}, std::nullopt, std::nullopt, hooks);
    test::require(!machine.executor().is_patched(kCode), "mismatching code: not installed");
    unsetenv("NWIIU_REWRITES");
}

// ---- g3d_resdic_* --------------------------------------------------------------
// A synthetic Patricia dictionary in the layout the guest code reads: header
// (+0 size, +4 count), root node at +8, entry i at +8 + 16 i; node +0 ref bit,
// +4 left, +6 right (u16 indices), +8 name offset (from +8), +C data offset
// (from +C); names = u32 length + bytes + NUL. Bit test = the helper's:
// bit (ref & 7) of name[ref >> 3], 0 past the length. Refs decrease going down
// (root ref 0xFFFFFFFF); a child whose ref is not smaller is a back edge.
struct DicNode {
    uint32_t ref = 0xFFFFFFFFu;
    uint16_t left = 0, right = 0;
    std::string key;
    uint32_t data = 0;  // data offset (0 = none)
};
uint32_t dic_bit(const std::string& k, uint32_t ref) {
    const uint32_t byte = ref >> 3;
    return byte < k.size() ? (static_cast<uint8_t>(k[byte]) >> (ref & 7)) & 1u : 0u;
}
uint32_t dic_search(const std::vector<DicNode>& t, const std::string& k) {
    uint32_t p = 0, x = t[0].left;
    while (t[x].ref < t[p].ref) {
        p = x;
        x = dic_bit(k, t[x].ref) ? t[x].right : t[x].left;
    }
    return x;
}
bool dic_insert(std::vector<DicNode>& t, const std::string& k) {
    const uint32_t hit = dic_search(t, k);
    if (hit != 0 && t[hit].key == k) return false;
    const std::string& o = t[hit].key;  // root: "" (all bits 0)
    uint32_t i = UINT32_MAX;
    for (uint32_t ref = static_cast<uint32_t>(8 * std::max(k.size(), o.size())); ref-- > 0;) {
        if (dic_bit(k, ref) != dic_bit(o, ref)) {
            i = ref;
            break;
        }
    }
    if (i == UINT32_MAX) return false;
    uint32_t p = 0, x = t[0].left;
    while (t[x].ref < t[p].ref && t[x].ref > i) {
        p = x;
        x = dic_bit(k, t[x].ref) ? t[x].right : t[x].left;
    }
    DicNode n;
    n.ref = i;
    n.key = k;
    const uint16_t self = static_cast<uint16_t>(t.size());
    if (dic_bit(k, i)) {
        n.right = self;
        n.left = static_cast<uint16_t>(x);
    } else {
        n.left = self;
        n.right = static_cast<uint16_t>(x);
    }
    t.push_back(n);
    if (p == 0) t[0].left = self;
    else if (dic_bit(k, t[p].ref)) t[p].right = self;
    else t[p].left = self;
    return true;
}

struct DicImage {
    uint32_t dic = 0;
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> blobs;  // address, bytes
    std::vector<std::string> keys;
};
// Writes the dictionary at `dic` and its names at `names`.
DicImage dic_build(Rng& rng, uint32_t dic, uint32_t names, int n, int alphabet, int maxlen, bool root_name,
                   int corrupt) {
    std::vector<DicNode> t(1);
    t[0].key = "";
    DicImage img;
    img.dic = dic;
    for (int tries = 0; static_cast<int>(t.size()) - 1 < n && tries < n * 8; ++tries) {
        const uint32_t len = 1 + rng.below(static_cast<uint32_t>(maxlen));
        std::string k;
        for (uint32_t c = 0; c < len; ++c) k.push_back(static_cast<char>('a' + rng.below(static_cast<uint32_t>(alphabet))));
        if (rng.below(5) == 0) k[0] = static_cast<char>(0x80 + rng.below(0x7F));  // high bytes too
        if (dic_insert(t, k)) img.keys.push_back(k);
    }
    for (size_t i = 1; i < t.size(); ++i) t[i].data = rng.below(4) == 0 ? 0 : 0x100 + 4 * rng.below(64);
    std::vector<uint8_t> d(8 + 16 * t.size());
    std::vector<uint8_t> nm;
    const auto be32 = [](std::vector<uint8_t>& v, size_t at, uint32_t x) {
        v[at] = static_cast<uint8_t>(x >> 24);
        v[at + 1] = static_cast<uint8_t>(x >> 16);
        v[at + 2] = static_cast<uint8_t>(x >> 8);
        v[at + 3] = static_cast<uint8_t>(x);
    };
    be32(d, 0, static_cast<uint32_t>(d.size()));
    be32(d, 4, static_cast<uint32_t>(t.size() - 1));
    for (size_t i = 0; i < t.size(); ++i) {
        const size_t at = 8 + 16 * i;
        DicNode nd = t[i];
        if (corrupt > 0 && rng.below(static_cast<uint32_t>(corrupt)) == 0) {
            switch (rng.below(3)) {
            case 0: nd.ref = rng.next(); break;
            case 1: nd.left = static_cast<uint16_t>(rng.below(static_cast<uint32_t>(t.size() + 3))); break;
            default: nd.right = static_cast<uint16_t>(rng.next()); break;  // far outside the table
            }
        }
        be32(d, at, nd.ref);
        d[at + 4] = static_cast<uint8_t>(nd.left >> 8);
        d[at + 5] = static_cast<uint8_t>(nd.left);
        d[at + 6] = static_cast<uint8_t>(nd.right >> 8);
        d[at + 7] = static_cast<uint8_t>(nd.right);
        uint32_t name_off = 0;
        if (i != 0 || root_name) {
            // u32 length, bytes, NUL, pad to 4
            while (nm.size() % 4) nm.push_back(0);
            nm.resize(nm.size() + 4);
            be32(nm, nm.size() - 4, static_cast<uint32_t>(nd.key.size()));
            const uint32_t str = names + static_cast<uint32_t>(nm.size());
            for (const char c : nd.key) nm.push_back(static_cast<uint8_t>(c));
            nm.push_back(0);
            name_off = str - (dic + static_cast<uint32_t>(at) + 8);
        }
        be32(d, at + 8, name_off);
        be32(d, at + 12, nd.data);
    }
    img.blobs.push_back({dic, d});
    img.blobs.push_back({names, nm});
    return img;
}

void put_blobs(GuestMemory& m, const std::vector<std::pair<uint32_t, std::vector<uint8_t>>>& blobs) {
    for (const auto& [at, bytes] : blobs) {
        for (size_t i = 0; i < bytes.size(); ++i) m.write8(at + static_cast<uint32_t>(i), bytes[i], 0);
    }
}

void test_resdic() {
    Rng rng{21};
    const rw::Id ids[3] = {rw::Id::g3d_resdic_find_index, rw::Id::g3d_resdic_find_data, rw::Id::g3d_resdic_find};
    for (int round = 0; round < 240; ++round) {
        const rw::Id id = ids[round % 3];
        const int n = round < 6 ? round / 3 : static_cast<int>(1 + rng.below(round < 150 ? 24 : 300));
        // Dictionary and names near page boundaries in the data region.
        const uint32_t dic = kData + 0x1000 * (1 + rng.below(8)) - 8 * rng.below(64);
        const uint32_t names = kData + 0x14000 + 0x1000 * rng.below(8) - 4 * rng.below(32);
        const int corrupt = round % 11 == 10 ? 4 : 0;
        DicImage img = dic_build(rng, dic, names, n, 2 + static_cast<int>(rng.below(5)), 1 + static_cast<int>(rng.below(20)),
                                 rng.below(3) == 0, corrupt);
        // The key: a present one, a near miss, the empty string, a prefix.
        std::string key;
        const uint32_t pick = rng.below(6);
        if (!img.keys.empty() && pick <= 2) key = img.keys[rng.below(static_cast<uint32_t>(img.keys.size()))];
        else if (!img.keys.empty() && pick == 3) {
            key = img.keys[rng.below(static_cast<uint32_t>(img.keys.size()))];
            key.back() = static_cast<char>(key.back() ^ (1 << rng.below(7)));
            if (key.back() == 0) key.back() = 'z';
        } else if (!img.keys.empty() && pick == 4) {
            key = img.keys[rng.below(static_cast<uint32_t>(img.keys.size()))];
            key.resize(key.size() / 2);
        } else {
            for (uint32_t c = rng.below(6); c > 0; --c) key.push_back(static_cast<char>('a' + rng.below(4)));
        }
        const uint32_t keyat = kData + 0x30000 + 0x1000 * rng.below(4) - rng.below(16);
        const bool null_dic = id != rw::Id::g3d_resdic_find && round % 17 == 5;
        const uint32_t xer = rng.below(2) ? 0x80000000u : (rng.below(2) ? 0x20000000u : 0);  // SO / CA in
        const uint32_t r31 = rng.next();
        const Setup setup = [=](GuestMemory& m, CPUContext& cpu) {
            put_blobs(m, img.blobs);
            for (size_t i = 0; i < key.size(); ++i) m.write8(keyat + static_cast<uint32_t>(i), static_cast<uint8_t>(key[i]), 0);
            m.write8(keyat + static_cast<uint32_t>(key.size()), 0, 0);
            cpu.gpr[3] = null_dic ? 0 : dic;
            cpu.gpr[4] = keyat;
            cpu.gpr[5] = static_cast<uint32_t>(key.size());  // Find's length argument
            cpu.gpr[31] = r31;
            cpu.xer = xer;
        };
        const std::string name = std::string(rw::info(id).name) + " round " + std::to_string(round) + " n " +
                                 std::to_string(img.keys.size()) + (corrupt ? " corrupt" : "");
        g_hook_find_too = round % 5 == 4;
        check_case(id, setup, name, corrupt == 0);
        check_budget(id, setup, name, 1 + rng.below(60 + 40 * static_cast<uint32_t>(key.size()) + 20 * 12));
        g_hook_find_too = false;
        // The model: FindIndex returns the key's entry index, FindData its data pointer.
        if (corrupt == 0 && !null_dic && id != rw::Id::g3d_resdic_find) {
            const Result r = run_once(id, setup, "1", 50'000'000);
            int want = -1;
            for (size_t i = 0; i < img.keys.size(); ++i) {
                if (img.keys[i] == key) want = static_cast<int>(i);  // insertion order = node order
            }
            if (id == rw::Id::g3d_resdic_find_index) {
                test::require(static_cast<int32_t>(r.snap.gpr[3]) == want, name + ": index model");
            } else if (want < 0) {
                test::require(r.snap.gpr[3] == 0, name + ": data model (missing)");
            }
        }
    }
    // A name inside the stack words the code writes: declined, guest result.
    {
        Rng r2{22};
        DicImage img = dic_build(r2, kData + 0x2000, kData + 0x5000, 10, 3, 6, false, 0);
        const std::string key = img.keys[0];
        const Setup on_stack = [=](GuestMemory& m, CPUContext& cpu) {
            put_blobs(m, img.blobs);
            for (size_t i = 0; i <= key.size(); ++i)
                m.write8(kR1 - 0x18 + static_cast<uint32_t>(i), i < key.size() ? static_cast<uint8_t>(key[i]) : 0, 0);
            cpu.gpr[3] = kData + 0x2000;
            cpu.gpr[4] = kR1 - 0x18;
        };
        check_case(rw::Id::g3d_resdic_find_index, on_stack, "resdic key on the written stack words", false);
    }
    // A dictionary in unmapped memory: the guest faults at the same load.
    const Setup unmapped = [](GuestMemory& m, CPUContext& cpu) {
        m.write8(kData + 0x100, 'a', 0);
        m.write8(kData + 0x101, 0, 0);
        cpu.gpr[3] = 0x30000000;
        cpu.gpr[4] = kData + 0x100;
    };
    check_case(rw::Id::g3d_resdic_find_data, unmapped, "resdic unmapped dictionary", false);
    // A key that runs off the end of the mapping (no NUL): the guest faults in strlen.
    const Setup no_nul = [](GuestMemory& m, CPUContext& cpu) {
        for (uint32_t i = 0; i < 64; ++i) m.write8(kData + kDataSize - 64 + i, 'q', 0);
        cpu.gpr[3] = kData + 0x2000;
        cpu.gpr[4] = kData + kDataSize - 64;
    };
    check_case(rw::Id::g3d_resdic_find_index, no_nul, "resdic key without NUL", false);
}

// The dict patterns: Find needs its helper behind the `bl`, the wrappers need
// Find behind theirs; scan() reports all three in the real layout.
void test_resdic_patterns() {
    const std::vector<uint8_t> bytes = bytes_of(dic_image());
    rw::Params p;
    test::require(rw::match_words(rw::Id::g3d_resdic_find_index, bytes.data(), bytes.size(), kCode,
                                  kCode + kDicIndexOff, &p),
                  "find_index matches");
    test::require(p.find == kCode + kDicFindOff && p.helper == kCode + kDicHelperOff, "find_index callee + helper");
    test::require(rw::match_words(rw::Id::g3d_resdic_find_data, bytes.data(), bytes.size(), kCode, kCode + kDicDataOff, &p) &&
                      p.find == kCode + kDicFindOff,
                  "find_data matches");
    test::require(rw::match_words(rw::Id::g3d_resdic_find, bytes.data(), bytes.size(), kCode, kCode + kDicFindOff, &p) &&
                      p.helper == kCode + kDicHelperOff,
                  "find matches");
    const auto hits = rw::scan(bytes.data(), bytes.size(), kCode);
    test::require(hits.size() == 3, "scan finds Find + both wrappers");
    // A changed helper word breaks all three; a wrapper whose bl misses Find breaks only that one.
    std::vector<uint32_t> w = dic_image();
    w[kDicHelperOff / 4 + 7] ^= 0x00010000u;
    std::vector<uint8_t> b2 = bytes_of(w);
    test::require(rw::scan(b2.data(), b2.size(), kCode).empty(), "helper mutated: nothing matches");
    w = dic_image();
    w[kDicIndexOff / 4 + 12] -= 4;  // bl Find-4
    b2 = bytes_of(w);
    test::require(rw::scan(b2.data(), b2.size(), kCode).size() == 2, "wrapper bl elsewhere: no match");
    // The bl target outside the image (negative offset): no match, no crash.
    w = dic_image();
    w[kDicIndexOff / 4 + 12] = 0x4B000001u;
    b2 = bytes_of(w);
    test::require(!rw::match_words(rw::Id::g3d_resdic_find_index, b2.data(), b2.size(), kCode, kCode + kDicIndexOff, nullptr),
                  "bl out of the image");
    ExecutionImage image;
    image.memory.map(kCode, 0x1000, {true, false, true}, bytes);
    test::require(rw::match(rw::Id::g3d_resdic_find_data, image.memory, kCode + kDicDataOff, p) &&
                      p.find == kCode + kDicFindOff && p.function == kCode + kDicDataOff,
                  "match on guest memory");
}
} // namespace

int main() {

    test_patterns();
    test_not_installed();
    test_crc16();
    test_aabb();
    test_sphere();
    test_plane();
    test_resdic_patterns();
    test_resdic();
    std::printf("rewrites_test: %d cases ok, %llu native runs\n", g_cases,
                static_cast<unsigned long long>(g_native));
    return 0;
}
