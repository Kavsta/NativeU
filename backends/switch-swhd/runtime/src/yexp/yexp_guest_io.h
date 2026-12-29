// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (pmcs-hwfix, licence TBD by USER) File reads and writes of guest memory through a host bounce buffer.
//
// Why (PMCS HW e72419e0, 2026-12-28: data abort, translation fault L3, GX2 render thread reading a uniform block):
// on the console, a file read is an IPC with a receive buffer (fsFileRead, map-alias "B" buffer). While the request is
// in flight the kernel takes every whole page of that buffer out of the process's user mappings (Horizon's
// SetupForIpcClient: KernelReadWrite | NotMapped; a send buffer becomes read-only). When the buffer is guest memory,
// any other thread that touches those pages during the read faults: here the render thread, still drawing the title
// screen from memory the game had already handed to the next scene's file load. The Wii U (DMA) and Ryujinx (no
// unmapping) never show it. Reads and writes of guest memory therefore go through host memory that only the
// calling thread touches, in chunks; the guest pages stay mapped the whole time. Cost: one memcpy per chunk
// (~0.2 ms per MiB on the A57) against ~10-20 ms per MiB of SD card.
//
// Word: YEXP_IO_BOUNCE = 0 (off: the old direct read) | 1 or unset (on, 1024 KiB chunks; on by default on the
// Switch only) | <n> (on, n KiB chunks, 64..8192). Platform-neutral parts here, unit-tested on the host
// (runtime/tools/yexp_guest_io_test.cpp); the per-thread buffer is in yexp_guest_io.cpp.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace yexp::guest_io {

constexpr size_t kDefaultChunk = size_t{1} << 20;
constexpr size_t kMinChunk = size_t{64} << 10;
constexpr size_t kMaxChunk = size_t{8} << 20;

// chunk bytes for the word's value (0: off). `dflt_on`: the platform default when the word is unset or empty.
inline size_t parse_chunk(const char* word, bool dflt_on) {
    if (word == nullptr || *word == '\0') return dflt_on ? kDefaultChunk : 0;
    uint64_t v = 0;
    for (const char* p = word; *p; ++p) {
        if (*p < '0' || *p > '9' || v > 1000000) return dflt_on ? kDefaultChunk : 0;  // junk: the platform default
        v = v * 10 + uint64_t(*p - '0');
    }
    if (v == 0) return 0;
    if (v == 1) return kDefaultChunk;
    const uint64_t bytes = v << 10;
    if (bytes < kMinChunk) return kMinChunk;
    if (bytes > kMaxChunk) return kMaxChunk;
    return size_t(bytes);
}

// `bytes` into dst through `bounce` (`chunk` bytes, > 0). read(offset_in_request, buffer, n) gives the bytes read (n,
// or fewer only at the end of the file) or < 0 on an error. Returns the bytes copied into dst (a short count: end of
// file), or -1 on an error (a reader error, or a reader that claims more than it was asked for); *got (optional)
// then holds the bytes copied before it. dst is written only by memcpy from the bounce buffer, never handed to `read`.
template <typename Read>
int64_t read_bounced(Read&& read, uint8_t* dst, uint64_t bytes, uint8_t* bounce, size_t chunk, uint64_t* got = nullptr) {
    uint64_t done = 0;
    int64_t result = 0;
    while (done < bytes) {
        const size_t want = size_t(bytes - done < chunk ? bytes - done : chunk);
        const int64_t n = read(done, bounce, want);
        if (n < 0 || n > int64_t(want)) {
            result = -1;
            break;
        }
        if (n) memcpy(dst + done, bounce, size_t(n));
        done += uint64_t(n);
        if (size_t(n) < want) break;  // end of file
    }
    if (got) *got = done;
    return result < 0 ? result : int64_t(done);
}

// `bytes` from src through `bounce`: write(offset_in_request, buffer, n) gives the bytes written (< n: stop) or < 0.
// Returns the bytes written, or -1 on an error (*got: the bytes written before it).
template <typename Write>
int64_t write_bounced(Write&& write, const uint8_t* src, uint64_t bytes, uint8_t* bounce, size_t chunk,
                      uint64_t* got = nullptr) {
    uint64_t done = 0;
    int64_t result = 0;
    while (done < bytes) {
        const size_t want = size_t(bytes - done < chunk ? bytes - done : chunk);
        memcpy(bounce, src + done, want);
        const int64_t n = write(done, static_cast<const uint8_t*>(bounce), want);
        if (n < 0 || n > int64_t(want)) {
            result = -1;
            break;
        }
        done += uint64_t(n);
        if (size_t(n) < want) break;
    }
    if (got) *got = done;
    return result < 0 ? result : int64_t(done);
}

// ---- runtime side (yexp_guest_io.cpp)
// chunk bytes in effect (0: off), from YEXP_IO_BOUNCE once
size_t chunk();
// this thread's bounce buffer of chunk() bytes (allocated on first use, kept for the thread's life); nullptr when off
// or when the heap has no room (the caller then reads directly, as before; logged once)
uint8_t* buffer();
// the size of this thread's buffer (after buffer() returned it): chunk(), or kMinChunk when the heap was short
size_t buffer_size();

}  // namespace yexp::guest_io
