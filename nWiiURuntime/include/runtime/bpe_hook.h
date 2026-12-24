#pragma once

// nxboot 2026-12-23: native byte-pair (BPE, Gage 1994) expansion loop.
//
// Archive loaders that store data BPE-compressed decode it one output byte at
// a time in guest code: per chunk a pair table (left[256], right[256]) on the
// stack, then for each of `count` input bytes a small stack machine:
//
//     c = next input byte (stream: ptr++, remaining--, pos++)
//     push c; while stack: c = pop; if left[c] == c: *out++ = c
//                                    else push right[c]; push left[c]
//
// On a slow host (Switch: ~50 ns per guest instruction) this is the whole boot
// load. BpeLoop replaces the per-input-byte loop head of such a decoder: it
// expands as many input bytes as the stream's buffer holds (never past the
// stream size, never more than `count`), writes the output and the stream /
// output-pointer fields, and hands the head block back to the guest code,
// which then sees count == 0 (next chunk header), an empty buffer (refill
// call) or the end of the stream (its own EOF path) exactly as before.
//
// Profile row (registers / offsets per build):
//   BpeLoop(ctx=rN,count=rN,stack=rN,left=OFF,right=OFF[,stream=8,out=12,size=4,rem=24,ptr=28,pos=36])
//     ctx    register holding the decoder object: +stream = stream object,
//            +out = output pointer (advanced per byte)
//     count  input bytes left in this chunk
//     stack  the guest stack index register (must be 0 at the hook)
//     left/right  r1 offsets of the two 256-byte pair tables
//     stream fields: +size total bytes, +rem bytes left in the buffer,
//            +ptr buffer cursor, +pos bytes consumed
// Gate: NWIIU_HLE_BPE=1 (default off).

#include "runtime/cpu_context.h"
#include "runtime/memory.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace nwii::runtime::bpe {

struct Params {
    uint32_t ctx = 27, count = 30, stack = 23;
    uint32_t left = 8, right = 264;
    uint32_t stream = 8, out = 12;
    uint32_t size = 4, rem = 24, ptr = 28, pos = 36;
};

struct Outcome {
    bool ok = false;           // false: declined, nothing written
    uint32_t inputs = 0;       // input bytes consumed
    uint32_t outputs = 0;      // bytes written
    uint64_t count = 0;        // guest instructions the guest code would execute (estimate)
    const char* why = "";      // decline reason
};

// Maximum expansion stack depth accepted (deeper input: decline that byte).
constexpr uint32_t kMaxDepth = 1024;

// Expands natively and applies the result (memory + registers count/stack).
// `limit` = instruction budget (at least one input byte always runs).
Outcome run(const Params& p, CPUContext& cpu, GuestMemory& memory, uint32_t hook,
            uint64_t limit);

Params parse(std::string_view spec);  // throws std::runtime_error
bool is_bpe_hook(std::string_view name);
int mode();  // NWIIU_HLE_BPE: 0 off, 1 native

// Reference expansion of one input byte (tests and run()): appends to out.
// Returns false when the stack would exceed kMaxDepth.
bool expand_byte(uint8_t c, const uint8_t* left, const uint8_t* right,
                 std::vector<uint8_t>& out, uint32_t& pushes);

struct Stats {
    uint64_t calls = 0, declined = 0, inputs = 0, outputs = 0;
};
Stats stats();
void reset_stats();

}  // namespace nwii::runtime::bpe
