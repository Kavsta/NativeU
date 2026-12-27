// fable-L2 NWIIU_NX_AUDIO_OFFLOAD: the guest-thread / mix-worker hand-off (runtime/ax_offload.h), header only.
// Built twice: plain, and with -fsanitize=thread (ax_offload_pipe_tsan_test) so a race in the hand-off fails ctest.
#include "runtime/ax_offload.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace {
using namespace nwii::runtime;

void require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

struct Job {
    std::array<uint32_t, 512> input{};
    uint64_t seq{};
    uint64_t output{};
    uint64_t order{};
};

struct Context {
    uint64_t ran{};  // worker only
    bool slow{};
};

void run(void* context, Job& job) {
    auto& c = *static_cast<Context*>(context);
    uint64_t sum = job.seq;
    for (const uint32_t v : job.input) sum = sum * 31 + v;
    if (c.slow && job.seq % 7 == 0) std::this_thread::sleep_for(std::chrono::microseconds(300));
    job.output = sum;
    job.order = c.ran++;
}

uint64_t expected(uint64_t seq) {
    uint64_t sum = seq;
    for (uint32_t i = 0; i < 512; ++i) sum = sum * 31 + static_cast<uint32_t>(seq * 2654435761u + i);
    return sum;
}

// The AX pattern: at frame n fill + post job n, then take job n - delay.
void pipeline(uint32_t delay, uint32_t frames, bool slow_worker, bool slow_producer, uint32_t spins) {
    Context context;
    context.slow = slow_worker;
    axoff::Pipeline<Job, axoff::kRing> pipe;
    pipe.start(&run, &context);
    require(pipe.started(), "worker started");
    uint64_t blocked = 0;
    for (uint64_t n = 0; n < frames; ++n) {
        Job& job = pipe.slot(n);
        job.seq = n;
        for (uint32_t i = 0; i < 512; ++i) job.input[i] = static_cast<uint32_t>(n * 2654435761u + i);
        require(pipe.posted() == n, "job numbers follow the posts");
        pipe.post();
        if (n >= delay) {
            const uint64_t want = n - delay;
            blocked += pipe.wait(want, spins);
            const Job& result = pipe.slot(want);
            require(result.seq == want && result.output == expected(want), "the result of job n - delay, intact");
            require(result.order == want, "jobs run in order, once each");
        }
        if (slow_producer && n % 5 == 0) std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    pipe.drain();
    require(pipe.done() == frames, "drain finishes every posted job");
    pipe.stop();
    require(!pipe.started() && context.ran == frames, "stop joins after the last job");
    std::printf("pipe delay=%u frames=%u slow_worker=%d slow_producer=%d spins=%u blocked=%llu\n", delay, frames,
                slow_worker, slow_producer, spins, static_cast<unsigned long long>(blocked));
}

// The producer role moves between host threads from frame to frame (AX stages are serialised, not pinned).
void migrating_producer() {
    Context context;
    axoff::Pipeline<Job, axoff::kRing> pipe;
    pipe.start(&run, &context);
    constexpr uint32_t delay = 2;
    uint64_t n = 0;
    for (uint32_t round = 0; round < 40; ++round) {
        std::thread producer([&] {
            for (uint32_t k = 0; k < 25; ++k, ++n) {
                Job& job = pipe.slot(n);
                job.seq = n;
                for (uint32_t i = 0; i < 512; ++i) job.input[i] = static_cast<uint32_t>(n * 2654435761u + i);
                pipe.post();
                if (n >= delay) {
                    pipe.wait(n - delay);
                    require(pipe.slot(n - delay).output == expected(n - delay), "hand-over across producer threads");
                }
            }
        });
        producer.join();
    }
    pipe.stop();
    require(context.ran == n, "all jobs ran");
}

void restart() {
    Context context;
    axoff::Pipeline<Job, axoff::kRing> pipe;
    pipe.drain();  // nothing posted, not started: returns
    for (uint32_t round = 0; round < 3; ++round) {
        pipe.start(&run, &context);
        const uint64_t base = pipe.posted();
        for (uint64_t n = base; n < base + 5; ++n) {
            pipe.slot(n).seq = n;
            pipe.post();
        }
        pipe.stop();
        require(pipe.done() == base + 5, "stop runs what was posted");
    }
}

void words() {
    using axoff::Mode;
    require(axoff::parse_mode(nullptr) == Mode::off && axoff::parse_mode("") == Mode::off &&
            axoff::parse_mode("0") == Mode::off && axoff::parse_mode("off") == Mode::off &&
            axoff::parse_mode("yes") == Mode::off, "off unless named");
    require(axoff::parse_mode("1") == Mode::thread && axoff::parse_mode("thread") == Mode::thread, "thread");
    require(axoff::parse_mode("2") == Mode::lean && axoff::parse_mode("lean") == Mode::lean &&
            axoff::parse_mode("inline") == Mode::lean, "lean");
    require(axoff::parse_delay(nullptr) == axoff::kDefaultDelay && axoff::parse_delay("") == axoff::kDefaultDelay &&
            axoff::parse_delay("0") == axoff::kDefaultDelay && axoff::parse_delay("13") == axoff::kDefaultDelay &&
            axoff::parse_delay("x") == axoff::kDefaultDelay && axoff::parse_delay("4x") == axoff::kDefaultDelay,
            "bad delay = default");
    require(axoff::parse_delay("1") == 1 && axoff::parse_delay("12") == 12 && axoff::parse_delay("6") == 6, "delay");
    require(axoff::kRing > axoff::kMaxDelay + 1, "a consumed slot is never the one being filled");
}
}  // namespace

int main() {
    words();
    pipeline(1, 4000, false, false, 2000);
    pipeline(2, 4000, false, true, 2000);
    pipeline(2, 1500, true, false, 0);     // the producer blocks on the worker
    pipeline(12, 3000, true, true, 50);
    migrating_producer();
    restart();
    std::printf("ax_offload_pipe_test OK\n");
    return 0;
}
