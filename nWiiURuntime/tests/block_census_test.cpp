// nxsync28 NWIIU_NX_BLOCK_CENSUS: thr_census.h Scope and the hooks in gate_handoff.h / render_thread.h.
#undef NDEBUG
#include "runtime/gate_handoff.h"
#include "runtime/render_thread.h"
#include "runtime/thr_census.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

namespace tc = nwii::runtime::thrcensus;
namespace gh = nwii::runtime::gatehandoff;
namespace rt = nwii::runtime::rthread;

namespace {
int g_failures = 0;
void require(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}
void nap_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

struct Delta {
    tc::Snapshot a = tc::snapshot(), b;
    void take() { b = tc::snapshot(); }
    uint64_t n(tc::Role r, tc::Cause c) const { return b.n[r][c] - a.n[r][c]; }
    uint64_t us(tc::Role r, tc::Cause c) const { return (b.ns[r][c] - a.ns[r][c]) / 1000; }
    uint64_t total_n() const {
        uint64_t t = 0;
        for (uint32_t r = 0; r < tc::kRoles; ++r)
            for (uint32_t c = 0; c < tc::kCauses; ++c) t += b.n[r][c] - a.n[r][c];
        return t;
    }
};
// wall us of a 30 ms forced wait: not less, and not absurdly more on a loaded host
bool about_30ms(uint64_t us) { return us >= 25'000 && us < 2'000'000; }

// One thread of role `r` blocks on a held HandoffLock for about 30 ms.
void forced_lock_wait(gh::HandoffLock& lock, tc::Role r) {
    lock.lock();
    std::thread t([&] {
        tc::set_role(r);
        lock.lock();
        lock.unlock();
    });
    while (lock.blocked_waiters() == 0) nap_ms(1);
    nap_ms(30);
    lock.unlock();
    t.join();
}
}  // namespace

int main() {
    gh::Config cfg;
    cfg.starve_ns = 0;
    {   // off: forced contention, no counter touched
        tc::g_block_on = false;
        gh::HandoffLock lock(cfg);
        Delta d;
        forced_lock_wait(lock, tc::kMain);
        { tc::Scope s(tc::kIdle); nap_ms(1); }
        d.take();
        require(d.total_n() == 0, "word off: no counter touched");
    }
    tc::g_block_on = true;
    {   // gate and gx2 causes, per role
        gh::HandoffLock gate(cfg), gx2(cfg);
        gx2.set_cause(tc::kGx2);
        Delta d;
        forced_lock_wait(gate, tc::kMain);
        forced_lock_wait(gx2, tc::kCafe0);
        d.take();
        require(d.n(tc::kMain, tc::kGate) == 1 && about_30ms(d.us(tc::kMain, tc::kGate)), "main gate 1 wait");
        require(d.n(tc::kCafe0, tc::kGx2) == 1 && about_30ms(d.us(tc::kCafe0, tc::kGx2)), "cafe0 gx2 1 wait");
        require(d.total_n() == 2, "nothing else");
    }
    {   // ring: producer park; idle: consumer park
        rt::Ring<int> ring(4, 0);
        Delta d;
        std::thread consumer([&] {
            tc::set_role(tc::kRender);
            require(ring.wait_work(std::chrono::steady_clock::now() + std::chrono::seconds(5)) == rt::Ring<int>::Wake::work,
                    "consumer woke for work");
            nap_ms(30);
            ring.take();
            ring.complete();
        });
        std::thread producer([&] {
            tc::set_role(tc::kMain);
            nap_ms(30);
            ring.begin() = 1;
            const uint64_t ticket = ring.commit();
            ring.wait(ticket);
        });
        producer.join();
        consumer.join();
        d.take();
        require(d.n(tc::kMain, tc::kRing) == 1 && about_30ms(d.us(tc::kMain, tc::kRing)), "main ring 1 wait");
        require(d.n(tc::kRender, tc::kIdle) == 1 && about_30ms(d.us(tc::kRender, tc::kIdle)), "render idle 1 park");
        require(d.total_n() == 2, "nothing else");
    }
    {   // nesting: inner waits belong to the outer cause; a gate re-take inside an idle park is split off
        tc::set_role(tc::kPool);
        Delta d;
        {
            tc::Scope outer(tc::kMalloc);
            tc::Scope inner(tc::kOther);
            nap_ms(5);
        }
        {
            tc::Scope park(tc::kIdle);
            nap_ms(30);
            tc::Scope retake(tc::kGate);
            nap_ms(30);
        }
        { tc::Scope quick(tc::kFence, 1'000'000'000ull); }  // below min_ns: not a wait
        d.take();
        require(d.n(tc::kPool, tc::kMalloc) == 1 && d.n(tc::kPool, tc::kOther) == 0, "nested other under malloc");
        require(d.n(tc::kPool, tc::kIdle) == 1 && d.n(tc::kPool, tc::kGate) == 1, "idle + gate inside it");
        require(about_30ms(d.us(tc::kPool, tc::kIdle)) && about_30ms(d.us(tc::kPool, tc::kGate)), "split times");
        require(d.n(tc::kPool, tc::kFence) == 0, "short call dropped");
    }
    {
        tc::Snapshot a{}, b{};
        b.n[tc::kMain][tc::kMalloc] = 600;
        b.ns[tc::kMain][tc::kMalloc] = 3'000'000;
        const std::string line = tc::blk_line(900, 300, b, a);
        require(line.rfind("blk: swap=900 main=malloc:2.0/10,gate:0.0/0,", 0) == 0, "line: " + line);
        require(line.find(" cafe0=malloc:") != std::string::npos && line.find(" render=malloc:") != std::string::npos,
                "cafe0 and render printed");
        require(line.find(" audio=") == std::string::npos, "quiet roles omitted");
    }
    return g_failures == 0 ? 0 : 1;
}
