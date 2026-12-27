#pragma once
// nxrcpu2 (2026-12-23) NWIIU_NX_UNIFORM_ZERO_RING=1 (default off; Switch SDL_GPU shim). Pure, host-testable.
// hw26 render thread (nxsym on the rcpu r2 elf): nx_gpu_push_uniform_sparse + its memset/memcpy were the largest
// render-thread item at the title (~15 % of render samples). In NWIIU_NX_UNIFORM_SPARSE=1 (zero) mode every push wrote
// each fetch block's zero hole (~24 KiB per stage image) and the zero padding up to the bound size into CPU-uncached
// ring memory. With the zero ring a command buffer's uniform chunks hold zero everywhere except the bytes the CPU wrote
// since the command buffer was last acquired: a push writes only its non-zero parts (head, tail, plain data) and
// records them; acquire (the command buffer's fence has passed, nothing reads the chunk) zeroes the recorded ranges
// again, and a chunk is zeroed once when it is allocated. Every slot a push gets is fresh (the ring cursor only moves
// forward within one use), so the hole and the padding read as zero without being written. Same slot bytes as the
// zero-hole path over the whole bound size (the padding past zero_fill_to was don't-care before; it is zero now).
#include "nx/uniform_hash.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace nwii::nx::zring {

struct Span {
    uint32_t chunk{}, offset{}, len{};
};

// Byte ranges written into the uniform chunks of one command buffer since its last acquire.
class Dirty {
public:
    void note(uint32_t chunk, uint32_t offset, uint32_t len) {
        if (len == 0) return;
        if (!spans_.empty()) {
            Span& b = spans_.back();
            if (b.chunk == chunk && b.offset + b.len == offset) {  // pushes are sequential: extend the last range
                b.len += len;
                return;
            }
        }
        spans_.push_back({chunk, offset, len});
    }
    // zero(chunk, offset, len) for every recorded range of a chunk that still exists (index < chunks: a trim may have
    // released the tail chunks), then forget them. Returns the bytes zeroed.
    template <typename Zero>
    uint64_t clear(size_t chunks, Zero&& zero) {
        uint64_t bytes = 0;
        for (const Span& s : spans_) {
            if (s.chunk >= chunks) continue;
            zero(s.chunk, s.offset, s.len);
            bytes += s.len;
        }
        spans_.clear();
        return bytes;
    }
    size_t size() const { return spans_.size(); }
    bool empty() const { return spans_.empty(); }

private:
    std::vector<Span> spans_;
};

// What one push skipped writing (bytes): the hole and the zero padding.
struct Saved {
    uint32_t hole{}, pad{};
};

// One sparse push into a fresh slot `cpu` at (chunk, at). l = uhash::sparse_layout(...); `end` = first byte after
// head/tail; `zero_to` = where the zero padding stops (shadow::zero_fill_to). zero_ring=false is the old write
// sequence byte for byte (head, hole zeros, tail, padding zeros); zero_ring=true writes head and tail only and records
// them in `dirty`.
inline Saved write_sparse(uint8_t* cpu, uint32_t chunk, uint32_t at, const uhash::SparseLayout& l, const void* head,
                          uint32_t head_bytes, const void* tail, uint32_t end, uint32_t zero_to, bool zero_ring,
                          Dirty* dirty) {
    Saved saved;
    std::memcpy(cpu, head, head_bytes);
    const bool pad = zero_to > end && end >= l.length;
    if (!zero_ring) {
        if (l.zero_to > l.zero_from) std::memset(cpu + l.zero_from, 0, l.zero_to - l.zero_from);
        if (l.tail_len != 0) std::memcpy(cpu + l.tail_at, tail, l.tail_len);
        if (pad) std::memset(cpu + end, 0, zero_to - end);
        return saved;
    }
    dirty->note(chunk, at, head_bytes);
    if (l.tail_len != 0) {
        std::memcpy(cpu + l.tail_at, tail, l.tail_len);
        dirty->note(chunk, at + l.tail_at, l.tail_len);
    }
    saved.hole = l.zero_to - l.zero_from;
    if (pad) saved.pad = zero_to - end;
    return saved;
}

// nxregspan: the non-zero parts of one push into a fresh slot of a zero ring; `pieces` have data / offset / bytes.
template <class Piece>
inline void write_pieces(uint8_t* cpu, uint32_t chunk, uint32_t at, const Piece* pieces, int n, Dirty* dirty) {
    for (int i = 0; i < n; ++i) {
        std::memcpy(cpu + pieces[i].offset, pieces[i].data, pieces[i].bytes);
        dirty->note(chunk, at + pieces[i].offset, pieces[i].bytes);
    }
}
// Content hash of a span push: (offset, length, bytes) of each piece, in a domain of its own.
template <class Piece>
inline uint64_t pieces_hash(const Piece* pieces, int n) {
    uint64_t h = 0x52454753'50414E31ull;
    for (int i = 0; i < n; ++i) {
        const uint32_t where[2] = {pieces[i].offset, pieces[i].bytes};
        h = uhash::hash(where, sizeof where, h);
        h = uhash::hash(pieces[i].data, pieces[i].bytes, h);
    }
    return h;
}
// Verify: the bound `size` bytes of a slot hold `ref` (ref_bytes <= size), zero after it.
inline bool slot_matches(const uint8_t* cpu, const void* ref, uint32_t ref_bytes, uint32_t size) {
    if (ref_bytes > size || std::memcmp(cpu, ref, ref_bytes) != 0) return false;
    for (uint32_t i = ref_bytes; i < size; ++i)
        if (cpu[i] != 0) return false;
    return true;
}

// One plain push (uniform_push): `length` bytes of data, zeros up to `zero_to`.
inline Saved write_plain(uint8_t* cpu, uint32_t chunk, uint32_t at, const void* data, uint32_t length,
                         uint32_t zero_to, bool zero_ring, Dirty* dirty) {
    Saved saved;
    std::memcpy(cpu, data, length);
    if (!zero_ring) {
        if (zero_to > length) std::memset(cpu + length, 0, zero_to - length);
        return saved;
    }
    dirty->note(chunk, at, length);
    if (zero_to > length) saved.pad = zero_to - length;
    return saved;
}

}  // namespace nwii::nx::zring
