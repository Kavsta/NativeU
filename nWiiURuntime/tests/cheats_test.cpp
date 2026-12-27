#include "runtime/cheats.h"
#include "test_support.h"

#include <cstdint>
#include <string>

namespace {
namespace ch = nwii::runtime::cheats;
using nwii::runtime::CPUContext;
using nwii::runtime::GuestMemory;

void test_enabled_list() {
    test::require(!ch::enabled_in(nullptr, "invuln"), "unset = off");
    test::require(!ch::enabled_in("", "invuln") && !ch::enabled_in("0", "invuln"), "empty / 0 = off");
    test::require(ch::enabled_in("invuln", "invuln"), "single name");
    test::require(ch::enabled_in("lives, INVULN", "invuln"), "list, spaces, case");
    test::require(ch::enabled_in("lives;invuln", "invuln"), "semicolon list (env.txt friendly)");
    test::require(!ch::enabled_in("invulnx,inv", "invuln"), "no prefix matches");
    test::require(ch::enabled_in("all", "anything"), "all");
}

void test_parse_reg_edit() {
    const auto e = ch::parse_reg_edit("CheatReg(cheat=invuln,reg=r0,op=max,src=[r29+5C4],expect=901D05C4)");
    test::require(e.cheat == "invuln" && e.reg == 0 && e.op == ch::RegEdit::Op::max &&
                      e.src == ch::RegEdit::Src::mem && e.src_reg == 29 && e.offset == 0x5C4 &&
                      e.has_expect && e.expect == 0x901D05C4,
                  "full CheatReg row");
    const auto n = ch::parse_reg_edit("CheatReg(cheat=x,reg=r31,op=set,src=[r1-10])");
    test::require(n.offset == -0x10 && n.reg == 31 && !n.has_expect, "negative offset");
    const auto i = ch::parse_reg_edit("CheatReg(cheat=x,reg=r3,op=set,src=#14)");
    test::require(i.src == ch::RegEdit::Src::imm && i.imm == 0x14, "immediate");
    const auto r = ch::parse_reg_edit("CheatReg(cheat=x,reg=r3,op=min,src=r4)");
    test::require(r.src == ch::RegEdit::Src::reg && r.src_reg == 4, "register source");
    test::require_throws([] { ch::parse_reg_edit("CheatReg(cheat=x,reg=r3,op=mul,src=#1)"); },
                         "op must be", "bad op");
    test::require_throws([] { ch::parse_reg_edit("CheatReg(cheat=x,reg=r3,op=set)"); },
                         "needs cheat, reg, op and src", "missing src");
    test::require_throws([] { ch::parse_reg_edit("CheatReg(cheat=x,reg=r3,op=set,src=#1,foo=2)"); },
                         "unknown parameter", "unknown key");
    test::require_throws([] { ch::parse_reg_edit("CheatReg(cheat=x,reg=r3,op=set,src=#XYZ)"); },
                         "bad hex", "bad immediate");
}

void test_apply_reg_edit() {
    GuestMemory mem;
    mem.map(0x10000000, 0x1000, {true, true, false});
    mem.write32(0x10000010, 10, 0);
    CPUContext cpu;
    cpu.gpr[29] = 0x10000000;
    auto e = ch::parse_reg_edit("CheatReg(cheat=x,reg=r0,op=max,src=[r29+10])");
    cpu.gpr[0] = 3;
    test::require(ch::apply_reg_edit(e, cpu, mem) && cpu.gpr[0] == 10, "max raises");
    cpu.gpr[0] = 12;
    test::require(ch::apply_reg_edit(e, cpu, mem) && cpu.gpr[0] == 12, "max keeps higher");
    cpu.gpr[0] = 0xFFFFFFFF;  // -1 (signed compare)
    test::require(ch::apply_reg_edit(e, cpu, mem) && cpu.gpr[0] == 10, "max is signed");
    auto m = ch::parse_reg_edit("CheatReg(cheat=x,reg=r0,op=min,src=#5)");
    cpu.gpr[0] = 9;
    test::require(ch::apply_reg_edit(m, cpu, mem) && cpu.gpr[0] == 5, "min");
    auto a = ch::parse_reg_edit("CheatReg(cheat=x,reg=r0,op=add,src=#2)");
    test::require(ch::apply_reg_edit(a, cpu, mem) && cpu.gpr[0] == 7, "add");
    auto bad = ch::parse_reg_edit("CheatReg(cheat=x,reg=r0,op=set,src=[r29+2000])");
    cpu.gpr[0] = 1;
    test::require(!ch::apply_reg_edit(bad, cpu, mem) && cpu.gpr[0] == 1,
                  "unreadable source leaves the register");
}

void test_mem_ops() {
    GuestMemory mem;
    mem.map(0x10000000, 0x1000, {true, true, false});
    mem.write32(0x10000000, 0x10000100, 0);  // pointer -> object
    mem.write32(0x10000104, 0x10000200, 0);  // object+4 -> inner
    auto ops = ch::parse_mem_ops(
        "freeze u32 10000020 = 14; once u8 [10000000]+4+8 = 3F; freeze u16 10000010+2 = BEEF");
    test::require(ops.size() == 3 && ops[0].freeze && ops[0].size == 4 && ops[0].base == 0x10000020 &&
                      !ops[1].freeze && ops[1].deref_base && ops[1].offsets.size() == 2 &&
                      ops[2].base == 0x10000012 && ops[2].offsets.empty(),
                  "op list parses");
    uint32_t at = 0;
    test::require(ch::resolve(ops[1], mem, at) && at == 0x10000208, "pointer chain resolves");
    test::require(ch::apply_mem_ops(ops, mem) == 3 && mem.read32(0x10000020, 0) == 0x14 &&
                      mem.read8(0x10000208, 0) == 0x3F && mem.read16(0x10000012, 0) == 0xBEEF,
                  "first apply writes all");
    mem.write32(0x10000020, 1, 0);
    mem.write8(0x10000208, 1, 0);
    test::require(ch::apply_mem_ops(ops, mem) == 2 && mem.read32(0x10000020, 0) == 0x14 &&
                      mem.read8(0x10000208, 0) == 1,
                  "freeze rewrites, once does not");
    auto null_ptr = ch::parse_mem_ops("freeze u32 [10000800]+4 = 1");
    test::require(ch::apply_mem_ops(null_ptr, mem) == 0, "null pointer skips");
    auto unmapped = ch::parse_mem_ops("freeze u32 20000000 = 1; freeze u32 [10000000]+F000 = 1");
    test::require(ch::apply_mem_ops(unmapped, mem) == 0, "unmapped target skips, no fault");
    test::require_throws([] { ch::parse_mem_ops("poke u32 10 = 1"); }, "freeze or once", "bad kind");
    test::require_throws([] { ch::parse_mem_ops("freeze u8 10 = 100"); }, "does not fit", "u8 range");
    test::require_throws([] { ch::parse_mem_ops("freeze u32 10"); }, "missing '= value'", "no value");
}

void test_cheats_table() {
    const std::string toml =
        "[target]\nx = \"1\"\n"
        "[cheats]\n"
        "# comment\n"
        "lives = \"freeze u8 10000000 = 63\"  # trailing\n"
        "beads = \"once u32 [10000004]+10 = 3E7\"\n"
        "[hle_hooks]\n"
        "\"02000000\" = \"Yaz0Decode\"\n";
    test::require(ch::parse_cheats_table(toml, nullptr).empty(), "nothing enabled");
    const auto one = ch::parse_cheats_table(toml, "beads");
    test::require(one.size() == 1 && one[0].name == "beads" && one[0].ops.size() == 1 &&
                      !one[0].ops[0].freeze,
                  "only named entries");
    test::require(ch::parse_cheats_table(toml, "all").size() == 2, "all");
    test::require_throws([] { ch::parse_cheats_table("[cheats]\nx = \"poke u8 1 = 1\"\n", nullptr); },
                         "freeze or once", "a malformed entry fails even when off");
}
}  // namespace

int main() {
    test_enabled_list();
    test_parse_reg_edit();
    test_apply_reg_edit();
    test_mem_ops();
    test_cheats_table();
    return 0;
}
