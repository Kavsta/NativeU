#pragma once
// plantfix (2026-12-26) NWIIU_PIPELINE_KEY_LOG=1 (default off, diagnostics only): which part of the pipeline key
// makes a live pipeline build a new variant. Every pipeline built (prewarm, async, in-line) is recorded per shader
// triple (vs, ps, blend); a LIVE build of a key that was not built before prints one line naming the fields in
// which it differs from the nearest earlier key of the same shaders (fewest differing fields): fmt = host format
// pack of the targets, raster = raster key (rx = xor bits), masks = MRT write masks, mrt = MRT blend words,
// new_shaders = no earlier key of those shaders. HW best37 built 92 live pipelines where best30 built 0, and the
// log only had the shader ids; this names the field, and so the word (RESOLVE_AHEAD / SO_SPEC ...) that moves it.
// Pure logic (no SDL), tests/pipeline_key_log_test.cpp.

#include <array>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace nwii::runtime::pkeylog {

inline bool enabled_from(const char* v) { return v != nullptr && v[0] != '\0' && v[0] != '0'; }

struct Key {
    uint32_t vs{}, ps{}, blend{};
    uint64_t fmt{}, raster{};
    uint32_t masks{};
    std::array<uint32_t, 7> mrt{};
};

// Comma list of the differing fields ("" = equal). Different shaders -> "shaders".
inline std::string diff_fields(const Key& a, const Key& b) {
    if (a.vs != b.vs || a.ps != b.ps || a.blend != b.blend) return "shaders";
    std::string out;
    const auto add = [&](const char* f) {
        if (!out.empty()) out += ',';
        out += f;
    };
    if (a.fmt != b.fmt) add("fmt");
    if (a.raster != b.raster) add("raster");
    if (a.masks != b.masks) add("masks");
    if (a.mrt != b.mrt) add("mrt");
    return out;
}

inline int diff_count(const Key& a, const Key& b) {
    return (a.fmt != b.fmt) + (a.raster != b.raster) + (a.masks != b.masks) + (a.mrt != b.mrt);
}

class Log {
public:
    explicit Log(unsigned line_cap = 2000, unsigned per_shader_cap = 64)
        : line_cap_(line_cap), per_shader_cap_(per_shader_cap) {}

    // Records `key`; returns the line to print for a new live variant ("" otherwise / over the cap).
    std::string note(const Key& key, bool live) {
        auto& list = known_[{key.vs, key.ps, key.blend}];
        const Key* found = nullptr;
        int best = 99;
        for (const Key& k : list) {
            const int d = diff_count(k, key);
            if (d == 0) return {};  // already built: not a new variant
            if (d < best) {
                best = d;
                found = &k;
            }
        }
        Key near_copy{};  // copied: the push_back below may move the list
        if (found) near_copy = *found;
        const Key* nearest = found ? &near_copy : nullptr;
        std::string diff = nearest ? diff_fields(*nearest, key) : "new_shaders";
        uint64_t rx = nearest ? (nearest->raster ^ key.raster) : 0;
        uint64_t fx = nearest ? (nearest->fmt ^ key.fmt) : 0;
        if (list.size() < per_shader_cap_) list.push_back(key);
        if (!live) return {};
        ++live_;
        if (!nearest) {
            ++new_shaders_;
        } else {
            if (nearest->fmt != key.fmt) ++fmt_;
            if (nearest->raster != key.raster) ++raster_;
            if (nearest->masks != key.masks) ++masks_;
            if (nearest->mrt != key.mrt) ++mrt_;
        }
        if (lines_ >= line_cap_) return {};
        ++lines_;
        char buf[320];
        std::snprintf(buf, sizeof buf,
                      "PIPELINE-KEY live vs=%08x ps=%08x blend=%08x fmt=%016llx raster=%016llx masks=%08x "
                      "mrt0=%08x diff=%s rx=%016llx fx=%016llx",
                      key.vs, key.ps, key.blend, static_cast<unsigned long long>(key.fmt),
                      static_cast<unsigned long long>(key.raster), key.masks, key.mrt[0], diff.c_str(),
                      static_cast<unsigned long long>(rx), static_cast<unsigned long long>(fx));
        return buf;
    }

    std::string summary() const {
        char buf[200];
        std::snprintf(buf, sizeof buf,
                      "PIPELINE-KEY-SUM live=%llu new_shaders=%llu fmt=%llu raster=%llu masks=%llu mrt=%llu",
                      static_cast<unsigned long long>(live_), static_cast<unsigned long long>(new_shaders_),
                      static_cast<unsigned long long>(fmt_), static_cast<unsigned long long>(raster_),
                      static_cast<unsigned long long>(masks_), static_cast<unsigned long long>(mrt_));
        return buf;
    }
    uint64_t live() const { return live_; }

private:
    unsigned line_cap_, per_shader_cap_;
    unsigned lines_{0};
    uint64_t live_{0}, new_shaders_{0}, fmt_{0}, raster_{0}, masks_{0}, mrt_{0};
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, std::vector<Key>> known_;
};

}  // namespace nwii::runtime::pkeylog
