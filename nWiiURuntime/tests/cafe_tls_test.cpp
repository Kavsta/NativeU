// asa: __tls_get_addr blocks (cafe_tls.h) on synthetic guest memory.
#include "runtime/cafe_tls.h"
#include "runtime/execution_image.h"
#include "test_support.h"

#include <cstdint>

namespace {
using nwii::runtime::GuestMemory;
using nwii::runtime::TlsBlocks;

constexpr uint32_t kTemplate = 0x10000000;  // 16-byte TLS template
constexpr uint32_t kIndex = 0x10001000;     // tls_index words
constexpr uint32_t kArea = 0x01050000;

GuestMemory make_memory() {
    GuestMemory memory;
    memory.map(kTemplate, 0x2000, {true, true, false});
    memory.map(kArea, 0x1000, {true, true, false});
    for (uint32_t i = 0; i < 16; ++i) memory.write8(kTemplate + i, static_cast<uint8_t>(0xA0 + i), 0);
    return memory;
}

void set_index(GuestMemory& memory, uint32_t module, uint32_t offset) {
    memory.write32(kIndex, module, 0);
    memory.write32(kIndex + 4, offset, 0);
}
}  // namespace

int main() {
    using nwii::runtime::tls_get_addr;
    {
        auto memory = make_memory();
        TlsBlocks blocks(kArea, 0x1000);
        set_index(memory, nwii::runtime::kRpxTlsModule, 4);
        const uint32_t a = tls_get_addr(blocks, memory, kIndex, 0x100, kTemplate, 16, 0);
        const uint32_t b = tls_get_addr(blocks, memory, kIndex, 0x200, kTemplate, 16, 0);
        test::require(a == kArea + 4, "first thread's block starts the area");
        test::require(b == kArea + 32 + 4, "second thread gets its own 32-byte aligned block");
        test::require(memory.read8(a, 0) == 0xA4 && memory.read8(b, 0) == 0xA4,
                      "each block is a copy of the template");
        memory.write8(a, 0x11, 0);
        test::require(tls_get_addr(blocks, memory, kIndex, 0x100, kTemplate, 16, 0) == a &&
                          memory.read8(a, 0) == 0x11 && memory.read8(b, 0) == 0xA4,
                      "a thread keeps its block and writes stay per thread");
        blocks.forget(0x100);
        test::require(tls_get_addr(blocks, memory, kIndex, 0x100, kTemplate, 16, 0) == a &&
                          memory.read8(a, 0) == 0xA4,
                      "a re-created thread reuses its slot with a fresh template copy");
        test::require(blocks.slots() == 2, "two slots in use");
        set_index(memory, 2, 0);
        test::require_throws([&] { (void)tls_get_addr(blocks, memory, kIndex, 0x100, kTemplate, 16, 0); },
                             "unsupported TLS module 2", "another module's index is refused");
        set_index(memory, 1, 16);
        test::require_throws([&] { (void)tls_get_addr(blocks, memory, kIndex, 0x100, kTemplate, 16, 0); },
                             "offset outside the TLS block", "an offset past the template is refused");
        set_index(memory, 1, 0);
        test::require_throws([&] { (void)tls_get_addr(blocks, memory, kIndex, 0x100, kTemplate, 0, 0); },
                             "unsupported TLS module", "an image without TLS refuses the call");
    }
    {
        auto memory = make_memory();
        TlsBlocks blocks(kArea, 64);
        (void)blocks.block_for(1, memory, kTemplate, 16, 0);
        (void)blocks.block_for(2, memory, kTemplate, 16, 0);
        test::require_throws([&] { (void)blocks.block_for(3, memory, kTemplate, 16, 0); },
                             "TLS area exhausted", "the area has a hard limit");
        test::require(blocks.block_for(1, memory, kTemplate, 16, 0) == kArea,
                      "existing threads still resolve when the area is full");
        memory.write8(kArea + 32, 0x55, 0);
        blocks.release(2);
        test::require(blocks.slots() == 1, "a released thread leaves the table");
        test::require(blocks.block_for(3, memory, kTemplate, 16, 0) == kArea + 32 &&
                          memory.read8(kArea + 32, 0) == 0xA0,
                      "a new thread reuses the released block with a fresh template");
        blocks.release(99);
        test::require(blocks.slots() == 2, "releasing an unknown thread is a no-op");
    }
    return 0;
}
