#pragma once

#include "runtime/latte_shader.h"

#include <string>
#include <string_view>

namespace nwii::runtime {

// Recreate only the current translator's std140 layout and final comparison.
// A changed layout or an existing test must fall back to ordinary warmup.
inline std::string mp10_cutout_source(const std::string& source, uint32_t compare) {
    constexpr std::string_view tail = "uvec4 texture_map[8]; };\n";
    const auto at = source.find(tail);
    if (at == std::string::npos || !source.ends_with("}\n") ||
        source.find("alphaRef") != std::string::npos ||
        (compare != 4 && compare != 6 && compare != 7) ||
        (source.find("outColor0 =") == std::string::npos) != (compare == 7)) return {};
    std::string result = source;
    result.insert(result.size() - 2, latte_alpha_discard(compare));
    result.insert(at + tail.size() - 3, "vec4 alphaRef; ");
    return result;
}

} // namespace nwii::runtime
