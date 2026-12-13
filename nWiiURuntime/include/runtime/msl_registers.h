#pragma once

#include <array>
#include <charconv>
#include <optional>
#include <string>
#include <string_view>

namespace nwii::runtime::msl {

// The translator declares `vec4 R[128]` and zeroes it in a loop; SPIRV-Cross keeps
// that as a 2 KB local array that the Metal compiler does not promote to
// registers. When every use of `R` is a constant index, each referenced
// register becomes its own float4 (zeroed like before); unreferenced
// registers are never read, so the result is the same program. Any other use
// of the identifier `R` (dynamic index, whole-array use) keeps the source.
inline bool msl_ident_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

inline std::optional<std::string> scalarize_register_array(std::string_view source) {
    constexpr std::string_view initialization =
        "    spvUnsafeArray<float4, 128> R;\n"
        "    for (int i = 0; i < 128; i++)\n"
        "    {\n"
        "        R[i] = float4(0.0);\n"
        "    }\n";
    // An existing symbol with this prefix could shadow a replacement.
    if (source.find("guest_r") != std::string_view::npos) return std::nullopt;
    const size_t initialization_at = source.find(initialization);
    if (initialization_at == std::string_view::npos) return std::nullopt;
    if (source.find(initialization, initialization_at + 1) != std::string_view::npos)
        return std::nullopt;  // two register files (helper function): leave it
    // `R` before the declaration (a helper using its own R) also disables it
    const std::string_view head = source.substr(0, initialization_at);
    for (size_t i = 0; i < head.size(); ++i)
        if (head[i] == 'R' && (i == 0 || !msl_ident_char(head[i - 1])) &&
            (i + 1 >= head.size() || !msl_ident_char(head[i + 1])))
            return std::nullopt;
    const std::string_view tail = source.substr(initialization_at + initialization.size());
    std::array<bool, 128> referenced{};
    std::string rewritten;
    rewritten.reserve(tail.size() + tail.size() / 8);
    size_t copied = 0;
    for (size_t i = 0; i < tail.size(); ++i) {
        if (tail[i] != 'R' || (i > 0 && msl_ident_char(tail[i - 1])) ||
            (i + 1 < tail.size() && msl_ident_char(tail[i + 1])))
            continue;
        // a standalone R: only R[<decimal>] is accepted
        if (i + 1 >= tail.size() || tail[i + 1] != '[') return std::nullopt;
        const size_t end = tail.find(']', i + 2);
        if (end == std::string_view::npos) return std::nullopt;
        unsigned index = 0;
        const auto digits = tail.substr(i + 2, end - i - 2);
        const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), index);
        if (digits.empty() || parsed.ec != std::errc{} ||
            parsed.ptr != digits.data() + digits.size() || index >= referenced.size())
            return std::nullopt;
        referenced[index] = true;
        rewritten.append(tail.substr(copied, i - copied));
        rewritten += "guest_r" + std::to_string(index);
        copied = end + 1;
        i = end;
    }
    rewritten.append(tail.substr(copied));
    std::string result(head);
    result.reserve(source.size() + 64);
    for (size_t index = 0; index < referenced.size(); ++index) {
        if (referenced[index])
            result += "    float4 guest_r" + std::to_string(index) + " = float4(0.0);\n";
    }
    result += rewritten;
    return result;
}

} // namespace nwii::runtime::msl
