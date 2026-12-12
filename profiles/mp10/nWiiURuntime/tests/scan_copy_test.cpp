#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "test_support.h"

#include <algorithm>
#include <array>
#include <vector>

using namespace nwii::runtime;

namespace {
constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kSetTv = 0xc0001000, kSetDrc = kSetTv + 4, kCopy = kSetDrc + 4;
constexpr uint32_t kBuffer = 0x20000000, kPixels = 0x21000000;

void check_scan(bool drc, bool tiled, bool alias) {
    ExecutionImage image;
    constexpr std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
    image.memory.map(kReturn, branch.size(), {true, false, true}, branch);
    image.imports.emplace(kSetTv, ImportTarget{"gx2", "GX2SetTVBuffer"});
    image.imports.emplace(kSetDrc, ImportTarget{"gx2", "GX2SetDRCBuffer"});
    image.imports.emplace(kCopy, ImportTarget{"gx2", "GX2CopyColorBufferToScanBuffer"});
    const uint32_t pitch = drc ? 864 : 640;
    const uint32_t size = pitch * 480 * 4;
    const uint32_t width = drc ? 854 : 640;
    image.memory.map(kBuffer, 0x9c, {true, true, false});
    image.memory.map(kPixels, size, {true, true, false});
    const uint32_t dst_address = alias ? kPixels : kPixels + 0x400000;
    if (!alias) image.memory.map(dst_address, size, {true, true, false});
    auto set = [&](uint32_t offset, uint32_t value) {
        image.memory.write32(kBuffer + offset, value, 0);
    };
    set(0x04, width);
    set(0x08, 480);
    set(0x14, 0x1a);
    set(0x20, size);
    set(0x24, kPixels);
    set(0x30, tiled ? 2 : 16);
    set(0x3c, pitch);
    CafeRuntime runtime(image);
    Executor executor(image);
    runtime.register_imports(executor);
    auto call = [&](uint32_t pc, std::array<uint32_t, 5> args) {
        CPUContext cpu{};
        cpu.pc = pc;
        cpu.lr = kReturn;
        std::copy(args.begin(), args.end(), cpu.gpr.begin() + 3);
        const auto stop = executor.run(cpu, 1);
        test::require(stop.category == StopCategory::instruction_budget &&
                      cpu.pc == kReturn, "GX2 scan import returned");
    };
    // Exercise both the direct arena write and the alias-safe staging path.
    call(drc ? kSetDrc : kSetTv, {dst_address, size, 1, 0x1a, 1});
    std::vector<uint8_t> expected(size), actual(size), input(size);
    for (unsigned pass = 0; pass < 4; ++pass) {
        // Reuse the same offset table when the channel order changes.
        const bool swap_rb = pass >= 2;
        set(0x14, swap_rb ? 0x19 : 0x1a);
        std::fill(input.begin(), input.end(), 0xff);
        for (uint32_t y = 0; y < 480; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                const auto linear = y * pitch + x;
                const auto tile = ((y / 8) * (pitch / 8) + x / 8) * 64;
                const auto in_tile = (x % 4) + (y % 2) * 4 +
                                     ((x / 4) % 2) * 8 + ((y % 8) / 2) * 16;
                const auto src = tiled ? tile + in_tile : linear;
                for (uint32_t c = 0; c < 4; ++c) {
                    const auto dst = swap_rb && (c == 0 || c == 2) ? 2 - c : c;
                    expected[linear * 4 + dst] = input[src * 4 + c] =
                        static_cast<uint8_t>(x + 17 * y + 31 * pass + c);
                }
            }
        }
        image.memory.write_bytes(kPixels, input, 0);
        if (!alias) image.memory.fill(dst_address, size, std::array<uint8_t, 1>{0xff}, 0);
        call(kCopy, {kBuffer, drc ? 4u : 1u});
        image.memory.read_bytes(dst_address, actual, 0);
        test::require(actual == expected, "scan preserves pixels, refreshes aliased input and clears padding");
    }
}
} // namespace

int main() {
    for (bool drc : {false, true}) {
        for (bool alias : {false, true}) {
            check_scan(drc, false, alias);
            check_scan(drc, true, alias);
        }
    }
}
