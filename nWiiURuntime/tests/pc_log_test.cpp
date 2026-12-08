// pmharden: these tests use assert(); keep it live in Release (-DNDEBUG) builds.
#undef NDEBUG
// zgfx2 NWIIU_PC_LOG: parsing of the PC list / limits / memory dump spec, the
// log-or-skip decision and the line format incl. the EABI back-chain walk.
// Synthetic guest memory only.
#include "runtime/pc_log.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <map>
#include <string>

namespace {
using nwii::runtime::pclog::Config;
using nwii::runtime::pclog::Hit;
using nwii::runtime::pclog::format;
using nwii::runtime::pclog::parse;

void test_pc_list_parsing() {
    const Config off = parse(nullptr, nullptr, nullptr, nullptr);
    test::require(!off.enabled() && off.max_lines == 32 && off.every == 4096 && off.mem_reg < 0,
                  "no env: disabled, defaults 32 lines / every 4096 / no memory dump");
    const Config c = parse("2BE2068,02be325c, 0x2408A34", nullptr, nullptr, nullptr);
    test::require(c.enabled() && c.count == 3 && c.pcs[0] == 0x02BE2068u && c.pcs[1] == 0x02BE325Cu &&
                      c.pcs[2] == 0x02408A34u,
                  "hex PCs, upper / lower case, optional 0x, comma and space separated");
    test::require(c.index_of(0x02BE325Cu) == 1 && c.index_of(0x02BE2064u) == -1,
                  "index_of finds listed PCs only");
    const Config bad = parse("zz,2000002,0,2000010", nullptr, nullptr, nullptr);
    test::require(bad.count == 1 && bad.pcs[0] == 0x02000010u,
                  "non-hex text, unaligned and zero PCs are skipped");
    std::string many;
    for (int i = 0; i < 20; ++i) many += "200" + std::to_string(i % 10) + "000,";
    const Config cap = parse(many.c_str(), nullptr, nullptr, nullptr);
    test::require(cap.count == 16, "at most 16 PCs");
}

void test_limits_and_memory_spec() {
    const Config c = parse("2000000", "5", "100", "r20:0x1C0");
    test::require(c.max_lines == 5 && c.every == 100 && c.mem_reg == 20 && c.mem_len == 0x1C0,
                  "max / every / r<N>:<len> parsed (len decimal or 0x)");
    test::require(c.should_log(1) && c.should_log(5) && !c.should_log(6) && !c.should_log(99) &&
                      c.should_log(100) && c.should_log(200),
                  "first max hits, then every N-th");
    const Config never = parse("2000000", "2", "0", "r3:16");
    test::require(!never.should_log(3) && !never.should_log(4096) && never.mem_reg == 3 &&
                      never.mem_len == 16,
                  "every=0 logs only the first hits");
    test::require(parse("2000000", "0", nullptr, nullptr).max_lines == 32 &&
                      parse("2000000", "200000", nullptr, nullptr).max_lines == 32,
                  "max outside 1..100000 keeps the default");
    test::require(parse("2000000", nullptr, nullptr, "r32:4").mem_reg < 0 &&
                      parse("2000000", nullptr, nullptr, "r3:0x401").mem_reg < 0 &&
                      parse("2000000", nullptr, nullptr, "3:4").mem_reg < 0 &&
                      parse("2000000", nullptr, nullptr, "r3").mem_reg < 0,
                  "bad register, oversize length or malformed spec: no memory dump");
}

struct FakeMemory {
    std::map<uint32_t, uint8_t> bytes;
    void put32(uint32_t a, uint32_t v) {
        for (int i = 0; i < 4; ++i) bytes[a + i] = static_cast<uint8_t>(v >> (24 - 8 * i));
    }
    uint8_t read8(uint32_t a) const {
        const auto it = bytes.find(a);
        return it == bytes.end() ? 0 : it->second;
    }
    uint32_t read32(uint32_t a) const {
        return (uint32_t(read8(a)) << 24) | (uint32_t(read8(a + 1)) << 16) |
               (uint32_t(read8(a + 2)) << 8) | read8(a + 3);
    }
};

void test_line_format_and_backtrace() {
    FakeMemory m;
    // r1 = 0x1000 -> 0x1040 (saved LR at 0x1044) -> 0x10A0 (LR at 0x10A4) -> 0 (end).
    m.put32(0x1000, 0x1040);
    m.put32(0x1044, 0x02000100);
    m.put32(0x1040, 0x10A0);
    m.put32(0x10A4, 0x02000200);
    m.put32(0x10A0, 0);
    m.put32(0x5000, 0x01020304);
    std::array<uint32_t, 32> gpr{};
    gpr[1] = 0x1000; gpr[3] = 0xDEADBEEF; gpr[4] = 4; gpr[20] = 0x5000; gpr[31] = 0x31;
    Hit h;
    h.pc = 0x02BE2068; h.lr = 0x02BE3248; h.thread = 7; h.n = 3; h.gpr = gpr.data();
    const auto r32 = [&m](uint32_t a) { return m.read32(a); };
    const auto r8 = [&m](uint32_t a) { return m.read8(a); };
    const std::string line = format(parse("2BE2068", nullptr, nullptr, "r20:6"), h, r32, r8);
    test::require(line ==
                      "PCLOG pc=02BE2068 n=3 th=7 lr=02BE3248 r3=DEADBEEF r4=00000004 r5=00000000 "
                      "r6=00000000 r20=00005000 r31=00000031 bt=02000100,02000200 mem=r20@00005000:010203040000",
                  "registers, two back-chain frames, memory bytes in hex");
    // A chain that points downwards (corrupt frame) ends the walk at once.
    FakeMemory bad;
    bad.put32(0x2000, 0x1000);
    gpr[1] = 0x2000;
    const std::string l2 = format(parse("2BE2068", nullptr, nullptr, nullptr), h,
                                  [&bad](uint32_t a) { return bad.read32(a); },
                                  [&bad](uint32_t a) { return bad.read8(a); });
    test::require(l2.size() > 3 && l2.substr(l2.size() - 3) == "bt=" && l2.find("mem=") == std::string::npos,
                  "downward back chain: empty backtrace; no memory spec: no mem field");
}
}  // namespace

int main() {
    test_pc_list_parsing();
    test_limits_and_memory_spec();
    test_line_format_and_backtrace();
    return 0;
}
