#pragma once

#include "nwiiu/analyzer/ppc_instruction.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <ostream>
#include <span>
#include <vector>

namespace nwiiu::recomp {

// Opt in when generating a project. Unselected projects keep byte-identical
// native bodies, including the existing generated parity fixtures.
inline bool emit_native_regions() {
    const char* v = std::getenv("NWIIU_NATIVE_REGIONS");
    return v && v[0] == '1' && !v[1];
}

struct NativeRegion {
    struct Span {
        uint32_t base;
        int32_t lo, hi;
        bool read, write;
    };
    size_t first{}, end{};
    std::array<Span, 5> spans{};
    size_t used{};
    bool integer{};
};

inline bool region_math(analyzer::PpcInstruction op) {
    if (op.opcode() != 4 || op.rc()) return false;
    // Pure paired arithmetic only. Indexed transfers, traps and operations
    // which might change a base register must break a region.
    switch (op.xo5()) {
    case 12: case 13: case 14: case 15: case 20: case 21: case 25: case 29:
        return true;
    default: return false;
    }
}

inline bool region_transfer(analyzer::PpcInstruction op) {
    return op.opcode() == 50 || op.opcode() == 54 ||
           ((op.opcode() == 56 || op.opcode() == 60) && op.ps_i() == 0);
}

inline int32_t region_offset(analyzer::PpcInstruction op) {
    return op.opcode() >= 56 ? op.ps_displacement() : op.simm();
}

// A region never crosses a basic block. Each original block keeps its
// entry and instruction budget. Require at least three redundant probes.
inline std::vector<NativeRegion> native_regions(std::span<const uint32_t> words) {
    std::vector<NativeRegion> result;
    for (size_t i = 0; i < words.size();) {
        if (!region_transfer(analyzer::PpcInstruction{words[i]})) {
            ++i;
            continue;
        }
        NativeRegion r{};
        r.first = i;
        size_t transfers = 0;
        for (; i < words.size() && i - r.first < 64; ++i) {
            const analyzer::PpcInstruction op{words[i]};
            if (region_math(op)) continue;
            if (!region_transfer(op)) break;
            const auto lo = region_offset(op);
            const auto hi = lo + (op.opcode() >= 56 && op.ps_w() ? 4 : 8);
            size_t j = 0;
            while (j < r.used && r.spans[j].base != op.ra()) ++j;
            if (j == r.spans.size()) break;
            if (j == r.used) r.spans[r.used++] = {op.ra(), lo, hi, false, false};
            auto& span = r.spans[j];
            if (std::max(hi, span.hi) - std::min(lo, span.lo) > 4096) break;
            span.lo = std::min(span.lo, lo);
            span.hi = std::max(span.hi, hi);
            span.read |= op.opcode() == 50 || op.opcode() == 56;
            span.write |= op.opcode() == 54 || op.opcode() == 60;
            ++transfers;
            r.end = i + 1;
        }
        if (transfers >= r.used + 3) result.push_back(r);
    }
    return result;
}

// Only consecutive D-form transfers. Stop before any load that would
// overwrite a base, or use of a base replaced by a previous load. The
// scalar instruction immediately following a region sees the new GPRs.
inline NativeRegion integer_region_at(std::span<const uint32_t> words, size_t first) {
    NativeRegion r{};
    r.integer = true;
    r.first = r.end = first;
    uint32_t bases = 0, written = 0;
    for (; r.end < words.size() && r.end - first < 16; ++r.end) {
        const analyzer::PpcInstruction op{words[r.end]};
        int32_t width;
        switch (op.opcode()) {
        case 32: case 36: width = 4; break;
        case 34: case 38: width = 1; break;
        case 40: case 42: case 44: width = 2; break;
        default: return r;
        }
        const bool load = op.opcode() == 32 || op.opcode() == 34 ||
                          op.opcode() == 40 || op.opcode() == 42;
        bases |= 1u << op.ra();
        if (load) written |= 1u << op.rt();
        if (op.ra() == 0 || (bases & written)) break;

        const auto lo = op.simm(), hi = lo + width;
        size_t j = 0;
        while (j < r.used && r.spans[j].base != op.ra()) ++j;
        if (j == 2) break;
        if (j == r.used) r.spans[r.used++] = {op.ra(), lo, hi, false, false};
        auto& s = r.spans[j];
        if (std::max(hi, s.hi) - std::min(lo, s.lo) > 4096) break;
        s.lo = std::min(lo, s.lo);
        s.hi = std::max(hi, s.hi);
        s.read |= load;
        s.write |= !load;
    }
    return r;
}

inline std::vector<NativeRegion> selected_native_regions(std::span<const uint32_t> words) {
    auto result = emit_native_regions() ? native_regions(words) : std::vector<NativeRegion>{};
    const char* enabled = std::getenv("NWIIU_INTEGER_REGIONS");
    if (!enabled || enabled[0] != '1' || enabled[1]) return result;
    // The integer and FP allowlists are disjoint. Require three saved
    // probes to amortise the extra guard and duplicate code.
    for (size_t i = 0; i + 4 <= words.size();) {
        const auto r = integer_region_at(words, i);
        if (r.end - i >= r.used + 3) {
            result.push_back(r);
            i = r.end;
        } else {
            ++i;
        }
    }
    std::sort(result.begin(), result.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    return result;
}

inline void emit_region_includes(std::ostream& out, const std::vector<NativeRegion>& regions) {
    const auto integer = [](const auto& r) { return r.integer; };
    if (std::any_of(regions.begin(), regions.end(), integer))
        out << "#include \"runtime/ppc_integer_region.h\"\n";
    if (!std::all_of(regions.begin(), regions.end(), integer))
        out << "#include \"runtime/ppc_region.h\"\n";
}

template<class Emit>
void emit_regions(std::ostream& out, std::span<const uint32_t> code,
                  const std::vector<NativeRegion>& regions, bool batch,
                  Emit emit_scalar) {
    size_t i = 0;
    for (const auto& r : regions) {
        while (i < r.first) emit_scalar(i++);
        out << "    {\n";
        for (size_t j = 0; j < r.used; ++j) {
            const auto& s = r.spans[j];
            if (r.integer) {
                out << "    auto* span" << s.base << " = nwii::runtime::ppc::integer_region::probe<"
                    << s.read << ", " << s.write << ">(cpu, memory, cpu.gpr[" << s.base
                    << "], " << s.lo << ", " << s.hi - s.lo << ");\n";
                continue;
            }
            out << "    auto* span" << s.base << " = memory.region_span<"
                << s.read << ", " << s.write << ">("
                << "nwii::runtime::ppc::effective_address(cpu, " << s.base
                << ", " << s.lo << "), " << s.hi - s.lo << ");\n";
        }
        out << "    if (";
        if (!r.integer) out << "nwii::runtime::ppc::region::enabled(cpu) && ";
        for (size_t j = 0; j < r.used; ++j) out << (j ? " && span" : "span") << r.spans[j].base;
        out << ") {\n";
        for (size_t k = i; k < r.end; ++k) {
            const analyzer::PpcInstruction op{code[k]};
            if (region_math(op)) {
                emit_scalar(k);
                continue;
            }
            const auto span = std::find_if(r.spans.begin(), r.spans.begin() + r.used,
                [&](const auto& s) { return s.base == op.ra(); });
            if (!batch) out << "    ++cpu.instruction_count;\n";
            if (r.integer) {
                out << "    nwii::runtime::ppc::integer_region::transfer<" << op.opcode()
                    << ">(cpu, " << op.rt() << ", span" << op.ra() << " + "
                    << op.simm() - span->lo << ");\n";
                continue;
            }
            out << "    nwii::runtime::ppc::region::transfer<" << op.opcode()
                << ", " << (op.opcode() >= 56 && op.ps_w()) << ">(cpu, "
                << op.rt() << ", span" << op.ra() << " + "
                << region_offset(op) - span->lo << ");\n";
        }
        out << "    } else {\n";
        while (i < r.end) emit_scalar(i++);
        out << "    }\n    }\n";
    }
    while (i < code.size()) emit_scalar(i++);
}
} // namespace nwiiu::recomp
