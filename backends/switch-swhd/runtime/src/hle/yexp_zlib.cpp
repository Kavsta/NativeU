// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) zlib125 (the system's zlib 1.2.5): inflate on the host's zlib. The guest's z_stream (56 bytes, 32-bit
// big-endian fields) is copied into a host z_stream kept per guest stream address before each call and back after it;
// the guest's zalloc / zfree are not used (the host allocates the inflate state).
#include <mutex>
#include <unordered_map>
#include <zlib.h>

#include "../runtime.h"

namespace {
// guest z_stream
constexpr uint32_t kNextIn = 0x00, kAvailIn = 0x04, kTotalIn = 0x08, kNextOut = 0x0C, kAvailOut = 0x10,
                   kTotalOut = 0x14, kMsg = 0x18, kDataType = 0x2C, kAdler = 0x30;

std::mutex g_z_m;
std::unordered_map<uint32_t, z_stream*> g_z;

z_stream* host_stream(uint32_t s) {
    std::lock_guard<std::mutex> lk(g_z_m);
    auto it = g_z.find(s);
    return it == g_z.end() ? nullptr : it->second;
}
void to_guest(uint32_t s, const z_stream* z) {
    st32(s + kNextIn, z->next_in ? mem::guest(z->next_in) : 0);
    st32(s + kAvailIn, z->avail_in);
    st32(s + kTotalIn, (uint32_t)z->total_in);
    st32(s + kNextOut, z->next_out ? mem::guest(z->next_out) : 0);
    st32(s + kAvailOut, z->avail_out);
    st32(s + kTotalOut, (uint32_t)z->total_out);
    st32(s + kMsg, 0);
    st32(s + kDataType, (uint32_t)z->data_type);
    st32(s + kAdler, (uint32_t)z->adler);
}
}  // namespace

// (z_stream*, windowBits, version, stream size) -> Z_OK / Z_MEM_ERROR / Z_STREAM_ERROR
HLE(zlib125, inflateInit2_) {
    const uint32_t s = arg(c, 0);
    if (!s) { ret(c, (uint32_t)Z_STREAM_ERROR); return; }
    z_stream* z = new z_stream{};
    z->next_in = ld32(s + kNextIn) ? mem::ptr(ld32(s + kNextIn)) : Z_NULL;
    z->avail_in = ld32(s + kAvailIn);
    const int r = inflateInit2(z, (int)arg(c, 1));
    if (r != Z_OK) {
        delete z;
        ret(c, (uint32_t)r);
        return;
    }
    {
        std::lock_guard<std::mutex> lk(g_z_m);
        if (z_stream* old = g_z[s]) { inflateEnd(old); delete old; }  // re-initialised without inflateEnd
        g_z[s] = z;
    }
    to_guest(s, z);
    ret(c, Z_OK);
}
HLE(zlib125, inflateInit_) {
    c->r[6] = c->r[5];  // (z_stream*, version, size) -> inflateInit2_(z_stream*, 15, version, size)
    c->r[5] = c->r[4];
    c->r[4] = 15;
    hle_find("zlib125", "inflateInit2_")(c);
}
// (z_stream*, flush) -> zlib's result
HLE(zlib125, inflate) {
    const uint32_t s = arg(c, 0);
    z_stream* z = host_stream(s);
    if (!z) { ret(c, (uint32_t)Z_STREAM_ERROR); return; }
    const uint32_t in = ld32(s + kNextIn), out = ld32(s + kNextOut);
    z->next_in = in ? mem::ptr(in) : Z_NULL;
    z->avail_in = ld32(s + kAvailIn);
    z->next_out = out ? mem::ptr(out) : Z_NULL;
    z->avail_out = ld32(s + kAvailOut);
    z->total_in = ld32(s + kTotalIn);
    z->total_out = ld32(s + kTotalOut);
    const int r = inflate(z, (int)arg(c, 1));
    to_guest(s, z);
    ret(c, (uint32_t)r);
}
HLE(zlib125, inflateReset) {
    z_stream* z = host_stream(arg(c, 0));
    if (!z) { ret(c, (uint32_t)Z_STREAM_ERROR); return; }
    const int r = inflateReset(z);
    to_guest(arg(c, 0), z);
    ret(c, (uint32_t)r);
}
HLE(zlib125, inflateEnd) {
    const uint32_t s = arg(c, 0);
    z_stream* z = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_z_m);
        auto it = g_z.find(s);
        if (it != g_z.end()) { z = it->second; g_z.erase(it); }
    }
    if (!z) { ret(c, (uint32_t)Z_STREAM_ERROR); return; }
    inflateEnd(z);
    delete z;
    st32(s + 0x1C, 0);  // state
    ret(c, Z_OK);
}
