// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (pmcs-hwfix, licence TBD by USER) the per-thread bounce buffer of yexp_guest_io.h
#include "yexp_guest_io.h"

#include <atomic>
#include <cstdlib>

#include "../runtime.h"

namespace yexp::guest_io {
namespace {
#ifdef __SWITCH__
constexpr bool kDefaultOn = true;
#else
constexpr bool kDefaultOn = false;  // desktop hosts do not take IPC buffers out of the process
#endif
struct Buffer {
    uint8_t* p = nullptr;
    size_t size = 0;  // chunk(), or kMinChunk when the heap had no room for it
    ~Buffer() { free(p); }
};
thread_local Buffer t_buffer;
std::atomic<bool> g_noRoomLogged{false};
}  // namespace

size_t chunk() {
    static const size_t c = [] {
        const size_t v = parse_chunk(getenv("YEXP_IO_BOUNCE"), kDefaultOn);
        LOG("[fs] guest memory file I/O: %s (YEXP_IO_BOUNCE; the console unmaps an IPC buffer's pages while the "
            "request runs)", v ? "through a host bounce buffer" : "direct");
        if (v) LOG("[fs] bounce chunk %zu KiB per thread", v >> 10);
        return v;
    }();
    return c;
}

size_t buffer_size() { return t_buffer.size; }

uint8_t* buffer() {
    const size_t c = chunk();
    if (!c) return nullptr;
    if (!t_buffer.p) {
        t_buffer.p = static_cast<uint8_t*>(aligned_alloc(0x1000, c));
        if (t_buffer.p) t_buffer.size = c;
        else if ((t_buffer.p = static_cast<uint8_t*>(aligned_alloc(0x1000, kMinChunk)))) t_buffer.size = kMinChunk;
        else if (!g_noRoomLogged.exchange(true))
            LOG("[fs] no heap for a bounce buffer: this thread reads guest memory directly");
    }
    return t_buffer.p;
}

}  // namespace yexp::guest_io
