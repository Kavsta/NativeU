#pragma once

#include "nwiiu/analyzer/ppc_instruction.h"
#include "nwiiu/recomp/native_generator.h"

#include <algorithm>
#include <bitset>
#include <ostream>
#include <utility>

namespace nwiiu::recomp::trace {

// GPR0..31, CR0..7, XER (SO input), CTR. Dirty at an exit is exactly
// the set of local values live out to the original execution environment.
constexpr unsigned cr = 32, xer = 40, ctr = 41;
using Registers = std::bitset<42>;
struct Effects {
    Registers read, written;
};
struct Step {
    uint32_t start, count;
    Registers dirty;
    std::vector<uint32_t> exits;
};
struct Plan {
    Registers live_in;
    std::vector<Step> steps;
    uint32_t count{};
};

// Closed allowlist. No memory, trapping or externally observable operations.
// Reuse the ordinary emitter for semantics, including SO, Rc, rotate masks,
// signedness and CTR decrement. Only register dependencies are described here.
inline bool effects(analyzer::PpcInstruction op, bool last, Effects& e) {
    const auto record = [&](unsigned field) {
        e.read.set(xer);
        e.written.set(cr + field);
    };
    switch (op.opcode()) {
    case 10: case 11: // cmpli, cmpi
        if (op.rt() & 3) return false;
        e.read.set(op.ra());
        record(op.bf());
        return true;
    case 14: case 15: // addi, addis
        if (op.ra()) e.read.set(op.ra());
        e.written.set(op.rt());
        return true;
    case 16: // bc
        if (!(op.bo() & 16)) e.read.set(cr + op.bi() / 4);
        if (!(op.bo() & 4)) {
            e.read.set(ctr);
            e.written.set(ctr);
        }
        [[fallthrough]];
    case 18: // b
        return last && !op.link();
    case 20: case 21: // rlwimi, rlwinm
        if (op.opcode() == 20) e.read.set(op.ra());
        if (op.rc()) record(0);
        [[fallthrough]];
    case 24: case 25: case 26: case 27: case 28: case 29:
        e.read.set(op.rs());
        e.written.set(op.ra());
        if (op.opcode() >= 28) record(0);
        return true;
    case 31:
        switch (op.extended_opcode()) {
        case 0: case 32: // cmp, cmpl
            if (op.rc() || (op.rt() & 3)) return false;
            e.read.set(op.ra()).set(op.rb());
            record(op.bf());
            return true;
        case 40: case 266: // subf, add (OE clear)
            e.read.set(op.ra()).set(op.rb());
            e.written.set(op.rt());
            break;
        case 28: case 60: case 316: case 444: // and, andc, xor, or
            e.read.set(op.rs()).set(op.rb());
            e.written.set(op.ra());
            break;
        default: return false;
        }
        if (op.rc()) record(0);
        return true;
    default: return false;
    }
}

inline bool extend(Plan& plan, uint32_t pc, const NativeBlockOptions& options) {
    const auto block = options.trace_blocks.find(pc);
    const auto target = options.chain_targets.find(pc);
    if (block == options.trace_blocks.end() || target == options.chain_targets.end() ||
        options.import_targets.contains(pc) || (pc & 3)) return false;
    const auto& words = block->second;
    if (words.empty() || words.size() > 16 - plan.count ||
        target->second.instruction_count != words.size() ||
        uint64_t{pc} + words.size() * 4 > UINT32_MAX) return false;
    Registers live = plan.live_in;
    Registers dirty = plan.steps.empty() ? Registers{} : plan.steps.back().dirty;
    for (size_t i = 0; i < words.size(); ++i) {
        Effects e;
        if (!effects(analyzer::PpcInstruction{words[i]}, i + 1 == words.size(), e))
            return false;
        live |= e.read & ~dirty;
        dirty |= e.written;
    }
    if ((live | dirty).count() > 10) return false;
    const auto count = static_cast<uint32_t>(words.size());
    const analyzer::PpcInstruction last{words.back()};
    const uint32_t next = pc + 4 * count;
    Step step{pc, count, dirty, {}};
    if (last.is_direct_branch())
        step.exits.push_back(last.branch_target(next - 4));
    if (!last.is_direct_branch() ||
        (last.opcode() == 16 && last.branch_option_is_conditional() &&
         next != step.exits.front()))
        step.exits.push_back(next);
    plan.steps.push_back(std::move(step));
    plan.live_in = live;
    plan.count += count;
    return true;
}

inline Plan plan_for(uint32_t start, const NativeBlockOptions& options) {
    if (!options.chain || !options.batch_accounting || !options.edge_sources.empty() ||
        !options.hot_successors.contains(start)) return {};
    Plan plan;
    uint32_t pc = start;
    // Repeated PCs are bounded unrolling, never a loop around a slice guard.
    while (plan.steps.size() < 3 && extend(plan, pc, options)) {
        auto& exits = plan.steps.back().exits;
        const auto edge = options.hot_successors.find(pc);
        if (edge == options.hot_successors.end() ||
            std::find(exits.begin(), exits.end(), edge->second) == exits.end()) break;
        pc = edge->second;
    }
    if (plan.steps.size() < 2) return {};
    for (size_t i = 1; i < plan.steps.size(); ++i)
        std::erase(plan.steps[i - 1].exits, plan.steps[i].start);
    return plan;
}

inline void transfer(std::ostream& out, Registers regs, bool load) {
    for (unsigned i = 0; i < regs.size(); ++i) {
        if (!regs[i]) continue;
        const std::string field = i < cr ? "gpr[" + std::to_string(i) + "]"
                                : i < xer ? "cr[" + std::to_string(i - cr) + "]"
                                : i == xer ? "xer" : "ctr";
        out << (load ? "        local." : "        cpu.") << field
            << (load ? " = cpu." : " = local.") << field << ";\n";
    }
}

// The budget covers the entire longest prefix. No callback, memory operation
// or indirect target is allowed between preflight and commit. Any later fault
// is therefore in an ordinary block after its full prefix has been charged.
template<class Hex, class Emit>
void emit(std::ostream& out, const Plan& plan, const NativeBlockOptions& options,
          Hex hex, Emit instruction) {
    if (plan.steps.empty()) return;
    out << "#if NWII_CAN_CHAIN\n"
           "    // Bounded integer trace. On a failed preflight run the original entry.\n"
           "    if (nwii::runtime::g_chain_gate.enabled && cpu.native_executor &&\n"
           "        cpu.instruction_count < cpu.native_instruction_endpoint &&\n"
           "        cpu.native_instruction_endpoint - cpu.instruction_count >= "
        << plan.count;
    std::set<uint32_t> checked;
    for (const auto& step : plan.steps) {
        if (!checked.insert(step.start).second) continue;
        out << " &&\n        !nwii::runtime::range_has_patch(" << hex(step.start)
            << ", " << step.count << ")";
    }
    out << ") {\n        nwii::runtime::CPUContext local{};\n";
    transfer(out, plan.live_in, true);
    unsigned prefix = 0;
    for (size_t i = 0; i < plan.steps.size(); ++i) {
        const auto& step = plan.steps[i];
        out << "        [](nwii::runtime::CPUContext& cpu) {\n";
        const auto& words = options.trace_blocks.at(step.start);
        for (unsigned j = 0; j < step.count; ++j)
            instruction(words[j], step.start + 4 * j, j + 1 == step.count);
        out << "        }(local);\n";
        prefix += step.count;
        if (step.exits.empty()) continue;
        const bool side = i + 1 < plan.steps.size();
        if (side) out << "        if (local.pc != " << hex(plan.steps[i+1].start) << ") {\n";
        transfer(out, step.dirty, false);
        out << "        cpu.pc = local.pc;\n"
               "        cpu.instruction_count += " << prefix << ";\n";
        for (uint32_t exit : step.exits) {
            const auto target = options.chain_targets.find(exit);
            if (target == options.chain_targets.end()) continue;
            out << "        if (cpu.pc == " << hex(exit)
                << (options.lean_guard ? " && nwii::runtime::chain_ok_lean(cpu, "
                                       : " && nwii::runtime::chain_ok(cpu, ")
                << hex(exit) << ", " << target->second.instruction_count << "))\n"
                << "            NWII_MUSTTAIL return " << target->second.symbol
                << "(cpu, memory);\n";
        }
        out << "        return;\n";
        if (side) out << "        }\n";
    }
    out << "    }\n#endif\n";
}
} // namespace nwiiu::recomp::trace
