#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

namespace nwii::runtime {

// Multiple guest addresses and layouts can decode to identical vertex streams.
// Share only immutable results. Weak references retain no bytes after the
// last cache or in-flight upload releases them. Each renderer owns its pool.
class Gx2StreamPool {
    using Bytes = std::vector<uint8_t>;
    using Stream = std::shared_ptr<const Bytes>;
    std::array<std::weak_ptr<const Bytes>, 4096> slots_{};

public:
    Stream take(Bytes&& bytes) {
        if (bytes.size() >= 16) {
            // Sampling only selects a candidate. Check every byte, including
            // padding and floating-point bit patterns, before reusing it.
            uint64_t key = bytes.size();
            for (size_t i = 0; i < 8; ++i) {
                uint32_t word;
                std::memcpy(&word, bytes.data() + (bytes.size() - 4) * i / 7, 4);
                key = (key ^ word) * 1099511628211ull;
            }
            auto& slot = slots_[(key ^ (key >> 32)) % slots_.size()];
            if (auto hit = slot.lock(); hit && *hit == bytes) return hit;
            auto fresh = std::make_shared<const Bytes>(std::move(bytes));
            slot = fresh;
            return fresh;
        }
        return std::make_shared<const Bytes>(std::move(bytes));
    }
};

} // namespace nwii::runtime
