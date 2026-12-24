// nu-pad fast path: SeqLatch (lock-free latest-state handoff), PadPoller (own
// thread, published state, unplug neutral, stop), merge_pad_samples. Synthetic
// samplers, no SDL.
#undef NDEBUG
#include "runtime/pad_latch.h"
#include "runtime/pad_poller.h"
#include "test_support.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

using namespace nwii::runtime;
using namespace std::chrono_literals;

namespace {
// A pattern where every field derives from one counter, so a torn read is visible. Floats use the low 23 bits so
// they stay exact (the stress writer passes 2^24 publishes in well under a second; float(n) and float(n + 1) are the
// same float above that, which hid tears between neighbouring publishes).
float pf(uint32_t n) { return float(n & 0x7FFFFFu); }
VpadInput pattern(uint32_t n) {
    VpadInput v;
    v.buttons = n;
    v.sticks = {pf(n), pf(n) + 1, pf(n) + 2, pf(n) + 3};
    v.acceleration = {pf(n), pf(n), pf(n)};
    v.gyro = {pf(n), pf(n), pf(n)};
    v.touch = {uint16_t(n), uint16_t(n >> 16), (n & 1) != 0};
    return v;
}
bool consistent(const VpadInput& v) {
    const float n = pf(v.buttons);
    return v.sticks[0] == n && v.sticks[1] == n + 1 && v.sticks[2] == n + 2 && v.sticks[3] == n + 3 &&
           v.acceleration[0] == n && v.acceleration[1] == n && v.acceleration[2] == n && v.gyro[0] == n &&
           v.gyro[1] == n && v.gyro[2] == n && v.touch.x == uint16_t(v.buttons) &&
           v.touch.y == uint16_t(v.buttons >> 16) && v.touch.down == ((v.buttons & 1) != 0);
}
bool is_neutral(const VpadInput& v) {
    const VpadInput z{};
    return v.buttons == 0 && v.sticks == z.sticks && v.acceleration == z.acceleration && v.gyro == z.gyro &&
           v.touch.x == 0 && v.touch.y == 0 && !v.touch.down;
}
// nxseqlock: what the stress reader may legally see -- the empty latch's neutral state (the reader can run before
// the writer's first publish; a loaded machine starts the writer thread late) or one whole publish. The old check
// called the neutral state torn: pad_fast_test 'no torn reads' flaked under load (laptop PM ctest, nxpc2).
bool whole_read(const VpadInput& v) { return v.buttons == 0 ? is_neutral(v) : consistent(v); }
}  // namespace

