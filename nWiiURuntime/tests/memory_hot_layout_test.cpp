// hotcold NWII_HOT_LAYOUT (runtime/hot_layout.h): this unit is compiled with
// the macro on, so GuestMemory::read*/write* here are the one-test inline
// accessors with the cold miss calls. They must give the bytes, the values
// and the faults of the byte-wise API on every kind of store: legacy pages,
// arena, arena + fast bits (hit, page cross, read-only, unmapped) and a flat
// host mapping. Synthetic data only.
#undef NDEBUG
#include "runtime/hot_layout.h"
#include "runtime/memory.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#if !NWII_HOT_LAYOUT
#error "memory_hot_layout_test must be built with NWII_HOT_LAYOUT=1"
#endif

namespace {
using namespace nwii::runtime;

struct Fault {
    bool faulted{};
    uint32_t address{}, width{}, pc{};
    int access{};
    bool operator==(const Fault&) const = default;
};

template <class Fn>
Fault fault_of(Fn&& fn) {
    try {
        fn();
    } catch (const GuestFault& f) {
        return {true, f.address, f.width, f.pc, static_cast<int>(f.access)};
    }
    return {};
}

uint64_t big_endian(const GuestMemory& m, uint32_t address, uint32_t width) {
    std::vector<uint8_t> bytes(width);
    m.read_bytes(address, bytes, 0);
    uint64_t value = 0;
    for (const uint8_t b : bytes) value = (value << 8) | b;
    return value;
}

uint64_t hash_of(const GuestMemory& m, uint32_t address, uint32_t size) {
    std::vector<uint8_t> bytes(size);
    m.read_bytes(address, bytes, 0);
    uint64_t h = 1469598103934665603ull;
    for (const uint8_t b : bytes) h = (h ^ b) * 1099511628211ull;
    return h;
}

void check_store(GuestMemory& m, const std::string& name) {
    const uint32_t rw = 0x10000000u, ro = 0x10010000u, hole = 0x10020000u;
    std::vector<uint8_t> seed(0x3000);
    for (size_t i = 0; i < seed.size(); ++i) seed[i] = static_cast<uint8_t>(i * 7 + 3);
    m.map(rw, 0x3000, {true, true, false}, seed);
    m.map(ro, 0x3000, {true, false, false}, seed);

    // Reads: inside a page, at the last byte that still fits, across a page.
    for (const uint32_t base : {rw, ro}) {
        for (const uint32_t offset : {0x10u, 0xFF8u, 0xFF9u, 0xFFCu, 0xFFDu, 0xFFEu, 0xFFFu, 0x1FFFu}) {
            const uint32_t a = base + offset;
            test::require(m.read8(a, 0x100) == big_endian(m, a, 1), name + ": read8");
            test::require(m.read16(a, 0x104) == big_endian(m, a, 2), name + ": read16");
            test::require(m.read32(a, 0x108) == big_endian(m, a, 4), name + ": read32");
            test::require(m.read64(a, 0x10C) == big_endian(m, a, 8), name + ": read64");
        }
    }
    // Writes: same offsets, read back byte-wise; neighbours untouched.
    uint64_t pattern = 0x0123456789ABCDEFull;
    for (const uint32_t offset : {0x20u, 0xFF8u, 0xFF9u, 0xFFCu, 0xFFDu, 0xFFEu, 0xFFFu, 0x1FFFu}) {
        const uint32_t a = rw + offset;
        pattern = pattern * 6364136223846793005ull + 1442695040888963407ull;
        const uint8_t before = m.read8(a - 1, 0), after8 = m.read8(a + 8, 0);
        m.write64(a, pattern, 0x200);
        test::require(big_endian(m, a, 8) == pattern, name + ": write64");
        test::require(m.read8(a - 1, 0) == before && m.read8(a + 8, 0) == after8,
                      name + ": write64 leaves the neighbours");
        m.write32(a, static_cast<uint32_t>(pattern >> 7), 0x204);
        test::require(big_endian(m, a, 4) == static_cast<uint32_t>(pattern >> 7), name + ": write32");
        m.write16(a, static_cast<uint16_t>(pattern >> 3), 0x208);
        test::require(big_endian(m, a, 2) == static_cast<uint16_t>(pattern >> 3), name + ": write16");
        m.write8(a, static_cast<uint8_t>(pattern >> 11), 0x20C);
        test::require(big_endian(m, a, 1) == static_cast<uint8_t>(pattern >> 11), name + ": write8");
    }
    // Faults carry the address, width, pc and access of the access itself.
    const uint64_t ro_before = hash_of(m, ro, 0x3000);
    test::require(fault_of([&] { m.read32(hole + 4, 0x300); }) ==
                      Fault{true, hole + 4, 4, 0x300, static_cast<int>(MemoryAccess::read)},
                  name + ": unmapped read32 faults with its pc");
    test::require(fault_of([&] { m.read8(hole, 0x304); }).faulted, name + ": unmapped read8 faults");
    test::require(fault_of([&] { m.write32(ro + 8, 1, 0x308); }) ==
                      Fault{true, ro + 8, 4, 0x308, static_cast<int>(MemoryAccess::write)},
                  name + ": read-only write32 faults with its pc");
    test::require(fault_of([&] { m.write16(ro + 0xFFF, 1, 0x30C); }).faulted &&
                      fault_of([&] { m.write64(hole + 0x10, 1, 0x310); }).faulted &&
                      fault_of([&] { m.write8(ro, 1, 0x314); }).faulted,
                  name + ": every write width faults on a read-only / unmapped page");
    test::require(hash_of(m, ro, 0x3000) == ro_before,
                  name + ": a refused write stored nothing");
    // The cold entry points are the miss side of the inline test.
    test::require(m.read32_cold(rw + 0x40, 0) == m.read32(rw + 0x40, 0) &&
                      m.read16_cold(rw + 0xFFF, 0) == m.read16(rw + 0xFFF, 0) &&
                      m.read64_cold(ro + 0xFFD, 0) == m.read64(ro + 0xFFD, 0) &&
                      m.read8_cold(ro + 1, 0) == m.read8(ro + 1, 0),
                  name + ": cold reads equal inline reads");
    m.write32_cold(rw + 0x80, 0xCAFEF00Du, 0);
    m.write8_cold(rw + 0x84, 0x5A, 0);
    m.write16_cold(rw + 0x86, 0xBEEF, 0);
    m.write64_cold(rw + 0x88, 0x1122334455667788ull, 0);
    test::require(m.read32(rw + 0x80, 0) == 0xCAFEF00Du && m.read8(rw + 0x84, 0) == 0x5A &&
                      m.read16(rw + 0x86, 0) == 0xBEEF &&
                      m.read64(rw + 0x88, 0) == 0x1122334455667788ull,
                  name + ": cold writes are read back inline");
}

// A flat host mapping has no fast bits: every access goes through the cold
// call, which serves it from the mapping without a callback.
void check_flat() {
    static uint32_t callbacks_used = 0;
    std::array<uint8_t, 64> storage{};
    GuestMemoryCallbacks cb{};
    cb.context = nullptr;
    cb.read8 = [](void*, uint32_t) -> uint8_t { ++callbacks_used; return 0; };
    cb.read16 = [](void*, uint32_t) -> uint16_t { ++callbacks_used; return 0; };
    cb.read32 = [](void*, uint32_t) -> uint32_t { ++callbacks_used; return 0; };
    cb.read64 = [](void*, uint32_t) -> uint64_t { ++callbacks_used; return 0; };
    cb.write8 = [](void*, uint32_t, uint8_t) { ++callbacks_used; };
    cb.write16 = [](void*, uint32_t, uint16_t) { ++callbacks_used; };
    cb.write32 = [](void*, uint32_t, uint32_t) { ++callbacks_used; };
    cb.write64 = [](void*, uint32_t, uint64_t) { ++callbacks_used; };
    cb.read_bytes = [](void*, uint32_t, uint8_t*, uint32_t) { ++callbacks_used; };
    cb.write_bytes = [](void*, uint32_t, const uint8_t*, uint32_t) { ++callbacks_used; };
    cb.flat_base = storage.data();
    cb.flat_size = uint64_t{1} << 32;
    GuestMemory m(cb);
    m.write32(0, 0x01234567u, 0);
    m.write16(8, 0xBEEF, 0);
    m.write8(12, 0x7F, 0);
    m.write64(16, 0x1122334455667788ull, 0);
    test::require(storage[0] == 0x01 && storage[3] == 0x67 && storage[8] == 0xBE &&
                      storage[9] == 0xEF && storage[12] == 0x7F && storage[16] == 0x11 &&
                      storage[23] == 0x88,
                  "flat: writes land big-endian in the host mapping");
    test::require(m.read32(0, 0) == 0x01234567u && m.read16(8, 0) == 0xBEEF &&
                      m.read8(12, 0) == 0x7F && m.read64(16, 0) == 0x1122334455667788ull,
                  "flat: reads come from the host mapping");
    test::require(callbacks_used == 0, "flat: no callback on the cold path");
}
}  // namespace

int main() {
    {
        GuestMemory legacy(GmemMode::legacy);
        check_store(legacy, "legacy");
    }
    {
        GuestMemory arena(GmemMode::arena);
        check_store(arena, "arena");
    }
    {
        GuestMemory fast(GmemMode::fast);
        test::require(fast.has_arena(), "fast store has an arena");
        check_store(fast, "fast");
    }
    check_flat();
    return 0;
}
