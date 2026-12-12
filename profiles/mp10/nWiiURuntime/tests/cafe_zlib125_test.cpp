#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "test_support.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::CafeRuntime;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::ImportTarget;
using nwii::runtime::StopCategory;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kAdler32 = 0xC0001000;
constexpr uint32_t kUncompress = 0xC0001004;
constexpr uint32_t kSource = kData + 0x40;
constexpr uint32_t kDestination = kData + 0x80;
constexpr uint32_t kDestinationLength = kData + 0xD0;

ExecutionImage make_image() {
    ExecutionImage image;
    image.memory.map(kData, 0x200, {true, true, false});
    image.memory.map(kReturn, 4, {true, false, true},
                     {reinterpret_cast<const uint8_t*>("\x48\0\0\0"), 4});
    image.imports.emplace(kAdler32, ImportTarget{"zlib125", "adler32"});
    image.imports.emplace(kUncompress,
                          ImportTarget{"zlib125", "uncompress"});
    return image;
}

void test_adler32_through_import() {
    auto image = make_image();
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);

    constexpr std::string_view input = "Wikipedia";
    image.memory.write_bytes(kData + 0x10,
                             std::span<const uint8_t>(
                                 reinterpret_cast<const uint8_t*>(input.data()),
                                 input.size()),
                             0);
    CPUContext cpu{};
    cpu.pc = kAdler32;
    cpu.lr = kReturn;
    cpu.gpr[3] = 1;
    cpu.gpr[4] = kData + 0x10;
    cpu.gpr[5] = static_cast<uint32_t>(input.size());
    const auto stop = executor.run(cpu, 1);
    test::require(stop.category == StopCategory::instruction_budget &&
                      cpu.pc == kReturn && cpu.gpr[3] == 0x11E60398,
                  "adler32 computes the zlib checksum over guest bytes");

    cpu = {};
    cpu.pc = kAdler32;
    cpu.lr = kReturn;
    cpu.gpr[3] = 0xFFFFFFFF;
    cpu.gpr[4] = 0;
    cpu.gpr[5] = 17;
    const auto null_stop = executor.run(cpu, 1);
    test::require(null_stop.category == StopCategory::instruction_budget &&
                      cpu.pc == kReturn && cpu.gpr[3] == 1,
                  "adler32 with null input returns its initial value");
}

void test_uncompress_through_import() {
    auto image = make_image();
    CafeRuntime cafe(image);
    Executor executor(image);
    cafe.register_imports(executor);

    constexpr std::array<uint8_t, 44> compressed{
        0x78, 0x9C, 0x73, 0xCE, 0xCF, 0xC9, 0x2F, 0x52, 0x08, 0x2E, 0xC8,
        0x49, 0x2C, 0xCE, 0xB0, 0x52, 0xC8, 0xCC, 0x4B, 0xCB, 0x49, 0x2C,
        0x49, 0x55, 0x48, 0x2F, 0x4D, 0x2D, 0x2E, 0x51, 0x48, 0x2A, 0x4D,
        0x4B, 0x4B, 0x2D, 0x2A, 0xD6, 0x03, 0x00, 0xF4, 0x68, 0x0D, 0x4B,
    };
    constexpr std::string_view expected = "Color Splash: inflate guest buffers.";
    image.memory.write_bytes(kSource, compressed, 0);
    image.memory.write32(kDestinationLength,
                         static_cast<uint32_t>(expected.size()), 0);

    CPUContext cpu{};
    cpu.pc = kUncompress;
    cpu.lr = kReturn;
    cpu.gpr[3] = kDestination;
    cpu.gpr[4] = kDestinationLength;
    cpu.gpr[5] = kSource;
    cpu.gpr[6] = static_cast<uint32_t>(compressed.size());
    const auto stop = executor.run(cpu, 1);
    std::array<uint8_t, expected.size()> output{};
    image.memory.read_bytes(kDestination, output, 0);
    test::require(stop.category == StopCategory::instruction_budget &&
                      cpu.pc == kReturn && cpu.gpr[3] == 0 &&
                      image.memory.read32(kDestinationLength, 0) ==
                          expected.size() &&
                      std::equal(output.begin(), output.end(),
                                 expected.begin()),
                  "uncompress inflates a guest zlib stream and updates length");

    image.memory.write32(kDestinationLength, 4, 0);
    cpu = {};
    cpu.pc = kUncompress;
    cpu.lr = kReturn;
    cpu.gpr[3] = kDestination;
    cpu.gpr[4] = kDestinationLength;
    cpu.gpr[5] = kSource;
    cpu.gpr[6] = static_cast<uint32_t>(compressed.size());
    const auto short_stop = executor.run(cpu, 1);
    test::require(short_stop.category == StopCategory::instruction_budget &&
                      cpu.pc == kReturn &&
                      cpu.gpr[3] == static_cast<uint32_t>(-5) &&
                      image.memory.read32(kDestinationLength, 0) == 4,
                  "uncompress reports an undersized output buffer");
}

} // namespace

int main() {
    test_adler32_through_import();
    test_uncompress_through_import();
}
