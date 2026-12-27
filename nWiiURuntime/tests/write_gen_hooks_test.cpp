// nxgen (write_gen.h): every write path that can feed the GPU bumps the write
// generation of the pages it touched, AFTER the bytes are stored:
//   - GuestMemory bulk writers (write_bytes, fill, move_bytes, write_bytes_bulk,
//     checked_span + mark_written), in the paged store and with the guest
//     arena / window (NWIIU_GMEM_FAST=1, the path the Switch window uses);
//   - HLE imports: DCFlushRange(NoSync), DCStoreRange(NoSync), DCInvalidateRange,
//     DCZeroRange, OSBlockMove, OSBlockSet, memcpy, memmove, memset;
//   - GX2Invalidate (a range, and no range = everything), DMAECopyMem /
//     DMAEFillMem (DMA), the FS byte-loop fallback;
//   - stream-out landing and readbacks write through write_bytes (renderer).
// Synthetic images only.
#undef NDEBUG
#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "runtime/machine.h"
#include "runtime/fs_read_bulk.h"
#include "runtime/memory.h"
#include "runtime/write_gen.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
using nwii::runtime::CafeRuntime;
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::Machine;
using nwii::runtime::GmemMode;
using nwii::runtime::GuestMemory;
using nwii::runtime::MemoryAccess;
using nwii::runtime::StopCategory;
namespace wgen = nwii::runtime::wgen;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kImport = 0xC0000000;
constexpr uint32_t kData = 0x10000000;   // 4 pages (below the default heap)
constexpr uint32_t kOther = 0x10100000;  // 4 pages

wgen::Map& map() { return *wgen::activate(); }

// generation of one page moved since `before`
bool moved(uint32_t address, uint32_t before) { return map().range_gen(address, 1) > before; }
uint32_t gen(uint32_t address, uint32_t size = 1) { return map().range_gen(address, size); }

