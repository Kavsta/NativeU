#include <cctype>
#include "nwiiu/recomp/copy_codegen.h"
#include "nwiiu/recomp/leaf_chaining.h"
#include "nwiiu/recomp/native_generator.h"
#include "nwiiu/recomp/nopc_codegen.h"
#include "nwiiu/recomp/pinned_codegen.h"
#include "nwiiu/recomp/paired_codegen.h"
#include "nwiiu/recomp/region_codegen.h"
#include "nwiiu/recomp/trace_codegen.h"

#include "nwiiu/analyzer/ppc_instruction.h"
#include "runtime/ppc_semantics.h"

#include <algorithm>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace nwiiu::recomp {
namespace {
using nwiiu::analyzer::PpcInstruction;
constexpr std::string_view kKeywords[]{
    "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand",
    "bitor", "bool", "break", "case", "catch", "char", "char8_t",
    "char16_t", "char32_t", "class", "compl", "concept", "const",
    "consteval", "constexpr", "constinit", "const_cast", "continue",
    "co_await", "co_return", "co_yield", "decltype", "default", "delete",
    "do", "double", "dynamic_cast", "else", "enum", "explicit", "export",
    "extern", "false", "float", "for", "friend", "goto", "if", "inline",
    "int", "long", "mutable", "namespace", "new", "noexcept", "not",
    "not_eq", "nullptr", "operator", "or", "or_eq", "private", "protected",
    "public", "register", "reinterpret_cast", "requires", "return", "short",
    "signed", "sizeof", "static", "static_assert", "static_cast", "struct",
    "switch", "template", "this", "thread_local", "throw", "true", "try",
    "typedef", "typeid", "typename", "union", "unsigned", "using",
    "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq",
};

bool is_identifier(std::string_view name) {
    const auto is_alpha = [](char value) {
        return (value >= 'A' && value <= 'Z') ||
               (value >= 'a' && value <= 'z') || value == '_';
    };
    const auto is_alnum = [&is_alpha](char value) {
        return is_alpha(value) || (value >= '0' && value <= '9');
    };
    if (name.empty() || name == "main" || name.front() == '_' ||
        name.find("__") != std::string_view::npos ||
        !is_alpha(name.front())) {
        return false;
    }
    for (const char value : name.substr(1)) {
        if (!is_alnum(value)) {
            return false;
        }
    }
    for (const auto keyword : kKeywords) {
        if (name == keyword) {
            return false;
        }
    }
    return true;
}

std::string hex32(uint32_t value) {
    std::ostringstream output;
    output << "0x" << std::uppercase << std::hex << std::setfill('0')
           << std::setw(8) << value;
    return output.str();
}

const char* boolean(bool value) { return value ? "true" : "false"; }

std::string base_gpr(uint32_t reg) {
    return reg == 0 ? "0" : "cpu.gpr[" + std::to_string(reg) + "]";
}

void validate_overrides(
    uint32_t start_address, std::span<const uint32_t> instructions,
    const std::map<uint32_t, uint32_t>& branch_overrides) {
    const uint64_t end_address = static_cast<uint64_t>(start_address) +
                                 instructions.size() * sizeof(uint32_t);
    if (end_address >
        static_cast<uint64_t>(std::numeric_limits<uint32_t>::max()) + 1) {
        throw std::invalid_argument("instruction range wraps guest address space");
    }
    for (const auto& [address, target] : branch_overrides) {
        (void)target;
        if (address < start_address || address >= end_address ||
            (address - start_address) % sizeof(uint32_t) != 0) {
            throw std::invalid_argument("branch override is outside function");
        }
        const size_t index = (address - start_address) / sizeof(uint32_t);
        if (!PpcInstruction{instructions[index]}.is_direct_branch()) {
            throw std::invalid_argument("branch override does not name a direct branch");
        }
    }
}

void validate_instruction(const PpcInstruction& instruction) {
    const uint32_t opcode = instruction.opcode();
    const uint32_t xo = instruction.extended_opcode();
    switch (opcode) {
    case 4:
        if (instruction.rc()) {
            break;
        }
        if (instruction.xo5() == 6 || instruction.xo5() == 7) {
            if ((xo & 32u) && !instruction.ra()) break;
            return;
        }
        if (xo == 528 || xo == 560 || xo == 592 || xo == 624) {
            return;
        }
      if ((instruction.xo5() == 12 || instruction.xo5() == 13 ||
     instruction.xo5() == 25) &&
    instruction.rb() == 0) {
    return;
}

if (instruction.xo5() == 18 && instruction.frc() == 0) {
    return;
}
if ((xo == 72 || xo == 136 || xo == 264) && instruction.ra() == 0) {
    return;
}
        if (instruction.xo5() == 10 || instruction.xo5() == 11 ||
            instruction.xo5() == 14 || instruction.xo5() == 15 ||
            instruction.xo5() == 23 || instruction.xo5() == 28 ||
            instruction.xo5() == 29 || instruction.xo5() == 30 ||
            instruction.xo5() == 31) {
            return;
        }
        if ((instruction.xo5() == 20 || instruction.xo5() == 21) &&
            instruction.frc() == 0) {
            return;
        }
        if ((xo == 26 || xo == 24) && instruction.ra() == 0) {
            return;  // ps_rsqrte / ps_res
        }
        if (xo == 32 && (instruction.rt() & 3) == 0) {
            return;
        }
        if (xo == 40 && instruction.ra() == 0) {
            return;
        }
        break;
    case 7:
        return;
    case 8:
        return;
    case 10:
    case 11:
        if ((instruction.rt() & 0x3) == 0) {
            return;
        }
        break;
    case 12:
    case 13:
    case 14:
    case 15:
    case 16:
    case 18:
    case 20:
    case 21:
    case 24:
    case 25:
    case 26:
    case 27:
    case 23:
    case 28:
    case 29:
    case 32:
    case 34:
    case 36:
    case 38:
    case 44:
    case 40:
    case 42:
    case 46:
    case 47:
    case 48:
    case 50:
    case 52:
    case 54:
        return;
    case 33:
    case 35:
    case 41:
    case 43:
        if (instruction.ra() != 0 && instruction.ra() != instruction.rt()) {
            return;
        }
        throw std::invalid_argument("reserved update load form");
    case 37:
    case 39:
    case 45:
    case 53:
    case 55:
        if (instruction.ra() != 0) {
            return;
        }
        throw std::invalid_argument("reserved update store form");
    case 49:
    case 51:
        if (instruction.ra() != 0) {
            return;
        }
        throw std::invalid_argument("reserved update load form");
    case 57:
        if (instruction.ra() != 0) {
            return;
        }
        break;
    case 56:
    case 60:
        return;  // any GQR: type and scale are read from cpu.gqr at run time
    case 61:
        if (instruction.ra() != 0) {
            return;
        }
        break;
    case 19:
        if (xo == 16 || xo == 528) {
            if ((instruction.rb() & 0x1C) != 0) {
                break;
            }
            if (xo == 528 && (instruction.bo() & 0x04) == 0) {
                throw std::invalid_argument("bcctr cannot decrement CTR");
            }
            return;
        }
        if (xo == 150 && instruction.bo() == 0 &&
            instruction.bi() == 0 && instruction.rb() == 0 &&
            !instruction.link()) {
            return;
        }
        if ((xo == 193 || xo == 289) && !instruction.link()) {
            return;
        }
        break;
    case 31:
        switch (xo) {
        case 0:
        case 4:
        case 23:
        case 87:
        case 32:
        case 343:
        case 151:
        case 407:
        case 983:
        case 725:
        case 215:
        case 279:
        case 535:
        case 663:
        case 20:
        case 534:
        case 662:
        case 790:
        case 918:
            if (!instruction.rc() &&
                ((xo != 0 && xo != 32) ||
                 (instruction.rt() & 0x3) == 0)) {
                return;
            }
            break;
        case 10:
        case 11:
        case 8:
        case 792:
        case 28:
        case 60:
        case 75:
        case 24:
        case 40:
        case 124:
        case 476:
        case 284:
        case 136:
        case 235:
        case 266:
        case 316:
        case 444:
        case 459:
        case 491:
        case 1003:
        case 536:
        case 824:
            return;
        case 26:
        case 104:
            if (instruction.rb() == 0) {
                return;
            }
            break;
        case 412:
        case 138:
            return;
        case 150:
            if (instruction.rc()) {
                return;
            }
            break;
        case 232:
        case 744:
        case 200:
        case 712:
        case 202:
        case 714:
        case 234:
        case 746:
            if (instruction.rb() == 0) {
                return;
            }
            break;
        case 922:
        case 954:
            if (instruction.rb() == 0) {
                return;
            }
            break;
        case 311:
            if (!instruction.rc() && instruction.ra() != 0 &&
                instruction.ra() != instruction.rt()) {
                return;
            }
            break;
        case 599:
        case 727:
            if (!instruction.rc()) return;
            break;
        case 631:
        case 759:
        case 567:
            if (!instruction.rc() && instruction.ra() != 0) {
                return;
            }
            break;
        case 55:
            if (!instruction.rc() && instruction.ra() != 0 &&
                instruction.ra() != instruction.rt()) {
                return;
            }
            break;
        case 183:
        case 695:
            if (!instruction.rc() && instruction.ra() != 0) {
                return;
            }
            break;
        case 119:
        case 375:
            if (!instruction.rc() && instruction.ra() != 0 &&
                instruction.ra() != instruction.rt()) {
                return;
            }
            break;
        case 247:
        case 439:
            if (!instruction.rc() && instruction.ra() != 0) {
                return;
            }
            break;
        case 598:
        case 854:
            if (instruction.rt() <= (xo == 598 ? 1u : 0u) &&
                !instruction.ra() && !instruction.rb() && !instruction.rc()) {
                return;
            }
            break;
        case 54:
        case 86:
        case 982:  // icbi: no instruction cache to invalidate (code is translated, not fetched)
            if (!instruction.rc() && instruction.rt() == 0) {
                return;
            }
            break;
        case 1014:
            if (!instruction.rc() && instruction.rt() == 0) {
                return;
            }
            break;
        case 597:
            if (!instruction.rc() &&
                nwii::runtime::ppc::valid_lswi_form(
                    instruction.rt(), instruction.ra(), instruction.rb())) {
                return;
            }
            break;
        case 339:
        case 467:
            // LR, CTR and the graphics quantization registers (GQR0..7 and
            // their user-mode UGQR aliases).
            if (!instruction.rc() &&
                (instruction.spr() == 8 || instruction.spr() == 9 ||
                 nwii::runtime::ppc::spr_is_gqr(instruction.spr()))) {
                return;
            }
            break;
        case 19:
            if (!instruction.rc() && instruction.ra() == 0 &&
                instruction.rb() == 0) {
                return;
            }
            break;
        }
        break;
    case 59:
        if (instruction.rc()) {
            break;
        }
        if (instruction.xo5() == 18 && instruction.frc() == 0) {
            return;
        }
        if ((instruction.xo5() == 20 ||
             instruction.xo5() == 21) &&
            instruction.frc() == 0) {
            return;
        }
        if (instruction.xo5() == 25 && instruction.rb() == 0) {
            return;
        }
        if (instruction.xo5() == 28 || instruction.xo5() == 29 ||
            instruction.xo5() == 30) {
            return;
        }
        if (xo == 24 && instruction.ra() == 0) {
            return;
        }
        break;
    case 63:
        if (instruction.rc()) {
            break;
        }
        if (instruction.xo5() == 18 && instruction.frc() == 0) {
            return;
        }
        if (instruction.xo5() == 20) {
            return;
        }
        if (instruction.xo5() == 21 && instruction.frc() == 0) {
            return;
        }
        if (instruction.xo5() == 25 && instruction.rb() == 0) {
            return;
        }
        if (instruction.xo5() == 29) {
            return;
        }
        if (instruction.xo5() == 30) {
            return;
        }
        if (instruction.xo5() == 28) {
            return;
        }
        if (instruction.xo5() == 23) {
            return;
        }
        if ((xo == 0 || xo == 32) && (instruction.rt() & 0x3) == 0) {  // fcmpu, fcmpo
            return;
        }
        if ((xo == 136 || xo == 264) && instruction.ra() == 0) {
            return;
        }
        if (xo == 14 && instruction.ra() == 0) {
            return;
        }
        if (xo == 26 && instruction.ra() == 0) {
            return;
        }
        if ((xo == 12 || xo == 15 || xo == 40 || xo == 72) &&
            instruction.ra() == 0) {
            return;
        }
        break;
    }
    throw std::invalid_argument("unsupported PowerPC instruction");
}

// Limit extra code to blocks with at least four ordinary two-lane transfers.
// Existing dense loads, regions and their scalar fallbacks take precedence.
std::vector<size_t> pair_span_indices(std::span<const uint32_t> code, bool paired,
                                      const std::vector<NativeRegion>& regions) {
    const char* setting = std::getenv("NWIIU_PAIR_SPANS");
    if (!setting || std::string_view(setting) != "1" || code.size() < 4) return {};
    std::vector<size_t> sites;
    for (size_t i = 0; i < code.size(); ++i) {
        const PpcInstruction op{code[i]};
        if ((op.opcode() != 60 && (op.opcode() != 56 || paired)) ||
            op.ps_w() || op.ps_i() != 0) continue;
        if (std::none_of(regions.begin(), regions.end(), [i](const auto& r) {
                return r.first <= i && i < r.end;
            })) sites.push_back(i);
    }
    if (sites.size() < 4) sites.clear();
    return sites;
}

// nxguest --lean-pc: drop an instruction's `cpu.pc = literal` store (and its
// `cpu.pc += 4`) when its code reads nothing of the context but registers and
// guest memory: the memory calls get the literal as their pc. The text test is
// conservative: any other use of cpu.pc or of the whole context (`cpu` passed
// to a helper) keeps the instruction as emitted.
std::string lean_pc_text(const std::string& text, const std::string& pc) {
    const std::string store = "    cpu.pc = " + pc + ";\n";
    const auto at = text.find(store);
    if (at == std::string::npos) return text;
    std::string body = text.substr(0, at) + text.substr(at + store.size());
    for (std::string::size_type p; (p = body.find("    cpu.pc += 4;\n")) != std::string::npos;)
        body.erase(p, 17);
    for (std::string::size_type p; (p = body.find(", cpu.pc)")) != std::string::npos;)
        body.replace(p, 9, ", " + pc + ")");
    if (body.find("cpu.pc") != std::string::npos ||
        body.find("cpu.instruction_count") != std::string::npos)
        return text;
    // Any `cpu` not followed by '.' (the whole context passed on) keeps it.
    for (std::string::size_type p = 0; (p = body.find("cpu", p)) != std::string::npos; p += 3) {
        const bool word_start = p == 0 || !(std::isalnum(static_cast<unsigned char>(body[p - 1])) || body[p - 1] == '_');
        const bool word_end = p + 3 >= body.size() || !(std::isalnum(static_cast<unsigned char>(body[p + 3])) || body[p + 3] == '_');
        if (word_start && word_end && (p + 3 >= body.size() || body[p + 3] != '.')) return text;
    }
    return body;
}

// nxguest --bail-miss: the inline page test emitted in front of a D-form
// load/store (after its comment line). Empty for every other instruction.
std::string bail_test(const std::string& type, const std::string& ea, bool write,
                      const std::string& pc, size_t done) {
    const int bytes = type == "uint8_t" ? 1 : type == "uint16_t" ? 2 : type == "uint32_t" ? 4 : 8;
    std::ostringstream line;
    line << "    if (!memory.fast_span_ok<" << type << ">(" << ea << ", "
         << (write ? "true" : "false") << ") && memory.bail_on()) [[unlikely]]\n"
         << "        return nwii::runtime::native_bail(cpu, " << pc << ", " << done << ", " << ea << ", "
         << (bytes | (write ? 0x80 : 0)) << ");\n";
    return line.str();
}

std::string bail_miss_line(uint32_t word, const std::string& pc, size_t done) {
    const PpcInstruction instruction{word};
    const uint32_t op = instruction.opcode();
    if (op == 31) {
        // X-form indexed loads/stores (EA = (ra|0) + rb), byte-reversed too.
        struct Form { uint32_t xo; const char* type; bool write; };
        static constexpr Form forms[]{
            {23, "uint32_t", false},  {55, "uint32_t", false},  {87, "uint8_t", false},
            {119, "uint8_t", false},  {151, "uint32_t", true},  {183, "uint32_t", true},
            {215, "uint8_t", true},   {247, "uint8_t", true},   {279, "uint16_t", false},
            {311, "uint16_t", false}, {343, "uint16_t", false}, {375, "uint16_t", false},
            {407, "uint16_t", true},  {439, "uint16_t", true},  {534, "uint32_t", false},
            {662, "uint32_t", true},  {790, "uint16_t", false}, {918, "uint16_t", true},
            {535, "uint32_t", false}, {567, "uint32_t", false}, {599, "uint64_t", false},
            {631, "uint64_t", false}, {663, "uint32_t", true},  {695, "uint32_t", true},
            {727, "uint64_t", true},  {759, "uint64_t", true}};
        const uint32_t xo = instruction.extended_opcode();
        for (const Form& form : forms) {
            if (form.xo != xo) continue;
            std::string ea = instruction.ra() != 0
                                 ? "cpu.gpr[" + std::to_string(instruction.ra()) + "] + " : std::string{};
            ea += "cpu.gpr[" + std::to_string(instruction.rb()) + "]";
            return bail_test(form.type, ea, form.write, pc, done);
        }
        return {};
    }
    if (op < 32 || op > 55 || op == 46 || op == 47) return {};
    const char* type = (op >= 50 && op <= 51) || op >= 54 ? "uint64_t"
                       : op == 34 || op == 35 || op == 38 || op == 39 ? "uint8_t"
                       : op >= 40 && op <= 45 ? "uint16_t" : "uint32_t";
    const bool write = (op >= 36 && op <= 39) || op == 44 || op == 45 || op >= 52;
    std::string ea = instruction.ra() != 0
                         ? "cpu.gpr[" + std::to_string(instruction.ra()) + "] + " : std::string{};
    ea += "static_cast<uint32_t>(" + std::to_string(instruction.simm()) + ")";
    return bail_test(type, ea, write, pc, done);
}

// nxpsq0 --psq-gqr0: psq_l / psq_lu / psq_st / psq_stu naming GQR0 (99.8 %
// of the psq sites in the Yoshi export).
bool psq_gqr0_site(const PpcInstruction& instruction) {
    const uint32_t op = instruction.opcode();
    return (op == 56 || op == 57 || op == 60 || op == 61) && instruction.ps_i() == 0;
}

// The inline GQR0 form (ppc_semantics_inl.h psq_l_gqr0 / psq_st_gqr0): a fast
// arm with plain float lanes, else the generic helper at the same address
// (psq_*_miss). The effective address is computed once, before either arm,
// from the same rA value the helper would read; the update forms write rA
// after the access, as psq_lu / psq_stu do. `lean` (--lean-pc): the caller
// emitted no pc store, so only the helper arm stores the literal pc (the fast
// arm cannot fault and reads no pc); otherwise the fast arm advances the pc
// like the helper. `pc` is the pc expression the fast arm's accessors get.
// `leaf` (nxleafblk --leaf-blocks): the helper arm leaves the block instead
// (pin::leaf::GuestMemoryView::bail_insn; the interpreter runs the psq with
// its GQR), so the block keeps no call; hosts without unchecked accesses keep
// the helper.
std::string psq_gqr0_text(const PpcInstruction& instruction, const std::string& pc_literal,
                          bool batch, bool lean, bool leaf = false) {
    const uint32_t op = instruction.opcode();
    const bool load = op == 56 || op == 57;
    const bool update = op == 57 || op == 61;
    const std::string w = instruction.ps_w() ? "true" : "false";
    const std::string reg = std::to_string(instruction.rt());
    const std::string ra = std::to_string(instruction.ra());
    std::ostringstream text;
    text << "    {\n"
         << "        const uint32_t nwii_ea = "
         << (instruction.ra() == 0 ? std::string("0u") : "cpu.gpr[" + ra + "]")
         << " + static_cast<uint32_t>(" << instruction.ps_displacement() << ");\n"
         << "        if (!nwii::runtime::ppc::" << (load ? "psq_l_gqr0<" : "psq_st_gqr0<") << w
         << ">(cpu, memory, " << reg << ", nwii_ea, " << (batch ? pc_literal : std::string("cpu.pc"))
         << ")) [[unlikely]] {\n";
    if (lean) text << "            cpu.pc = " << pc_literal << ";\n";
    if (leaf) text << "#if NWII_FAULT_UNCHECKED\n            memory.bail_insn(" << pc_literal << ");\n#else\n";
    text << "            nwii::runtime::ppc::" << (load ? "psq_l_miss<" : "psq_st_miss<") << w
         << ">(cpu, memory, " << reg << ", nwii_ea);\n";
    if (leaf) text << "#endif\n";
    if (lean) {
        text << "        }\n";
    } else {
        text << "        } else {\n"
                "            cpu.pc += 4;\n"
                "        }\n";
    }
    if (update) text << "        cpu.gpr[" << ra << "] = nwii_ea;\n";
    text << "    }\n";
    return text.str();
}

// `psq_gqr0`: 0 = off, 1 = --psq-gqr0, 2 = --psq-gqr0 with --lean-pc.
void emit_instruction(std::ostringstream& output, bool paired,
                      const PpcInstruction& instruction, uint32_t address,
                      bool final,
                      const std::map<uint32_t, uint32_t>& branch_overrides,
                      bool batch_accounting = false, bool pair_span = false,
                      int psq_gqr0 = 0, bool leaf = false, bool reloc_static = false) {
    validate_instruction(instruction);
    output << "    // " << hex32(address) << ": " << hex32(instruction.raw())
           << '\n';
    const bool psq_inline = psq_gqr0 != 0 && !pair_span && psq_gqr0_site(instruction);
    if (psq_inline && batch_accounting && psq_gqr0 == 2) {
        // --lean-pc: the pc literal is stored in the helper arm only.
    } else if (batch_accounting) {
        // --batch-accounting (cschain F3): the block adds its instruction
        // count once at its end, and the pc becomes a literal here, so every
        // helper (memory slow paths, faults, branch targets) sees the exact
        // pc as a constant; the compiler drops the stores that nothing can
        // observe. A fault materialises the count in the block's handler.
        output << "    cpu.pc = " << hex32(address) << ";\n";
    } else {
        // Recompiled blocks only need the instruction count, which the host
        // uses to charge the quantum. trace_instruction also maintains a
        // 32-entry PC ring with a modulo and an optional store on every guest
        // instruction, which only the headless runner ever reads back; on
        // this path it is pure overhead and the module has to keep pace with
        // a JIT.
        output << "    ++cpu.instruction_count;\n";
    }

    const uint32_t opcode = instruction.opcode();
    const uint32_t xo = instruction.extended_opcode();
    if ((opcode == 16 || opcode == 18 ||
         (opcode == 19 && (xo == 16 || xo == 528))) &&
        !final) {
        throw std::invalid_argument("branch must terminate function");
    }

    if (pair_span) {
        output << "    nwii::runtime::ppc::pair_span<" << opcode << ">(cpu, memory, "
               << instruction.rt() << ", " << instruction.ra() << ", "
               << instruction.ps_displacement() << ");\n";
        return;
    }
    if (psq_inline) {
        output << psq_gqr0_text(instruction, hex32(address), batch_accounting,
                                batch_accounting && psq_gqr0 == 2, leaf);
        return;
    }
    switch (opcode) {
    case 4:
        if (instruction.xo5() == 6 || instruction.xo5() == 7) {
            const char* op = (xo & 1u) ? ((xo & 32u) ? "psq_stu" : "psq_st")
                                       : ((xo & 32u) ? "psq_lu" : "psq_l");
            output << "    nwii::runtime::ppc::" << op << "(cpu, memory, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << ((instruction.raw() >> 10) & 1u) << ", " << ((instruction.raw() >> 7) & 7u)
                   << ", static_cast<int32_t>(cpu.gpr[" << instruction.rb() << "]));\n";
            return;
        }
        if (xo == 528 || xo == 560 || xo == 592 || xo == 624) {
            const char* name = xo == 528   ? "ps_merge00"
                               : xo == 560 ? "ps_merge01"
                               : xo == 592 ? "ps_merge10"
                                           : "ps_merge11";
            output << "    nwii::runtime::ppc::" << name << "(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ");\n";
        } else if (xo == 72) {
            output << "    nwii::runtime::ppc::ps_mr(cpu, "
                   << instruction.rt() << ", " << instruction.rb()
                   << ");\n";
        } else if (xo == 136 || xo == 264) {
            output << "    nwii::runtime::ppc::"
                   << (xo == 136 ? "ps_nabs" : "ps_abs") << "(cpu, "
                   << instruction.rt() << ", " << instruction.rb()
                   << ");\n";
        } else if (instruction.xo5() == 18) {
            output << "    nwii::runtime::ppc::ps_div(cpu, "
                   << instruction.rt() << ", " << instruction.ra()
                   << ", " << instruction.rb() << ");\n";
        } else if (xo == 40) {
            output << "    nwii::runtime::ppc::ps_neg(cpu, "
                   << instruction.rt() << ", " << instruction.rb() << ");\n";
        } else if (xo == 32) {
            output << "    nwii::runtime::ppc::ps_cmpo0(cpu, "
                   << instruction.bf() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ");\n";
        } else if (xo == 26) {
            output << "    nwii::runtime::ppc::ps_rsqrte(cpu, "
                   << instruction.rt() << ", " << instruction.rb()
                   << ");\n";
        } else if (xo == 24) {
            output << "    nwii::runtime::ppc::ps_res(cpu, "
                   << instruction.rt() << ", " << instruction.rb()
                   << ");\n";
        } else if (instruction.xo5() == 12 ||
                   instruction.xo5() == 13 ||
                   instruction.xo5() == 25) {
            const char* name = instruction.xo5() == 12   ? "ps_muls0"
                               : instruction.xo5() == 13 ? "ps_muls1"
                                                        : "ps_mul";
            output << "    nwii::runtime::ppc::" << name << "(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.frc() << ");\n";
        } else if (instruction.xo5() == 20 ||
                   instruction.xo5() == 21) {
            output << "    nwii::runtime::ppc::"
                   << (instruction.xo5() == 20 ? "ps_sub" : "ps_add")
                   << "(cpu, " << instruction.rt() << ", "
                   << instruction.ra() << ", " << instruction.rb()
                   << ");\n";
        } else {
            const char* name = instruction.xo5() == 10   ? "ps_sum0"
                               : instruction.xo5() == 11 ? "ps_sum1"
                               : instruction.xo5() == 14 ? "ps_madds0"
                               : instruction.xo5() == 15 ? "ps_madds1"
                               : instruction.xo5() == 23 ? "ps_sel"
                               : instruction.xo5() == 28 ? "ps_msub"
                               : instruction.xo5() == 30 ? "ps_nmsub"
                               : instruction.xo5() == 31 ? "ps_nmadd"
                                                        : "ps_madd";
            output << "    nwii::runtime::ppc::" << name << "(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.frc() << ", " << instruction.rb()
                   << ");\n";
        }
        return;
    case 7:
        output << "    nwii::runtime::ppc::mulli(cpu, " << instruction.rt()
               << ", " << instruction.ra() << ", " << instruction.simm()
               << ");\n";
        return;
    case 8:
        output << "    nwii::runtime::ppc::subfic(cpu, " << instruction.rt()
               << ", " << instruction.ra() << ", " << instruction.simm()
               << ");\n";
        return;
    case 10:
        output << "    nwii::runtime::ppc::cmpli(cpu, " << instruction.bf()
               << ", " << instruction.ra() << ", " << instruction.uimm()
               << ");\n";
        return;
    case 11:
        output << "    nwii::runtime::ppc::cmpi(cpu, " << instruction.bf()
               << ", " << instruction.ra() << ", " << instruction.simm()
               << ");\n";
        return;
    case 12:
    case 13:
        output << "    nwii::runtime::ppc::addic(cpu, " << instruction.rt()
               << ", " << instruction.ra() << ", " << instruction.simm()
               << ", " << boolean(opcode == 13) << ");\n";
        return;
    case 14:
        output << "    cpu.gpr[" << instruction.rt() << "] = "
               << base_gpr(instruction.ra())
               << " + static_cast<uint32_t>(" << instruction.simm()
               << ");\n"
                  "    cpu.pc += 4;\n";
        return;
    case 15:
        output << "    cpu.gpr[" << instruction.rt() << "] = "
               << base_gpr(instruction.ra())
               << " + (static_cast<uint32_t>(" << instruction.simm()
               << ") << 16);\n"
                  "    cpu.pc += 4;\n";
        return;
    case 16: {
        const auto override = branch_overrides.find(address);
        output << "    nwii::runtime::ppc::bc(cpu, ";
        if (override == branch_overrides.end()) {
            output << hex32(instruction.branch_target(address));
        } else {
            // nxleafblk --reloc-static: the loader's target once the executor
            // has checked every relocated word (Executor::arm_static_relocations).
            if (reloc_static)
                output << "(nwii::runtime::g_reloc_static_ok ? " << hex32(override->second) << " : ";
            output << "nwii::runtime::ppc::relocated_branch_target(memory, "
                   << hex32(address) << ", " << hex32(instruction.raw()) << ", "
                   << hex32(override->second) << ')';
            if (reloc_static) output << ')';
        }
        output << ", " << instruction.bo() << ", " << instruction.bi() << ", "
               << boolean(instruction.link()) << ");\n";
        return;
    }
    case 18: {
        const auto override = branch_overrides.find(address);
        output << "    nwii::runtime::ppc::b(cpu, ";
        if (override == branch_overrides.end()) {
            output << hex32(instruction.branch_target(address));
        } else {
            // nxleafblk --reloc-static: the loader's target once the executor
            // has checked every relocated word (Executor::arm_static_relocations).
            if (reloc_static)
                output << "(nwii::runtime::g_reloc_static_ok ? " << hex32(override->second) << " : ";
            output << "nwii::runtime::ppc::relocated_branch_target(memory, "
                   << hex32(address) << ", " << hex32(instruction.raw()) << ", "
                   << hex32(override->second) << ')';
            if (reloc_static) output << ')';
        }
        output << ", " << boolean(instruction.link()) << ");\n";
        return;
    }
    case 19:
        if (xo == 16 || xo == 528) {
            output << "    nwii::runtime::ppc::"
                   << (xo == 16 ? "bclr" : "bcctr") << "(cpu, 0x"
                   << std::uppercase << std::hex << instruction.bo()
                   << std::dec << ", " << instruction.bi() << ", "
                   << boolean(instruction.link()) << ");\n";
        } else if (xo == 193) {
            output << "    nwii::runtime::ppc::crxor(cpu, "
                   << instruction.bo() << ", " << instruction.bi() << ", "
                   << instruction.rb() << ");\n";
        } else if (xo == 289) {
            output << "    nwii::runtime::ppc::creqv(cpu, "
                   << instruction.bo() << ", " << instruction.bi() << ", "
                   << instruction.rb() << ");\n";
        } else {
            output << "    nwii::runtime::ppc::isync(cpu);\n";
        }
        return;
    case 20:
        output << "    nwii::runtime::ppc::rlwimi(cpu, " << instruction.ra()
               << ", " << instruction.rs() << ", " << instruction.sh()
               << ", " << instruction.mb() << ", " << instruction.me()
               << ", " << boolean(instruction.rc()) << ");\n";
        return;
    case 21:
        output << "    nwii::runtime::ppc::rlwinm(cpu, " << instruction.ra()
               << ", " << instruction.rs() << ", " << instruction.sh()
               << ", " << instruction.mb() << ", " << instruction.me()
               << ", " << boolean(instruction.rc()) << ");\n";
        return;
    case 23:
        output << "    nwii::runtime::ppc::rlwnm(cpu, " << instruction.ra()
               << ", " << instruction.rs() << ", " << instruction.rb()
               << ", " << instruction.mb() << ", " << instruction.me()
               << ", " << boolean(instruction.rc()) << ");\n";
        return;
    case 24:
    case 25:
    case 26:
    case 27: {
        const char op = opcode == 24 || opcode == 25 ? '|' : '^';
        const uint32_t immediate =
            opcode == 25 || opcode == 27 ? instruction.uimm() << 16
                                         : instruction.uimm();
        output << "    cpu.gpr[" << instruction.ra() << "] = cpu.gpr["
               << instruction.rs() << "] " << op << " " << immediate
               << ";\n"
                  "    cpu.pc += 4;\n";
        return;
    }
    case 28:
    case 29:
        output << "    nwii::runtime::ppc::andi_dot(cpu, "
               << instruction.ra() << ", " << instruction.rs() << ", "
               << (opcode == 29 ? instruction.uimm() << 16
                                : instruction.uimm())
               << ");\n";
        return;
    case 31:
        switch (xo) {
        case 0:
        case 32:
            output << "    nwii::runtime::ppc::"
                   << (xo == 0 ? "cmp" : "cmpl") << "(cpu, "
                   << instruction.bf() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ");\n";
            return;
        case 4:
            output << "    nwii::runtime::ppc::tw(cpu, " << instruction.rt()
                   << ", " << instruction.ra() << ", " << instruction.rb()
                   << ");\n";
            return;
        case 19:
            output << "    nwii::runtime::ppc::mfcr(cpu, "
                   << instruction.rt() << ");\n";
            return;
        case 87:
            output << "    nwii::runtime::ppc::lbzx(cpu, memory, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ");\n";
            return;
        case 279:
        case 311:
            output << "    nwii::runtime::ppc::"
                   << (xo == 279 ? "lhzx" : "lhzux")
                   << "(cpu, memory, " << instruction.rt() << ", "
                   << instruction.ra() << ", " << instruction.rb()
                   << ");\n";
            return;
        case 535:
        case 567:
            output << "    nwii::runtime::ppc::"
                   << (xo == 535 ? "lfsx" : "lfsux")
                   << "(cpu, memory, " << instruction.rt() << ", "
                   << instruction.ra() << ", " << instruction.rb()
                   << ");\n";
            return;
        case 599:
        case 631:
        case 727:
        case 759:
            output << "    nwii::runtime::ppc::"
                   << (xo == 599 ? "lfdx" : xo == 631 ? "lfdux"
                       : xo == 727 ? "stfdx" : "stfdux")
                   << "(cpu, memory, " << instruction.rt() << ", "
                   << instruction.ra() << ", " << instruction.rb()
                   << ");\n";
            return;
        case 20:
        case 119:
        case 375:
        case 534:
            output << "    nwii::runtime::ppc::"
                   << (xo == 20    ? "lwarx"
                       : xo == 119 ? "lbzux"
                       : xo == 375 ? "lhaux"
                                   : "lwbrx")
                   << "(cpu, memory, " << instruction.rt() << ", "
                   << instruction.ra() << ", " << instruction.rb()
                   << ");\n";
            return;
        case 55:
        case 183:
        case 695:
            output << "    nwii::runtime::ppc::"
                   << (xo == 55 ? "lwzux" : xo == 183 ? "stwux" : "stfsux")
                   << "(cpu, memory, " << instruction.rt() << ", "
                   << instruction.ra() << ", " << instruction.rb()
                   << ");\n";
            return;
        case 150:
        case 247:
        case 439:
        case 662:
            output << "    nwii::runtime::ppc::"
                   << (xo == 150   ? "stwcx"
                       : xo == 247 ? "stbux"
                       : xo == 439 ? "sthux"
                                   : "stwbrx")
                   << "(cpu, memory, " << instruction.rt() << ", "
                   << instruction.ra() << ", " << instruction.rb()
                   << ");\n";
            return;
        case 790:
        case 918: {
            // lhbrx / sthbrx (Pushmo World's Cotton3.rpx): byte-reversed halfword
            // load / store, written out here instead of a ppc:: helper so the
            // shard ABI headers (ppc_semantics*.h) stay unchanged (no shard
            // rebuild for titles without these words). Same text shape as the helpers (memory calls take
            // cpu.pc, then `cpu.pc += 4`), so --lean-pc treats it like them.
            const std::string ea = (instruction.ra() == 0
                                        ? std::string{}
                                        : "cpu.gpr[" + std::to_string(instruction.ra()) + "] + ") +
                                   "cpu.gpr[" + std::to_string(instruction.rb()) + "]";
            if (xo == 790) {
                output << "    cpu.gpr[" << instruction.rt()
                       << "] = static_cast<uint16_t>(__builtin_bswap16(memory.read16(" << ea
                       << ", cpu.pc)));\n";
            } else {
                output << "    memory.write16(" << ea << ", static_cast<uint16_t>(__builtin_bswap16("
                       << "static_cast<uint16_t>(cpu.gpr[" << instruction.rt() << "]))), cpu.pc);\n";
            }
            output << "    cpu.pc += 4;\n";
            return;
        }
        case 1014:
            output << "    nwii::runtime::ppc::dcbz(cpu, memory, "
                   << instruction.ra() << ", " << instruction.rb()
                   << ");\n";
            return;
        case 598:
        case 854:
            output << "    nwii::runtime::ppc::memory_barrier(cpu);\n";
            return;
        case 54:
        case 86:
            output << "    nwii::runtime::ppc::"
                   << (xo == 54 ? "dcbst" : "dcbf") << "(cpu);\n";
            return;
        case 982:  // icbi: a no-op that advances pc, like dcbst
            output << "    nwii::runtime::ppc::dcbst(cpu);  // icbi\n";
            return;
        case 23:
        case 343:
        case 151:
        case 983:
        case 407:
        case 215:
        case 663:
            output << "    nwii::runtime::ppc::"
                   << (xo == 23    ? "lwzx"
                       : xo == 343 ? "lhax"
                       : xo == 151 ? "stwx"
                       : xo == 215 ? "stbx"
                       : xo == 407 ? "sthx"
                       : xo == 663 ? "stfsx"
                                   : "stfiwx")
                   << "(cpu, memory, " << instruction.rt() << ", "
                   << instruction.ra() << ", " << instruction.rb()
                   << ");\n";
            return;
        case 232:
        case 744:
            output << "    nwii::runtime::ppc::subfme(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << boolean(xo == 744) << ", "
                   << boolean(instruction.rc()) << ");\n";
            return;
        case 200:
        case 712:
            output << "    nwii::runtime::ppc::subfze(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << boolean(xo == 712) << ", "
                   << boolean(instruction.rc()) << ");\n";
            return;
        case 202:
        case 714:
            output << "    nwii::runtime::ppc::addze(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << boolean(xo == 714) << ", "
                   << boolean(instruction.rc()) << ");\n";
            return;
  case 234:
        case 746:
            output << "    nwii::runtime::ppc::addme(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << boolean(xo == 746) << ", "
                   << boolean(instruction.rc()) << ");\n";
            return;
        case 138:
            output << "    nwii::runtime::ppc::adde(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ", false, "
                   << boolean(instruction.rc()) << ");\n";
            return;
        case 491:
        case 1003:
            output << "    nwii::runtime::ppc::divw(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ", " << boolean(xo == 1003) << ", "
                   << boolean(instruction.rc()) << ");\n";
            return;
        case 26:
            output << "    nwii::runtime::ppc::cntlzw(cpu, "
                   << instruction.ra() << ", " << instruction.rs() << ", "
                   << boolean(instruction.rc()) << ");\n";
            return;
        case 104:
            output << "    nwii::runtime::ppc::neg(cpu, " << instruction.rt()
                   << ", " << instruction.ra() << ", "
                   << boolean(instruction.rc()) << ");\n";
            return;
        case 8:
        case 10:
        case 11:
        case 75:
        case 459:
        case 40:
        case 136:
        case 235:
        case 266: {
            const char* name = xo == 8     ? "subfc"
                               : xo == 10  ? "addc"
                               : xo == 11  ? "mulhwu"
                               : xo == 40  ? "subf"
                               : xo == 75  ? "mulhw"
                               : xo == 136 ? "subfe"
                               : xo == 235 ? "mullw"
                               : xo == 459 ? "divwu"
                                           : "add";
            output << "    nwii::runtime::ppc::" << name
                   << "(cpu, " << instruction.rt() << ", "
                   << instruction.ra() << ", " << instruction.rb() << ", "
                   << boolean(instruction.rc()) << ");\n";
            return;
        }
        case 24:
        case 536:
        case 124:
        case 476:
        case 284:
        case 316:
        case 28:
        case 60:
        case 412:
        case 444: {
            if (xo == 444 && !instruction.rc()) {
                output << "    cpu.gpr[" << instruction.ra()
                       << "] = cpu.gpr[" << instruction.rs()
                       << "] | cpu.gpr[" << instruction.rb()
                       << "];\n"
                          "    cpu.pc += 4;\n";
                return;
            }
            if (xo == 476 || xo == 284) {
                output << "    nwii::runtime::ppc::"
                       << (xo == 476 ? "nand_" : "eqv")
                       << "(cpu, " << instruction.ra() << ", "
                       << instruction.rs() << ", " << instruction.rb()
                       << ", " << boolean(instruction.rc()) << ");\n";
                return;
            }

            const char* name = xo == 24    ? "slw"
                               : xo == 28  ? "and_"
                               : xo == 60  ? "andc"
                               : xo == 124 ? "nor_"
                               : xo == 316 ? "xor_"
                               : xo == 444 ? "or_"
                               : xo == 412 ? "orc"
                                           : "srw";
            output << "    nwii::runtime::ppc::" << name << "(cpu, "
                   << instruction.ra() << ", " << instruction.rs() << ", "
                   << instruction.rb() << ", " << boolean(instruction.rc())
                   << ");\n";
            return;
        }
        case 339:
        case 467:
            output << "    nwii::runtime::ppc::"
                   << (xo == 339 ? "mfspr" : "mtspr") << "(cpu, "
                   << instruction.rt() << ", " << instruction.spr()
                   << ");\n";
            return;
        case 597:
        case 725:
            output << "    nwii::runtime::ppc::"
                   << (xo == 597 ? "lswi" : "stswi")
                   << "(cpu, memory, " << instruction.rt() << ", "
                   << instruction.ra() << ", " << instruction.rb()
                   << ");\n";
            return;
        case 824:
            output << "    nwii::runtime::ppc::srawi(cpu, "
                   << instruction.ra() << ", " << instruction.rs() << ", "
                   << instruction.sh() << ", " << boolean(instruction.rc())
                   << ");\n";
            return;
        case 792:
            output << "    nwii::runtime::ppc::sraw(cpu, "
                   << instruction.ra() << ", " << instruction.rs() << ", "
                   << instruction.rb() << ", " << boolean(instruction.rc())
                   << ");\n";
            return;
        case 922:
            output << "    nwii::runtime::ppc::extsh(cpu, "
                   << instruction.ra() << ", " << instruction.rs() << ", "
                   << boolean(instruction.rc()) << ");\n";
            return;
        case 954:
            output << "    nwii::runtime::ppc::extsb(cpu, "
                   << instruction.ra() << ", " << instruction.rs() << ", "
                   << boolean(instruction.rc()) << ");\n";
            return;
        }
        break;
    case 32:
    case 33:
    case 34:
    case 35:
    case 36:
    case 37:
    case 38:
    case 39:
    case 40:
    case 41:
    case 42:
    case 43:
    case 44:
    case 45:
    case 46:
    case 47: {
        if (opcode == 32) {
            output << "    cpu.gpr[" << instruction.rt()
                   << "] = memory.read32("
                   << base_gpr(instruction.ra())
                   << " + static_cast<uint32_t>(" << instruction.simm()
                   << "), cpu.pc);\n"
                      "    cpu.pc += 4;\n";
            return;
        }
        if (opcode == 36) {
            output << "    memory.write32(" << base_gpr(instruction.ra())
                   << " + static_cast<uint32_t>(" << instruction.simm()
                   << "), cpu.gpr[" << instruction.rt()
                   << "], cpu.pc);\n"
                      "    cpu.pc += 4;\n";
            return;
        }
        constexpr const char* names[]{"lwz", "lwzu", "lbz", "lbzu",
                                      "stw", "stwu", "stb", "stbu",
                                      "lhz", "lhzu", "lha", "lhau",
                                      "sth", "sthu", "lmw", "stmw"};
        output << "    nwii::runtime::ppc::" << names[opcode - 32]
               << "(cpu, memory, " << instruction.rt() << ", "
               << instruction.ra() << ", " << instruction.simm()
               << ");\n";
        return;
    }
    case 48:
    case 49:
    case 50:
    case 51:
    case 52:
    case 53:
    case 54:
    case 55: {
        const char* name = opcode == 48   ? "lfs"
                           : opcode == 49 ? "lfsu"
                           : opcode == 50 ? "lfd"
                           : opcode == 51 ? "lfdu"
                           : opcode == 52 ? "stfs"
                           : opcode == 53 ? "stfsu"
                           : opcode == 54 ? "stfd"
                                          : "stfdu";
        output << "    nwii::runtime::ppc::" << name << "(cpu, memory, "
               << instruction.rt() << ", " << instruction.ra() << ", "
               << instruction.simm() << ");\n";
        return;
    }
    case 56:
        if (paired && paired_float_candidate(instruction)) {
            output << "    nwii::runtime::ppc::paired::load_pair(cpu, memory, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.ps_displacement() << ");\n";
            return;
        }
        output << "    nwii::runtime::ppc::psq_l(cpu, memory, "
               << instruction.rt() << ", " << instruction.ra() << ", "
               << boolean(instruction.ps_w()) << ", " << instruction.ps_i()
               << ", " << instruction.ps_displacement() << ");\n";
        return;
    case 57:
        output << "    nwii::runtime::ppc::psq_lu(cpu, memory, "
               << instruction.rt() << ", " << instruction.ra() << ", "
               << boolean(instruction.ps_w()) << ", " << instruction.ps_i()
               << ", " << instruction.ps_displacement() << ");\n";
        return;
    case 60:
        output << "    nwii::runtime::ppc::psq_st(cpu, memory, "
               << instruction.rt() << ", " << instruction.ra() << ", "
               << boolean(instruction.ps_w()) << ", " << instruction.ps_i()
               << ", " << instruction.ps_displacement() << ");\n";
        return;
    case 61:
        output << "    nwii::runtime::ppc::psq_stu(cpu, memory, "
               << instruction.rt() << ", " << instruction.ra() << ", "
               << boolean(instruction.ps_w()) << ", " << instruction.ps_i()
               << ", " << instruction.ps_displacement() << ");\n";
        return;
    case 59:
        if (xo == 24) {
            output << "    nwii::runtime::ppc::fres(cpu, "
                   << instruction.rt() << ", " << instruction.rb()
                   << ");\n";
        } else if (instruction.xo5() == 18) {
            output << "    nwii::runtime::ppc::fdivs(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ");\n";
        } else if (instruction.xo5() == 20) {
            output << "    nwii::runtime::ppc::fsubs(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ");\n";
        } else if (instruction.xo5() == 21) {
            output << "    nwii::runtime::ppc::fadds(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ");\n";
        } else if (instruction.xo5() == 25) {
            output << "    nwii::runtime::ppc::fmuls(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.frc() << ");\n";
        } else if (instruction.xo5() == 28) {
            output << "    nwii::runtime::ppc::fmsubs(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ", " << instruction.frc()
                   << ");\n";
        } else if (instruction.xo5() == 29) {
            output << "    nwii::runtime::ppc::fmadds(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ", " << instruction.frc()
                   << ");\n";
        } else if (instruction.xo5() == 30) {
            output << "    nwii::runtime::ppc::fnmsubs(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ", " << instruction.frc()
                   << ");\n";
        } else {
            throw std::invalid_argument(
                "unsupported single-precision floating-point instruction");
        }
        return;
    case 63:
        if (instruction.xo5() == 18) {
            output << "    nwii::runtime::ppc::fdiv(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ");\n";
        } else if (instruction.xo5() == 20) {
            output << "    nwii::runtime::ppc::fsub(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ");\n";
        } else if (instruction.xo5() == 21) {
            output << "    nwii::runtime::ppc::fadd(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ");\n";
        } else if (instruction.xo5() == 25) {
            output << "    nwii::runtime::ppc::fmul(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.frc() << ");\n";
        } else if (instruction.xo5() == 29) {
            output << "    nwii::runtime::ppc::fmadd(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ", " << instruction.frc()
                   << ");\n";
        } else if (instruction.xo5() == 30) {
            output << "    nwii::runtime::ppc::fnmsub(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ", " << instruction.frc()
                   << ");\n";
        } else if (instruction.xo5() == 28) {
            output << "    nwii::runtime::ppc::fmsub(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ", " << instruction.frc()
                   << ");\n";
        } else if (instruction.xo5() == 23) {
            output << "    nwii::runtime::ppc::fsel(cpu, "
                   << instruction.rt() << ", " << instruction.ra() << ", "
                   << instruction.frc() << ", " << instruction.rb()
                   << ");\n";
        } else if (xo == 0 || xo == 32) {  // fcmpo = fcmpu for the CR field
            output << "    nwii::runtime::ppc::fcmpu(cpu, "
                   << instruction.bf() << ", " << instruction.ra() << ", "
                   << instruction.rb() << ");\n";
        } else if (xo == 264) {
            output << "    nwii::runtime::ppc::fabs(cpu, "
                   << instruction.rt() << ", " << instruction.rb()
                   << ");\n";
        } else if (xo == 136) {
            output << "    nwii::runtime::ppc::fnabs(cpu, "
                   << instruction.rt() << ", " << instruction.rb()
                   << ");\n";
        } else if (xo == 14) {
            output << "    nwii::runtime::ppc::fctiw(cpu, "
                   << instruction.rt() << ", " << instruction.rb()
                   << ");\n";
        } else if (xo == 26) {
            output << "    nwii::runtime::ppc::frsqrte(cpu, "
                   << instruction.rt() << ", " << instruction.rb()
                   << ");\n";
        } else if (xo == 12 || xo == 15 || xo == 40 || xo == 72) {
            const char* name = xo == 12   ? "frsp"
                               : xo == 15 ? "fctiwz"
                               : xo == 40 ? "fneg"
                                          : "fmr";
            output << "    nwii::runtime::ppc::" << name << "(cpu, "
                   << instruction.rt() << ", " << instruction.rb()
                   << ");\n";
        }
        return;
    }
    throw std::invalid_argument("unsupported PowerPC instruction");
}
// Static successors of a block: taken target of a direct branch or call, and
// the fall-through where execution can continue past the last instruction.
// Register targets (bclr, bcctr) and overridden branches have no static taken
// target. The runtime compares cpu.pc with each before entering it, so a
// successor that is not taken is harmless.
std::vector<uint32_t> chain_successors(
    uint32_t start_address, std::span<const uint32_t> instructions,
    const std::map<uint32_t, uint32_t>& branch_overrides) {
    const uint32_t last_address =
        start_address +
        static_cast<uint32_t>((instructions.size() - 1) * sizeof(uint32_t));
    const PpcInstruction last{instructions.back()};
    const uint32_t fallthrough = last_address + 4;
    const bool overridden = branch_overrides.contains(last_address);
    std::vector<uint32_t> result;
    if (last.opcode() == 18) {
        if (!overridden) {
            result.push_back(last.branch_target(last_address));
        }
    } else if (last.opcode() == 16) {
        if (!overridden) {
            result.push_back(last.branch_target(last_address));
        }
        result.push_back(fallthrough);
    } else if (last.opcode() == 19 &&
               (last.extended_opcode() == 16 ||
                last.extended_opcode() == 528)) {
        if ((last.bo() & 0x14) != 0x14) {
            result.push_back(fallthrough);
        }
    } else {
        result.push_back(fallthrough);
    }
    return result;
}

