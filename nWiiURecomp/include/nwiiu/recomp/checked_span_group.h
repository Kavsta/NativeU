#pragma once

// Independent C++20 proposal for guarded guest-memory span planning.
// This file deliberately models only generic instruction metadata and guest
// address ranges. It contains no title data and exposes no host pointer.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <vector>
#include <utility>

namespace nwiiu::recomp::checked_span_group {

inline constexpr std::uint64_t guest_address_space_size = std::uint64_t{1} << 32;
inline constexpr std::size_t guest_register_count = 32;

struct Access {
    std::uint8_t base_register{};
    std::int32_t displacement{};
    std::uint32_t width{};
    bool reads{};
    bool writes{};
    // Set for a load or other operation that changes a guest register. The
    // group planner rejects writes to any base register used in the group.
    std::optional<std::uint8_t> writes_register;
};

struct SpanRequirement {
    std::uint8_t base_register{};
    std::int64_t low_offset{};
    std::int64_t high_offset{}; // exclusive
    bool reads{};
    bool writes{};
};

struct Limits {
    std::size_t maximum_base_registers{4};
    std::uint64_t maximum_span_bytes{4096};
    std::size_t minimum_checks_saved{1};
};

class GroupPlan {
    friend std::optional<GroupPlan> form_group(std::span<const Access>, Limits);
    GroupPlan(std::span<const Access> ops, std::vector<SpanRequirement> guards)
        : operations(ops.begin(), ops.end()), spans(std::move(guards)) {}
public:
    // Only form_group may construct a plan. Guards and operations stay paired.
    const std::vector<Access> operations;
    const std::vector<SpanRequirement> spans;
};

inline std::optional<GroupPlan> form_group(std::span<const Access> candidates,
                                           Limits limits = {}) {
    if (candidates.empty() || limits.maximum_base_registers == 0 ||
        limits.maximum_span_bytes == 0) {
        return std::nullopt;
    }

    std::vector<SpanRequirement> spans;
    std::vector<bool> used_base(guest_register_count, false);

    for (const auto& access : candidates) {
        if (access.base_register >= guest_register_count || access.width == 0 ||
            (!access.reads && !access.writes)) {
            return std::nullopt;
        }
        if (access.writes_register && *access.writes_register >= guest_register_count) {
            return std::nullopt;
        }

        const auto low = static_cast<std::int64_t>(access.displacement);
        const auto high = low + static_cast<std::int64_t>(access.width);
        auto span = std::find_if(spans.begin(), spans.end(), [&](const auto& item) {
            return item.base_register == access.base_register;
        });

        if (span == spans.end()) {
            if (spans.size() >= limits.maximum_base_registers) return std::nullopt;
            spans.push_back({access.base_register, low, high,
                                  access.reads, access.writes});
            used_base[access.base_register] = true;
            span = std::prev(spans.end());
        } else {
            span->low_offset = std::min(span->low_offset, low);
            span->high_offset = std::max(span->high_offset, high);
            span->reads = span->reads || access.reads;
            span->writes = span->writes || access.writes;
        }

        const auto span_bytes = static_cast<std::uint64_t>(span->high_offset - span->low_offset);
        if (span_bytes == 0 || span_bytes > limits.maximum_span_bytes) return std::nullopt;
    }

    // A preflighted base must keep the same value for every transfer in this
    // group. A caller must split before any operation that writes one of them.
    for (const auto& access : candidates) {
        if (access.writes_register && used_base[*access.writes_register]) {
            return std::nullopt;
        }
    }

    // Scalar execution would check once per operation; the group checks once
    // per distinct base. Require a minimum reduction to amortize the guard.
    if (candidates.size() < spans.size() ||
        candidates.size() - spans.size() < limits.minimum_checks_saved) {
        return std::nullopt;
    }
    return GroupPlan(candidates, std::move(spans));
}

struct CheckedRange {
    std::uint32_t start{};
    std::uint64_t end_exclusive{};

    [[nodiscard]] std::uint64_t size() const noexcept {
        return end_exclusive - start;
    }
};

// PermissionCheck(start, length, reads, writes) must validate the complete
// range, including mapping, access rights, tracing/watch state, and any
// runtime-specific restrictions. It must not return an unchecked pointer.
template<class PermissionCheck>
std::optional<std::vector<CheckedRange>> check_group(
    const GroupPlan& plan,
    std::span<const std::uint32_t> register_values,
    std::uint32_t page_size,
    PermissionCheck&& permission_check) {
    if (page_size == 0 || plan.operations.empty() || plan.spans.empty()) {
        return std::nullopt;
    }

    std::vector<CheckedRange> checked;
    checked.reserve(plan.spans.size());
    for (const auto& requirement : plan.spans) {
        if (requirement.base_register >= register_values.size() ||
            requirement.high_offset <= requirement.low_offset) {
            return std::nullopt;
        }

        const auto base = static_cast<std::int64_t>(register_values[requirement.base_register]);
        const auto start = base + requirement.low_offset;
        const auto end = base + requirement.high_offset;
        if (start < 0 || end <= start ||
            end > static_cast<std::int64_t>(guest_address_space_size)) {
            return std::nullopt;
        }

        const auto start_u = static_cast<std::uint64_t>(start);
        const auto end_u = static_cast<std::uint64_t>(end);
        if (start_u / page_size != (end_u - 1) / page_size) return std::nullopt;

        const auto range = CheckedRange{static_cast<std::uint32_t>(start_u), end_u};
        if (!permission_check(range.start, range.size(),
                              requirement.reads, requirement.writes)) {
            return std::nullopt;
        }
        checked.push_back(range);
    }
    return checked;
}

} // namespace nwiiu::recomp::checked_span_group
