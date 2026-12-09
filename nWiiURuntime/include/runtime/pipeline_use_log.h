#pragma once
// zlists4 (2026-12-09) NWIIU_PIPELINE_USE_LOG=1: log every distinct pipeline the render
// thread actually asks for (a prewarmed / cached hit, or a live build), once, as
//   PIPELINE-USED hash=<16 hex> blend=<8 hex> fmt=<16 hex> raster=<16 hex> mrt=<8 hex> b=<7 x 8 hex>
// = the PipelineKey fields of a shader-list record (pipeline_hash, blend_word, format_pack,
// raster_key, mrt_masks, mrt_blend). A list record whose fields appear here was used by play
// = confirmed by our runtime, independent of how the pipeline got into memory (list prewarm,
// journal, live). Replay / prewarm threads are not counted. Diagnostics only; off by default.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <set>
#include <string>
#include <tuple>

namespace nwii::runtime::pipeuse {

using Key = std::tuple<uint32_t, uint32_t, uint32_t, uint64_t, uint64_t, uint32_t,
                       std::array<uint32_t, 7>>;

inline std::string format_line(const Key& k) {
    char buf[256];
    const uint64_t hash = (static_cast<uint64_t>(std::get<1>(k)) << 32) | std::get<0>(k);
    const auto& b = std::get<6>(k);
    std::snprintf(buf, sizeof buf,
                  "PIPELINE-USED hash=%016llx blend=%08x fmt=%016llx raster=%016llx mrt=%08x "
                  "b=%08x%08x%08x%08x%08x%08x%08x",
                  static_cast<unsigned long long>(hash), std::get<2>(k),
                  static_cast<unsigned long long>(std::get<3>(k)),
                  static_cast<unsigned long long>(std::get<4>(k)), std::get<5>(k), b[0], b[1],
                  b[2], b[3], b[4], b[5], b[6]);
    return buf;
}

inline bool env_enabled(const char* v) { return v != nullptr && v[0] != '\0' && v[0] != '0'; }

class UseLog {
public:
    // true the first time `k` is seen
    bool note(const Key& k) {
        std::lock_guard lock(m_);
        return seen_.insert(k).second;
    }
    size_t size() const {
        std::lock_guard lock(m_);
        return seen_.size();
    }

private:
    mutable std::mutex m_;
    std::set<Key> seen_;
};

inline bool enabled() {
    static const bool on = env_enabled(std::getenv("NWIIU_PIPELINE_USE_LOG"));
    return on;
}

}  // namespace nwii::runtime::pipeuse
