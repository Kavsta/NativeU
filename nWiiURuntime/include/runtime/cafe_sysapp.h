#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace nwii::runtime {

// Region flags are shared with MCP_GetSysProdSettings. A system region
// override is intentionally limited to the three retail regions supported by
// the system title IDs below.
inline uint32_t cafe_system_region_with_override(
    uint32_t current_region, const char* override_value) noexcept {
    if (override_value == nullptr) return current_region;
    const std::string_view value{override_value};
    if (value == "1") return 0x01;
    if (value == "2") return 0x02;
    if (value == "4") return 0x04;
    return current_region;
}

inline uint64_t cafe_system_application_title_id(
    uint32_t application, uint32_t region) noexcept {
    // WUT SYSTEM_APP_ID order; the table stores Japanese retail IDs.
    constexpr std::array<uint64_t, 12> japanese_titles{
        0x0005001010040000, 0x0005001010047000, 0x0005001010048000,
        0x0005001010049000, 0x000500101004A000, 0x000500101004B000,
        0x000500101004C000, 0x000500101004D000, 0x000500101004E000,
        0x000500301001700A, 0x000500101005A000, 0x0005001010062000};
    if (application >= japanese_titles.size()) return 0;

    const uint64_t japanese_title = japanese_titles[application];
    switch (region) {
    case 0x01: return japanese_title;
    case 0x02: return japanese_title + 0x100;
    case 0x04: return japanese_title + 0x200;
    default: return 0;
    }
}

} // namespace nwii::runtime
