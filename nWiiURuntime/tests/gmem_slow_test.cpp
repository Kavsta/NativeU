// nxover: the paged store's slow accessors (one load/store + byte reverse, write-trace hooks gated on trace_on_)
// against a byte-array reference model, in legacy and arena modes, plus the NWIIU_GMEM_SLOW_CENSUS counters.
#include "runtime/gmem_census.h"
#include "runtime/memory.h"
#include "test_support.h"

#include <cstdint>
#include <cstdlib>
#include <random>
#include <vector>

namespace {
using namespace nwii::runtime;

constexpr uint32_t kBase = 0x10000000u;
constexpr uint32_t kSize = 0x6000u;  // six pages: cross-page accesses on every boundary

struct Model {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(kSize, 0);
    uint64_t read(uint32_t address, unsigned width) const {
        uint64_t v = 0;
        for (unsigned i = 0; i < width; ++i) v = v << 8 | bytes[address - kBase + i];
        return v;
    }
    void write(uint32_t address, unsigned width, uint64_t value) {
        for (unsigned i = 0; i < width; ++i) bytes[address - kBase + i] = static_cast<uint8_t>(value >> (8 * (width - 1 - i)));
    }
};

uint64_t mem_read(const GuestMemory& m, uint32_t a, unsigned w) {
    switch (w) {
    case 1: return m.read8(a, 0);
    case 2: return m.read16(a, 0);
    case 4: return m.read32(a, 0);
    default: return m.read64(a, 0);
    }
}
void mem_write(GuestMemory& m, uint32_t a, unsigned w, uint64_t v) {
    switch (w) {
    case 1: m.write8(a, static_cast<uint8_t>(v), 0); break;
    case 2: m.write16(a, static_cast<uint16_t>(v), 0); break;
    case 4: m.write32(a, static_cast<uint32_t>(v), 0); break;
    default: m.write64(a, v, 0); break;
    }
}

void fuzz(GmemMode mode, uint32_t seed, const char* what) {
    GuestMemory m(mode);
    m.map(kBase, kSize, {true, true, false});
    Model ref;
    std::mt19937 rng(seed);
    const unsigned widths[4] = {1, 2, 4, 8};
    for (int i = 0; i < 40000; ++i) {
        const unsigned w = widths[rng() % 4];
        // bias towards page edges so both the in-page and the cross-page paths run
        uint32_t off = rng() % (kSize - w + 1);
        if (rng() % 4 == 0) off = ((rng() % 5 + 1) * 0x1000u - 1 - rng() % 8) % (kSize - w + 1);
        const uint32_t a = kBase + off;
        if (rng() % 2) {
            const uint64_t v = (uint64_t{rng()} << 32) | rng();
            const uint64_t masked = w == 8 ? v : v & ((uint64_t{1} << (8 * w)) - 1);
            mem_write(m, a, w, masked);
            ref.write(a, w, masked);
        } else {
            test::require(mem_read(m, a, w) == ref.read(a, w), what);
        }
    }
    for (uint32_t a = kBase; a < kBase + kSize; ++a) test::require(m.read8(a, 0) == ref.read(a, 1), what);
}

void unwritten_reads_zero() {
    GuestMemory m(GmemMode::legacy);
    m.map(kBase, kSize, {true, true, false});
    test::require(m.read32(kBase + 0x100, 0) == 0, "untouched page reads 0 (32)");
    test::require(m.read64(kBase + 0x2FFC, 0) == 0, "untouched cross-page reads 0 (64)");
    test::require(m.read16(kBase + 0x4FFF, 0) == 0, "untouched cross-page reads 0 (16)");
    m.write32(kBase + 0xFFE, 0xA1B2C3D4u, 0);  // straddles pages 0 and 1
    test::require(m.read8(kBase + 0xFFE, 0) == 0xA1 && m.read8(kBase + 0x1001, 0) == 0xD4, "cross-page store bytes");
    test::require(m.read32(kBase + 0xFFE, 0) == 0xA1B2C3D4u, "cross-page load");
    m.write64(kBase + 0x10, 0x0102030405060708ull, 0);
    test::require(m.read8(kBase + 0x10, 0) == 1 && m.read8(kBase + 0x17, 0) == 8, "big-endian 64 store");
    test::require(m.read16(kBase + 0x12, 0) == 0x0304, "16 load inside a 64 store");
}

void census_counts() {
    namespace gc = gmemcensus;
    GuestMemory m(GmemMode::legacy);
    m.map(kBase, kSize, {true, true, false});
    gc::set_enabled(false);
    auto before = gc::snapshot();
    (void)m.read32(kBase, 0);
    m.write16(kBase, 1, 0);
    auto after = gc::snapshot();
    test::require(after.total() == before.total(), "census off counts nothing");
    gc::set_enabled(true);
    before = gc::snapshot();
    for (int i = 0; i < 3; ++i) (void)m.read32(kBase + 4 * i, 0);
    m.write16(kBase, 7, 0);
    m.write16(kBase + 2, 7, 0);
    (void)m.read8(kBase, 0);
    m.write64(kBase + 8, 9, 0);
    after = gc::snapshot();
    test::require(after.reads[2] - before.reads[2] == 3, "r32 counted");
    test::require(after.reads[0] - before.reads[0] == 1, "r8 counted");
    test::require(after.writes[1] - before.writes[1] == 2, "w16 counted");
    test::require(after.writes[3] - before.writes[3] == 1, "w64 counted");
    test::require(after.total() - before.total() == 7, "census total");
    gc::Snapshot last = before;
    const std::string line = gc::take_line(last, 1);
    test::require(line.rfind("gmem_slow_k_f=0.01 ", 0) == 0, "census line total (7 per frame = 0.01 k)");
    test::require(last.total() == after.total(), "take_line advances the snapshot");
    gc::set_enabled(false);
}

void traced_memory_same_values() {
    // A trace variable set at construction turns the hooks on; values must not change.
    ::setenv("NWIIU_POOL_TRACE", "1", 1);
    fuzz(GmemMode::legacy, 7, "legacy with a write trace on");
    ::unsetenv("NWIIU_POOL_TRACE");
}
}  // namespace

int main() {
    fuzz(GmemMode::legacy, 1, "legacy slow accessors match the byte model");
    fuzz(GmemMode::arena, 2, "arena slow accessors match the byte model");
    unwritten_reads_zero();
    census_counts();
    traced_memory_same_values();
    return 0;
}
