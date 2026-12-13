#pragma once

#include "runtime/gx2_vertex_window.h"
#include "runtime/gx2_stream_pool.h"

#include <cstdlib>

#include <array>
#include <cstdint>
#include <cstring>
#include <exception>
#include <list>
#include <map>
#include <unordered_map>
#include <memory>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

namespace nwii::runtime {

// Big-endian view of a bulk guest-memory read, adapted from SplashComp's
// drawprep::BulkView. Addresses stay in guest coordinates.
struct Gx2BulkView {
    std::span<const uint8_t> bytes;
    uint32_t address{};

    explicit operator bool() const { return !bytes.empty(); }
    uint8_t read8(uint32_t a, uint32_t) const { return bytes[a - address]; }
    uint16_t read16(uint32_t a, uint32_t) const {
        const auto* p = bytes.data() + (a - address);
        return static_cast<uint16_t>((uint32_t{p[0]} << 8) | p[1]);
    }
    uint32_t read32(uint32_t a, uint32_t) const {
        const auto* p = bytes.data() + (a - address);
        return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) |
               (uint32_t{p[2]} << 8) | p[3];
    }
};

template <class Memory>
Gx2BulkView read_gx2_bulk(const Memory& memory, uint32_t address,
                         uint64_t size, std::vector<uint8_t>& scratch) {
    constexpr size_t max_read = 4u << 20;
    if (size == 0 || size > max_read || uint64_t{address} + size > (uint64_t{1} << 32)) {
        return {};
    }
    try {
        if constexpr (requires { memory.contiguous_read(address, uint32_t{}); }) {
            const auto view = memory.contiguous_read(address, static_cast<uint32_t>(size));
            if (!view.empty()) return {view, address};
        }
        scratch.resize(static_cast<size_t>(size));
        memory.read_bytes(address, scratch, 0);
    } catch (const std::exception&) {
        // Preserve the scalar path for partially mapped or unusual layouts.
        return {};
    }
    return {scratch, address};
}

class Gx2VertexCache {
    // Hash only the lookup key. Every hit still checks the guest bytes
    // before a decoded stream can be reused, including same-frame rewrites.
    using BufferKey = uint64_t;

public:
    using Layout = std::tuple<uint32_t, uint32_t, uint32_t, uint32_t,
                              uint32_t, bool, uint32_t, uint32_t>;
    using Decoded = std::shared_ptr<const std::vector<uint8_t>>;

    struct Stats {
        uint64_t reads{}, read_bytes{}, hits{}, misses{}, changed{}, decoded_bytes_reused{};
    };

private:
    struct Buffer {
        std::vector<uint8_t> raw;
        std::map<Layout, Decoded> layouts;
        size_t decoded_bytes{};
        std::list<BufferKey>::iterator lru;
    };
    struct Slot {
        bool prepared{};
        Gx2BulkView view{};
        Buffer* cached{};
    };

public:
    void begin_draw() {
        slots_.fill({});
        while (bytes_ > (64u << 20) || buffers_.size() > 4096) {
            const auto buffer = buffers_.find(lru_.front());
            bytes_ -= buffer->second.raw.size() + buffer->second.decoded_bytes;
            buffers_.erase(buffer);
            lru_.pop_front();
        }
    }

    template <class Memory>
    Gx2BulkView prepare(const Memory& memory, size_t slot, uint32_t address,
                        uint32_t size, bool cache, Gx2VertexWindow window = {}) {
        auto& current = slots_[slot];
        if (current.prepared) {
            return current.view;
        }
        current.prepared = true;
        auto& scratch = scratch_[slot];
        const auto fresh = read_gx2_bulk(memory, address, size, scratch);
        if (!fresh) {
            return {};
        }
        ++stats_.reads;
        stats_.read_bytes += size;
        if (!cache) {
            current.view = fresh;
            return current.view;
        }
        const auto update_raw = [&](Buffer& buffer) {
            if (fresh.bytes.data() == scratch.data()) buffer.raw.swap(scratch);
            else buffer.raw.assign(fresh.bytes.begin(), fresh.bytes.end());
        };
        const BufferKey key = (uint64_t{address} << 32) | size;
        auto [entry, inserted] = buffers_.try_emplace(key);
        auto& buffer = entry->second;
        if (inserted) {
            try {
                buffer.lru = lru_.insert(lru_.end(), key);
            } catch (...) {
                buffers_.erase(entry);
                throw;
            }
            update_raw(buffer);
            bytes_ += size;
        } else {
            lru_.splice(lru_.end(), lru_, buffer.lru);
            // Verify once per draw, even within the same swap. Guest writes
            // to a recycled attribute address can occur between draws.
            // The decoded streams describe a single complete snapshot. A
            // draw may only rely on records checked for that draw. On a
            // mismatch refresh the whole snapshot and invalidate all layouts.
            if (window.begin >= window.end || window.end > size) window = {0, size};
            if (std::memcmp(buffer.raw.data() + window.begin, fresh.bytes.data() + window.begin,
                            window.end - window.begin) != 0) {
                ++stats_.changed;
                update_raw(buffer);
                buffer.layouts.clear();
                bytes_ -= buffer.decoded_bytes;
                buffer.decoded_bytes = 0;
            }
        }
        current.cached = &buffer;
        current.view = {buffer.raw, address};
        return current.view;
    }

    Decoded find(size_t slot, const Layout& layout) {
        const auto* buffer = slots_[slot].cached;
        if (buffer == nullptr) {
            return {};
        }
        const auto hit = buffer->layouts.find(layout);
        if (hit == buffer->layouts.end()) {
            ++stats_.misses;
            return {};
        }
        ++stats_.hits;
        stats_.decoded_bytes_reused += hit->second->size();
        return hit->second;
    }

    Decoded remember(size_t slot, const Layout& layout, std::vector<uint8_t>& data) {
        auto* buffer = slots_[slot].cached;
        if (buffer == nullptr || data.empty() || data.size() > (2u << 20)) {
            return {};
        }
        const auto decoded = pool_ ? pool_->take(std::move(data))
            : std::make_shared<const std::vector<uint8_t>>(std::move(data));
        const auto [entry, inserted] = buffer->layouts.emplace(layout, decoded);
        if (inserted) {
            bytes_ += decoded->size();
            buffer->decoded_bytes += decoded->size();
        }
        return entry->second;
    }

    const Stats& stats() const { return stats_; }

private:
    std::array<Slot, 16> slots_{};
    std::array<std::vector<uint8_t>, 16> scratch_;
    std::list<BufferKey> lru_;
    struct BufferHash {
        size_t operator()(BufferKey key) const noexcept {
            // Mix both the aligned address and length on power-of-two tables.
            key ^= key >> 31;
            key *= 0x9e3779b97f4a7c15ULL;
            return static_cast<size_t>(key ^ (key >> 32));
        }
    };
    // Rehashing preserves references to live nodes used by the current draw.
    std::unordered_map<BufferKey, Buffer, BufferHash> buffers_;
    size_t bytes_{};
    Stats stats_{};
    std::unique_ptr<Gx2StreamPool> pool_{[] {
        const auto* value = std::getenv("NWIIU_VTX_INTERN");
        return value && *value && *value != '0' ? std::make_unique<Gx2StreamPool>() : nullptr;
    }()};
};

}  // namespace nwii::runtime
