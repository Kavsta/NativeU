#pragma once

#include <charconv>
#include <cstdint>
#include <string_view>

namespace nwii::runtime {

// A console country ID is independent of the game's region bit mask.
// Default to a US console alongside the existing English language default.
inline uint32_t cafe_country_id(const char* setting) {
    constexpr uint32_t default_country = 49;
    if (setting == nullptr) return default_country;
    const std::string_view value(setting);
    uint32_t id = 0;
    const auto end = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, id);
    if (result.ec != std::errc{} || result.ptr != end || id == 0 || id > 255)
        return default_country;
    return id;
}

}  // namespace nwii::runtime
