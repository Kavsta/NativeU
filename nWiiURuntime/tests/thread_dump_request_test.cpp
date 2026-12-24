// nxreview (2026-12-23): cross-thread guest thread dumps go through the scheduler (runtime/thread_dump_request.h).
// The Switch stall watchdog used to walk Machine::threads_ / pending_callbacks_ from its own thread while the guest
// ran. Run as `thread_dump_request_test <mode>`: 1 = cooperative, 3 = parallel guest cores.
//   mailbox : request -> one service -> one take; no request = no produce call; repeated requests coalesce;
//   machine : another host thread requests while a Machine runs; the scheduler services it (run loop / host_worker)
//             and the text names the guest threads; nothing is serviced without a request.
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/machine.h"
#include "runtime/thread_dump_request.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::GuestMemory;
using nwii::runtime::HleAction;
using nwii::runtime::ImportTarget;
using nwii::runtime::Machine;
using nwii::runtime::StopCategory;
using nwii::runtime::ThreadDumpMailbox;
namespace abi = nwii::runtime::abi;

void test_mailbox() {
    ThreadDumpMailbox box;
    int produced = 0;
    const auto produce = [&] {
        ++produced;
        return std::string("dump ") + std::to_string(produced);
    };
    uint64_t seen = 0;
    std::string out;
    test::require(!box.service(produce) && produced == 0, "no request: nothing produced");
    test::require(!box.take(seen, out), "no request: nothing to take");
    box.request();
    box.request();  // coalesces
    test::require(box.pending(), "request pending");
    test::require(box.service(produce) && produced == 1, "one service per request");
    test::require(!box.service(produce) && produced == 1, "request consumed");
    test::require(box.take(seen, out) && out == "dump 1", "dump taken");
    test::require(!box.take(seen, out), "taken once");
    box.request();
    test::require(box.service(produce) && box.take(seen, out) && out == "dump 2", "second request, second dump");
}

constexpr uint32_t kProg = 0x02000000;
constexpr uint32_t kDone = 0x02100000;
constexpr uint32_t kBlock = 0x10000800;
constexpr uint32_t kThreadOfCore[3] = {abi::kDefaultThreadCore0, 0, abi::kDefaultThreadCore2};

constexpr uint32_t d_form(uint32_t op, uint32_t rt, uint32_t ra, int32_t d) {
    return op << 26 | rt << 21 | ra << 16 | (static_cast<uint32_t>(d) & 0xFFFF);
}

// r20 = n << 16, count down to zero (a few hundred ms of guest work), then Done.
std::vector<uint8_t> spin_then_done(uint32_t base, uint32_t n_hi) {
    std::vector<uint32_t> w;
    w.push_back(d_form(15, 20, 0, static_cast<int32_t>(n_hi)));  // addis r20, 0, n_hi
    const uint32_t loop = base + static_cast<uint32_t>(w.size()) * 4;
    w.push_back(d_form(13, 20, 20, -1));                            // addic. r20, r20, -1
    const uint32_t here = base + static_cast<uint32_t>(w.size()) * 4;
    w.push_back(16u << 26 | 4u << 21 | 2u << 16 | ((loop - here) & 0xFFFC));  // bne loop
    const uint32_t at = base + static_cast<uint32_t>(w.size()) * 4;
    w.push_back(18u << 26 | ((kDone - at) & 0x03FFFFFC));                    // b Done
    std::vector<uint8_t> bytes;
    for (uint32_t x : w)
        for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(x >> s));
    bytes.resize(0x100, 0);
    return bytes;
}

void test_machine(uint32_t mode) {
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    image.memory.map(0x10000000, 0x10000, {true, true, false});
    image.memory.map(0x4FFF0000, 0x10000, {true, true, false});
    image.imports.emplace(kDone, ImportTarget{"test", "Done"});
    for (uint32_t core = 0; core < 3; ++core)
        image.memory.map(kProg + core * 0x100, 0x100, {true, false, true}, spin_then_done(kProg + core * 0x100, 0x30));
    auto machine = std::make_unique<Machine>(image);
    std::atomic<uint32_t> done{0};
    machine->executor().register_hle(kDone, [&](CPUContext&, GuestMemory&) {
        machine->block_current(kBlock + 4 * done.fetch_add(1));
        return HleAction::reschedule;
    });
    for (uint32_t core = 0; core < 3; ++core) {
        const uint32_t thread = core == 1 ? machine->main_thread_address() : kThreadOfCore[core];
        machine->context(thread).pc = kProg + core * 0x100;
        machine->set_thread_affinity(thread, static_cast<uint8_t>(1u << core));
        if (core != 1) machine->resume_thread(thread);
    }
    auto& box = nwii::runtime::thread_dump_mailbox();
    const uint64_t seq0 = box.sequence();
    std::atomic<bool> finished{false};
    std::string text;
    bool got = false;
    std::thread watchdog([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        box.request();
        uint64_t seen = seq0;
        while (!got && !finished.load()) {
            got = box.take(seen, text);
            if (!got) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (!got) got = box.take(seen, text);
    });
    const auto stop = machine->run(2'000'000'000, 64);
    finished.store(true);
    watchdog.join();
    test::require(stop.category == StopCategory::deadlock && done.load() == 3,
                  "machine: all three cores finish (stop: " + stop.reason + ")");
    if (!got) {
        // The request may have landed after the last scheduler turn (a very fast host): one more run services it.
        machine->run(1, 64);
        uint64_t seen = seq0;
        got = box.take(seen, text);
    }
    test::require(got, "machine: the scheduler serviced the cross-thread request");
    test::require(text.find("THREAD address=") != std::string::npos, "machine: the dump lists guest threads");
    test::require(text.find("THREAD-CALLBACKS") != std::string::npos, "machine: the dump lists callbacks");
    const uint64_t seq1 = box.sequence();
    test::require(seq1 == seq0 + 1, "machine: one request, one dump");
    test::require(!box.pending(), "machine: request consumed");
    std::printf("thread_dump_request_test mode %u: dump %zu bytes\n", mode, text.size());
}

}  // namespace

int main(int argc, char** argv) {
    const uint32_t mode = argc >= 2 ? static_cast<uint32_t>(std::atoi(argv[1])) : 1;
    setenv("NWIIU_GUEST_CORES", std::to_string(mode).c_str(), 1);
    unsetenv("NWIIU_HOST_THREADS");
    test_mailbox();
    test_machine(mode);
    std::puts("thread_dump_request_test: ok");
    return EXIT_SUCCESS;
}
