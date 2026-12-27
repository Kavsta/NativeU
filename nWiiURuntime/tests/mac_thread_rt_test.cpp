// macbest: NWIIU_MAC_THREAD_RT (runtime/mac_thread_rt.h): word parsing, tick maths, role mapping, and on Apple the
// policy really lands on a thread (read back through thread_policy_get / qos_class_self). Synthetic, no game.
#include "runtime/mac_thread_rt.h"

#include <cmath>
#include <cstdio>
#include <thread>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

using namespace nwii::runtime;
using macrt::Mode;
using threadrole::Role;

int main() {
    // off: unset, "0", "off", "", unknown
    for (const char* w : {static_cast<const char*>(nullptr), "0", "off", "", "fast", "RT"})
        CHECK(macrt::parse(w, "60", "50").mode == Mode::off);
    CHECK(macrt::parse("qos", nullptr, nullptr).mode == Mode::qos);
    CHECK(macrt::parse("rt", nullptr, nullptr).mode == Mode::rt);
    CHECK(macrt::parse("1", nullptr, nullptr).mode == Mode::rt);
    // period from the flip cap; nonsense caps keep 60
    CHECK(std::fabs(macrt::parse("rt", "30", nullptr).period_ms - 33.333) < 0.01);
    CHECK(std::fabs(macrt::parse("rt", "0", nullptr).period_ms - 16.667) < 0.01);
    CHECK(std::fabs(macrt::parse("rt", "x", nullptr).period_ms - 16.667) < 0.01);
    CHECK(std::fabs(macrt::parse("rt", "5000", nullptr).period_ms - 16.667) < 0.01);
    // computation percent clamps to the default outside 5..95
    CHECK(macrt::parse("rt", nullptr, "70").comp_pct == 70);
    CHECK(macrt::parse("rt", nullptr, "99").comp_pct == 50);
    CHECK(macrt::parse("rt", nullptr, "0").comp_pct == 50);
    // ticks: Apple Silicon timebase 125/3 (24 MHz), 60 fps, 50 %
    {
        const auto t = macrt::ticks_for(macrt::parse("rt", "60", "50"), 125, 3);
        CHECK(t.period >= 399999 && t.period <= 400001);       // 16.667 ms / 41.667 ns
        CHECK(t.computation >= 199999 && t.computation <= 200001);
        CHECK(t.constraint == t.period);
        const auto one = macrt::ticks_for(macrt::parse("rt", "60", "50"), 1, 1);  // ns timebase (Intel)
        CHECK(one.period >= 16666666 && one.period <= 16666667);
        CHECK(macrt::ticks_for(macrt::parse("rt", "60", "50"), 0, 1).period == 0);
    }
    // roles: rt = guest + render, qos = render only, never the pools / audio / resolve helper
    CHECK(macrt::applies(Mode::rt, Role::guest) && macrt::applies(Mode::rt, Role::render));
    CHECK(!macrt::applies(Mode::rt, Role::worker) && !macrt::applies(Mode::rt, Role::audio) &&
          !macrt::applies(Mode::rt, Role::loader) && !macrt::applies(Mode::rt, Role::resolve));
    CHECK(macrt::applies(Mode::qos, Role::render) && !macrt::applies(Mode::qos, Role::guest));
    CHECK(!macrt::applies(Mode::off, Role::render) && !macrt::applies(Mode::off, Role::guest));
    // maccores: parallel guest cores give the guest policy to the Cafe core 1 worker only, and only in rt mode
    CHECK(macrt::worker_gets_guest_policy(Mode::rt, true));
    CHECK(!macrt::worker_gets_guest_policy(Mode::rt, false));
    CHECK(!macrt::worker_gets_guest_policy(Mode::qos, true));
    CHECK(!macrt::worker_gets_guest_policy(Mode::off, true));
#if defined(__APPLE__)
    // The time-constraint policy lands on the thread that asks for it (read back), only for its roles.
    {
        bool applied = false, worker_applied = true;
        thread_time_constraint_policy_data_t got{};
        std::thread([&] {
            const auto cfg = macrt::parse("rt", "60", "50");
            worker_applied = macrt::apply_self(cfg, Role::worker);
            applied = macrt::apply_self(cfg, Role::guest);
            mach_msg_type_number_t n = THREAD_TIME_CONSTRAINT_POLICY_COUNT;
            boolean_t get_default = 0;
            thread_policy_get(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                              reinterpret_cast<thread_policy_t>(&got), &n, &get_default);
        }).join();
        CHECK(!worker_applied);
        CHECK(applied);
        mach_timebase_info_data_t tb{};
        mach_timebase_info(&tb);
        const auto want = macrt::ticks_for(macrt::parse("rt", "60", "50"), tb.numer, tb.denom);
        CHECK(got.period == want.period && got.computation == want.computation && got.constraint == want.constraint);
        CHECK(got.preemptible == 1);
    }
    // qos mode: render role gets user-interactive; a plain thread keeps its class
    {
        qos_class_t before = QOS_CLASS_UNSPECIFIED, after = QOS_CLASS_UNSPECIFIED, plain = QOS_CLASS_UNSPECIFIED;
        std::thread([&] {
            before = qos_class_self();
            macrt::apply_self(macrt::parse("qos", nullptr, nullptr), Role::render);
            after = qos_class_self();
        }).join();
        std::thread([&] {
            macrt::apply_self(macrt::parse("qos", nullptr, nullptr), Role::guest);  // not a qos-mode role
            plain = qos_class_self();
        }).join();
        CHECK(after == QOS_CLASS_USER_INTERACTIVE);
        CHECK(plain != QOS_CLASS_USER_INTERACTIVE || before == QOS_CLASS_USER_INTERACTIVE);
    }
    // install_from_env with the word off installs no hook (default = no change)
    CHECK(macrt::install_from_env() == Mode::off);  // NWIIU_MAC_THREAD_RT unset in ctest
    CHECK(threadrole::g_hook.load() == nullptr);
#endif
    if (g_failures == 0) std::puts("mac_thread_rt_test OK");
    return g_failures == 0 ? 0 : 1;
}
