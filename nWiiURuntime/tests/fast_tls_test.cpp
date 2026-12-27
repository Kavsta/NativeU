// nxmainrt: runtime/fast_tls.h on the host (thread_local emulation of the libnx user TLS slots): allocation, the
// layout self-check, per-thread isolation, empty slots on new threads, exhaustion.
#include "runtime/fast_tls.h"
#include "test_support.h"

#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

namespace ft = nwii::runtime::fasttls;

namespace {
void test_alloc_and_isolation() {
    const int a = ft::alloc();
    const int b = ft::alloc();
    test::require(a >= 0 && b >= 0 && a != b, "two distinct slots");
    test::require(ft::get(a) == nullptr && ft::get(b) == nullptr, "slots start empty (self_check restored them)");
    int x = 1, y = 2;
    ft::set(a, &x);
    ft::set(b, &y);
    test::require(ft::get(a) == &x && ft::get(b) == &y, "set / get per slot");
    std::atomic<int> bad{0};
    std::vector<std::thread> t;
    for (int i = 0; i < 6; ++i)
        t.emplace_back([&, i] {
            if (ft::get(a) != nullptr || ft::get(b) != nullptr) bad.fetch_add(1);  // new thread: empty
            int mine = i;
            ft::set(a, &mine);
            for (int k = 0; k < 10000; ++k)
                if (ft::get(a) != &mine) bad.fetch_add(1);
            if (ft::thread_key() == 0) bad.fetch_add(1);
        });
    for (auto& th : t) th.join();
    test::require(bad.load() == 0, "per-thread values, empty on new threads, non-zero keys");
    test::require(ft::get(a) == &x, "other threads never touched this thread's slot");
    ft::set(a, nullptr);
    ft::set(b, nullptr);
}

void test_keys_distinct() {
    const uintptr_t mine = ft::thread_key();
    uintptr_t other = 0;
    std::thread th([&] { other = ft::thread_key(); });
    th.join();
    test::require(mine != 0 && other != 0 && mine != other, "live threads have distinct keys");
    test::require(ft::thread_key() == mine, "key stable on a thread");
}

void test_self_check() {
    test::require(!ft::self_check(-1), "no slot: check fails");
    const int s = ft::alloc();
    test::require(s >= 0, "slot");
    int v = 0;
    ft::set(s, &v);
    test::require(!ft::self_check(s), "a slot that is not empty fails the check (stale / foreign value)");
    test::require(ft::get(s) == &v, "a failed check leaves the value");
    ft::set(s, nullptr);
    test::require(ft::self_check(s), "empty slot: check passes and leaves it empty");
    test::require(ft::get(s) == nullptr, "empty after the check");
}

void test_exhaustion() {
    ft::g_emul_fail.store(1);
    test::require(ft::alloc() == -1, "refused allocation returns -1");
    int last = 0;
    while ((last = ft::alloc()) >= 0) {
    }
    test::require(last == -1 && ft::alloc() == -1, "slots run out: -1, never an out-of-range index");
}
}  // namespace

int main() {
    test_alloc_and_isolation();
    test_keys_distinct();
    test_self_check();
    test_exhaustion();
    std::puts("fast_tls_test OK");
}
