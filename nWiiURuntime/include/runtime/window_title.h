#pragma once
// Default window title (NWIIU_WINDOW_TITLE overrides it).
namespace nwii::runtime {
inline const char* window_title_or_default(const char* env) {
    return env != nullptr ? env : "NativeU";
}
}  // namespace nwii::runtime