void check_memory_writers(GmemMode mode, const char* name) {
    GuestMemory memory(mode);
    memory.map(kData, 0x4000, {true, true, false});
    memory.map(kOther, 0x4000, {true, true, false});
    const std::array<uint8_t, 16> bytes{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    std::string why;
    const auto expect = [&](bool ok, const char* what) {
        why = std::string(name) + ": " + what;
        test::require(ok, why);
    };

    uint32_t g = gen(kData + 0x10);
    const uint32_t g_page1 = gen(kData + 0x1000);
    const uint64_t mw = map().bumps(wgen::kSrcMemWrite);
    memory.write_bytes(kData + 0x10, bytes, 0);
    expect(moved(kData + 0x10, g) && memory.read8(kData + 0x10, 0) == 1, "write_bytes bumps");
    expect(map().bumps(wgen::kSrcMemWrite) == mw + 1, "write_bytes bumps exactly once (nxgen2: no mark_written double bump)");
    const uint64_t mf = map().bumps(wgen::kSrcMemWrite);
    memory.fill(kData + 0x200, 0x40, std::array<uint8_t, 1>{0}, 0);
    expect(map().bumps(wgen::kSrcMemWrite) == mf + 1, "fill bumps exactly once");
    expect(gen(kData + 0x1000) == g_page1, "write_bytes leaves other pages");

    g = gen(kData + 0x1FF8);
    const uint32_t g_next = gen(kData + 0x2000);
    memory.write_bytes(kData + 0x1FF8, bytes, 0);  // straddles pages 1 and 2
    expect(moved(kData + 0x1FF8, g) && moved(kData + 0x2000, g_next), "straddling write bumps both pages");

    g = gen(kData + 0x3000);
    const std::array<uint8_t, 1> zero{0};
    memory.fill(kData + 0x3000, 0x100, zero, 0);
    expect(moved(kData + 0x3000, g), "fill bumps");

    g = gen(kOther);
    if (memory.move_bytes(kOther, kData + 0x10, 16, 0)) {
        expect(moved(kOther, g) && memory.read8(kOther, 0) == 1, "move_bytes bumps the destination");
    }
    g = gen(kOther + 0x1000);
    if (memory.write_bytes_bulk(kOther + 0x1000, bytes, 0)) {
        expect(moved(kOther + 0x1000, g), "write_bytes_bulk bumps");
    }
    g = gen(kOther + 0x2000);
    if (uint8_t* p = memory.checked_span(kOther + 0x2000, 16, 0, MemoryAccess::write)) {
        p[0] = 0x77;
        expect(!moved(kOther + 0x2000, g), "a raw span write alone is not seen ...");
        memory.mark_written(kOther + 0x2000, 16);
        expect(moved(kOther + 0x2000, g), "... until mark_written (FS direct reads, lzma, scan copies)");
    }
    // FS fallback byte loop
    g = gen(kOther + 0x3000);
    nwii::runtime::fsbulk::copy_to_guest(memory, kOther + 0x3000, bytes.data(), bytes.size(), 0, false);
    expect(moved(kOther + 0x3000, g), "FS byte-loop copy bumps");
    // a faulting write_bytes still bumps (partial write possible)
    g = gen(kData + 0x3FF8);
    bool faulted = false;
    try {
        memory.write_bytes(kData + 0x3FF8, bytes, 0);  // runs past the mapping
    } catch (...) {
        faulted = true;
    }
    expect(faulted && moved(kData + 0x3FF8, g), "a faulting bulk write still bumps");
}

ExecutionImage make_image() {
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    constexpr std::array<uint8_t, 16> nops{0x60, 0, 0, 0, 0x60, 0, 0, 0, 0x60, 0, 0, 0, 0x60, 0, 0, 0};
    image.memory.map(kReturn, nops.size(), {true, false, true}, nops);
    image.memory.map(kData, 0x4000, {true, true, false});
    image.memory.map(kOther, 0x4000, {true, true, false});
    return image;
}

struct Hle {
    ExecutionImage image = make_image();
    std::vector<std::pair<std::string, std::string>> names;
    std::unique_ptr<Machine> machine;
    explicit Hle(std::vector<std::pair<std::string, std::string>> imports) : names(std::move(imports)) {
        for (size_t i = 0; i < names.size(); ++i)
            image.imports.emplace(kImport + 4 * static_cast<uint32_t>(i),
                                  nwii::runtime::ImportTarget{names[i].first, names[i].second});
        machine = std::make_unique<Machine>(image);
    }
    void call(const std::string& name, std::array<uint32_t, 4> args) {
        size_t i = 0;
        while (i < names.size() && names[i].second != name) ++i;
        test::require(i < names.size(), "import registered in the test");
        auto& cpu = machine->main_context();
        cpu.running = true;
        cpu.pc = kImport + 4 * static_cast<uint32_t>(i);
        cpu.lr = kReturn;
        for (size_t a = 0; a < args.size(); ++a) cpu.gpr[3 + a] = args[a];
        const auto stop = machine->run(1, 1);
        test::require(stop.category == StopCategory::instruction_budget, name + " returns normally");
    }
};

void check_hle_imports() {
    Hle h({{"coreinit", "DCFlushRange"},
           {"coreinit", "DCFlushRangeNoSync"},
           {"coreinit", "DCStoreRange"},
           {"coreinit", "DCStoreRangeNoSync"},
           {"coreinit", "DCInvalidateRange"},
           {"coreinit", "DCZeroRange"},
           {"coreinit", "OSBlockMove"},
           {"coreinit", "OSBlockSet"},
           {"coreinit", "memcpy"},
           {"coreinit", "memmove"},
           {"coreinit", "memset"},
           {"gx2", "GX2Invalidate"},
           {"dmae", "DMAECopyMem"},
           {"dmae", "DMAEFillMem"}});
    const auto bumps = [](wgen::Source s) { return map().bumps(s); };
    struct Case {
        const char* name;
        std::array<uint32_t, 4> args;
        uint32_t page;
        wgen::Source source;
    };
    const Case cases[] = {
        {"DCFlushRange", {kData, 0x20}, kData, wgen::kSrcDcFlush},
        {"DCFlushRangeNoSync", {kData + 0x1000, 0x20}, kData + 0x1000, wgen::kSrcDcFlush},
        {"DCStoreRange", {kData + 0x2000, 0x20}, kData + 0x2000, wgen::kSrcDcStore},
        {"DCStoreRangeNoSync", {kData + 0x3000, 0x20}, kData + 0x3000, wgen::kSrcDcStore},
        {"DCInvalidateRange", {kOther, 0x20}, kOther, wgen::kSrcDcInval},
        {"DCZeroRange", {kOther + 0x1000, 0x40}, kOther + 0x1000, wgen::kSrcDcZero},
        {"OSBlockMove", {kOther + 0x2000, kData, 0x40}, kOther + 0x2000, wgen::kSrcMemWrite},
        {"OSBlockSet", {kOther + 0x3000, 0xAB, 0x40}, kOther + 0x3000, wgen::kSrcMemWrite},
        {"memcpy", {kData + 0x100, kOther, 0x40}, kData + 0x100, wgen::kSrcMemWrite},
        {"memmove", {kData + 0x1100, kOther, 0x40}, kData + 0x1100, wgen::kSrcMemWrite},
        {"memset", {kData + 0x2100, 0x5A, 0x40}, kData + 0x2100, wgen::kSrcMemWrite},
        {"GX2Invalidate", {0x40 /*CPU_ATTRIBUTE_BUFFER*/, kData + 0x3100, 0x200}, kData + 0x3100,
         wgen::kSrcGx2Inval},
        {"DMAECopyMem", {kOther + 0x100, kData, 0x10, 0}, kOther + 0x100, wgen::kSrcDma},
        {"DMAEFillMem", {kOther + 0x1100, 0xDEADBEEF, 0x10}, kOther + 0x1100, wgen::kSrcDma},
    };
    for (const auto& c : cases) {
        const uint32_t before = gen(c.page);
        const uint64_t count = bumps(c.source);
        h.call(c.name, c.args);
        test::require(moved(c.page, before), std::string(c.name) + " bumps its range");
        test::require(bumps(c.source) > count, std::string(c.name) + " counted under its source");
    }
    test::require(h.image.memory.read32(kOther + 0x1100, 0) == 0xDEADBEEF, "DMAEFillMem wrote");
    // GX2Invalidate with no usable range (size -1 or 0): everything moves
    const uint32_t far = 0x10103F00;
    const uint32_t before = gen(far);
    const uint64_t all = bumps(wgen::kSrcGx2InvalAll);
    h.call("GX2Invalidate", {0x2 /*TEXTURE*/, 0, 0xFFFFFFFFu});
    test::require(moved(far, before) && bumps(wgen::kSrcGx2InvalAll) == all + 1,
                  "GX2Invalidate(-1) bumps everything");
    const uint32_t before2 = gen(far);
    h.call("GX2Invalidate", {0x2, kData, 0});
    test::require(moved(far, before2), "GX2Invalidate size 0 (no range) bumps everything");
    // mode 0 is not a notification
    const uint32_t before3 = gen(kData + 0x3F00);
    h.call("GX2Invalidate", {0, kData + 0x3F00, 0x10});
    test::require(!moved(kData + 0x3F00, before3), "GX2Invalidate mode 0 does nothing");
}

void check_off_is_free() {
    // with no map nothing is recorded (hooks are a null check); the map is
    // process-wide, so this runs first
    test::require(wgen::active() == nullptr, "no map before activation");
    GuestMemory memory(GmemMode::legacy);
    memory.map(kData, 0x1000, {true, true, false});
    const std::array<uint8_t, 4> b{1, 2, 3, 4};
    memory.write_bytes(kData, b, 0);
    wgen::note_write(kData, 4, wgen::kSrcDcFlush);
    wgen::note_all(wgen::kSrcGx2InvalAll);
    test::require(wgen::active() == nullptr, "hooks never create the map");
}
}  // namespace

int main() {
    check_off_is_free();
    wgen::activate();
    check_memory_writers(GmemMode::legacy, "paged store");
    check_memory_writers(GmemMode::arena, "arena");
    check_memory_writers(GmemMode::fast, "guest window (fast arena)");
    check_hle_imports();
    std::puts("write_gen_hooks_test ok");
    return 0;
}
