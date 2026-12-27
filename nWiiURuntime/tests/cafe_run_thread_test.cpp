// OSRunThread on the default core threads (Cemu semantics): a fresh thread
// runs the entry, and so does one whose previous run ended (MORIBUND); a
// non-default thread is refused. Synthetic guest images only.
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/machine.h"
#include "test_support.h"

#include <array>
#include <cstdint>

namespace {
namespace abi = nwii::runtime::abi;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Machine;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kEntry = 0x02001000;
constexpr uint32_t kRunThread = 0xC0001000;
constexpr uint32_t kExitThread = 0xC0001004;
constexpr uint32_t kIsTerminated = 0xC0001008;
constexpr uint32_t kJobs = 0x10000000;
constexpr uint32_t kCaller = 0x02002000;

ExecutionImage make_image() {
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    std::array<uint8_t, 0x100> nops{};
    for (size_t i = 0; i < nops.size(); i += 4) nops[i] = 0x60;
    nops[nops.size() - 4] = 0x48;  // b .
    image.memory.map(kReturn, nops.size(), {true, false, true}, {nops.data(), nops.size()});
    // lis r4,0x1000; lwz r5,0(r4); addi r5,r5,1; stw r5,0(r4); blr: count jobs
    const uint8_t job[20] = {0x3C, 0x80, 0x10, 0x00, 0x80, 0xA4, 0x00, 0x00, 0x38, 0xA5,
                             0x00, 0x01, 0x90, 0xA4, 0x00, 0x00, 0x4E, 0x80, 0x00, 0x20};
    image.memory.map(kEntry, 0x100, {true, false, true}, {job, sizeof(job)});
    image.memory.map(kJobs, 0x1000, {true, true, false});
    // r3=r30 r4=r31, call OSRunThread via ctr, twice; store r3 at kJobs+0x10,
    // 1 at kJobs+0x14, then spin.
    const uint32_t caller[] = {0x7FC3F378, 0x7FE4FB78, 0x3D80C000, 0x618C1000, 0x7D8903A6,
                               0x4E800421, 0x7FC3F378, 0x7FE4FB78, 0x3D80C000, 0x618C1000,
                               0x7D8903A6, 0x4E800421, 0x3C801000, 0x90640010, 0x38A00001,
                               0x90A40014, 0x48000000};
    std::array<uint8_t, sizeof(caller)> code{};
    for (size_t i = 0; i < std::size(caller); ++i) {
        code[i * 4] = static_cast<uint8_t>(caller[i] >> 24);
        code[i * 4 + 1] = static_cast<uint8_t>(caller[i] >> 16);
        code[i * 4 + 2] = static_cast<uint8_t>(caller[i] >> 8);
        code[i * 4 + 3] = static_cast<uint8_t>(caller[i]);
    }
    image.memory.map(kCaller, 0x100, {true, false, true}, {code.data(), code.size()});
    image.memory.map(0x4FFF0000, 0x10000, {true, true, false});
    image.imports.emplace(kRunThread, nwii::runtime::ImportTarget{"coreinit", "OSRunThread"});
    image.imports.emplace(kIsTerminated,
                          nwii::runtime::ImportTarget{"coreinit", "OSIsThreadTerminated"});
    image.imports.emplace(kExitThread, nwii::runtime::ImportTarget{"coreinit", "OSExitThread"});
    return image;
}

uint32_t run_thread(Machine& machine, uint32_t thread) {
    auto& cpu = machine.main_context();
    cpu.running = true;
    cpu.pc = kRunThread;
    cpu.lr = kReturn;
    cpu.gpr[3] = thread;
    cpu.gpr[4] = kEntry;
    cpu.gpr[5] = 0;
    cpu.gpr[6] = 0;
    machine.run(1, 1);
    return cpu.gpr[3];
}

uint8_t state(ExecutionImage& image, uint32_t thread) {
    return image.memory.read8(thread + abi::kOsThreadStateOffset, 0);
}
}  // namespace

int main() {
    auto image = make_image();
    Machine machine(image);
    constexpr uint32_t core2 = abi::kDefaultThreadCore2;
    test::require(run_thread(machine, core2) == 1, "fresh default thread runs");
    for (int i = 0; i < 64 && state(image, core2) != abi::kThreadMoribund; ++i) {
        machine.run(256, 256);
    }
    test::require(state(image, core2) == abi::kThreadMoribund, "the job ran and ended");
    test::require(run_thread(machine, core2) == 1, "an ended default thread runs a new job");
    test::require(state(image, core2) == abi::kThreadReady, "and is ready again");
    for (int i = 0; i < 64 && state(image, core2) != abi::kThreadMoribund; ++i) {
        machine.run(256, 256);
    }
    test::require(state(image, core2) == abi::kThreadMoribund, "the second job ended too");
    test::require(image.memory.read32(kJobs, 0) == 2, "both jobs ran");

    // Two OSRunThread calls back to back: the first job has not run yet when
    // the second call comes (on hardware it would already have ended on its
    // own core). The caller waits for it to end, then the second job runs.
    auto& cpu = machine.main_context();
    cpu.running = true;
    cpu.pc = kCaller;
    cpu.gpr[30] = core2;
    cpu.gpr[31] = kEntry;
    for (int i = 0; i < 64 && image.memory.read32(kJobs + 0x14, 0) == 0; ++i) {
        machine.run(256, 256);
    }
    test::require(image.memory.read32(kJobs + 0x14, 0) == 1, "caller finished");
    test::require(image.memory.read32(kJobs + 0x10, 0) == 1, "second back-to-back call succeeds");
    for (int i = 0; i < 64 && state(image, core2) != abi::kThreadMoribund; ++i) {
        machine.run(256, 256);
    }
    test::require(image.memory.read32(kJobs, 0) == 4, "both back-to-back jobs ran");
    test::require(run_thread(machine, abi::kMainThread) == 0, "the main thread is refused");

    // OSIsThreadTerminated (Cemu): MORIBUND or NONE is terminated; a zeroed,
    // never-created thread object is NONE (no fault on the missing tag).
    auto is_terminated = [&](uint32_t thread) {
        auto& c = machine.main_context();
        c.running = true;
        c.pc = kIsTerminated;
        c.lr = kReturn;
        c.gpr[3] = thread;
        machine.run(1, 1);
        return c.gpr[3];
    };
    test::require(is_terminated(kJobs + 0x400) == 1, "never-created thread is terminated");
    test::require(is_terminated(core2) == 1, "ended job is terminated");
    test::require(is_terminated(abi::kMainThread) == 0, "running main thread is not");
    return 0;
}
