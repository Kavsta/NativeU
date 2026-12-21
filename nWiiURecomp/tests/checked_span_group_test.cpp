#include "nwiiu/recomp/checked_span_group.h"

// All register values and page numbers below are synthetic fixture data.

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <map>
#include <span>
#include <string_view>
#include <vector>

namespace checked_span_group = nwiiu::recomp::checked_span_group;

namespace {

using checked_span_group::Access;
using checked_span_group::CheckedRange;
using checked_span_group::Limits;

void require(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "failed: " << message << '\n';
        std::exit(1);
    }
}

struct Permission {
    bool readable{};
    bool writable{};
};

struct SyntheticMemory {
    std::uint32_t page_size{4096};
    std::map<std::uint64_t, Permission> pages;

    bool allows(std::uint32_t start, std::uint64_t length,
                bool reads, bool writes) const {
        if (length == 0) return false;
        const auto first = static_cast<std::uint64_t>(start) / page_size;
        const auto last = (static_cast<std::uint64_t>(start) + length - 1) / page_size;
        for (auto page = first; page <= last; ++page) {
            const auto it = pages.find(page);
            if (it == pages.end() || (reads && !it->second.readable) ||
                (writes && !it->second.writable)) {
                return false;
            }
        }
        return true;
    }
};

std::vector<Access> mixed_base_accesses() {
    return {
        {2, 0, 4, true, false, std::uint8_t{5}},
        {2, 8, 4, true, false, std::uint8_t{6}},
        {9, -4, 2, false, true, std::nullopt},
        {9, 4, 2, false, true, std::nullopt},
    };
}

void groups_keep_order_and_merge_per_base() {
    const auto accesses = mixed_base_accesses();
    const auto plan = checked_span_group::form_group(accesses, Limits{4, 64, 2});
    require(plan.has_value(), "eligible mixed-base group is formed");
    require(plan->operations.size() == 4, "all operations are retained");
    require(plan->spans.size() == 2, "one span is formed per base register");
    require(plan->operations[0].base_register == 2 &&
            plan->operations[1].base_register == 2 &&
            plan->operations[2].base_register == 9 &&
            plan->operations[3].base_register == 9,
            "operation order is unchanged");
    require(plan->spans[0].base_register == 2 && plan->spans[0].low_offset == 0 &&
            plan->spans[0].high_offset == 12 && plan->spans[0].reads &&
            !plan->spans[0].writes, "first span merges read range and rights");
    require(plan->spans[1].base_register == 9 && plan->spans[1].low_offset == -4 &&
            plan->spans[1].high_offset == 6 && !plan->spans[1].reads &&
            plan->spans[1].writes, "second span merges write range and rights");
}

void runtime_checks_each_same_page_span() {
    const auto accesses = mixed_base_accesses();
    const auto plan = checked_span_group::form_group(accesses, Limits{4, 64, 2});
    require(plan.has_value(), "fixture plan exists");

    std::array<std::uint32_t, 32> registers{};
    registers[2] = 0x1040;
    registers[9] = 0x3040;
    SyntheticMemory memory;
    memory.pages[1] = {true, false};
    memory.pages[3] = {true, true};

    auto checked = checked_span_group::check_group(
        *plan, registers, memory.page_size,
        [&](std::uint32_t start, std::uint64_t size, bool reads, bool writes) {
            return memory.allows(start, size, reads, writes);
        });
    require(checked.has_value() && checked->size() == 2,
            "both checked spans pass mapping and permission checks");
    require((*checked)[0].start == 0x1040 && (*checked)[0].size() == 12,
            "read span uses its full conservative range");
    require((*checked)[1].start == 0x303c && (*checked)[1].size() == 10,
            "negative displacement is checked without unsigned wrap");
}

void overlapping_bases_remain_independent_preflight_spans() {
    const auto accesses = mixed_base_accesses();
    const auto plan = checked_span_group::form_group(accesses, Limits{4, 64, 2});
    require(plan.has_value(), "fixture plan exists");

    std::array<std::uint32_t, 32> registers{};
    registers[2] = 0x1040;
    registers[9] = 0x1044; // The two synthetic ranges overlap.
    SyntheticMemory memory;
    memory.pages[1] = {true, true};
    const auto checked = checked_span_group::check_group(
        *plan, registers, memory.page_size,
        [&](std::uint32_t start, std::uint64_t size, bool reads, bool writes) {
            return memory.allows(start, size, reads, writes);
        });
    require(checked.has_value() && checked->size() == 2,
            "overlapping base ranges are both preflighted");
    require((*checked)[0].start == 0x1040 && (*checked)[1].start == 0x1040,
            "overlap does not merge or reorder base spans");
}

