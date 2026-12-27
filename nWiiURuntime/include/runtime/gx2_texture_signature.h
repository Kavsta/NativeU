#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include "runtime/write_gen.h"

namespace nwii::runtime {

// A guest may rewrite a sampled image in place (e.g. video planes), and
// GX2Invalidate often carries no usable range. The GPU texture cache therefore
// validates guest-memory textures against a cheap content signature, at most
// once per swap per texture.

inline constexpr size_t kTextureSignatureMaxSamples = 4096;

// Strided 64-bit FNV-1a over 8-byte words. Integer division can yield
// nearly twice max_samples words. The last word is always mixed again
// if already sampled by the loop. The byte count is
// mixed in so differently sized images do not collide trivially.
// Same signature over any random-access source: word_at(byte_offset) returns
// the 8 bytes at that offset (host-order load), byte_at(offset) one byte.
template <typename WordAt, typename ByteAt>
uint64_t texture_signature_sampled(size_t size, WordAt&& word_at_bytes,
                                   ByteAt&& byte_at,
                                   size_t max_samples = kTextureSignatureMaxSamples) {
    constexpr uint64_t kPrime = 1099511628211ull;
    uint64_t hash = 1469598103934665603ull;
    const auto mix = [&](uint64_t value) { hash = (hash ^ value) * kPrime; };
    mix(size);
    const size_t words = size / 8;
    if (words == 0) {
        for (size_t offset = 0; offset < size; ++offset) {
            mix(byte_at(offset));
        }
        return hash;
    }
    const size_t samples = std::max<size_t>(max_samples, 2);
    const size_t stride = std::max<size_t>(1, words / samples);
    for (size_t index = 0; index < words; index += stride) {
        mix(word_at_bytes(index * 8));
    }
    mix(word_at_bytes((words - 1) * 8));
    // Trailing bytes after the last whole word.
    for (size_t offset = words * 8; offset < size; ++offset) {
        mix(byte_at(offset));
    }
    return hash;
}

inline uint64_t texture_signature(
    std::span<const uint8_t> bytes,
    size_t max_samples = kTextureSignatureMaxSamples) {
    return texture_signature_sampled(
        bytes.size(),
        [&](size_t offset) {
            uint64_t value;
            std::memcpy(&value, bytes.data() + offset, sizeof(value));
            return value;
        },
        [&](size_t offset) -> uint64_t { return bytes[offset]; }, max_samples);
}

// pmspeed3: signature of an image given as chunks. One chunk = the whole image
// contiguous; otherwise chunk k covers guest page k of the image (chunk 0
// starts `lead` bytes into its page, the image start), as visit_bytes yields.
// Equal to texture_signature over the concatenated bytes.
inline uint64_t texture_signature_chunks(size_t size, size_t lead,
                                         const std::vector<const uint8_t*>& chunks) {
    if (chunks.size() == 1) {
        return texture_signature(std::span<const uint8_t>(chunks[0], size));
    }
    const auto byte_at = [&](size_t off) -> uint64_t {
        const size_t abs = off + lead;
        return abs < 0x1000u ? chunks[0][off] : chunks[abs >> 12][abs & 0xFFFu];
    };
    const auto word_at = [&](size_t off) -> uint64_t {
        uint64_t v;
        const size_t abs = off + lead;
        if (abs + 8 <= 0x1000u) {
            std::memcpy(&v, chunks[0] + off, 8);
            return v;
        }
        if (abs >= 0x1000u && (abs & 0xFFFu) <= 0x1000u - 8) {
            std::memcpy(&v, chunks[abs >> 12] + (abs & 0xFFFu), 8);
            return v;
        }
        uint8_t tmp[8];
        for (size_t k = 0; k < 8; ++k) tmp[k] = static_cast<uint8_t>(byte_at(off + k));
        std::memcpy(&v, tmp, 8);
        return v;
    };
    return texture_signature_sampled(size, word_at, byte_at);
}

// Reuse the existing hash only after comparing every word and tail byte it
// samples. This does not rely on GX2 invalidation or incomplete write tracking.
class TextureSampleSignature {
public:
    uint64_t signature(std::span<const uint8_t> bytes, bool* reused = nullptr) {
        const size_t words = bytes.size() / 8;
        const size_t stride = std::max<size_t>(1, words / kTextureSignatureMaxSamples);
        const size_t count = words == 0 ? 0 : (words - 1) / stride + 2;
        uint64_t tail = 0;
        if (bytes.size() % 8 != 0)
            std::memcpy(&tail, bytes.data() + words * 8, bytes.size() % 8);

        bool same = valid_ && size_ == bytes.size() && samples_.size() == count && tail == tail_;
        if (same && words != 0) {
            if (stride == 1) {
                // The last word occurs twice in the hash. Check both copies,
                // including if it changed during the previous sample.
                same = std::memcmp(bytes.data(), samples_.data(), words * 8) == 0 &&
                       samples_[words - 1] == samples_[words];
            } else {
                size_t sample = 0;
                uint64_t difference = 0;
                for (size_t i = 0; i < words; i += stride) {
                    uint64_t value;
                    std::memcpy(&value, bytes.data() + i * 8, 8);
                    difference |= value ^ samples_[sample++];
                }
                uint64_t last;
                std::memcpy(&last, bytes.data() + (words - 1) * 8, 8);
                same = difference == 0 && last == samples_[sample];
            }
        }
        if (reused) *reused = same;
        if (same) return signature_;
        if (samples_.capacity() < count)
            std::vector<uint64_t>(count).swap(samples_);
        else
            samples_.resize(count);
        // Hash exactly what we store. Rereading guest bytes for the hash
        // could pair the saved samples with a different image.
        size_t sample = 0;
        signature_ = texture_signature_sampled(
            bytes.size(),
            [&](size_t offset) {
                uint64_t word;
                std::memcpy(&word, bytes.data() + offset, 8);
                samples_[sample++] = word;
                return word;
            },
            [&](size_t offset) { return reinterpret_cast<const uint8_t*>(&tail)[offset % 8]; });
        tail_ = tail;
        size_ = bytes.size();
        valid_ = true;
        return signature_;
    }
private:
    std::vector<uint64_t> samples_;
    size_t size_{};
    uint64_t signature_{};
    uint64_t tail_{};
    bool valid_{};
};

// Optional render-thread memo. The address only selects a candidate. Every
// use rechecks the original sample set, even after a same-address rewrite.
// At most 128 entries of 8192 words each (8 MiB of sample payload).
class TextureSampleMemo {
    struct Entry {
        uint64_t key{};
        uint64_t used{};
        TextureSampleSignature samples;
    };
    std::array<std::array<Entry, 4>, 32> sets_{};
    uint64_t clock_{};

public:
    struct Stats {
        uint64_t checks{}, reused{}, bytes{};
    };
    Stats contiguous, strided;
    uint64_t evictions{};

