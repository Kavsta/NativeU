// nxsofast: the stream-out input gather (drawprep::gather_so_input) copies each
// attribute buffer once per job, not once per slot, and the input rows stay
// byte-identical to the legacy per-slot decode (synthetic buffers only).
#include "runtime/gx2_draw_prep.h"
#include "test_support.h"

#include <cstdint>
#include <cstring>
#include <random>
#include <span>
#include <stdexcept>
#include <vector>

namespace {
using namespace nwii::runtime::drawprep;

// Synthetic big-endian guest memory with read_bytes (the bulk path) and a
// count of bulk copies; `fault_lo..fault_hi` throws like an unmapped page.
struct CountMem {
    std::vector<uint8_t> b = std::vector<uint8_t>(1u << 20);
    mutable uint64_t bulk_reads{}, bulk_bytes{};
    uint32_t fault_lo{~0u}, fault_hi{~0u};
    void check(uint32_t a, uint32_t n) const {
        if (a < fault_hi && a + n > fault_lo) throw std::runtime_error("fault");
        if (uint64_t{a} + n > b.size()) throw std::runtime_error("oob");
    }
    uint8_t read8(uint32_t a, uint32_t) const { check(a, 1); return b[a]; }
    uint16_t read16(uint32_t a, uint32_t) const {
        check(a, 2);
        return static_cast<uint16_t>((b[a] << 8) | b[a + 1]);
    }
    uint32_t read32(uint32_t a, uint32_t) const {
        check(a, 4);
        return (uint32_t{b[a]} << 24) | (uint32_t{b[a + 1]} << 16) | (uint32_t{b[a + 2]} << 8) | b[a + 3];
    }
    void read_bytes(uint32_t a, std::span<uint8_t> s, uint32_t) const {
        check(a, static_cast<uint32_t>(s.size()));
        ++bulk_reads;
        bulk_bytes += s.size();
        std::memcpy(s.data(), b.data() + a, s.size());
    }
};

// The legacy loop of the stream-out path (wiiu_renderer.h before nxsofast).
std::vector<uint8_t> legacy(const CountMem& mem, const std::vector<SoSlot>& slots, const std::vector<SoBuffer>& bufs,
                            uint32_t first, uint32_t vertices) {
    const uint32_t n = static_cast<uint32_t>(slots.size());
    std::vector<uint8_t> input(size_t{vertices} * std::max<uint32_t>(1u, n) * 16u, 0);
    std::vector<uint8_t> decoded;
    for (uint32_t slot = 0; slot < n; ++slot) {
        const auto& in = slots[slot];
        const auto& source = bufs[in.buffer];
        if (!source.valid || in.skip) continue;
        const uint32_t pitch = stream_pitch(in.fmt.data_format);
        const uint32_t available = source.stride == 0 ? 0u : source.size / source.stride;
        decoded.assign(size_t{vertices} * pitch, 0);
        decode_vertices(mem, in.fmt, source.address, source.stride, available, first, vertices, decoded.data());
        for (uint32_t v = 0; v < vertices; ++v)
            std::memcpy(input.data() + (size_t{v} * n + slot) * 16u, decoded.data() + size_t{v} * pitch,
                        std::min<uint32_t>(pitch, 16u));
    }
    return input;
}

std::vector<uint8_t> gathered(const CountMem& mem, const std::vector<SoSlot>& slots, const std::vector<SoBuffer>& bufs,
                              uint32_t first, uint32_t vertices, bool once) {
    const uint32_t n = static_cast<uint32_t>(slots.size());
    std::vector<uint8_t> input(size_t{vertices} * std::max<uint32_t>(1u, n) * 16u, 0);
    SoGatherScratch sc;
    gather_so_input(mem, std::span<const SoSlot>(slots), std::span<const SoBuffer>(bufs), first, vertices,
                    input.data(), sc, once);
    return input;
}

void fill(CountMem& mem, uint32_t seed) {
    std::mt19937 r(seed);
    for (auto& x : mem.b) x = static_cast<uint8_t>(r());
}

constexpr uint32_t kFormats[] = {1, 7, 15, 16, 25, 26, 31, 32, 13, 29, 47, 34, 0, 99};

}  // namespace

