#pragma once
#include "runtime/thr_census.h"
// nxbench (NWIIU_NX_BENCH=1): the Switch side of nx/selfbench.h. All calls do nothing while the word is off.
#include <switch.h>

#include <cstdint>
#include <string>

#include "nx/fake_hid.h"
#include "nx/selfbench.h"

namespace nwii::nx::selfbench {

// main(), after env.txt: reads the words; when on, sets the route and census words and drops EXIT_SWAP / captures.
// false = this process only started a chain (or could not): leave main() now.
bool arm(int argc, char** argv, const char* title_dir);
bool enabled();
// Game thread, before the Machine: the copy of the save the game must use (throws: never fall back to the real save).
std::string prepare_save(const std::string& title_dir);
// Once per main-loop turn; true = the report is written, leave the loop.
bool tick();

// Around a blocking GPU wait.
struct GpuWait {
    uint64_t t0;
    nwii::runtime::thrcensus::Scope census{nwii::runtime::thrcensus::kFence};  // nxsync28: blk: fence
    GpuWait() : t0(g_probe.recording.load(std::memory_order_relaxed) ? armGetSystemTick() : 0) {}
    ~GpuWait() {
        if (t0 != 0) g_probe.gpu_wait_ticks.fetch_add(armGetSystemTick() - t0, std::memory_order_relaxed);
    }
};

}  // namespace nwii::nx::selfbench
