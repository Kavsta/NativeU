#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string_view>
#include <vector>

#include "runtime/key_less.h"
#include "runtime/draw_packet.h"
#include "runtime/gx2_rt_sample.h"

namespace nwii::runtime {

// Surface cache bookkeeping (pmsurf steps 2-4). Pure logic, no GPU types, so
// the state machine, routing decisions and readback sets are unit tested on
// synthetic keys.
//
// Cemu keeps one host texture per guest surface and treats guest RAM as
// stale while the host texture was written by the GPU. A surface is
//   guest_valid  RAM holds the current contents (never rendered / CPU wrote)
//   gpu_valid    the GPU texture holds the current contents (RAM may be stale)
// A draw / clear / GPU copy into a surface sets gpu_valid and clears
// guest_valid; a readback to RAM sets guest_valid again (gpu stays valid).

enum SurfaceRole : uint8_t {
    kRoleColor = 1,
    kRoleDepth = 2,
    kRoleSampled = 4,
};

struct SurfaceState {
    bool guest_valid{true};
    bool gpu_valid{false};
    uint64_t last_render_swap{0};
    uint64_t write_order{0};
    uint8_t roles{0};
    uint64_t signature{0};
    uint32_t array_layers{};  // validated mip-zero 2D array, else 0
};

// Where the next sample of a surface must come from.
enum class SampleSource : uint8_t {
    // GPU texture is current: bind / GPU-copy it, never decode RAM
    gpu,
    // RAM is current and the surface was never uploaded: decode + upload
    upload_guest,
};

class SurfaceCache {
public:
    SurfaceState& touch(const Gx2RtKey& key) { return entries_[key]; }

    const SurfaceState* find(const Gx2RtKey& key) const {
        const auto it = entries_.find(key);
        return it == entries_.end() ? nullptr : &it->second;
    }

    // A draw / clear / GPU copy wrote the surface on the GPU.
    void on_gpu_write(const Gx2RtKey& key, uint64_t swap, uint8_t role,
                      uint32_t array_layers = 0) {
        auto& entry = entries_[key];
        entry.gpu_valid = true;
        entry.guest_valid = false;
        entry.last_render_swap = swap;
        entry.array_layers = array_layers;
        entry.write_order = ++write_order_;
        entry.roles |= role;
    }

    // The same RGBA8 allocation may be rendered through either the UNORM
    // or sRGB view. Only the encoding changes. Ordering within a swap matters.
    std::optional<Gx2RtKey> newer_rgba8_view(Gx2RtKey key) const {
        const auto format = std::get<3>(key);
        if ((format != 0x1A && format != 0x41A) || !std::get<0>(key)) return {};
        auto other = key;
        std::get<3>(other) ^= 0x400u;
        const auto* src = find(other);
        if (!src || !src->gpu_valid) return {};
        const auto* dst = find(key);
        if (dst && dst->write_order >= src->write_order) return {};
        return other;
    }

    // Resolving a format view preserves the content generation. Counting it
    // as a new write would trigger a redundant copy in the reverse direction.
    void on_view_resolve(const Gx2RtKey& dst, const Gx2RtKey& src) {
        const auto& from = entries_.at(src);
        auto& to = entries_[dst];
        to.write_order = from.write_order;
        to.array_layers = from.array_layers;
        to.last_render_swap = from.last_render_swap;
        to.gpu_valid = true;
        to.guest_valid = from.guest_valid;
        to.roles |= kRoleSampled;
    }

    // A deferred clear changes what the next CPU read must see. Leave the
    // GPU generation alone until materialisation so scan copies still see
    // the completed frame. A never-rendered target remains guest-backed.
    void on_pending_clear(const Gx2RtKey& key) {
        const auto it = entries_.find(key);
        if (it != entries_.end() && it->second.gpu_valid) {
            it->second.guest_valid = false;
        }
    }

    // The GPU contents were written back to guest RAM.
    void on_readback(const Gx2RtKey& key) {
        if (const auto it = entries_.find(key); it != entries_.end()) {
            it->second.guest_valid = true;
        }
    }

    // The guest CPU rewrote the memory of the surface: the GPU copy is stale.
    void on_guest_write(const Gx2RtKey& key) {
        if (const auto it = entries_.find(key); it != entries_.end()) {
            it->second.gpu_valid = false;
            it->second.guest_valid = true;
        }
    }

    void erase(const Gx2RtKey& key) { entries_.erase(key); }

    // The GPU entry that currently backs a sample of `wanted`: an exact key
    // match first, otherwise a gpu_valid entry on the same backing image with
    // other logical dimensions. nullopt when RAM must be used.
    std::optional<Gx2RtKey> gpu_source(const Gx2RtKey& wanted) const {
        if (const auto it = entries_.find(wanted);
            it != entries_.end() && it->second.gpu_valid) {
            return wanted;
        }
        // Only entries with the same image address can share the backing;
        // walk that key range (first match in key order, as before). The full
        // walk ran per sampled texture and grew with every texture touched.
        std::optional<Gx2RtKey> found;
        for_each_same_backing(entries_, wanted,
                              [&](const Gx2RtKey& key, const SurfaceState& state) {
                                  if (!state.gpu_valid) return false;
                                  found = key;
                                  return true;
                              });
        return found;
    }

    SampleSource sample_source(const Gx2RtKey& wanted) const {
        return gpu_source(wanted) ? SampleSource::gpu
                                  : SampleSource::upload_guest;
    }

    // The content-signature revalidation of guest textures only makes sense
    // for surfaces whose RAM is the truth.
    bool should_revalidate(const Gx2RtKey& key) const {
        const auto* state = find(key);
        return state == nullptr || !state->gpu_valid;
    }

    size_t size() const { return entries_.size(); }
    // nxdrawpkt slot 2: keys ever added (an epoch: an image with no entry gets one only through an insert) and
    // whether any entry names `image`.
    uint64_t inserts() const { return entries_.inserts(); }
    bool has_image(uint32_t image) const {
        const auto it = entries_.lower_bound(Gx2RtKey{image});
        return it != entries_.end() && it->first[0] == image;
    }
    const std::map<Gx2RtKey, SurfaceState, KeyLess>& entries() const {
        return entries_;
    }

private:
    uint64_t write_order_{};
    drawpkt::CountedMap<std::map<Gx2RtKey, SurfaceState, KeyLess>> entries_;
};

}  // namespace nwii::runtime