int main() {
    // 1. Yarn-like job: 16 slots over 2 interleaved buffers + 1 invalid +
    //    a chained slot: once = one copy per buffer, byte-exact.
    {
        CountMem mem;
        fill(mem, 1);
        std::vector<SoBuffer> bufs{{0x1000, 56, 56 * 529, true}, {0x20000, 32, 32 * 529, true}, {0x50000, 16, 1600, false}};
        std::vector<SoSlot> slots;
        for (uint32_t s = 0; s < 16; ++s) {
            const uint32_t b = s < 10 ? 0 : (s < 15 ? 1 : 2);
            const uint32_t df = kFormats[s % 12];
            const uint32_t off = (s * 4) % (b == 0 ? 40 : 16);
            slots.push_back(SoSlot{b, InputFmt{df, off, s % 3, s & 1, (s & 2) != 0, false}, s == 3});
        }
        const auto ref = legacy(mem, slots, bufs, 0, 529);
        mem.bulk_reads = 0;
        const auto got = gathered(mem, slots, bufs, 0, 529, true);
        test::require(got == ref, "once: byte-exact against the legacy loop");
        test::require(mem.bulk_reads == 2, "once: one bulk copy per valid attribute buffer");
        mem.bulk_reads = 0;
        const auto off = gathered(mem, slots, bufs, 0, 529, false);
        test::require(off == ref, "per-slot: byte-exact");
        test::require(mem.bulk_reads == 14, "per-slot: one copy per live slot (word off = legacy)");
    }
    // 2. Randomised: first/vertices past available, stride 0, unsupported
    //    formats (eb 0), oversize union (> bulk_max_bytes), faulting union.
    {
        std::mt19937 r(7);
        for (int iter = 0; iter < 3000; ++iter) {
            CountMem mem;
            fill(mem, 100 + iter);
            const uint32_t nb = 1 + r() % 3;
            std::vector<SoBuffer> bufs;
            for (uint32_t b = 0; b < nb; ++b) {
                const uint32_t stride = (r() % 5 == 0) ? 0u : 4u * (1 + r() % 16);
                const uint32_t size = stride == 0 ? 64u : stride * (r() % 300);
                bufs.push_back({0x400u + b * 0x40000u + (r() % 64), stride, size, r() % 8 != 0});
            }
            const uint32_t n = 1 + r() % 16;
            std::vector<SoSlot> slots;
            for (uint32_t s = 0; s < n; ++s) {
                const uint32_t df = kFormats[r() % 14];
                slots.push_back(SoSlot{static_cast<uint32_t>(r() % nb),
                                       InputFmt{df, 4u * (r() % 8), r() % 3, r() % 4, (r() & 1) != 0, (r() & 1) != 0},
                                       r() % 9 == 0});
            }
            const uint32_t first = r() % 64, vertices = 1 + r() % 400;
            if (iter % 50 == 7) {  // a hole inside buffer 0's union only (between two slots' reads)
                mem.fault_lo = bufs[0].address + 2;
                mem.fault_hi = bufs[0].address + 3;
            }
            bool threw_ref = false, threw_got = false;
            std::vector<uint8_t> ref, got;
            try { ref = legacy(mem, slots, bufs, first, vertices); } catch (...) { threw_ref = true; }
            try { got = gathered(mem, slots, bufs, first, vertices, true); } catch (...) { threw_got = true; }
            test::require(threw_ref == threw_got, "random: same exception behaviour");
            if (!threw_ref) test::require(got == ref, "random: byte-exact");
        }
    }
    // 3. Union larger than bulk_max_bytes: falls back per slot, still exact.
    {
        CountMem mem;
        mem.b.resize(20u << 20);
        fill(mem, 3);
        std::vector<SoBuffer> bufs{{0x100, 8192, 8192 * 1100, true}};
        std::vector<SoSlot> slots{{0, InputFmt{34, 0, 2, 0, false, false}, false},
                                  {0, InputFmt{34, 8000, 2, 0, false, false}, false}};
        const auto ref = legacy(mem, slots, bufs, 0, 1100);
        const auto got = gathered(mem, slots, bufs, 0, 1100, true);
        test::require(got == ref, "oversize: byte-exact");
    }
    std::puts("so_gather_test: ok");
    return 0;
}
