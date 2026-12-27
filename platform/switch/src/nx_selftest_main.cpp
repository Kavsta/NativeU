// nxm1 on-target self-test (synthetic data only, no game): platform layer + runtime pieces under Horizon.
// Prints "nxm1-selftest: PASS n/n" and NXDONE; frames to sdmc:/nxport/selftest_*.ppm.
#include "nx/granule_map.h"
#include "nx/nx_platform.h"
#include "nx/nx_present.h"
#include "runtime/memory.h"

#include <switch.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace {
int g_pass = 0, g_total = 0;
void check(bool ok, const char* what) {
    ++g_total;
    if (ok) ++g_pass;
    nwii::nx::log("nxm1-selftest: %s %s", ok ? "ok  " : "FAIL", what);
}
}  // namespace

int main(int, char**) {
    using namespace nwii;
    mkdir("sdmc:/nxport", 0777);
    nx::log_open("sdmc:/nxport/selftest_log.txt");
    const auto totals = nx::memory_totals();
    nx::log("nxm1-selftest: start total=%llu MiB used=%llu MiB alias=%llu MiB sysres=%llu KiB",
            (unsigned long long)(totals.total >> 20), (unsigned long long)(totals.used >> 20),
            (unsigned long long)(totals.alias_region >> 20), (unsigned long long)(totals.system_resource >> 10));

    // env file
    if (FILE* f = std::fopen("sdmc:/nxport/selftest_env.txt", "w")) {
        std::fputs("# comment\nNXM1_A=1\nNXM1_B=two words\n\nbad line\n", f);
        std::fclose(f);
    }
    check(nx::load_env_file("sdmc:/nxport/selftest_env.txt") == 2 && std::getenv("NXM1_A") &&
              std::strcmp(std::getenv("NXM1_B"), "two words") == 0,
          "env file K=V");

    // mmap emulation: small anonymous map is zeroed, page aligned, writable
    auto* p = static_cast<uint8_t*>(mmap(nullptr, 10000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0));
    bool zero = p != MAP_FAILED && (reinterpret_cast<uintptr_t>(p) & 0xFFF) == 0;
    for (int i = 0; zero && i < 10000; ++i) zero = p[i] == 0;
    if (p != MAP_FAILED) {
        p[9999] = 7;
        munmap(p, 10000);
    }
    check(zero, "mmap anon small: aligned + zeroed");

    // guest window: on Ryujinx (no system resource for NROs) the alias commit is refused -> MAP_FAILED
    setenv("NWIIU_NX_WINDOW", "eager", 1);
    void* win = mmap(nullptr, (uint64_t{1} << 32) + (1 << 20), PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    const auto ws = nx::window_stats();
    nx::log("nxm1-selftest: window %s base=%p committed=%llu MiB", win == MAP_FAILED ? "refused (legacy store)" : "ok",
            win, (unsigned long long)(ws.committed_bytes >> 20));
    if (win != MAP_FAILED) {
        check(nx::window_commit(static_cast<uint8_t*>(win) + 0x10000000, 0x400000), "window eager commit 4 MiB");
        static_cast<uint8_t*>(win)[0x10000000 + 5] = 9;
        check(static_cast<uint8_t*>(win)[0x10000000 + 5] == 9, "window rw");
        munmap(win, 0);
    } else {
        check(true, "window refused cleanly (MAP_FAILED, no crash)");
    }

    // granule map
    nx::GranuleMap map(64ull << 20, 2ull << 20);
    const auto runs = map.missing(3ull << 20, 4ull << 20);
    check(runs.size() == 1 && runs[0].first == 1 && runs[0].count == 3, "granule runs");

    // runtime guest memory in the default (legacy page-table) mode, big-endian accessors
    {
        runtime::GuestMemory memory;
        memory.map(0x10000000, 0x200000, {true, true, false});
        memory.write32(0x10000010, 0x11223344, 0);
        check(memory.read32(0x10000010, 0) == 0x11223344 && memory.read8(0x10000010, 0) == 0x11,
              "GuestMemory legacy map/read/write (BE)");
    }

    // runtime guest memory in fast (arena) mode: the arena is the Horizon window, map() commits it
    {
        runtime::GuestMemory memory(runtime::GmemMode::fast);
        const bool arena = memory.has_arena();
        nx::log("nxm1-selftest: fast GuestMemory arena=%d", arena);
        if (arena) {
            memory.map(0x10000000, 0x01000000, {true, true, false});  // 16 MiB "MEM2"
            memory.map(0xF4000000, 0x00200000, {true, true, false});  // "MEM1"
            memory.write32(0x10FFFFFC, 0xCAFEF00D, 0);
            memory.write32(0xF4000040, 0x01020304, 0);
            const auto w = nx::window_stats();
            nx::log("nxm1-selftest: window committed=%llu MiB", (unsigned long long)(w.committed_bytes >> 20));
            check(memory.read32(0x10FFFFFC, 0) == 0xCAFEF00D && memory.read32(0xF4000040, 0) == 0x01020304 &&
                      w.committed_bytes >= (18ull << 20) && w.committed_bytes <= (24ull << 20),
                  "GuestMemory fast arena on the Horizon window (eager commit per map)");
        } else {
            check(true, "fast GuestMemory fell back to legacy (no window on this host)");
        }
    }

    // threads: std::thread on libnx pthreads
    int value = 0;
    std::thread t([&] { value = 42; });
    t.join();
    check(value == 42, "std::thread");

    // deko3d presenter: gradient, read back, compare
    {
        nx::Presenter presenter;
        std::vector<uint8_t> rgba(size_t{nx::Presenter::kWidth} * nx::Presenter::kHeight * 4);
        for (uint32_t y = 0; y < nx::Presenter::kHeight; ++y)
            for (uint32_t x = 0; x < nx::Presenter::kWidth; ++x) {
                uint8_t* px = &rgba[(size_t{y} * nx::Presenter::kWidth + x) * 4];
                px[0] = uint8_t(x * 255 / 1279); px[1] = uint8_t(y * 255 / 719); px[2] = 128; px[3] = 255;
            }
        for (int i = 0; i < 30; ++i) presenter.present_rgba(rgba.data(), nx::Presenter::kWidth, nx::Presenter::kHeight);
        std::vector<uint8_t> back;
        const bool rb = presenter.read_back(back);
        const bool same = rb && back.size() == rgba.size() && std::memcmp(back.data(), rgba.data(), back.size()) == 0;
        if (rb) nx::write_ppm("sdmc:/nxport/selftest_present.ppm", back.data(), 1280, 720, 4);
        check(same, "deko3d present_rgba + read back bit-exact");
    }

    nx::log("nxm1-selftest: PASS %d/%d", g_pass, g_total);
    nx::log("nxm1-selftest: NXDONE");
    nx::log_close();
    return g_pass == g_total ? 0 : 1;
}
