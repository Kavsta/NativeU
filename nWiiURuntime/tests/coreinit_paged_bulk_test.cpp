// nxbest3: OSBlockSet / OSBlockMove on the paged store (no arena, the Switch NRO case) with NWIIU_MEMCPY_FAST=1 copy in
// page-sized chunks; the bytes equal the byte loop's (memset / memmove semantics, page straddles, both overlaps).
#include "runtime/machine.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

namespace {
using nwii::runtime::ExecutionImage;
using nwii::runtime::GmemMode;
using nwii::runtime::GuestMemory;
using nwii::runtime::Machine;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kSet = 0xC0001000;
constexpr uint32_t kMove = 0xC0001004;
constexpr uint32_t kBase = 0x10000000;
constexpr uint32_t kSize = 0x6000;

struct Rig {
    ExecutionImage image;
    std::unique_ptr<Machine> machine;
    std::vector<uint8_t> shadow;  // the byte-loop reference
    Rig() : shadow(kSize) {
        image.memory = GuestMemory(GmemMode::legacy);
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        image.memory.map(kReturn, 0x20, {true, false, true},
                         {reinterpret_cast<const uint8_t*>("\x60\0\0\0\x60\0\0\0\x60\0\0\0\x60\0\0\0"
                                                           "\x60\0\0\0\x60\0\0\0\x60\0\0\0\x60\0\0\0"),
                          0x20});
        image.memory.map(kBase, kSize, {true, true, false});
        for (uint32_t i = 0; i < kSize; ++i) {
            shadow[i] = static_cast<uint8_t>(i * 13 + 5);
            image.memory.write8(kBase + i, shadow[i], 0);
        }
        image.imports.emplace(kSet, nwii::runtime::ImportTarget{"coreinit", "OSBlockSet"});
        image.imports.emplace(kMove, nwii::runtime::ImportTarget{"coreinit", "OSBlockMove"});
        machine = std::make_unique<Machine>(image);
    }
    uint32_t call(uint32_t pc, uint32_t a, uint32_t b, uint32_t c) {
        auto& cpu = machine->main_context();
        cpu.running = true;
        cpu.pc = pc;
        cpu.lr = kReturn;
        cpu.gpr[3] = a;
        cpu.gpr[4] = b;
        cpu.gpr[5] = c;
        machine->run(1, 1);
        return cpu.gpr[3];
    }
    bool same() {
        std::vector<uint8_t> got(kSize);
        image.memory.read_bytes(kBase, got, 0);
        return got == shadow;
    }
};

void test_block_set() {
    Rig r;
    test::require(!r.image.memory.has_arena(), "legacy memory is the paged store (no arena)");
    r.call(kSet, kBase + 0x0FF0, 0x1A5, 0x2030);  // value byte 0xA5, straddles three pages
    std::memset(r.shadow.data() + 0x0FF0, 0xA5, 0x2030);
    test::require(r.same(), "OSBlockSet paged = memset");
    test::require(r.call(kSet, kBase + 0x10, 0, 0) == kBase + 0x10 && r.same(), "zero count: nothing, returns dst");
}

void test_block_move_overlaps() {
    for (int dir = 0; dir < 3; ++dir) {
        Rig r;
        const uint32_t src = 0x0800, dst = dir == 0 ? 0x0900 : dir == 1 ? 0x0700 : 0x4000, n = 0x1F00;
        const uint32_t ret = r.call(kMove, kBase + dst, kBase + src, n);
        std::memmove(r.shadow.data() + dst, r.shadow.data() + src, n);
        test::require(ret == kBase + dst && r.same(), "OSBlockMove paged = memmove (forward, backward, disjoint)");
    }
}
// nxover: counts up to 1 KiB use a stack buffer; overlaps, a page straddle and the 1024/1025 boundary.
void test_block_move_small() {
    const struct { uint32_t src, dst, n; } cases[] = {
        {0x0100, 0x0104, 16}, {0x0104, 0x0100, 16}, {0x0FF8, 0x2FFC, 24}, {0x0FF0, 0x0FF8, 1024},
        {0x0200, 0x0000, 1025}, {0x3000, 0x3001, 1}, {0x5000, 0x0010, 1024}};
    for (const auto& c : cases) {
        Rig r;
        const uint32_t ret = r.call(kMove, kBase + c.dst, kBase + c.src, c.n);
        std::memmove(r.shadow.data() + c.dst, r.shadow.data() + c.src, c.n);
        test::require(ret == kBase + c.dst && r.same(), "OSBlockMove small counts = memmove");
    }
}
}  // namespace

int main() {
    setenv("NWIIU_MEMCPY_FAST", "1", 1);
    test_block_set();
    test_block_move_overlaps();
    test_block_move_small();
    return 0;
}
