#pragma once

#include "runtime/cafe_country.h"
#include "runtime/cafe_sysapp.h"

#include <charconv>
#include <cstdlib>
#include <string_view>

namespace nwii::runtime {

// The SDK indexes the virtual language.txt resource with cafe.language.
// Each record is six bytes, including quotes, comma and newline.
inline constexpr std::string_view kLanguageCodes =
    "\"ja\",\n\"en\",\n\"fr\",\n\"de\",\n\"it\",\n\"es\",\n"
    "\"zh\",\n\"ko\",\n\"nl\",\n\"pt\",\n\"ru\",\n\"zh\",\n";

struct CafeLocale {
    uint32_t region{4};
    uint32_t language{1};
    uint32_t country{49};

    std::string_view language_code() const {
        return kLanguageCodes.substr(language * 6 + 1, 2);
    }
};

inline CafeLocale cafe_locale(uint32_t mask, const char* region,
                              const char* language, const char* country) {
    CafeLocale result;
    // Preserve the previous MP10 metadata preference. The mask describes
    // compatible consoles, not a value to return directly to MCP.
    for (uint32_t candidate : {4u, 2u, 1u, 0x10u, 0x20u, 0x40u}) {
        if (mask & candidate) {
            result.region = candidate;
            break;
        }
    }
    result.region = cafe_system_region_with_override(result.region, region);
    result.country = cafe_country_id(country);
    result.language = result.region == 1 ? 0 : 1;
    if (language) {
        const std::string_view value{language};
        uint32_t id{};
        const auto end = value.data() + value.size();
        const auto [ptr, error] = std::from_chars(value.data(), end, id);
        if (error == std::errc{} && ptr == end && id < kLanguageCodes.size() / 6) {
            result.language = id;
        }
    }
    return result;
}

} // namespace nwii::runtime