    uint64_t signature(uint32_t image, std::span<const uint8_t> bytes) {
        if (bytes.size() < 512) return texture_signature(bytes);
        const uint64_t key = uint64_t(image) << 32 | bytes.size();
        // Guest image addresses are often page-aligned.
        const uint64_t hash = (key ^ (key >> 29)) * 0x9e3779b97f4a7c15ull;
        auto& set = sets_[hash >> 59];
        Entry* entry = &set.front();
        for (auto& candidate : set) {
            if (candidate.key == key) {
                entry = &candidate;
                break;
            }
            if (candidate.used < entry->used) entry = &candidate;
        }
        if (entry->key != key && entry->used) ++evictions;
        entry->key = key;
        entry->used = ++clock_;
        bool reused;
        const auto value = entry->samples.signature(bytes, &reused);
        const size_t words = bytes.size() / 8;
        const size_t stride = std::max<size_t>(1, words / kTextureSignatureMaxSamples);
        auto& stats = stride == 1 ? contiguous : strided;
        ++stats.checks;
        stats.reused += reused;
        stats.bytes += ((words - 1) / stride + 2) * 8 + bytes.size() % 8;
        return value;
    }
};

enum class TextureValidation {
    skip,       // already checked this swap
    first,      // no previous signature; recorded, nothing to refresh
    unchanged,  // content identical to the cached upload
    changed,    // content differs: re-upload / re-capture
};

struct TextureSignatureState {
    uint64_t signature{};
    uint64_t checked_swap{};
    bool valid{};
    // nxgen: image-range write generation the signature was taken at
    bool gen_ok{};
    uint32_t gen{};
};

inline constexpr uint64_t kTextureCheckForced = ~uint64_t{0};

// Pure once-per-swap gate.
inline bool texture_check_due(const TextureSignatureState& state,
                              uint64_t swap) {
    return !state.valid || state.checked_swap != swap;
}

// GX2Invalidate hint: re-validate at the next use regardless of the gate.
inline void texture_signature_invalidate(TextureSignatureState& state) {
    state.checked_swap = kTextureCheckForced;
}

// Computes the signature through `compute` only when a check is due, updates
// `state`, and reports what to do with the cached texture.
template <typename Compute>
TextureValidation validate_texture_signature(TextureSignatureState& state,
                                             uint64_t swap,
                                             Compute&& compute) {
    if (!texture_check_due(state, swap)) {
        return TextureValidation::skip;
    }
    const uint64_t current = compute();
    const bool had = state.valid;
    const bool same = had && state.signature == current;
    state.signature = current;
    state.checked_swap = swap;
    state.valid = true;
    if (!had) {
        return TextureValidation::first;
    }
    return same ? TextureValidation::unchanged : TextureValidation::changed;
}

// nxgen (write_gen.h): validate_texture_signature with the image range's
// write generation `gen` read BEFORE compute(). Same once-per-swap gate. A
// texture whose generation did not move since its last signature is
// unchanged without hashing (fast); verify hashes anyway and counts a
// different signature as a mismatch (then it is reported changed: correct).
template <typename Compute>
TextureValidation validate_texture_signature_gen(TextureSignatureState& state, uint64_t swap,
                                                 uint32_t gen, bool fast, bool verify,
                                                 wgen::KindCounters& counters, Compute&& compute,
                                                 bool* mismatch = nullptr) {
    if (!texture_check_due(state, swap)) {
        return TextureValidation::skip;
    }
    const bool can_reuse = state.valid && state.gen_ok && state.gen == gen;
    if (can_reuse && fast && !verify) {
        state.checked_swap = swap;
        wgen::KindCounters::inc(counters.reuse[wgen::kTexture]);
        return TextureValidation::unchanged;
    }
    const uint64_t current = compute();
    const bool had = state.valid;
    const bool same = had && state.signature == current;
    if (can_reuse) {
        wgen::KindCounters::inc(counters.checked[wgen::kTexture]);
        if (!same) {
            wgen::KindCounters::inc(counters.bad[wgen::kTexture]);
            if (mismatch) *mismatch = true;
        } else if (fast) {
            wgen::KindCounters::inc(counters.reuse[wgen::kTexture]);
        }
    } else {
        wgen::KindCounters::inc(counters.fresh[wgen::kTexture]);
    }
    state.signature = current;
    state.checked_swap = swap;
    state.valid = true;
    state.gen = gen;
    state.gen_ok = true;
    if (!had) {
        return TextureValidation::first;
    }
    return same ? TextureValidation::unchanged : TextureValidation::changed;
}

// textfix2: is a cached upload stale? Off (revalidate false) = never; else
// the once-per-swap gate above, stale only when the content changed since
// the recorded signature (the first check records it).
template <typename Compute>
bool texture_upload_stale(bool revalidate, TextureSignatureState& state,
                          uint64_t swap, Compute&& compute) {
    if (!revalidate) return false;
    return validate_texture_signature(state, swap, compute) ==
           TextureValidation::changed;
}

}  // namespace nwii::runtime
