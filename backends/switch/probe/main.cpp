#include "benchmark.hpp"
#include "synthetic.hpp"
#include <cstdio>
#ifdef __SWITCH__
#include <switch.h>
#else
#include <chrono>
#endif

static std::uint64_t ticks() {
#ifdef __SWITCH__
    return armGetSystemTick();
#else
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}

int main() {
#ifdef __SWITCH__
    consoleInit(nullptr);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad{};
    padInitializeDefault(&pad);
    const auto freq = armGetSystemTickFreq();
#else
    constexpr auto freq = 1000000000ull;
#endif
    std::printf("NativeU | isolated memory probe | A scalar, B grouped\n");
#ifdef __SWITCH__
    consoleUpdate(nullptr);
#endif
    nativeu::probe::Synthetic job;
    unsigned n = 0;
    const bool matched = nativeu::probe::benchmark(job, ticks, [&](nativeu::probe::Sample sample) {
        std::printf("%u %c %9.3f ms  %016llx\n", ++n, sample.grouped ? 'B' : 'A',
                    1000.0 * sample.ticks / freq, (unsigned long long)sample.fingerprint);
    });
    const bool ok = matched && job.fingerprint() == 0x53b61bdff84d3cd5ull;
    std::printf("%s | %u measured passes\n", ok ? "PASS" : "FAIL", n);
#ifdef __SWITCH__
    std::printf("Press + to exit.\n");
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(nullptr);
    }
    consoleExit(nullptr);
#endif
    return ok ? 0 : 1;
}
