// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base, base/cpuprof; licence TBD by USER) The thread sampler's file (platform/thread_sampler_switch.cpp,
// "WWHDSAMP1": a text header, then binary records {u32 thread, u32 count, u64 frame[count]}) as text, so that the run
// folder holds it under a name the remote agent serves (.txt): prof.samples stayed on the card in every HW run so far.
//   YEXPPROFT1 <threads>
//   <tag>                       one line per thread, in the sampler's order
//   base <hex>                  the executable's base, as in the binary header
//   <thread> <frame> <frame>..  one line per record; a frame is
//                                 <hex>   an address inside the executable, minus the base
//                                 g<hex>  a guest return address (the binary's bit 63 tag)
//                                 x<hex>  any other value, whole (libraries outside the executable, marker records);
//                                         the two letters are not hex digits, so a plain <hex> is never mistaken
// tools/swhdbase/prof_text.py turns the text back into the binary file (byte for byte) for tools/switch/main_profile.py.
// No allocation beyond one record; portable (host tests: tools/swhdbase/test_prof_text.sh).
#pragma once
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace yexp_prof_text {
constexpr uint32_t kMaxFrames = 64;          // the sampler's kMaxFrames: a record with more is a damaged file
constexpr uint64_t kGuestTag = 1ull << 63;   // the sampler's kGuestTag
constexpr uint64_t kInside = 1ull << 32;     // offsets below this are written relative to the base

// one frame as text (no separator); returns the characters written
inline int frame_text(char* out, size_t size, uint64_t frame, uint64_t base) {
    if (frame & kGuestTag) return snprintf(out, size, "g%" PRIx64, frame & ~kGuestTag);
    if (frame >= base && frame - base < kInside) return snprintf(out, size, "%" PRIx64, frame - base);
    return snprintf(out, size, "x%" PRIx64, frame);
}

// one record as a text line: "<thread> <frame> <frame>..\n"; false when a write failed
inline bool record_line(FILE* out, uint32_t thread, uint32_t count, const uint64_t* frames, uint64_t base) {
    char text[32];
    if (fprintf(out, "%u", unsigned(thread)) < 0) return false;
    for (uint32_t k = 0; k < count; k++) {
        frame_text(text, sizeof text, frames[k], base);
        if (fprintf(out, " %s", text) < 0) return false;
    }
    return fputc('\n', out) != EOF;
}

// (base/p7) in: a WWHDSAMP1 file at its start; out: the text header (YEXPPROFT1, the tags, the base line). *base: the
// executable's base. False when the header is not the sampler's or a write failed.
inline bool header_to_text(FILE* in, FILE* out, uint64_t* base) {
    char line[128];
    if (!fgets(line, sizeof line, in)) return false;
    int n = 0;
    if (sscanf(line, "WWHDSAMP1 %d", &n) != 1 || n < 0 || n > 4096) return false;
    if (fprintf(out, "YEXPPROFT1 %d\n", n) < 0) return false;
    for (int i = 0; i < n; i++) {
        if (!fgets(line, sizeof line, in)) return false;
        if (!strchr(line, '\n')) return false;  // (a tag is at most 15 characters)
        if (fputs(line, out) < 0) return false;
    }
    if (!fgets(line, sizeof line, in)) return false;
    unsigned long long b = 0;
    if (sscanf(line, "base %llx", &b) != 1) return false;
    if (fprintf(out, "base %llx\n", b) < 0) return false;
    *base = b;
    return true;
}

// in: a WWHDSAMP1 file at its start; out: the text. False when the header is not the sampler's, a record is damaged
// (count above kMaxFrames) or a write failed; a record cut off at the end of the file is dropped (the sampler was
// still writing). *records: the records written.
inline bool to_text(FILE* in, FILE* out, uint64_t* records) {
    if (records) *records = 0;
    uint64_t base = 0;
    if (!header_to_text(in, out, &base)) return false;
    for (;;) {
        uint32_t head[2];
        if (fread(head, 4, 2, in) != 2) break;
        if (head[1] > kMaxFrames) return false;
        uint64_t frames[kMaxFrames];
        if (fread(frames, 8, head[1], in) != head[1]) break;
        if (!record_line(out, head[0], head[1], frames, base)) return false;
        if (records) ++*records;
    }
    return fflush(out) == 0;
}

// (base/p7) whole records already in memory (the hitch sampler's chunks: {u32 thread, u32 count, u64 frame[count]}...)
// appended to out as text lines. False when a record is damaged (count above kMaxFrames, or cut off: a chunk holds
// whole records only) or a write failed. *records: the records written (added to).
inline bool chunk_to_text(const uint8_t* data, size_t size, FILE* out, uint64_t base, uint64_t* records) {
    size_t at = 0;
    while (at < size) {
        if (size - at < 8) return false;
        uint32_t thread, count;
        memcpy(&thread, data + at, 4);
        memcpy(&count, data + at + 4, 4);
        if (count > kMaxFrames || size - at - 8 < size_t(count) * 8) return false;
        uint64_t frames[kMaxFrames];
        memcpy(frames, data + at + 8, size_t(count) * 8);
        if (!record_line(out, thread, count, frames, base)) return false;
        if (records) *records += 1;
        at += 8 + size_t(count) * 8;
    }
    return true;
}
}  // namespace yexp_prof_text
