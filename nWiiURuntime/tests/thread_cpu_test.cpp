// nxsync28 NWIIU_NX_THREAD_CPU: runtime/thread_cpu.h + thr_census.h.
#undef NDEBUG
#include "runtime/thread_cpu.h"
#include "runtime/thread_role.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

namespace tc = nwii::runtime::thrcensus;

namespace {
int g_failures = 0;
void require(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}
// Burns CPU on this thread until its own CPU clock has advanced by ns (independent of machine load).
void burn(uint64_t ns) {
    const uint64_t t0 = nwii::runtime::resolveprof::thread_cpu_ns();
    volatile uint64_t x = 0;
    while (nwii::runtime::resolveprof::thread_cpu_ns() - t0 < ns) x = x + 1;
}
void run_two(uint64_t main_ns, uint64_t render_ns) {
    std::thread a([&] {
        tc::set_role(tc::kMain);
        tc::beat(true);
        burn(main_ns);
        tc::beat(true);
    });
    std::thread b([&] {
        nwii::runtime::threadrole::apply(nwii::runtime::threadrole::Role::render);
        tc::beat(true);
        burn(render_ns);
        tc::beat(true);
    });
    a.join();
    b.join();
}
bool near(uint64_t got, uint64_t want) { return got >= want - want / 10 && got <= want + want / 10; }
}  // namespace

int main() {
    require(!tc::flag_from(nullptr) && !tc::flag_from("0") && tc::flag_from("1"), "word parse");
    // off: nothing is counted
    tc::g_cpu_on = false;
    auto before = tc::snapshot();
    run_two(20'000'000, 20'000'000);
    auto after = tc::snapshot();
    require(after.cpu_ns == before.cpu_ns, "word off: no counter touched");
    // on: each role within 10 %
    tc::g_cpu_on = true;
    before = tc::snapshot();
    run_two(200'000'000, 100'000'000);
    after = tc::snapshot();
    const uint64_t m = after.cpu_ns[tc::kMain] - before.cpu_ns[tc::kMain];
    const uint64_t r = after.cpu_ns[tc::kRender] - before.cpu_ns[tc::kRender];
    require(near(m, 200'000'000), "main within 10 % (" + std::to_string(m) + ")");
    require(near(r, 100'000'000), "render within 10 % (" + std::to_string(r) + ")");
    require(after.cpu_ns[tc::kPool] == before.cpu_ns[tc::kPool], "idle role stays 0");
    // roles set by threadrole::apply
    std::thread([&] {
        using R = nwii::runtime::threadrole::Role;
        nwii::runtime::threadrole::apply(R::audio);
        require(tc::t_role == tc::kAudio, "apply(audio)");
        nwii::runtime::threadrole::apply(R::worker);
        require(tc::t_role == tc::kPool, "apply(worker) = pool");
        nwii::runtime::threadrole::apply(R::loader);
        require(tc::t_role == tc::kPool, "apply(loader) = pool");
        nwii::runtime::threadrole::apply(R::guest);
        require(tc::t_role == tc::kPool, "apply(guest) leaves the role to the scheduler");
    }).join();
    const std::string line = tc::thr_line(600, 300, 3'000'000'000ull, after, before);
    require(line.rfind("thr: swap=600 wall_ms/f=10.00 main=", 0) == 0, "line: " + line);
    require(line.find(" render=0.3") != std::string::npos && line.find(" pool=0.00") != std::string::npos,
            "line values: " + line);
    return g_failures == 0 ? 0 : 1;
}