// Reconstruct the actual condition from post-branch CTR and unchanged CR.
// Comparing cpu.pc with fallthrough alone loses taken-to-next-instruction.
void emit_outcome(std::ostream& out, PpcInstruction last) {
    const bool indirect = last.is_branch_to_lr() || last.is_branch_to_ctr();
    out << "    using nwii::runtime::edges::Kind;\n"
           "    const Kind outcome = ";
    if (last.opcode() == 16 || indirect) {
        if (!(last.bo() & 4))
            out << "(cpu.ctr " << ((last.bo() & 2) ? "==" : "!=") << " 0) && ";
        if (!(last.bo() & 16))
            out << "((cpu.cr[" << last.bi() / 4 << "] & "
                << (8 >> (last.bi() % 4)) << ") "
                << ((last.bo() & 8) ? "!=" : "==") << " 0) && ";
        out << "true ? " << (indirect ? "Kind::indirect" : "Kind::taken")
            << " : Kind::fallthrough;\n";
    } else {
        out << (last.opcode() == 18 ? "Kind::direct" : "Kind::fallthrough") << ";\n";
    }
}

std::string generate_native(
    std::string_view name, uint32_t start_address,
    std::span<const uint32_t> instructions,
    const std::map<uint32_t, uint32_t>& branch_overrides,
    bool require_terminator, const NativeBlockOptions* options = nullptr) {
    if (!is_identifier(name)) {
        throw std::invalid_argument("invalid native function identifier");
    }
    if (instructions.empty()) {
        throw std::invalid_argument("native function has no instructions");
    }
    const PpcInstruction terminator{instructions.back()};
    const bool valid_terminator =
        terminator.opcode() == 16 || terminator.opcode() == 18 ||
        (terminator.opcode() == 19 &&
         (terminator.extended_opcode() == 16 ||
          terminator.extended_opcode() == 528));
    if (require_terminator && !valid_terminator) {
        throw std::invalid_argument(
            "native function must end in a direct or indirect branch");
    }
    validate_overrides(start_address, instructions, branch_overrides);

    std::vector<uint32_t> chain;
    if (options != nullptr && options->chain) {
        for (const uint32_t successor :
             chain_successors(start_address, instructions, branch_overrides)) {
            if (options->chain_targets.contains(successor) &&
                std::find(chain.begin(), chain.end(), successor) ==
                    chain.end()) {
                chain.push_back(successor);
            }
        }
    }
    const bool collect = options && options->edge_sources.contains(start_address);
    auto plan = options && branch_overrides.empty()
        ? trace::plan_for(start_address, *options) : trace::Plan{};
    if (!plan.steps.empty() &&
        !std::ranges::equal(instructions, options->trace_blocks.at(start_address)))
        plan = {};
    std::optional<uint32_t> resume;
    if (!collect && chain.size() == 1) {
        resume = leaf_resume(start_address, instructions, chain.front(),
                             options->leaf_targets, options->chain_targets);
    }
    const auto copy_edge = !collect && std::find(chain.begin(), chain.end(), start_address) != chain.end()
        ? counted_copy_edge(instructions) : std::string{};
    const bool batch = options != nullptr && options->batch_accounting;
    // nxguest --indirect-chain: a block ending in bclr / bcctr (no static taken
    // target) tail-calls the executor's registered block for cpu.pc when the
    // runtime publishes the table (NWIIU_INDIRECT_CHAIN=1), instead of
    // returning to the dispatcher that would make the same lookup.
    const bool indirect_tail = options != nullptr && options->chain &&
        options->fast_guard && options->indirect_chain && !collect &&
        terminator.opcode() == 19 &&
        (terminator.extended_opcode() == 16 || terminator.extended_opcode() == 528);
    const bool fast = options != nullptr && options->fast_guard;
    // nxpsq0 --psq-gqr0: the inline GQR0 form replaces paired::load_pair (same
    // lanes; no try/catch, and the block can take the pinned form).
    const bool psq_gqr0 = options != nullptr && options->psq_gqr0;
    const bool paired = !psq_gqr0 && use_paired_loads(instructions);
    const auto regions = selected_native_regions(instructions);
    std::ostringstream output;
    emit_region_includes(output, regions);
    const auto spans = pair_span_indices(instructions, paired, regions);
    // --pinned-args (pinregs): every block takes the pinned convention; the
    // body is compiled over the register views when nothing in it needs the
    // real context ("pinned form"), else it spills and reloads ("fallback").
    const bool pin_abi = options != nullptr && options->pinned_args;
    if (pin_abi && (!options->chain || !batch || !options->lean_guard ||
                    !plan.steps.empty() || collect || resume || options->bail_miss))
        throw std::invalid_argument(
            "--pinned-args needs --chain-blocks --batch-accounting --lean-guard "
            "and excludes trace fusion, edge training, --bail-miss and NWIIU_CHAIN_LEAVES");
    const bool pin_form = pin_abi && !paired && regions.empty() &&
                          spans.empty() && copy_edge.empty() &&
                          pinned::pin_safe(instructions, psq_gqr0);
    if (options != nullptr && options->fault_access && !pin_abi)
        throw std::invalid_argument("--fault-access needs --pinned-args");
    // nxfault --fault-access: pinned-form bodies over the unchecked memory view.
    const bool fault_form = pin_form && options->fault_access;
    // nxleafblk --leaf-blocks: fault-form bodies over the leaf view (an access
    // that faults leaves the block for the interpreter instead of calling a
    // slow path and merging back). Restart-unsafe bodies and bodies with
    // relocated branches keep the fault form.
    if (options != nullptr && options->leaf_blocks && !options->fault_access)
        throw std::invalid_argument("--leaf-blocks needs --fault-access");
    const bool leaf_form = fault_form && options->leaf_blocks && branch_overrides.empty() &&
                           pinned::leaf_safe(instructions);
    // nxfpr --fpr-local: leaf bodies that touch an FPR run over the FPR-local
    // view (runtime/fpr_local.h); other blocks keep the leaf text unchanged.
    if (options != nullptr && options->fpr_local && !options->leaf_blocks)
        throw std::invalid_argument("--fpr-local needs --leaf-blocks");
    const bool fpr_form = leaf_form && options->fpr_local &&
                          std::any_of(instructions.begin(), instructions.end(), ppc_touches_fpr);
    if (options != nullptr && options->lean_chain && !pin_abi)
        throw std::invalid_argument("--lean-chain needs --pinned-args");
    // nxleafblk --lean-chain: pinned-form tails (fallback-form blocks keep theirs).
    const bool lean_chain = pin_form && options->lean_chain;
    // nximport --direct-imports: the static exit of the last instruction (its
    // loader-relocated target when it has one) when that is an import.
    if (options != nullptr && options->direct_imports && !pin_abi)
        throw std::invalid_argument("--direct-imports needs --pinned-args");
    std::optional<uint32_t> import_exit;
    if (pin_abi && options->direct_imports && (terminator.opcode() == 18 || terminator.opcode() == 16)) {
        const uint32_t last_address =
            start_address + static_cast<uint32_t>((instructions.size() - 1) * sizeof(uint32_t));
        const auto relocated = branch_overrides.find(last_address);
        const uint32_t target = relocated != branch_overrides.end() ? relocated->second
                                                                    : terminator.branch_target(last_address);
        if (options->direct_import_targets.contains(target)) import_exit = target;
    }
    // nxleafblk --so-static: before the includes (runtime/ppc_semantics_inl.h).
    if (options != nullptr && options->so_static) output << "#define NWII_SO_STATIC 1\n";
    // nxbswap --bswap-elide: before the includes too (runtime/ppc_semantics_inl.h inline namespace bs1).
    if (options != nullptr && options->bswap_elide && !options->leaf_blocks)
        throw std::invalid_argument("--bswap-elide needs --leaf-blocks");
    if (options != nullptr && options->bswap_elide) output << "#define NWII_BSWAP_ELIDE 1\n";
    if (pin_abi) output << "#include \"runtime/pinned_args.h\"\n";
    if (fault_form) output << "#include \"runtime/fault_access.h\"\n";
    if (leaf_form) output << "#include \"runtime/leaf_access.h\"\n";
    if (fpr_form) output << "#include \"runtime/fpr_local.h\"\n";
    if (!spans.empty()) output << "#include \"runtime/ppc_pair_span.h\"\n";
    if (collect) output << "#include \"runtime/native_edges.h\"\n";
    const bool hot_block = options != nullptr && options->hot_blocks.contains(start_address);
    const bool warm_block = options != nullptr && !hot_block &&
                            options->warm_blocks.contains(start_address);
    if (hot_block || warm_block) output << "#include \"runtime/hot_layout.h\"\n";
    if (paired) output << "#include \"runtime/ppc_pairs.h\"\n";
    output << "#include \"runtime/cpu_context.h\"\n"
              "#include \"runtime/memory.h\"\n"
              "#include \"runtime/ppc_semantics.h\"\n";
    // nxpc2 --lean-pc2: after pinned_args.h, so the pinned set is built too.
    const bool pc2 = batch && !collect && options != nullptr && options->lean_pc2 &&
                     plan.steps.empty();
    if (pc2) output << "#include \"runtime/ppc_nopc.h\"\n";
    if (!copy_edge.empty()) output << "#include \"runtime/counted_copy.h\"\n";
    if (batch) {
        output << "#include \"runtime/batch_accounting.h\"\n";
    }
    if (!chain.empty() || indirect_tail || import_exit ||
        (batch && !collect && options != nullptr && options->bail_miss)) {
        output << "#include \"runtime/block_chain.h\"\n"
                  "#if NWII_CAN_CHAIN\n";
        if (resume) {
            output << "extern \"C\" void "
                   << options->chain_targets.at(*resume).symbol
                   << "(nwii::runtime::CPUContext&, "
                      "nwii::runtime::GuestMemory&);\n";
        }
        auto declarations = chain;
        for (const auto& step : plan.steps)
            for (uint32_t exit : step.exits)
                if (options->chain_targets.contains(exit) &&
                    std::find(declarations.begin(), declarations.end(), exit) ==
                        declarations.end())
                    declarations.push_back(exit);
        for (const uint32_t successor : declarations) {
            if (pin_abi) {
                output << pinned::declaration(
                    options->chain_targets.at(successor).symbol);
                continue;
            }
            output << "extern \"C\" void "
                   << options->chain_targets.at(successor).symbol
                   << "(nwii::runtime::CPUContext&, "
                      "nwii::runtime::GuestMemory&);\n";
        }
        output << "#endif\n";
    }
    // --hot-tiers: tier 0/1 bodies carry a tier-prefixed name; `name` is an
    // alias (or, without ELF aliases, a forwarding entry) emitted after it.
    const auto tier = options != nullptr ? options->tier_names.find(start_address)
                                         : std::map<uint32_t, uint8_t>::const_iterator{};
    const bool tiered = options != nullptr && tier != options->tier_names.end();
    const std::string body_name =
        tiered ? "nwii_t" + std::to_string(tier->second) + "_" + std::string(name)
               : std::string(name);
    if (pin_abi)
        output << pinned::head(name, pin_form,
                               hot_block ? "NWII_HOT_BLOCK " : warm_block ? "NWII_WARM_BLOCK " : "",
                               tiered ? body_name + "_p" : std::string{}, fault_form,
                               leaf_form ? hex32(start_address) : std::string{}, fpr_form);
    else
    output << "\n"
              "extern \"C\" "
           << (hot_block ? "NWII_HOT_BLOCK " : warm_block ? "NWII_WARM_BLOCK " : "") << "void "
           << body_name
           << "(nwii::runtime::CPUContext& cpu,\n"
              "                               nwii::runtime::GuestMemory& memory) {\n"
              "    (void)memory;\n";
    if (!plan.steps.empty()) {
        trace::emit(output, plan, *options, hex32,
            [&](uint32_t word, uint32_t pc, bool last) {
                emit_instruction(output, false, PpcInstruction{word}, pc, last, {}, true);
            });
    }
    // nxpc2: the pc the block leaves with (nopc_codegen.h kNext).
    if (pc2) output << "    uint32_t " << nopc::kNext << " = 0;\n";
    if (batch) {
        output << "    try {\n";
    }
    const bool lean_pc = batch && !collect && options != nullptr &&
                         (options->lean_pc || pc2);
    bool pc2_final = false;  // the last instruction wrote the exit variable
    const bool bail = batch && !collect && options != nullptr && options->bail_miss;
    // nxmainrt --multiword-pairs: pinned lmw / stmw two registers per access.
    const bool mw_pairs = options != nullptr && options->multiword_pairs;
    std::ostringstream body;
    emit_regions(body, instructions, regions, batch, [&](size_t index) {
        const uint32_t address =
            start_address + static_cast<uint32_t>(index * sizeof(uint32_t));
        try {
            if (pin_form && pinned::is_multiword(instructions[index])) {
                // Validation and the comment / pc literal as usual; the loop
                // of the helper is written out (pinned_codegen.h).
                std::ostringstream plain;
                emit_instruction(plain, paired,
                                 PpcInstruction{instructions[index]}, address,
                                 index + 1 == instructions.size(),
                                 branch_overrides, batch, false, 0, false,
                                 options != nullptr && options->reloc_static);
                const std::string text = plain.str();
                if (pc2) {
                    // nxpc2: the written-out loop with the literal pc.
                    const std::string head = text.substr(0, text.find('\n') + 1);
                    const auto words = nopc::literal_multiword(
                        pinned::multiword(instructions[index], mw_pairs), hex32(address));
                    if (!words.empty()) {
                        body << head << words;
                        return;
                    }
                }
                body << text.substr(0, text.find("    nwii::runtime::ppc::"))
                     << pinned::multiword(instructions[index], mw_pairs);
                return;
            }
            std::ostringstream one;
            const bool span = std::binary_search(spans.begin(), spans.end(), index);
            const bool psq_site = psq_gqr0 && !span &&
                                  psq_gqr0_site(PpcInstruction{instructions[index]});
            emit_instruction(one, paired, PpcInstruction{instructions[index]},
                             address, index + 1 == instructions.size(),
                             branch_overrides, batch, span,
                             psq_gqr0 ? (lean_pc ? 2 : 1) : 0, leaf_form,
                             options != nullptr && options->reloc_static);
            std::string text;
            const bool last = index + 1 == instructions.size();
            // A psq site is already in its --lean-pc form (pc in the helper
            // arm), also under --lean-pc2, which keeps psq as emitted.
            if (pc2 && !psq_site) {
                text = nopc::convert(one.str(), hex32(address), last && valid_terminator);
                if (!text.empty() && last && valid_terminator) pc2_final = true;
            }
            if (text.empty())
                text = lean_pc && !psq_site ? lean_pc_text(one.str(), hex32(address)) : one.str();
            if (bail) {
                const auto line = bail_miss_line(instructions[index], hex32(address), index);
                if (!line.empty()) text.insert(text.find('\n') + 1, line);
            }
            body << text;
        } catch (const std::invalid_argument& error) {
            throw std::invalid_argument("instruction " + hex32(address) +
                                        " (" + hex32(instructions[index]) +
                                        "): " + error.what());
        }
    });
    output << (pin_form ? pinned::retarget(body.str(), fault_form, leaf_form, fpr_form) : body.str());
    if (batch) {
        // Anything thrown inside the body (GuestFault from a memory slow path,
        // an unaligned branch target, tw, ...) leaves cpu.pc at the literal of
        // the instruction that threw; the handler adds the instructions up to
        // and including it, exactly what the per-instruction count held.
        // nxcode: in pinned form the fault arm flushes the pinned registers
        // and the count first (cpu.pc is the real context's either way).
        if (lean_pc)
            output << "    } catch (const nwii::runtime::GuestFault& fault) {\n"
                   << (pin_form ? "        cpu.flush_fault();\n" : "")
                   << (pc2 ? "        cpu.pc = fault.pc;\n"
                           : "        if (fault.pc != 0) cpu.pc = fault.pc;\n")
                   << (pin_form ? "        nwii::runtime::batch_fault(cpu.real, "
                                : "        nwii::runtime::batch_fault(cpu, ")
                   << hex32(start_address) << ");\n"
                      "        throw;\n";
        output << "    } catch (...) {\n"
               // nxpc2: cpu.pc may still be an earlier block's; a host
               // exception gets the block start (one instruction counted).
               << (pc2 ? "        cpu.pc = " + hex32(start_address) + ";\n" : std::string{})
               << (pin_form ? "        cpu.flush_fault();\n"
                              "        nwii::runtime::batch_fault(cpu.real, "
                            : "        nwii::runtime::batch_fault(cpu, ")
               << hex32(start_address)
               << ");\n";
        if (collect)
            output << "        nwii::runtime::edges::hit(" << hex32(start_address)
                   << ", cpu.pc, nwii::runtime::edges::Kind::fault);\n";
        output << "        throw;\n"
                  "    }\n"
               << (pin_form ? "    cpu.account(" : "    cpu.instruction_count += ")
               << instructions.size() << (pin_form ? ");\n" : ";\n");
    }
    if (!valid_terminator) {
        output << (pc2 ? "    " + std::string(nopc::kNext) + " = " : std::string("    cpu.pc = "))
               << hex32(start_address + static_cast<uint32_t>(
                                            instructions.size() *
                                            sizeof(uint32_t)))
               << ";\n";
    } else if (pc2 && !pc2_final) {
        // An unconverted last instruction (relocated branch) wrote cpu.pc.
        output << "    " << nopc::kNext << " = cpu.pc;\n";
    }
    // nxpc2: the tails test the exit variable; cpu.pc is written where the
    // block leaves chained code (below), not on a taken tail.
    const std::string next_pc = pc2 ? std::string(nopc::kNext) : std::string("cpu.pc");
    const std::string store_next =
        pc2 ? "    cpu.pc = " + std::string(nopc::kNext) + ";\n" : std::string{};
    if (collect) emit_outcome(output, terminator);
    if (!chain.empty() || indirect_tail || import_exit) {
        // Guarded tail call into a static successor: the same tests the shard
        // dispatcher and the executor make before entering a block, so
        // pre-emption points do not move (block_chain.h).
        const bool lean = options->lean_guard;
        // nxguest --fast-guard: one bound per edge (chain_fast); the gate,
        // executor and patch tests are folded into cpu.chain_endpoint.
        const auto guard = [&](uint32_t pc, uint64_t n) {
            std::ostringstream text;
            if (fast)
                text << "nwii::runtime::chain_fast(cpu, " << n << ")";
            else
                text << (lean ? "nwii::runtime::chain_ok_lean(cpu, "
                              : "nwii::runtime::chain_ok(cpu, ")
                     << hex32(pc) << ", " << n << ")";
            return text.str();
        };
        output << "#if NWII_CAN_CHAIN\n"
               << (pin_form || fast ? "    {\n"
                   : lean ? "    if (nwii::runtime::g_chain_gate.enabled) {\n"
                          : "    if (nwii::runtime::g_block_chain) {\n");
        for (const uint32_t successor : chain) {
            const auto& target = options->chain_targets.at(successor);
            if (pin_abi) {
                // Pinned form: the gate, the executor and the budget are one
                // compare on the pinned counter (pin::chain_ok). Fallback
                // form: the plain guard (fast or lean), then the arguments
                // are reloaded.
                // nxleafblk --lean-chain: pin::chain_lean (no out-of-line patch search).
                output << "        if (" << next_pc << " == " << hex32(successor) << " && "
                       << (pin_form ? std::string(lean_chain ? "nwii::runtime::pin::chain_lean(cpu.budget, "
                                                             : "nwii::runtime::pin::chain_ok(cpu.budget, ") +
                                          hex32(successor) + ", " +
                                          std::to_string(target.instruction_count) + ")"
                                    : guard(successor, target.instruction_count))
                       << ") {\n";
                if (successor == start_address && !copy_edge.empty())
                    output << "        " << store_next << "            " << copy_edge << "\n";
                output << "            NWII_MUSTTAIL return "
                       << pinned::symbol(target.symbol)
                       << (pin_form ? "(NWII_PIN_PASS);\n" : "(NWII_PIN_RELOAD);\n")
                       << "        }\n";
                continue;
            }
            output << "        if (" << next_pc << " == " << hex32(successor) << " && "
                   << guard(successor, target.instruction_count) << ") {\n";
            if (collect)
                output << "            nwii::runtime::edges::hit(" << hex32(start_address)
                       << ", cpu.pc, outcome);\n";
            if (successor == start_address && !copy_edge.empty())
                output << "        " << store_next << "            " << copy_edge << "\n";
            if (resume) {
                const auto& next = options->chain_targets.at(*resume);
                output << "            " << target.symbol << "(cpu, memory);\n"
                       << "            if (cpu.running && cpu.pc == " << hex32(*resume);
                if (fast)
                    output << " && " << guard(*resume, next.instruction_count) << ")\n";
                else
                    output << (lean ? " && nwii::runtime::g_chain_gate.enabled && nwii::runtime::chain_ok_lean(cpu, "
                                    : " && nwii::runtime::g_block_chain && nwii::runtime::chain_ok(cpu, ")
                           << hex32(*resume) << ", " << next.instruction_count << "))\n";
                output
                       << "                NWII_MUSTTAIL return " << next.symbol << "(cpu, memory);\n";
            } else {
                output << "            NWII_MUSTTAIL return " << target.symbol << "(cpu, memory);\n";
            }
            output << "        }\n";
        }
        // nximport --direct-imports: the import edge, with at least one
        // instruction of budget left (else the slice ends before the import,
        // as in the executor); pin::import_entry flushes like flush_exit.
        if (import_exit) {
            output << "        if (" << next_pc << " == " << hex32(*import_exit) << " && "
                   << (pin_form ? "cpu.budget >= 2" : "nwii::runtime::pin::entry_budget(cpu) >= 2") << ") {\n";
            if (pc2) output << "            cpu.pc = " << hex32(*import_exit) << ";\n";
            output << "            NWII_MUSTTAIL return nwii::runtime::pin::import_entry("
                   << (pin_form ? "NWII_PIN_PASS" : "NWII_PIN_RELOAD") << ");\n"
                   << "        }\n";
        }
        // nxcode: pinned blocks chain indirectly only into pinned bodies
        // (pin::indirect_target: the table holds them with
        // NWIIU_PINNED_ENTRY=1, else it answers nullptr).
        if (indirect_tail && pc2) output << "    " << store_next;
        if (indirect_tail && pin_form)
            output << (lean_chain ? "        if (const auto next = nwii::runtime::pin::indirect_lean(cpu.real, cpu.budget))\n"
                                  : "        if (const auto next = nwii::runtime::pin::indirect_target(cpu.real, cpu.budget))\n")
                   << "            NWII_MUSTTAIL return next(NWII_PIN_PASS);\n";
        else if (indirect_tail && pin_abi)
            output << "        if (const auto next = nwii::runtime::pin::indirect_target(cpu, "
                      "nwii::runtime::pin::entry_budget(cpu)))\n"
                      "            NWII_MUSTTAIL return next(NWII_PIN_RELOAD);\n";
        else if (indirect_tail)
            output << "        if (const auto next = nwii::runtime::indirect_target(cpu))\n"
                      "            NWII_MUSTTAIL return next(cpu, memory);\n";
        output << "    }\n#endif\n";
    }
    if (collect) {
        output << "    Kind reason = Kind::dispatch_exit;\n";
        for (uint32_t pc : chain) {
            output << "    if (cpu.pc == " << hex32(pc) << ")\n"
                      "        reason = cpu.instruction_count >= cpu.native_instruction_endpoint ||\n"
                      "                 cpu.native_instruction_endpoint - cpu.instruction_count < "
                   << options->chain_targets.at(pc).instruction_count
                   << " ? Kind::budget : Kind::guard;\n";
        }
        for (auto pc : chain_successors(start_address, instructions, branch_overrides)) {
            if (options->interpreter_targets.contains(pc))
                output << "    if (cpu.pc == " << hex32(pc)
                       << ") reason = Kind::interpreter;\n";
            if (options->import_targets.contains(pc))
                output << "    if (cpu.pc == " << hex32(pc)
                       << ") reason = Kind::import_exit;\n";
        }
        for (auto [pc, destination] : branch_overrides) {
            (void)pc;
            if (options->import_targets.contains(destination))
                output << "    if (cpu.pc == " << hex32(destination)
                       << ") reason = Kind::import_exit;\n";
        }
        output << "    nwii::runtime::edges::hit(" << hex32(start_address)
               << ", cpu.pc, outcome | reason);\n";
    }
    output << store_next;
    if (pin_form)
        output << "    cpu.flush_exit(" << instructions.size() << ");\n";
    output << "}\n";
    if (tiered && pin_abi)
        output << "NWII_TIER_ALIAS_PIN(" << pinned::symbol(name) << ", " << body_name << "_p)\n";
    else if (tiered)
        output << "NWII_TIER_ALIAS(" << name << ", " << body_name << ")\n";
    if (pin_abi) output << pinned::entry(name);
    return output.str();
}
} // namespace

bool can_fuse_trace(uint32_t start, const NativeBlockOptions& options) {
    return !trace::plan_for(start, options).steps.empty();
}

std::string generate_native_block(
    std::string_view name, uint32_t start_address,
    std::span<const uint32_t> instructions,
    const std::map<uint32_t, uint32_t>& branch_overrides) {
    return generate_native(name, start_address, instructions, branch_overrides,
                           false);
}

std::string generate_native_block(
    std::string_view name, uint32_t start_address,
    std::span<const uint32_t> instructions,
    const std::map<uint32_t, uint32_t>& branch_overrides,
    const NativeBlockOptions& options) {
    return generate_native(name, start_address, instructions, branch_overrides,
                           false, &options);
}

std::string generate_native_function(
    std::string_view name, uint32_t start_address,
    std::span<const uint32_t> instructions,
    const std::map<uint32_t, uint32_t>& branch_overrides) {
    return generate_native(name, start_address, instructions, branch_overrides,
                           true);
}
} // namespace nwiiu::recomp
