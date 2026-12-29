#include "release_clock.h"
#include <cassert>
#include <cstdio>
#include <thread>

int main() {
    pmcsclock::History history;
    assert(history.time_of(1, 1, 33, 57, 16) == 57); // No completion yet.
    history.publish(1, 3);
    assert(history.time_of(1, 1, 33, 57, 16) == 33); // Due tick bounds early completion.
    assert(history.time_of(1, 4, 33, 57, 16) == 57);
    assert(history.time_of(1, 1, 33, 42, 16) == 42);
    assert(history.time_of(1, 1, 33, 140, 16) == 140); // Ignore stale sample.
    assert(history.time_of(1, 1, 33, 90, 16) == 58); // At most one frame of credit.
    history.publish(9, 47);
    assert(history.time_of(1, 1, 33, 57, 16) == 57); // Ring slot reused.
    assert(history.time_of(9, 1, 33, 57, 16) == 47);
    assert(history.time_of(9, 1, 8, 45, 16) == 45);
    std::thread writer([&] {
        for (int i = 10; i < 1000000; ++i) history.publish(i, i * 10);
    });
    for (int i = 10; i < 1000000; ++i) {
        const auto time = history.time_of(i, i * 10 - 1, i * 10 - 5, i * 10 + 20, 16);
        assert(time == i * 10 || time == i * 10 + 20);
    }
    writer.join();
    puts("Passed completion bounds and concurrent ring checks.");
}
