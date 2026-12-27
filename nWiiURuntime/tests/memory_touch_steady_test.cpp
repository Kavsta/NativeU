// nxresolves2: GuestMemory::touch_page on a page that already holds every bit stores nothing. Steady-state writes
// from another thread (the render thread's stream-out landing) then no longer race with the guest thread's plain
// reads of the page attribute byte (validate_range / fast paths): the TSan report of renderer_fake_gpu_test's
// resolve SO case. Synthetic data only. Under the NWIIU_TSAN build the concurrent part is the race control's
// fixed case (a report fails the test: TSAN_OPTIONS halt_on_error=1).
#include "runtime/memory.h"
#include "runtime/nx_count.h"
#include "test_support.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

namespace cnt = nwii::runtime::cnt;
using nwii::runtime::GmemMode;
using nwii::runtime::GuestMemory;
using nwii::runtime::MemoryAccess;

int main() {
    constexpr uint32_t kBase = 0x10000000;
    GuestMemory m(GmemMode::fast);
    m.map(kBase, 0x10000, {true, true, false});
    const std::vector<uint8_t> bytes(256, 0x5A);
    m.write_bytes(kBase + 0x1000, bytes, 0);  // first touch: bits go up
    test::require(m.read8(kBase + 0x1000, 0) == 0x5A, "first write lands");
    const auto s = cnt::snapshot();
    for (int i = 0; i < 100; ++i) m.write_bytes(kBase + 0x1000 + i, bytes, 0);
    test::require(cnt::snapshot().v[cnt::k_attr_atomic] == s.v[cnt::k_attr_atomic],
                  "touched page: no attribute read-modify-write per write");
    test::require(m.read32(kBase + 0x1000, 0) == 0x5A5A5A5Au, "data still lands");
    // a fresh page still gets its bits (and the fast path afterwards)
    const auto f = cnt::snapshot();
    m.write_bytes(kBase + 0x3000, bytes, 0);
    test::require(cnt::snapshot().v[cnt::k_attr_atomic] > f.v[cnt::k_attr_atomic],
                  "fresh page: bits set");
    test::require(m.read8(kBase + 0x3000, 0) == 0x5A, "fresh page write lands");
    // concurrent: one thread keeps writing a touched page, another validates / reads it
    std::atomic<bool> stop{false};
    std::thread writer([&] {
        std::vector<uint8_t> b(64);
        for (int i = 0; i < 20000; ++i) {
            b[0] = static_cast<uint8_t>(i);
            m.write_bytes(kBase + 0x1800, b, 0);
        }
        stop = true;
    });
    uint64_t reads = 0;
    while (!stop.load(std::memory_order_acquire)) {
        m.validate_range(kBase + 0x1100, 64, 0, MemoryAccess::read);
        (void)m.read32(kBase + 0x1100, 0);
        ++reads;
    }
    writer.join();
    test::require(reads > 0, "reader ran");
    std::puts("memory_touch_steady_test: ok");
    return 0;
}
