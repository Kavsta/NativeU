#pragma once
// pmspeed2 NWIIU_SCAN_ASYNC: pure state machine for the fenced scan readback
// ring. The renderer submits the scan-buffer readback with a fence and keeps
// going; completed slots are resolved (encoded + uploaded) in submit order at
// the next scan copy, so the presented frame is one swap late and the CPU only
// blocks when every slot is still in flight.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace nwii::runtime {

// pmbest7: which guest scan-copy sources the GPU sRGB-encode pass (the
// renderer's rgba8 view shader: texelFetch + linear->sRGB, alpha kept) may
// convert straight into the presented RGBA8 texture. Only formats whose host
// texture samples to the same linear values the CPU encode reads back:
// RGB10A2 UNORM (GX2 0x19, upstream word NWIIU_SCAN_DIRECT_RGB10) and
// R11G11B10 unsigned float (GX2 0x816, NWIIU_SCAN_DIRECT_FLOAT; the Color
// Splash TV buffer, whose CPU path was a GPU idle wait + 720p readback + CPU
// encode + window blit every frame). Both words default off.
enum class ScanEncodeKind : uint8_t { none, rgb10a2, r11g11b10f };
constexpr ScanEncodeKind scan_gpu_encode_kind(uint32_t gx2_format) {
    return gx2_format == 0x19u    ? ScanEncodeKind::rgb10a2
           : gx2_format == 0x816u ? ScanEncodeKind::r11g11b10f
                                  : ScanEncodeKind::none;
}
constexpr bool scan_gpu_encode_allowed(ScanEncodeKind kind, bool rgb10_word, bool float_word) {
    return (kind == ScanEncodeKind::rgb10a2 && rgb10_word) ||
           (kind == ScanEncodeKind::r11g11b10f && float_word);
}

// Direct copies need like-for-like UNORM data. An explicitly requested
// linear RGB10A2 or R11G11B10 float scan can use a GPU sRGB conversion pass instead.
// A renderer-owned texture may only be reused by the same kind of writer.
// In particular, a delayed SDL texture upload must not overwrite a GPU copy.
struct DirectScan {
    uint32_t target;
    uint32_t width, height;
    uint32_t scale, upscale;
    bool plain_rgba8, transfer, popup, movie, capture;

    bool encode_linear{};
    // A packed floating-point source needs a real sRGB conversion, never
    // a byte copy. Its implicit alpha is one. Only use the existing texel
    // fetch shader when the source and snapshot have matching extents.
    static constexpr bool encode_packed(uint32_t gx2, bool rgb10, bool r11,
        bool same_extent, bool srgb_encode, bool pending, bool allow10, bool allow11) {
        return same_extent && srgb_encode && !pending &&
            ((allow10 && gx2 == 0x19 && rgb10) ||
             (allow11 && gx2 == 0x816 && r11));
    }
    constexpr bool eligible() const {
        return (target == 1 || target == 4) && width && height &&
               scale == 1 && upscale == 1 &&
               ((plain_rgba8 && !transfer && !encode_linear) ||
                (!plain_rgba8 && transfer && encode_linear)) &&
               !popup && !movie && !capture;
    }
    constexpr bool reuse_gpu(bool owned, uint32_t old_w, uint32_t old_h) const {
        return owned && width == old_w && height == old_h && eligible();
    }
};

inline bool scan_async_enabled(const char* value) {
    return value != nullptr && value[0] != '\0' && value[0] != '0';
}
// tphd-perf: NWIIU_SCAN_ASYNC=2 also takes the plain RGBA8 TV copy (no
// transfer: the readback bytes are the presented bytes) through the ring.
// 0 = off, 1 = sRGB-encoding float TV copies, 2 = both TV paths.
// 3 queues both screens and finishes at this swap. 4 defers a complete
// TV + GamePad pair together, so the CPU can start the next guest frame.
inline int scan_async_level(const char* value) {
    if (!scan_async_enabled(value)) return 0;
    if (value[1] == '\0' && value[0] >= '2' && value[0] <= '4') return value[0] - '0';
    return 1;
}

// A scan fence belongs to one display. Treat the two guest copies as a
// single presentation unit, even when the first fence signals immediately.
// Old slots can retire during acquisition, but this swap's slots must wait
// for the boundary. Any synchronous writer makes the whole swap synchronous.
class ScanPair {
public:
    void submitted(uint32_t target) { targets_ |= target; }
    void synchronize() { synchronous_ = true; }
    bool prior(uint64_t resolved) const { return resolved < boundary_; }
    unsigned finish(uint64_t submitted, size_t pending) {
        const bool pair = !synchronous_ && targets_ == (1u | 4u) &&
                          submitted - boundary_ == 2 && pending >= 2;
        boundary_ = submitted;
        targets_ = 0;
        synchronous_ = false;
        return pair ? 2u : 0u;
    }

private:
    uint64_t boundary_{};
    uint32_t targets_{};
    bool synchronous_{};
};

template <std::size_t N>
class ScanAsyncRing {
    static_assert(N >= 2, "ring needs at least two slots");

public:
    static constexpr std::size_t kSlots = N;

