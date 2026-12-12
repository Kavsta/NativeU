#pragma once

#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace nwii::runtime {

// Linear R8, sampled as (1,1,1,R). The same guest storage can hold a
// different set of glyphs after a menu transition. Compare the source
// bytes once per frame, before the first draw, and expand only on change.
class Gx2TextMask {
public:
    static bool supports(uint32_t format, uint32_t mode, uint32_t components) {
        return format == 1 && mode == 1 && components == 0x05050500u;
    }

    bool checked(uint64_t frame) const {
        return !source_.empty() && frame_ == frame;
    }

    bool matches(std::span<const uint8_t> bytes) const {
        return !bytes.empty() && bytes.size() == source_.size() &&
               std::memcmp(bytes.data(), source_.data(), bytes.size()) == 0;
    }

    void remember(uint64_t frame, std::span<const uint8_t> bytes) {
        source_.assign(bytes.begin(), bytes.end());
        frame_ = frame;
    }

    void reuse(uint64_t frame) { frame_ = frame; }

    static std::vector<uint8_t> expand(std::span<const uint8_t> bytes,
                                       uint32_t width, uint32_t height,
                                       uint32_t pitch) {
        if (!width || !height || pitch < width ||
            uint64_t{height - 1} * pitch + width > bytes.size()) {
            return {};
        }
        std::vector<uint8_t> rgba(size_t{width} * height * 4, 255);
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                rgba[(size_t{y} * width + x) * 4 + 3] = bytes[size_t{y} * pitch + x];
            }
        }
        return rgba;
    }

private:
    uint64_t frame_{};
    std::vector<uint8_t> source_;
};

} // namespace nwii::runtime
