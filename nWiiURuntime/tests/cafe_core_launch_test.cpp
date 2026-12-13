#include "runtime/cafe_abi.h"
#include "runtime/machine.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

namespace {
using namespace nwii::runtime;

std::atomic<unsigned> arrived{}, finished{};
std::atomic<bool> failed{};
std::array<std::thread::id, 3> workers;

// Rendezvous in native guest code, outside the serialized HLE handlers.
// Sequentially visiting all three cores cannot satisfy this test.
void rendezvous(CPUContext& cpu, GuestMemory&) {
    const auto slot = cpu.gpr[7];
    if (slot >= workers.size() || cpu.gpr[3] != slot) {
        failed = true;
    } else {
        workers[slot] = std::this_thread::get_id();
        arrived.fetch_or(1u << slot);
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::seconds(2);
        while (arrived.load() != 7 && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::yield();
        }
        if (arrived.load() != 7) failed = true;
        finished.fetch_or(1u << slot);
    }
    ++cpu.instruction_count;
    cpu.pc += 4;
}
} // namespace

int main() {
    using namespace nwii::runtime;
    constexpr uint32_t query = 0xC0100000;
    constexpr uint32_t code = 0x02000000;
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    constexpr std::array<uint8_t, 8> nops{0x60, 0, 0, 0, 0x60, 0, 0, 0};
    image.memory.map(code, nops.size(), {true, false, true}, nops);
    image.imports.emplace(query, ImportTarget{"coreinit", "OSGetCoreId"});
    Machine machine(image);
    machine.executor().register_native(code, 1, rendezvous);
    constexpr std::array<uint32_t, 3> threads{
        abi::kDefaultThreadCore0, abi::kMainThread, abi::kDefaultThreadCore2};
    for (unsigned slot = 0; slot < threads.size(); ++slot) {
        auto& cpu = machine.context(threads[slot]);
        cpu.pc = query;
        cpu.lr = code;
        cpu.gpr[7] = slot;
        cpu.running = true;
        if (slot != 1) machine.resume_thread(threads[slot]);
    }
    // The budget stops further scheduling. All in-flight slices must finish.
    const auto stop = machine.run(1, 1);
    if (failed || finished.load() != 7 || workers[0] == workers[1] ||
        workers[1] == workers[2] || workers[0] == workers[2] ||
        stop.category != StopCategory::instruction_budget) {
        std::fprintf(stderr, "Cafe rendezvous failed, arrived=%u finished=%u\n",
                     arrived.load(), finished.load());
        return 1;
    }
}