int main() {
    // --- SeqLatch: default, latest wins ---
    {
        SeqLatch<VpadInput> latch;
        test::require(latch.load().buttons == 0 && latch.publishes() == 0, "empty latch is neutral");
        latch.publish(pattern(7));
        latch.publish(pattern(9));
        test::require(latch.load().buttons == 9 && consistent(latch.load()), "latest publish wins");
        test::require(latch.publishes() == 2, "publish count");
    }
    // --- SeqLatch: a hammering writer never yields a torn read ---
    {
        SeqLatch<VpadInput> latch;
        // nxseqlock regression: a read before the first publish is not a torn read (deterministic; the race that
        // hit it is only the reader thread starting before the writer).
        test::require(whole_read(latch.load()), "pre-publish neutral read is whole");
        test::require(!whole_read([] { VpadInput t = pattern(5); t.sticks[2] = pattern(6).sticks[2]; return t; }()),
                      "a mixed read is caught");
        test::require(!whole_read([] { VpadInput t = pattern(1u << 24); t.gyro[1] = pf((1u << 24) + 1); return t; }()),
                      "a tear above 2^24 publishes is caught");
        std::atomic<bool> stop{false};
        std::atomic<uint64_t> torn{0}, reads{0}, backwards{0};
        std::thread writer([&] {
            for (uint32_t n = 1; !stop.load(); ++n) latch.publish(pattern(n));
        });
        std::thread reader([&] {
            uint32_t last = 0;
            while (!stop.load()) {
                const VpadInput v = latch.load();
                if (!whole_read(v)) torn.fetch_add(1);
                if (v.buttons < last) backwards.fetch_add(1);
                last = v.buttons;
                reads.fetch_add(1);
            }
        });
        std::this_thread::sleep_for(400ms);
        stop.store(true);
        writer.join();
        reader.join();
        std::fprintf(stderr, "SeqLatch stress: %llu reads, %llu publishes\n",
                     (unsigned long long)reads.load(), (unsigned long long)latch.publishes());
        test::require(reads.load() > 1000 && latch.publishes() > 1000, "stress made progress");
        test::require(torn.load() == 0, "no torn reads");
        test::require(backwards.load() == 0, "reads never go back in time");
    }
    // --- merge_pad_samples ---
    {
        VpadInput main, pad;
        main.buttons = 0x8000;           // A from the keyboard
        pad.buttons = 0x4000;            // B from the pad
        pad.sticks = {0.6F, 0.0F, 0.0F, 0.9F};
        main.sticks = {0.0F, 0.0F, 0.0F, 0.0F};
        auto m = merge_pad_samples(main, pad);
        test::require(m.buttons == 0xC000, "buttons are ORed");
        test::require(m.sticks[0] == 0.6F && m.sticks[3] == 0.9F, "pad sticks used when the main one is idle");
        main.sticks = {1.0F, 0.0F, 0.0F, 0.0F};  // keyboard pushes full right
        pad.sticks = {-1.0F, 0.0F, 0.0F, 0.0F};  // pad full left, equal magnitude
        m = merge_pad_samples(main, pad);
        test::require(m.sticks[0] == 1.0F, "tie goes to the main (keyboard) sample");
        main.sticks = {0.3F, 0.0F, 0.0F, 0.0F};
        m = merge_pad_samples(main, pad);
        test::require(m.sticks[0] == -1.0F, "larger magnitude wins (DSU vs pad)");
    }
    // --- PadPoller: publishes on its own thread, decoupled from the reader ---
    {
        std::atomic<uint32_t> value{0};
        std::atomic<bool> plugged{true};
        PadPoller poller;
        poller.start([&](VpadInput& out) {
            out = pattern(value.load());
            return plugged.load();
        }, 500, 5000);
        test::require(poller.running(), "poller running");
        // Change the source, measure how long until the latch shows it (no main-thread pump).
        uint64_t worst_us = 0;
        for (uint32_t n = 1; n <= 40; ++n) {
            const auto t0 = std::chrono::steady_clock::now();
            value.store(n);
            while (poller.latest().buttons != n) {
                if (std::chrono::steady_clock::now() - t0 > 500ms) test::require(false, "pad change reaches the latch");
                std::this_thread::yield();
            }
            const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                std::chrono::steady_clock::now() - t0).count();
            worst_us = std::max<uint64_t>(worst_us, us);
            test::require(consistent(poller.latest()), "published state consistent");
            std::this_thread::sleep_for(3ms);
        }
        std::fprintf(stderr, "PadPoller change->latch worst %llu us (period 500 us), polls %llu max_gap %llu us\n",
                     (unsigned long long)worst_us, (unsigned long long)poller.polls(),
                     (unsigned long long)poller.max_gap_us());
        test::require(worst_us < 100000, "change reaches the latch within 100 ms even on a loaded machine");
        // Unplug: neutral once, then stays neutral and the poller idles.
        plugged.store(false);
        const auto t0 = std::chrono::steady_clock::now();
        while (poller.latest().buttons != 0) {
            if (std::chrono::steady_clock::now() - t0 > 500ms) test::require(false, "unplug publishes neutral");
            std::this_thread::yield();
        }
        const uint64_t after = poller.latch().publishes();
        std::this_thread::sleep_for(60ms);
        test::require(poller.latch().publishes() == after, "no publishes while no pad is connected");
        // Replug.
        value.store(77);
        plugged.store(true);
        const auto t1 = std::chrono::steady_clock::now();
        while (poller.latest().buttons != 77) {
            if (std::chrono::steady_clock::now() - t1 > 500ms) test::require(false, "replug picked up");
            std::this_thread::yield();
        }
        poller.stop();
        test::require(!poller.running(), "poller stopped");
        poller.stop();  // idempotent
        const uint64_t polls = poller.polls();
        std::this_thread::sleep_for(20ms);
        test::require(poller.polls() == polls, "no polling after stop");
    }
    std::puts("pad_fast_test ok");
    return 0;
}