    // Slot for the next submit; nullopt when every slot is in flight (the
    // caller must resolve the oldest one first, blocking if needed).
    std::optional<std::size_t> free_slot() const {
        if (count_ == N) {
            return std::nullopt;
        }
        return (head_ + count_) % N;
    }
    // Marks the slot returned by free_slot() as submitted (sequence number
    // = number of submits so far).
    void submitted() {
        ++count_;
        ++submit_seq_;
    }
    // Oldest in-flight slot (the next one that may be resolved), if any.
    std::optional<std::size_t> oldest() const {
        if (count_ == 0) {
            return std::nullopt;
        }
        return head_;
    }
    // Newest in-flight slot (what a synchronous drain must wait for last).
    std::optional<std::size_t> newest() const {
        if (count_ == 0) {
            return std::nullopt;
        }
        return (head_ + count_ - 1) % N;
    }
    // The oldest slot has been resolved (or dropped).
    void resolved() {
        if (count_ != 0) {
            head_ = (head_ + 1) % N;
            --count_;
            ++resolve_seq_;
        }
    }
    std::size_t in_flight() const { return count_; }
    bool empty() const { return count_ == 0; }
    uint64_t submits() const { return submit_seq_; }
    uint64_t resolves() const { return resolve_seq_; }
    // Frames the displayed image lags behind the newest submit.
    uint64_t lag() const { return submit_seq_ - resolve_seq_; }

private:
    std::size_t head_{};
    std::size_t count_{};
    uint64_t submit_seq_{};
    uint64_t resolve_seq_{};
};

// pmharden: the renderer's policy around the ring, as pure functions over
// callbacks so it can be tested without a GPU.
//
// Both scan targets can use the same raw readback and sRGB encoder.
// Keep DRC synchronous in TV-only modes, where a second queued copy
// could arrive at a different swap. Levels 3 and 4 pair both displays.
constexpr bool scan_async_eligible(int level, uint32_t scan_target,
                                   bool encode_transfer, bool source_rgba8) {
    const bool tv = level > 0 && scan_target == 1;
    const bool drc = (level == 3 || level == 4) && scan_target == 4;
    return (tv || drc) && encode_transfer && !source_rgba8;
}
// Level 2 (tphd-perf): also a TV copy without any transfer from an RGBA8
// source; the slot is resolved as a plain byte copy (scan_async_plain).
constexpr bool scan_async_plain(int level, uint32_t scan_target, bool any_transfer,
                                bool source_rgba8) {
    const bool eligible = (level >= 2 && scan_target == 1) || ((level == 3 || level == 4) && scan_target == 4);
    return eligible && !any_transfer && source_rgba8;
}

// Resolves the oldest in-flight slot: `ready(slot)` (only asked when !wait)
// says whether the GPU finished, `resolve(slot)` consumes it. false = nothing
// resolved (empty ring, or not ready and !wait).
template <std::size_t N, class Ready, class Resolve>
bool scan_async_resolve_oldest(ScanAsyncRing<N>& ring, bool wait, Ready&& ready,
                               Resolve&& resolve) {
    const auto index = ring.oldest();
    if (!index) {
        return false;
    }
    if (!wait && !ready(*index)) {
        return false;
    }
    resolve(*index);
    ring.resolved();
    return true;
}

// When the latest copy sometimes finishes before present and sometimes
// after, draining everything ready alternates skipped and repeated images.
// Hold only the newest submission from this swap. Older copies may still
// become ready after acquisition. A swap with no new copy can show the last
// image, and explicit drains always bypass this presentation policy.
template <std::size_t N, class Ready, class Resolve>
void scan_async_present(ScanAsyncRing<N>& ring, uint64_t& previous_submit,
                        bool defer_latest, Ready&& ready, Resolve&& resolve) {
    const bool hold = defer_latest && ring.submits() != previous_submit;
    previous_submit = ring.submits();
    while (ring.in_flight() > (hold ? 1u : 0u) &&
           scan_async_resolve_oldest(ring, false, ready, resolve)) {
    }
}

// Waits for and resolves every in-flight slot, oldest first (frame dumps,
// shutdown, any synchronous scan writer).
template <std::size_t N, class Ready, class Resolve>
void scan_async_drain(ScanAsyncRing<N>& ring, Ready&& ready, Resolve&& resolve) {
    while (!ring.empty()) {
        scan_async_resolve_oldest(ring, true, ready, resolve);
    }
}

// Slot for the next submit: resolves what the GPU has already finished, and
// blocks on the oldest slot (counting it in `blocked`) only when every slot is
// still in flight. The caller fills the slot and calls ring.submitted().
template <std::size_t N, class Ready, class Resolve>
std::size_t scan_async_acquire(ScanAsyncRing<N>& ring, uint64_t& blocked,
                               Ready&& ready, Resolve&& resolve) {
    while (scan_async_resolve_oldest(ring, false, ready, resolve)) {
    }
    if (!ring.free_slot()) {
        ++blocked;
        scan_async_resolve_oldest(ring, true, ready, resolve);
    }
    return *ring.free_slot();
}

}  // namespace nwii::runtime
