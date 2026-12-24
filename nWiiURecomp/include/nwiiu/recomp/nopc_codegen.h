#pragma once

// nxpc2 (2026-12-23, fable-nxcg T2): text pieces of --lean-pc2 ("pc only at
// exits"); runtime/ppc_nopc.h describes the pc-free helpers and the contract.
// Kept apart from native_generator.cpp (nxret edits the same file).

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace nwiiu::recomp::nopc {
// Helper forms that run over the pc view. Not here, as fable-nxcg brief 2
// says: lwarx / stwcx. (reservation), tw (trap), psq_* (brief 4 rewrites
// them), relocated branches (branch overrides), paired::load_pair and
// pair_span (other namespaces); inline forms are --lean-pc's.
inline constexpr std::string_view kForms[] = {
    // integer
    "mulli", "subfic", "cmpli", "cmpi", "addic", "rlwinm", "rlwnm", "rlwimi",
    "andi_dot", "cmp", "cmpl", "mfcr", "subf", "subfc", "subfe", "subfme",
    "subfze", "neg", "cntlzw", "and_", "andc", "nor_", "nand_", "eqv",
    "mulhwu", "mulhw", "divwu", "divw", "mullw", "add", "addc", "addze",
    "addme", "adde", "slw", "srw", "or_", "orc", "xor_", "srawi", "sraw",
    "extsb", "extsh", "mfspr", "mtspr", "crxor", "creqv", "isync", "dcbf",
    "dcbst",
    // loads / stores
    "lwzu", "lhzu", "lhz", "lha", "lhau", "lbz", "lbzu", "stw", "stwu", "stb",
    "stbu", "sth", "sthu", "lmw", "stmw", "lwzx", "lwzux", "lwbrx", "lbzux",
    "lhaux", "lbzx", "lhax", "lhzx", "lhzux", "stwx", "stwux", "stwbrx",
    "dcbz", "stbx", "stbux", "sthx", "sthux", "lswi", "stswi", "stfiwx",
    "stfsx", "lfsx", "lfsux", "stfsux", "lfs", "lfsu", "lfd", "lfdu",
    "stfdux", "stfdx", "lfdux", "lfdx", "stfs", "stfsu", "stfd", "stfdu",
    // floating point / paired singles (registers only)
    "fdivs", "fres", "fadds", "fmuls", "fmul", "fmadds", "fmadd", "fnmsub",
    "fmsub", "fnmsubs", "fmsubs", "fsubs", "fsub", "fadd", "fdiv", "frsp",
    "fctiw", "fctiwz", "fmr", "fneg", "fabs", "fnabs", "frsqrte", "fcmpu",
    "fsel", "ps_merge00", "ps_merge10", "ps_merge01", "ps_merge11", "ps_neg",
    "ps_abs", "ps_nabs", "ps_mr", "ps_div", "ps_muls0", "ps_muls1", "ps_mul",
    "ps_madd", "ps_madds0", "ps_madds1", "ps_sum0", "ps_sum1", "ps_add",
    "ps_sub", "ps_msub", "ps_sel", "ps_cmpo0", "ps_res", "ps_rsqrte",
    "ps_nmsub", "ps_nmadd",
    // branches (block exits: the next pc goes to the exit variable)
    "b", "bc", "bclr", "bcctr",
};

inline bool convertible(std::string_view name) {
    return std::find(std::begin(kForms), std::end(kForms), name) != std::end(kForms);
}

// Exit variable of a --lean-pc2 block: the pc the block leaves with. The real
// cpu.pc is written from it only where it leaves chained code.
inline constexpr std::string_view kNext = "nwii_next";

// One instruction's emitted text (comment line, `    cpu.pc = <pc>;`, one
// `    nwii::runtime::ppc::<form>(cpu...);` line) in pc-free form, or empty
// when the text has any other shape or the form is not convertible (the
// caller then keeps --lean-pc's treatment). `final`: the block's last
// instruction, whose next pc is copied to the exit variable.
inline std::string convert(const std::string& text, const std::string& pc, bool final) {
    const auto comment_end = text.find('\n');
    if (comment_end == std::string::npos || text.compare(0, 7, "    // ") != 0) return {};
    const std::string head = text.substr(0, comment_end + 1);
    const std::string store = "    cpu.pc = " + pc + ";\n";
    if (text.compare(head.size(), store.size(), store) != 0) return {};
    const std::string call = text.substr(head.size() + store.size());
    constexpr std::string_view prefix = "    nwii::runtime::ppc::";
    if (call.compare(0, prefix.size(), prefix) != 0) return {};
    if (call.empty() || call.back() != '\n' ||
        call.find('\n') != call.size() - 1) return {};
    const auto open = call.find('(', prefix.size());
    if (open == std::string::npos) return {};
    const std::string name = call.substr(prefix.size(), open - prefix.size());
    if (!convertible(name)) return {};
    std::string args = call.substr(open + 1, call.size() - 1 - (open + 1));  // up to ");"
    if (args.size() < 2 || args.compare(args.size() - 2, 2, ");") != 0) return {};
    args.resize(args.size() - 2);
    if (args != "cpu" && args.compare(0, 5, "cpu, ") != 0) return {};
    // Nothing else may name the context or the pc (relocated branch targets,
    // ...): the rest are literals and `memory`.
    const std::string rest = args.substr(3);
    if (rest.find("cpu") != std::string::npos || rest.find("relocated") != std::string::npos)
        return {};
    std::string out = head;
    out += "    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, " + pc + "}; nwii::runtime::ppc::nopc::" +
           name + "(nwii_v" + rest + ");";
    if (final) out += " " + std::string(kNext) + " = nwii_v.pc;";
    out += " }\n";
    return out;
}

// pinned_codegen.h multiword() text (lmw / stmw written out) with the literal
// pc in its memory calls and without the pc advance.
inline std::string literal_multiword(std::string text, const std::string& pc) {
    for (std::string::size_type at; (at = text.find(", cpu.pc)")) != std::string::npos;)
        text.replace(at, 9, ", " + pc + ")");
    for (std::string::size_type at; (at = text.find("    cpu.pc += 4;\n")) != std::string::npos;)
        text.erase(at, 17);
    return text.find("cpu.pc") == std::string::npos ? text : std::string{};
}
} // namespace nwiiu::recomp::nopc
