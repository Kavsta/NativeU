// asa: OSAllocVirtAddr / OSMapMemory window (cafe_vmem.h) and the coreinit handlers.
#include "runtime/cafe_vmem.h"
#include "runtime/machine.h"
#include "test_support.h"

#include <cstdint>

namespace {
using nwii::runtime::kVirtPage;
using nwii::runtime::VirtMemory;

void test_allocator() {
    VirtMemory vm(0xA0000000, 0x00100000);  // 1 MiB = 8 pages
    const uint32_t a = vm.alloc(0x1000, 0);
    const uint32_t b = vm.alloc(kVirtPage + 1, 0);
    test::require(a == 0xA0000000 && b == 0xA0000000 + kVirtPage, "first fit, page-rounded sizes");
    const uint32_t c = vm.alloc(0x100, 0x80000);
    test::require(c == 0xA0080000, "alignment above the page is honoured");
    test::require(vm.alloc(0x80000, 0) == 0, "no room for 4 pages in the rest of the window");
    test::require(vm.alloc(0x1000, 0, 0xA00C0000) == 0xA00C0000, "a floor skips the lower window");
    test::require(vm.free(b) && !vm.free(b), "free once");
    test::require(vm.alloc(2 * kVirtPage, 0) == 0xA0000000 + kVirtPage, "freed range is reused");
    test::require(vm.alloc(0x100, 3) == 0, "non power-of-two alignment is refused");
    test::require(vm.alloc(0, 0) == 0, "zero size is refused");
    test::require(vm.in_window(0xA0000000, 0x100000) && !vm.in_window(0xA0000000, 0x100001) &&
                      !vm.in_window(0x9FFFF000, 0x2000), "window bounds");
    const auto first = vm.take_unbacked(0xA0000000 + 0x100, 2 * kVirtPage);
    test::require(first.size() == 1 && first[0].first == 0xA0000000 && first[0].second == 3 * kVirtPage,
                  "an unaligned range backs every page it touches, merged");
    const auto again = vm.take_unbacked(0xA0000000, 4 * kVirtPage);
    test::require(again.size() == 1 && again[0].first == 0xA0000000 + 3 * kVirtPage &&
                      again[0].second == kVirtPage, "only the new page is returned");
}

// The overlay arena owns 0xA0000000..+448 MiB once enabled: nothing maps or allocates below the floor.
void test_floor() {
    VirtMemory vm;
    test::require(!vm.in_use() && !vm.has_backed(), "empty at start");
    vm.set_floor(0xBC000000);
    test::require(!vm.in_window(0xA0000000, 0x1000) && vm.in_window(0xBC000000, 0x1000),
                  "the window starts at the floor");
    test::require(vm.alloc(0x1000, 0) == 0xBC000000 && vm.in_use(), "allocation starts at the floor");
    int runs = 0;
    vm.back(0xBC000000, 0x1000, [&](uint32_t run, uint32_t bytes) {
        runs += run == 0xBC000000 && bytes == kVirtPage;
    });
    vm.back(0xBC000000, 0x1000, [&](uint32_t, uint32_t) { runs += 10; });
    test::require(runs == 1 && vm.has_backed(), "back() maps each page once");
}
}  // namespace

int main() {
    test_allocator();
    test_floor();
    return 0;
}