void unsafe_or_unprofitable_groups_are_rejected() {
    auto writes_base = mixed_base_accesses();
    writes_base[1].writes_register = std::uint8_t{2};
    require(!checked_span_group::form_group(writes_base, Limits{4, 64, 1}),
            "writes to a preflighted base reject the group");

    const std::array<Access, 2> distinct_bases{{
        {1, 0, 4, true, false, std::uint8_t{7}},
        {2, 0, 4, true, false, std::uint8_t{8}},
    }};
    require(!checked_span_group::form_group(distinct_bases, Limits{4, 64, 1}),
            "one operation per base does not save a check");

    const std::array<Access, 2> too_wide{{
        {1, 0, 4, true, false, std::uint8_t{7}},
        {1, 128, 4, true, false, std::uint8_t{8}},
    }};
    require(!checked_span_group::form_group(too_wide, Limits{4, 64, 1}),
            "oversized aggregate spans are rejected");
}

void crossing_unmapped_and_wrapped_spans_fail_closed() {
    const auto accesses = mixed_base_accesses();
    const auto plan = checked_span_group::form_group(accesses, Limits{4, 64, 2});
    require(plan.has_value(), "fixture plan exists");

    std::array<std::uint32_t, 32> registers{};
    registers[2] = 0x1ffc;
    registers[9] = 0x3040;
    SyntheticMemory memory;
    memory.pages[1] = {true, true};
    memory.pages[2] = {true, true};
    memory.pages[3] = {true, true};
    const auto callback = [&](std::uint32_t start, std::uint64_t size,
                              bool reads, bool writes) {
        return memory.allows(start, size, reads, writes);
    };

    require(!checked_span_group::check_group(*plan, registers, memory.page_size, callback),
            "a merged span crossing a page boundary is rejected");

    registers[2] = 0xfffffff8;
    require(!checked_span_group::check_group(*plan, registers, memory.page_size, callback),
            "an address range wrapping past the guest address space is rejected");

    registers[2] = 0x1040;
    memory.pages[1] = {false, false};
    require(!checked_span_group::check_group(*plan, registers, memory.page_size, callback),
            "missing permissions reject the full group before execution");

    memory.pages.erase(1);
    require(!checked_span_group::check_group(*plan, registers, memory.page_size, callback),
            "an unmapped page rejects the full group before execution");
}

void upper_boundary_and_denied_later_base() {
    auto ops = mixed_base_accesses();
    const auto plan = checked_span_group::form_group(ops);
    require(plan.has_value(), "fixture planned");
    std::array<std::uint32_t, 32> regs{};
    regs[2] = 0xfffffff4;
    regs[9] = 4096 + 4;
    auto yes = [](auto, auto, bool, bool) { return true; };
    auto ranges = checked_span_group::check_group(*plan, regs, 4096, yes);
    require(ranges && ranges->at(0).end_exclusive == (1ULL << 32), "exact upper limit");
    require(!checked_span_group::check_group(*plan, regs, 4096,
        [](auto,auto,bool,bool write) { return !write; }), "denied second span");
    require(!checked_span_group::check_group(*plan, regs, 0, yes), "zero page");
    regs[9] = 2;
    require(!checked_span_group::check_group(*plan, regs, 4096, yes), "negative start");
    ops[0].base_register = 32;
    require(!checked_span_group::form_group(ops), "out of range base");
}

} // namespace

int main() {
    upper_boundary_and_denied_later_base();
    groups_keep_order_and_merge_per_base();
    runtime_checks_each_same_page_span();
    overlapping_bases_remain_independent_preflight_spans();
    unsafe_or_unprofitable_groups_are_rejected();
    crossing_unmapped_and_wrapped_spans_fail_closed();
    std::cout << "synthetic checked-span group proposal: ok\n";
}
