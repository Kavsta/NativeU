#pragma once

// pinregs (2026-12-22): text pieces of the --pinned-args block flavour
// (runtime/pinned_args.h describes the calling convention and the views).
// Kept apart from native_generator.cpp so the flavour stays a handful of
// `if (pin_abi)` branches there.

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace nwiiu::recomp::pinned {
// Symbol of the pinned-convention body of a block; the plain symbol stays the
// standard-convention entry.
inline std::string symbol(std::string_view plain) {
    return std::string(plain) + "_p";
}

// Instructions whose helpers index the GPR file with a run-time value (the
// pinned locals would have to live in memory) or are not forced inline over
// the views (paired-single quantized loads / stores). A block holding one is
// emitted in fallback form. lmw / stmw (every function prologue and epilogue)
// would be in the first group; pinned form writes them out per register
// instead (multiword below).
// nxpsq0 --psq-gqr0 (`psq_gqr0`): a psq_* naming GQR0 is emitted as the
// inline GQR0 form (forced inline over the views; its helper arm hands only
// the real context to the real helper), so it no longer forces fallback.
inline bool pin_safe(uint32_t word, bool psq_gqr0 = false) {
    const uint32_t opcode = word >> 26;
    const uint32_t xo = (word >> 1) & 0x3FF;
    switch (opcode) {
    case 56: case 57: case 60: case 61:  // psq_l, psq_lu, psq_st, psq_stu
        return psq_gqr0 && ((word >> 12) & 7) == 0;  // the I (GQR index) field
    case 4: {
        const uint32_t xo6 = (word >> 1) & 0x3F;
        return !(xo6 == 6 || xo6 == 7 || xo6 == 38 || xo6 == 39);  // psq_*x
    }
    case 31:
        // lswx, lswi, stswx, stswi
        return !(xo == 533 || xo == 597 || xo == 661 || xo == 725);
    default:
        return true;
    }
}

inline bool pin_safe(std::span<const uint32_t> words, bool psq_gqr0 = false) {
    for (const uint32_t word : words)
        if (!pin_safe(word, psq_gqr0)) return false;
    return true;
}

// nxleafblk --leaf-blocks: a leaf access restarts its whole instruction in
// the interpreter. lmw writes rT..r31 one word at a time; when rA is one of
// them a restart after a partial load would use the overwritten base. Such a
// block keeps the fault (merge) form.
inline bool leaf_safe(std::span<const uint32_t> words) {
    for (const uint32_t word : words) {
        const uint32_t ra = (word >> 16) & 31;
        if ((word >> 26) == 46 && ra != 0 && ra >= ((word >> 21) & 31)) return false;
    }
    return true;
}

inline bool is_multiword(uint32_t word) {
    return (word >> 26) == 46 || (word >> 26) == 47;
}

// lmw / stmw of a pinned-form block: the helper's loop with its constant
// register range written out, so every gpr[] index is a literal. Same order,
// same addresses, same pc for a fault (the caller has set cpu.pc).
// nxmainrt --multiword-pairs (`pairs`): two consecutive registers per access
// through pin::store2 / pin::load2 (runtime/multiword_pair.h): one 8-byte
// host access on the fast path, and on any miss / fault the two 4-byte
// accesses in order, so registers, memory, fault pc and fault address equal
// the per-register form. An odd last register keeps read32 / write32.
inline std::string multiword(uint32_t word, bool pairs = false) {
    const bool load = (word >> 26) == 46;
    const uint32_t first = (word >> 21) & 31;
    const uint32_t ra = (word >> 16) & 31;
    const int32_t displacement = static_cast<int16_t>(word & 0xFFFF);
    std::string text = "    {\n        const uint32_t nwii_ea = " +
                       (ra == 0 ? std::string("0")
                                : "cpu.gpr[" + std::to_string(ra) + "]") +
                       " + static_cast<uint32_t>(" +
                       std::to_string(displacement) + ");\n";
    for (uint32_t reg = first, offset = 0; reg < 32;) {
        const std::string address =
            "nwii_ea + " + std::to_string(offset) + "u";
        if (pairs && reg + 1 < 32) {
            const std::string r0 = std::to_string(reg), r1 = std::to_string(reg + 1);
            text += load ? "        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, " + address +
                               ", cpu.pc); cpu.gpr[" + r0 + "] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[" +
                               r1 + "] = static_cast<uint32_t>(nwii_w); }\n"
                         : "        nwii::runtime::pin::store2(memory, " + address + ", static_cast<uint32_t>(cpu.gpr[" +
                               r0 + "]), static_cast<uint32_t>(cpu.gpr[" + r1 + "]), cpu.pc);\n";
            reg += 2;
            offset += 8;
            continue;
        }
        text += load ? "        cpu.gpr[" + std::to_string(reg) +
                           "] = memory.read32(" + address + ", cpu.pc);\n"
                     : "        memory.write32(" + address + ", cpu.gpr[" +
                           std::to_string(reg) + "], cpu.pc);\n";
        ++reg;
        offset += 4;
    }
    return text + "    }\n    cpu.pc += 4;\n";
}

// The plain body text, retargeted at the helpers built over the views.
// `fault` (nxfault --fault-access): the helpers over the unchecked fault
// memory view of runtime/fault_access.h instead.
// `leaf` (nxleafblk --leaf-blocks): the leaf view of runtime/leaf_access.h.
// `fpr` (nxfpr --fpr-local, leaf bodies only): the FPR-local helpers of
// runtime/fpr_local.h.
inline std::string retarget(std::string body, bool fault = false, bool leaf = false, bool fpr = false) {
    constexpr std::string_view from = "nwii::runtime::ppc::";
    const std::string_view to = fpr ? "nwii::runtime::pin::leaff::ppc::"
                                : leaf ? "nwii::runtime::pin::leaf::ppc::"
                                : fault ? "nwii::runtime::pin::fault::ppc::" : "nwii::runtime::pin::ppc::";
    for (size_t at = 0; (at = body.find(from, at)) != std::string::npos;
         at += to.size())
        body.replace(at, from.size(), to);
    return body;
}

inline std::string declaration(std::string_view plain) {
    return "extern \"C\" NWII_PIN_CC void " + symbol(plain) +
           "(NWII_PIN_TYPES);\n";
}

// Function head. Pinned form: `cpu` / `memory` are the views. Fallback form:
// they are the real objects and the arguments are spilled first.
// `mark` (nxcode): the --hot-order attribute text of the block
// (NWII_HOT_BLOCK / NWII_WARM_BLOCK + space, or empty); it goes on the
// pinned body, which is the code that runs in chains.
// `body` (nxcode --hot-tiers): the name the pinned body is emitted under
// (nwii_t<tier>_<symbol>_p; symbol(plain) is then an alias); empty = symbol(plain).
// `fault` (nxfault --fault-access): the pinned form's memory is the
// unchecked view of runtime/fault_access.h.
// `leaf_start` (nxleafblk --leaf-blocks): the block's first pc as a literal;
// non-empty = the memory view is the leaf view (it bails, see leaf_access.h).
// `fpr` (nxfpr --fpr-local, with leaf_start): the FPR-local context view and
// the leaf memory view over it (runtime/fpr_local.h).
inline std::string head(std::string_view plain, bool pinned_form,
                        std::string_view mark = {}, const std::string& body = {},
                        bool fault = false, const std::string& leaf_start = {}, bool fpr = false) {
    std::string text = "\nextern \"C\" " + std::string(mark) + "NWII_PIN_CC void " +
                       (body.empty() ? symbol(plain) : body) +
                       "(NWII_PIN_PARAMS) {\n";
    if (pinned_form) {
        const bool local = fpr && !leaf_start.empty();
        text += std::string(local ? "    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,\n"
                                  : "    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,\n") +
                "        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};\n"
                + (!leaf_start.empty()
                       ? std::string(local ? "    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, "
                                           : "    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, ") +
                             leaf_start + "};\n"
                       : std::string(fault ? "    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};\n"
                                           : "    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};\n"));
    } else {
        text += "    nwii::runtime::CPUContext& cpu = nwii_pin_cpu;\n"
                "    nwii::runtime::GuestMemory& memory = nwii::runtime::pin::memory_object();\n"
                "    nwii::runtime::pin::spill(cpu, nwii_pin_budget, nwii_pin_g0, nwii_pin_g1,\n"
                "                              nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);\n";
    }
    return text + "    (void)memory;\n";
}

// Standard-convention entry kept under the plain symbol.
inline std::string entry(std::string_view plain) {
    return "\nextern \"C\" void " + std::string(plain) +
           "(nwii::runtime::CPUContext& cpu,\n"
           "                               nwii::runtime::GuestMemory& memory) {\n"
           "    nwii::runtime::pin::enter(&" + symbol(plain) + ", cpu, memory);\n"
           "}\n";
}
} // namespace nwiiu::recomp::pinned
