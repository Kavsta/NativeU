// Synthetic tests for wall-clock vblank pacing (fake clock, no real sleeping).
#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "runtime/gx2_runtime.h"
#include "runtime/swap_pacer.h"
#include "runtime/cafe_time.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::CafeRuntime;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::SwapPacer;

constexpr int64_t kP = SwapPacer::kNtscVblankNs;

struct Fake {
    int64_t now{1000000000};
    std::vector<int64_t> slept_to;
    std::unique_ptr<SwapPacer> make(double cap = 0.0) {
        return std::make_unique<SwapPacer>(
            [this] { return now; },
            [this](int64_t t) {
                slept_to.push_back(t);
                if (t > now) now = t;
            },
            kP, cap);
    }
};

// Simulate `frames` swaps where each frame costs `work_ns` of CPU time.
std::vector<int64_t> run_frames(Fake& f, SwapPacer& p, uint32_t interval,
                                int frames, int64_t work_ns) {
    std::vector<int64_t> flips;
    for (int i = 0; i < frames; ++i) {
        f.now += work_ns;
        p.swap(interval);
        flips.push_back(f.now);
    }
    return flips;
}

double rate(const std::vector<int64_t>& flips) {
    return (flips.size() - 1) * 1e9 / (flips.back() - flips.front());
}

// Pacing follows the game's swap interval in wall time, whatever the host display
// refreshes at: frames that cost one 120 Hz (or 60 Hz) refresh of CPU time still land
// on the 59.94 / 29.97 grid, never at 2x speed.
void test_display_refresh_independent() {
    for (const int64_t work_ns : {int64_t{8333333}, int64_t{16666667}, int64_t{4166667}}) {
        Fake a;
        auto p1 = a.make();
        auto f1 = run_frames(a, *p1, 1, 600, work_ns);
        test::require(rate(f1) > 59.8 && rate(f1) < 60.1, "interval 1 stays 59.94/s on any display rate");
        Fake b;
        auto p2 = b.make();
        auto f2 = run_frames(b, *p2, 2, 600, work_ns);
        test::require(rate(f2) > 29.9 && rate(f2) < 30.05, "interval 2 stays 29.97/s on any display rate");
    }
}

void test_interval_rates() {
    Fake a;
    auto p1 = a.make();
    auto f1 = run_frames(a, *p1, 1, 600, 5000000); // fast host, 5 ms frames
    test::require(rate(f1) > 59.8 && rate(f1) < 60.1, "interval 1 -> 59.94/s");
    Fake b;
    auto p2 = b.make();
    auto f2 = run_frames(b, *p2, 2, 600, 5000000);
    test::require(rate(f2) > 29.9 && rate(f2) < 30.05,
                  "interval 2 -> 29.97/s");
}

void test_fast_host_40fps_is_capped_to_30() {
    Fake a;
    auto p = a.make();
    // 25 ms frames (40 fps unpaced), interval 2: still 29.97.
    auto f = run_frames(a, *p, 2, 600, 25000000);
    test::require(rate(f) > 29.9 && rate(f) < 30.05, "40fps host -> 29.97/s");
}

void test_explicit_30fps_cap_does_not_add_a_vblank() {
    Fake clock;
    auto pacer = clock.make(30.0);
    const auto presents = run_frames(clock, *pacer, 2, 600, 25000000);
    test::require(rate(presents) > 29.9 && rate(presents) <= 30.0,
                  "explicit 30fps cap preserves interval-2 throughput");
    for (size_t i = 1; i < presents.size(); ++i) {
        test::require(presents[i] - presents[i - 1] >= 33333333,
                      "explicit cap spaces presents by at least 1/30 second");
    }
}

void test_no_bursts_and_no_debt() {
    Fake a;
    auto p = a.make();
    std::vector<int64_t> flips;
    for (int i = 0; i < 200; ++i) {
        // Every 20th frame is a 200 ms hitch (~12 vblanks late).
        a.now += (i % 20 == 19) ? 200000000 : 10000000;
        p->swap(2);
        flips.push_back(a.now);
    }
    for (size_t i = 1; i < flips.size(); ++i) {
        test::require(flips[i] - flips[i - 1] >= 3 * kP / 2 - 1,
                      "no present closer than 1.5 vblanks at interval 2 (no burst)");
    }
}

void test_wait_for_vsync_wakes_on_vblank() {
    Fake a;
    auto p = a.make();
    p->wait_vsync(); // starts the grid at t0 = 1e9; next vblank = t0 + P
    test::require(a.now == 1000000000 + kP, "first wait ends on vblank 1");
    a.now += kP / 3;
    uint64_t v = p->wait_vsync();
    test::require(v == 2 && a.now == 1000000000 + 2 * kP,
                  "mid-interval wait ends on the next vblank");
    // Already exactly on a vblank: waits a full period, never returns early.
    const int64_t before = a.now;
    p->wait_vsync();
    test::require(a.now == before + kP, "on-vblank wait takes a full period");
}

void test_counters_monotonic() {
    Fake a;
    auto p = a.make();
    uint64_t last_vb = 0, last_flips = 0;
    for (int i = 0; i < 100; ++i) {
        a.now += (i * 7919) % 40000000;
        const uint64_t vb = p->swap(1 + (i % 3));
        test::require(vb >= last_vb && p->flips() == last_flips + 1,
                      "flip vblank and flip count monotonic");
        last_vb = vb;
        last_flips = p->flips();
        if (i % 5 == 0) {
            const uint64_t w = p->wait_vsync();
            test::require(w >= p->vblank_now(), "vsync index monotonic");
        }
    }
}


// DrawDone -> WaitForVsync -> SwapScanBuffers per frame (what PM/WWHD call):
// the swap after the wait must not add a second vblank wait.
void test_wait_then_swap_does_not_stack() {
    for (int64_t work : {27000000LL, 5000000LL, 12000000LL}) {
        Fake a;
        auto p = a.make();
        std::vector<int64_t> flips;
        for (int i = 0; i < 300; ++i) {
            a.now += work;
            p->wait_vsync();
            a.now += 300000; // small work between wait and swap
            p->swap(2);
            flips.push_back(a.now);
        }
        test::require(rate(flips) > 29.5 && rate(flips) < 30.2,
                      "wait+swap per frame holds 29.97/s (no stacked waits)");
        for (size_t i = 1; i < flips.size(); ++i) {
            test::require(flips[i] - flips[i - 1] > 3 * kP / 2 - 2000000,
                          "wait+swap: no burst");
        }
    }
}

void test_interval_zero_flips_immediately() {
    Fake a;
    auto p = a.make();
    for (int i = 0; i < 10; ++i) {
        a.now += 1000000;
        p->swap(0);
    }
    test::require(a.slept_to.empty(), "interval 0 never sleeps");
}

void test_fps_cap() {
    Fake a;
    auto p = a.make(20.0); // 20 fps hard cap below interval 1 (59.94)
    auto f = run_frames(a, *p, 1, 200, 1000000);
    test::require(rate(f) > 19.5 && rate(f) < 20.2, "fps cap holds 20/s");
}


using nwii::runtime::GuestClockTie;
constexpr double kTb = GuestClockTie::kTimebaseHz;

std::unique_ptr<GuestClockTie> make_tie(Fake& f) {
    return std::make_unique<GuestClockTie>(
        [&f] { return f.now; },
        [&f](int64_t t) {
            f.slept_to.push_back(t);
            if (t > f.now) f.now = t;
        });
}

// Simulated paced guest: per frame the host spends `host_ns` of wall time and
// the guest executes `instr` ticks, then a vsync wait + flip runs. Returns
// guest/wall time ratio over `frames` frames after warm-up.
double sim_ratio(uint32_t interval, int64_t host_ns, uint64_t instr_per_frame,
                 int frames) {
    Fake f;
    auto p = f.make();
    auto tie = make_tie(f);
    uint64_t guest = 1000;
    tie->start(guest);
    const int64_t w0 = f.now;
    const uint64_t g0 = guest;
    for (int i = 0; i < frames; ++i) {
        f.now += host_ns;
        guest += instr_per_frame;
        p->swap(interval);
        guest = tie->clamp_forward(guest);
    }
    const double wall_s = (f.now - w0) / 1e9;
    return (guest - g0) / (wall_s * kTb);
}

void test_clock_tie_ratio_slow_fast_host() {
    // Slow host (50 ms frames, tiny instruction count): guest behind wall,
    // clamp catches it up -> ratio 1.
    double slow = sim_ratio(2, 50000000, 500000, 600);
    test::require(slow > 0.98 && slow < 1.02, "slow host: guest ratio ~1");
    // Fast host (5 ms frames): wall sleep fills to 33 ms, clamp adds time.
    double fast = sim_ratio(2, 5000000, 800000, 600);
    test::require(fast > 0.98 && fast < 1.02, "fast host: guest ratio ~1");
}

void test_clock_tie_never_backwards_when_guest_ahead() {
    Fake f;
    auto tie = make_tie(f);
    tie->start(0);
    // Guest executed far more ticks than wall allows: no rewind, no extra.
    uint64_t guest = 100000000;
    test::require(tie->clamp_forward(guest) == guest,
                  "guest ahead of wall is left alone");
    f.now += 1000000000; // 1 s wall
    test::require(tie->clamp_forward(guest) == guest,
                  "guest still ahead -> unchanged");
    f.now += 2000000000; // 3 s wall total: wall target ~186M > guest
    test::require(tie->clamp_forward(guest) > guest, "guest behind -> raised");
}

void test_clock_tie_idle_jump_capped_by_wall() {
    Fake f;
    auto tie = make_tie(f);
    uint64_t guest = 5000;
    tie->start(guest);
    const int64_t w0 = f.now;
    // Idle-heavy: game sleeps 100 ms of guest time; the jump waits for wall.
    const uint64_t target = guest + static_cast<uint64_t>(0.1 * kTb);
    guest = tie->idle_to(guest, target);
    test::require(guest == target, "idle jump reaches its target");
    test::require(f.now - w0 >= 99900000 && f.now - w0 <= 100100000,
                  "idle jump took ~100 ms of wall time");
    // A jump to a time already in the past of wall does not sleep.
    f.now += 500000000;
    const size_t sleeps = f.slept_to.size();
    guest = tie->idle_to(guest, guest + 1000);
    test::require(f.slept_to.size() == sleeps, "idle jump behind wall: no sleep");
}

void test_clock_tie_idle_heavy_ratio_10s() {
    // 30 fps loop that is mostly idle: guest sleeps (idle_to) between flips.
    Fake f;
    auto p = f.make();
    auto tie = make_tie(f);
    uint64_t guest = 0;
    tie->start(guest);
    const int64_t w0 = f.now;
    for (int i = 0; i < 300; ++i) {
        guest += 20000;                        // tiny CPU work
        f.now += 2000000;                      // 2 ms host
        guest = tie->idle_to(guest, guest + static_cast<uint64_t>(0.010 * kTb));
        p->swap(2);
        guest = tie->clamp_forward(guest);
    }
    const double r = (guest) / (((f.now - w0) / 1e9) * kTb);
    test::require(r > 0.98 && r < 1.02, "idle-heavy 10 s ratio ~1");
}

// Handler integration: GX2SwapScanBuffers / GX2WaitForVsync use the pacer and
// GX2SetSwapInterval feeds it; counters advance once per flip.
void test_gx2_handlers_use_pacer() {
    constexpr uint32_t kReturn = 0x02000000, kSwap = 0xC0006A00,
                       kInterval = 0xC0006A04, kVsync = 0xC0006A08;
    ExecutionImage image;
    constexpr std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
    image.memory.map(kReturn, branch.size(), {true, false, true}, branch);
    image.imports.emplace(kSwap, nwii::runtime::ImportTarget{
                                     "gx2", "GX2SwapScanBuffers"});
    image.imports.emplace(kInterval, nwii::runtime::ImportTarget{
                                         "gx2", "GX2SetSwapInterval"});
    image.imports.emplace(kVsync, nwii::runtime::ImportTarget{
                                      "gx2", "GX2WaitForVsync"});
    CafeRuntime runtime(image);
    Executor executor(image);
    runtime.register_imports(executor);
    Fake f;
    runtime.gx2().set_swap_pacer(f.make());

    auto call = [&](uint32_t pc, uint32_t r3) {
        CPUContext cpu;
        cpu.pc = pc;
        cpu.lr = kReturn;
        cpu.gpr[3] = r3;
        executor.run(cpu, 1);
    };
    call(kInterval, 2);
    const int64_t start = f.now;
    for (int i = 0; i < 30; ++i) {
        f.now += 8000000;
        call(kSwap, 0);
    }
    const double secs = (f.now - start) / 1e9;
    test::require(runtime.gx2().state().swap_count == 30 &&
                      runtime.gx2().state().flip_count == 30,
                  "swap/flip counters advance once per swap");
    test::require(30 / secs > 29.5 && 30 / secs < 32.0,
                  "GX2SwapScanBuffers paces to 29.97/s at interval 2");
    const int64_t before = f.now;
    call(kVsync, 0);
    test::require(f.now > before && f.now <= before + kP + 1 &&
                      runtime.gx2().state().vsync_wait_count == 1,
                  "GX2WaitForVsync waits on the host vblank clock");
}
void test_pace_deferred_for_skip() {
    using nwii::runtime::pace_deferred_for_skip;
    test::require(!pace_deferred_for_skip(0, "4150", nullptr), "no gate: always paced");
    test::require(!pace_deferred_for_skip(0, "4150", "0"), "gate 0: always paced");
    test::require(!pace_deferred_for_skip(0, nullptr, "1"), "gate without skip: paced");
    test::require(!pace_deferred_for_skip(0, "x", "1"), "unparsable skip: paced");
    test::require(pace_deferred_for_skip(0, "4150", "1") && pace_deferred_for_skip(4149, "4150", "1"),
                  "skip region: unpaced");
    test::require(!pace_deferred_for_skip(4150, "4150", "1") && !pace_deferred_for_skip(9000, "4150", "1"),
                  "from the skip swap on: paced");
}
// wp12: NWIIU_HARVEST_UNPACED=1 is the explicit harvest-only switch; it implies unpaced and wins
// over SWAP_PACE=1; nothing else changes.
void test_harvest_unpaced_switch() {
    using nwii::runtime::swap_pace_requested;
    test::require(swap_pace_requested("1", nullptr) && swap_pace_requested("1", "0"), "SWAP_PACE=1: paced");
    test::require(!swap_pace_requested("1", "1"), "HARVEST_UNPACED=1 wins over SWAP_PACE=1");
    test::require(!swap_pace_requested(nullptr, "1") && !swap_pace_requested("0", "1"), "harvest: unpaced");
    test::require(!swap_pace_requested(nullptr, nullptr) && !swap_pace_requested("0", nullptr),
                  "SWAP_PACE unset/0: unpaced (benchmark default unchanged)");
}
void test_ns_to_next_vblank_and_tie_ticks() {
    // The relative wait remains available as a diagnostic control.
    Fake f;
    auto p = f.make();
    const int64_t t0 = f.now;
    test::require(p->ns_to_next_vblank() == kP, "at grid start the next vblank is one period away");
    f.now = t0 + kP / 4;
    test::require(p->ns_to_next_vblank() == kP - kP / 4, "mid-period: remaining time to the next vblank");
    f.now = t0 + 3 * kP;
    test::require(p->ns_to_next_vblank() == kP, "exactly on a vblank: the next one, never zero");
    test::require(f.slept_to.empty(), "ns_to_next_vblank never sleeps the host");
    nwii::runtime::GuestClockTie tie([&f] { return f.now; }, [&f](int64_t t) { if (t > f.now) f.now = t; });
    const uint64_t one_vblank = tie.ticks_for_ns(kP);
    // 62.15 MHz timebase / 59.94 Hz = 1,036,875 ticks per vblank.
    test::require(one_vblank > 1036000 && one_vblank < 1037800, "one vblank in guest ticks at the Espresso timebase");
    test::require(tie.ticks_for_ns(0) == 0 && tie.ticks_for_ns(-5) == 0, "no ticks for non-positive durations");
}
void test_vsync_accounting_crosses_boundary() {
    Fake f;
    auto p = f.make();
    auto tie = make_tie(f);
    tie->start(30);
    const int64_t origin = f.now;
    p->swap(1);
    f.now += kP - 8'000;
    const auto entered = p->vsync_wait(7);
    f.now += 242'000;  // host preemption during clock accounting
    const auto accounted = tie->clamp_forward(30);
    test::require(entered.deadline_ns == origin + kP &&
                      tie->deadline_ticks(entered.deadline_ns) <= accounted,
                  "the original blank is already due at guest park");
    test::require(tie->idle_to(accounted, tie->deadline_ticks(entered.deadline_ns)) == accounted &&
                      f.slept_to.empty(), "do not restart a stale wait for another period");
    const auto second = p->vsync_wait(7);
    test::require(second.deadline_ns == origin + 2*kP && second.remaining_ns() > kP/2,
                  "a separate wait still requests the following blank");
    f.now = second.deadline_ns;
    test::require(p->vsync_wait(8).deadline_ns == origin + 3*kP &&
                      p->grace_shift_ns() == 0, "no grace or shared-owner clock shift");
}

void test_absolute_guest_deadlines() {
    Fake f;
    auto p = f.make();
    auto tie = make_tie(f);
    tie->start(5000);
    f.now += 123'456;  // The clock tie and vblank grid start at different times.
    const int64_t origin = f.now;
    for (int i = 1; i <= 600; ++i) {
        const auto wait = p->vsync_wait();
        test::require(wait.deadline_ns == origin + i * kP, "guest waits keep the grid");
        f.now += 3'000'000;  // Descheduled between HLE deadline choice and parking.
        const uint64_t tick = tie->deadline_ticks(wait.deadline_ns);
        test::require(tie->target_ticks() + tie->ticks_for_ns(wait.remaining_ns()) > tick,
                      "relative sleep would include scheduler latency");
        tie->idle_to(tie->target_ticks(), tick);
        test::require(f.now >= wait.deadline_ns && f.now <= wait.deadline_ns + 17 &&
                          tie->target_ticks() >= tick,
                      "wake on the first guest tick at or after vblank");
    }
    const auto late = p->vsync_wait();
    f.now = late.deadline_ns + 1'000'000;
    const auto before = f.slept_to.size();
    tie->idle_to(tie->target_ticks(), tie->deadline_ticks(late.deadline_ns));
    test::require(f.slept_to.size() == before, "elapsed guest deadline does not sleep again");

    // GX2SwapScanBuffers sleeps to the previous flip, then retries the HLE.
    const auto previous = p->swap(2);
    const auto retry = p->swap_wait(2);
    test::require(retry.remaining_ns() > SwapPacer::kSlackNs, "guest swap should block");
    f.now += 4'000'000;
    tie->idle_to(tie->target_ticks(), tie->deadline_ticks(retry.deadline_ns));
    test::require(f.now >= retry.deadline_ns && f.now <= retry.deadline_ns + 17 &&
                      p->swap_wait_ns(2) == 0 && p->swap(2) == previous + 2,
                  "guest swap retry keeps its deadline and interval");
}
void test_swap_wait_ns_matches_host_sleep_path() {
    // NWIIU_PACE_VSYNC_SLEEP: the swapping guest thread blocks for
    // swap_wait_ns() and re-executes the swap. That must flip on exactly the
    // vblanks the host-sleep path picks, and swap_wait_ns must never sleep.
    Fake host, guest;
    auto ph = host.make();
    auto pg = guest.make();
    {
        Fake fresh;  // separate pacer: a query starts the vblank grid
        auto p = fresh.make();
        test::require(p->swap_wait_ns(2) == 0, "first swap never waits");
        test::require(p->swap_wait_ns(0) == 0, "interval 0 never waits");
    }
    // Mixed frame costs: fast (8 ms), on-time (30 ms), late (45 ms).
    constexpr std::array<int64_t, 9> work{8000000, 8000000, 30000000, 45000000,
                                          8000000, 12000000, 33000000, 8000000, 20000000};
    for (const int64_t w : work) {
        host.now += w;
        guest.now += w;
        const uint64_t fh = ph->swap(2);
        const size_t sleeps = guest.slept_to.size();
        const int64_t wait = pg->swap_wait_ns(2);
        test::require(wait >= 0 && guest.slept_to.size() == sleeps,
                      "swap_wait_ns reports the wait without sleeping");
        guest.now += wait;  // the guest thread was blocked this long
        test::require(pg->swap_wait_ns(2) == 0, "after the wait the swap is due");
        const uint64_t fg = pg->swap(2);
        test::require(guest.slept_to.size() == sleeps,
                      "a swap retried after the guest wait does not sleep the host");
        test::require(fg == fh && guest.now == host.now,
                      "guest-blocked swaps flip on the host-sleep path's vblanks");
    }
}
} // namespace

// NWIIU_VSYNC_GRACE_US: a 34 ms frame (misses the 2nd vblank by ~0.6 ms)
// quantizes to 50 ms without grace and holds ~34 ms with a 2 ms grace;
// fast frames still hold 29.97/s (grace never lets a frame skip the swap
// spacing) and the parser is strict.
void test_vsync_grace() {
    auto run = [](int64_t grace, int64_t work, uint64_t* hits) {
        Fake a;
        auto p = a.make();
        p->set_vsync_grace_ns(grace);
        std::vector<int64_t> flips;
        for (int i = 0; i < 300; ++i) {
            a.now += work;
            p->wait_vsync();
            a.now += 300000;
            p->swap(2);
            flips.push_back(a.now);
        }
        if (hits != nullptr) *hits = p->grace_hits();
        return rate(flips);
    };
    uint64_t hits = 0;
    const double off = run(0, 34000000, &hits);
    test::require(off < 21.0 && hits == 0, "no grace: 34 ms frame -> 20 fps (50 ms)");
    const double on = run(2000000, 34000000, &hits);
    test::require(on > 28.5 && on < 29.97 && hits > 250, "grace 2 ms: 34 ms frame holds ~29 fps");
    test::require(run(2000000, 5000000, nullptr) > 29.5 && run(2000000, 5000000, nullptr) < 30.2,
                  "grace: fast frames still 29.97/s");
    test::require(run(2000000, 40000000, nullptr) < 21.0, "grace: a 6 ms miss still waits");
    test::require(nwii::runtime::parse_vsync_grace_ns("2000") == 2000000 &&
                      nwii::runtime::parse_vsync_grace_ns(nullptr) == 0 &&
                      nwii::runtime::parse_vsync_grace_ns("0") == 0 &&
                      nwii::runtime::parse_vsync_grace_ns("-5") == 0 &&
                      nwii::runtime::parse_vsync_grace_ns("12x") == 0 &&
                      nwii::runtime::parse_vsync_grace_ns("9000") == 0,
                  "grace parser strict 1..8000 us");
}

// wp12: NWIIU_VSYNC_GRACE_INTERVAL=1 keeps grace for interval-1 phases (a 17-20 ms frame holds
// ~55-60 fps instead of dropping a whole vblank) and leaves interval-2 phases on the exact grid
// (29.97/s; grace there shifted the grid every frame: 29.2/s).
void test_vsync_grace_interval_limit() {
    auto run = [](uint32_t interval, uint32_t max_interval, int64_t work) {
        Fake a;
        auto p = a.make();
        p->set_vsync_grace_ns(4000000);
        p->set_grace_max_interval(max_interval);
        std::vector<int64_t> flips;
        for (int i = 0; i < 600; ++i) {
            p->wait_vsync();
            a.now += work;
            p->swap(interval);
            flips.push_back(a.now);
        }
        return std::make_pair(rate(flips), p->grace_hits());
    };
    // Interval 1, frames that overrun the vblank by ~2 ms: grace on (limit 1) beats strict.
    const auto strict1 = run(1, 0, 18700000);
    test::require(strict1.second > 0, "interval 1 overrun: grace used without a limit");
    const auto lim1 = run(1, 1, 18700000);
    test::require(lim1.second == strict1.second && lim1.first == strict1.first,
                  "limit 1: interval-1 phases keep grace unchanged");
    // Interval 2 with a late vsync wait inside the grace window.
    const auto any2 = run(2, 0, 34500000);
    const auto lim2 = run(2, 1, 34500000);
    test::require(any2.second > 0, "interval 2: grace hits without a limit");
    test::require(lim2.second == 0, "limit 1: no grace at interval 2");
    test::require(lim2.first > 19.0 && lim2.first <= 29.98, "limit 1: interval 2 stays on the vblank grid");
}


// smooth2: NWIIU_VSYNC_GRACE_RECOVER_US. A wake overshoot of 0.5 ms per frame, absorbed by grace,
// slides the grid every frame (rate < 59.94). With recovery the long-run rate returns to the
// vblank rate; a single 3 ms late frame is still absorbed (one flip, no lost vblank).
void test_vsync_grace_recover() {
    auto run = [](int64_t recover, int64_t late_every, int64_t late_ns, uint64_t* rec) {
        Fake a;
        auto p = a.make();
        p->set_vsync_grace_ns(4000000);
        p->set_grace_max_interval(1);
        p->set_grace_recover_ns(recover);
        std::vector<int64_t> flips;
        for (int i = 0; i < 1200; ++i) {
            a.now += 6000000 + ((late_every && i % late_every == late_every - 1) ? late_ns : 0);
            p->swap(1);
            a.now += 500000;  // timer wake overshoot
            p->wait_vsync();
            flips.push_back(a.now);
        }
        if (rec) *rec = p->grace_recovered_ns();
        return rate(flips);
    };
    uint64_t rec = 0;
    const double off = run(0, 0, 0, nullptr);
    test::require(off < 59.5, "grace slides the grid under wake overshoot (rate below 59.94)");
    const double on = run(1000000, 0, 0, &rec);
    test::require(on > 59.7 && on < 60.2 && rec > 0, "grace recover restores the vblank rate");
    // Late frames (3 ms over budget every 10th frame): no frame costs a whole extra vblank.
    Fake a;
    auto p = a.make();
    p->set_vsync_grace_ns(4000000);
    p->set_grace_max_interval(1);
    p->set_grace_recover_ns(1000000);
    std::vector<int64_t> flips;
    for (int i = 0; i < 600; ++i) {
        a.now += 6000000 + (i % 10 == 9 ? 12500000 : 0);
        p->swap(1);
        a.now += 100000;
        p->wait_vsync();
        flips.push_back(a.now);
    }
    int over = 0;
    for (size_t i = 1; i < flips.size(); ++i) over += (flips[i] - flips[i - 1]) > 25000000;
    test::require(over == 0, "grace recover: 3 ms late frames never cost a whole vblank");
    test::require(p->grace_offset_ns() >= 0 && p->grace_offset_ns() <= 4000000 * 2,
                  "grace recover: outstanding shift bounded");
    // Off by default: no recovery counters move.
    uint64_t r0 = 1;
    run(0, 0, 0, &r0);
    test::require(r0 == 0, "grace recover default off");
}

// review-runtime 2026-12-06: grace may count a vblank only once. A vsync wait
// right after an earlier wait returned (back-to-back GX2WaitForVsync, or a
// wait loop) must wait a whole vblank again, as on hardware; before, every
// call within the grace window re-took the same vblank and slid the grid
// forward, so the waits never blocked.
void test_vsync_grace_counts_each_vblank_once() {
    Fake a;
    auto p = a.make();
    p->set_vsync_grace_ns(4000000);
    const uint64_t first = p->wait_vsync();
    const int64_t t_first = a.now;
    test::require(first == 1 && t_first == a.slept_to.back(), "first wait sleeps to vblank 1");
    // ten back-to-back waits, each 0.5 ms after the previous one returned
    uint64_t last = first;
    for (int i = 0; i < 10; ++i) {
        a.now += 500000;
        const uint64_t index = p->wait_vsync();
        test::require(index == last + 1, "back-to-back wait returns the next vblank");
        last = index;
    }
    test::require(a.now - t_first >= 10 * kP - 10 * 500000 && p->grace_hits() == 0,
                  "ten back-to-back waits take ten vblanks, no grace hit");
    // a late frame (vblank not yet handed out) still gets the grace ...
    a.now += 2 * kP + 1000000;
    const int64_t t_late = a.now;
    const uint64_t late = p->wait_vsync();
    test::require(late == last + 2 && a.now == t_late && p->grace_hits() == 1,
                  "late wait within the grace counts the missed vblank");
    // ... and a second wait right after it waits for the next vblank.
    a.now += 200000;
    test::require(p->wait_vsync() == late + 1 && a.now > t_late + kP / 2,
                  "wait after a grace hit waits a whole vblank");
    // guest-thread sleep form (NWIIU_PACE_VSYNC_SLEEP): same rule.
    Fake b;
    auto q = b.make();
    q->set_vsync_grace_ns(4000000);
    q->wait_vsync();          // start the grid, at vblank 1
    b.now += 2 * kP + 1000000;  // 1 ms after vblank 3, not handed out yet
    test::require(q->ns_to_next_vblank() == 1, "late sleep wait: grace, no sleep");
    b.now += 300000;          // the guest slept 1 ns and waits again
    const int64_t wait = q->ns_to_next_vblank();
    test::require(wait > kP / 2 && wait <= kP, "second sleep wait sleeps to the next vblank");
    b.now += wait;
    b.now += 200000;
    const int64_t again = q->ns_to_next_vblank();
    test::require(again > kP / 2 && again <= kP && q->grace_hits() == 1,
                  "a sleep wait right after the slept-to vblank waits a whole vblank");
}

void test_cafe_timebase() {
    using namespace nwii::runtime;
    constexpr uint32_t hz = 62'156'250;
    static_assert(next_vblank_tick(0, hz, 60) == 1'035'938);
    static_assert(next_vblank_tick(1'035'937, hz, 60) == 1'035'938);
    static_assert(next_vblank_tick(1'035'938, hz, 60) == 2'071'875);
    static_assert(next_vblank_tick(hz - 1, hz, 60) == hz);
    static_assert(next_vblank_tick(3ull * hz, hz, 30) == 3ull * hz + hz / 30);
    uint64_t tick = 0;
    for (unsigned n = 0; n < 60 * 3600; ++n) {
        tick = next_vblank_tick(tick, hz, 60);
    }
    test::require(tick == 3600ull * hz, "fractional vblank ticks do not drift");
    Fake fake;
    GuestClockTie clock([&] { return fake.now; }, [&](int64_t n) { fake.now = n; });
    {
        GuestTimebaseScope scope(&clock);
        test::require(GuestTimebaseScope::read(90) == 90, "unstarted timebase fallback");
        clock.start(90);
        fake.now += 1'000'000'000;
        test::require(GuestTimebaseScope::read(500) == 90 + hz,
                      "busy guest work is independent of elapsed time");
        {
            GuestTimebaseScope other(nullptr);
            test::require(GuestTimebaseScope::read(123) == 123, "nested guest isolation");
        }
        test::require(GuestTimebaseScope::read(123) == 90 + hz, "outer clock restored");
    }
    test::require(GuestTimebaseScope::read(456) == 456, "timebase scope restored");
}

void test_phase_grace() {
    constexpr int64_t late = 1'500'000;
    const auto prepare = [](SwapPacer& p) {
        p.set_vsync_grace_ns(4'000'000);
        p.set_phase_grace(true);
        p.swap(1, 7);
    };
    for (bool guest : {false, true}) {
        Fake f;
        const auto origin = f.now;
        auto p = f.make();
        prepare(*p);
        for (int i = 1; i <= 120; ++i) {
            f.now += i % 2 ? 5'000'000 : 9'000'000;
            if (guest) {
                const auto delay = p->swap_wait_ns(1);
                test::require(delay > SwapPacer::kSlackNs, "pacing blocked");
                p->note_guest_block(1, 7);
                f.now += delay;
            }
            p->swap(1, 7);
            f.now += late;
            if (guest) {
                test::require(p->ns_to_next_vblank(7) == 1, "accept a late guest wait");
            } else {
                test::require(p->wait_vsync(7) == static_cast<uint64_t>(i), "accept a late host wait");
            }
            test::require(p->vblank_time(0) == origin, "no cumulative phase drift");
        }
        test::require(p->phase_hits() == 120 && p->grace_shift_ns() == 0, "account preserved deadlines");
        test::require(p->ns_to_next_vblank(7) == kP - late, "one claim per vblank");
    }
    for (int case_id = 0; case_id < 6; ++case_id) {
        Fake f;
        auto p = f.make();
        prepare(*p);
        p->note_guest_block(1, 7);
        f.now += kP;
        if (case_id == 0) p->reset_phase();
        if (case_id == 1 || case_id == 2) f.now += kP;
        p->swap(case_id == 2 ? 2 : (case_id == 3 ? 0 : 1), case_id == 4 ? 8 : 7);
        f.now += late;
        p->ns_to_next_vblank(case_id == 5 ? 8 : 7);
        test::require(p->phase_hits() == 0 && p->grace_shift_ns() == late,
                      "discard cancelled, stale, other-interval or other-thread slack");
    }
    for (auto work : {17'000'000, 18'000'000, 19'000'000, 34'000'000}) {
        Fake f;
        auto p = f.make();
        const int interval = work > 30'000'000 ? 2 : 1;
        p->set_vsync_grace_ns(4'000'000);
        p->set_phase_grace(true);
        p->swap(interval);
        const auto start = f.now;
        for (int i = 0; i < 100; ++i) {
            f.now += work;
            p->wait_vsync();
            p->swap(interval);
        }
        test::require(f.now - start == int64_t{100} * work && !p->phase_hits(),
                      "sustained overload keeps sliding grace");
    }
    Fake capped;
    auto p = capped.make(30);
    prepare(*p);
    const auto start = capped.now;
    p->swap(1, 7);
    test::require(capped.now - start >= 33'333'333, "phase does not bypass frame cap");

}

// pace60: NWIIU_VSYNC_GRID=fixed. Guest loop as Yoshi runs it with NWIIU_PACE_VSYNC_SLEEP=1:
// work, GX2SwapScanBuffers (swap_wait: block to the previous flip's vblank, wake late by
// `wake_ns`; then swap = present), GX2WaitForVsync (vsync_wait, grace may return at once).
struct LoopResult {
    std::vector<int64_t> presents;
    double fps{};
    int over20{}, over34{}, under_half{};
};
template <class WorkFn>
LoopResult run_guest_loop(bool fixed, double cap, int frames, int64_t wake_ns, WorkFn work,
                          int64_t* t0_drift = nullptr, int64_t debt_ns = SwapPacer::kFixedDebtNs) {
    Fake a;
    auto p = a.make(cap);
    p->set_vsync_grace_ns(4000000);
    p->set_fixed_grid(fixed, debt_ns);
    LoopResult r;
    int64_t first_vblank1 = -1;
    for (int i = 0; i < frames; ++i) {
        a.now += work(i);
        const auto s = p->swap_wait(1);
        if (s.remaining_ns() > SwapPacer::kSlackNs) a.now = s.deadline_ns + wake_ns;
        p->swap(1);
        r.presents.push_back(a.now);
        if (first_vblank1 < 0) first_vblank1 = p->vblank_time(1);
        const auto v = p->vsync_wait(0);
        if (v.remaining_ns() > 0) a.now = v.deadline_ns + wake_ns;
    }
    if (t0_drift) *t0_drift = p->vblank_time(1) - first_vblank1;
    for (size_t i = 1; i < r.presents.size(); ++i) {
        const int64_t d = r.presents[i] - r.presents[i - 1];
        r.over20 += d > 20000000;
        r.over34 += d > 34000000;
        r.under_half += d < kP / 2;
    }
    r.fps = rate(r.presents);
    return r;
}

void test_vsync_grid_fixed() {
    using nwii::runtime::parse_vsync_grid_fixed;
    test::require(parse_vsync_grid_fixed("fixed") && !parse_vsync_grid_fixed(nullptr) &&
                      !parse_vsync_grid_fixed("") && !parse_vsync_grid_fixed("slide") &&
                      !parse_vsync_grid_fixed("fixed2"),
                  "VSYNC_GRID parser: only 'fixed'");
    using nwii::runtime::parse_vsync_grid_debt_ns;
    test::require(parse_vsync_grid_debt_ns(nullptr) == SwapPacer::kFixedDebtNs &&
                      parse_vsync_grid_debt_ns("8000") == 8000000 &&
                      parse_vsync_grid_debt_ns("20000") == SwapPacer::kFixedDebtNs &&
                      parse_vsync_grid_debt_ns("x") == SwapPacer::kFixedDebtNs,
                  "VSYNC_GRID_DEBT_US parser");
    // 1. Steady 10 ms frames after one late frame, 0.3 ms wake overshoot, 60 fps cap (the
    //    launcher words). The late frame puts the loop in the phase Yoshi runs in (the swap
    //    blocks to the vblank every frame, the vsync wait after it is taken by grace): the
    //    sliding grid then loses the overshoot every frame (PACE-STATS: swap_blocks and
    //    grace_hits ~59/s); the fixed grid keeps the vblank rate.
    auto steady = [](int i) { return int64_t{i == 1 ? 19500000 : 10000000}; };
    const auto slide = run_guest_loop(false, 60.0, 1200, 300000, steady);
    int64_t drift = -1;
    const auto fixed = run_guest_loop(true, 60.0, 1200, 300000, steady, &drift);
    test::require(slide.fps < 59.0, "sliding grid + cap: wake overshoot costs rate");
    test::require(fixed.fps > 59.85 && fixed.fps < 59.95 && fixed.over20 <= 1,
                  "fixed grid: steady frames hold 59.94");
    test::require(drift == 0, "fixed grid: t0 never moves");
    // 2. One 19.5 ms frame every 50: shown late, the next one comes early (catch-up), the rate holds.
    auto late = [](int i) { return int64_t{i % 50 == 49 ? 19500000 : 10000000}; };
    const auto fl = run_guest_loop(true, 60.0, 1200, 300000, late, &drift);
    test::require(fl.fps > 59.8 && drift == 0, "fixed grid: single late frames keep the rate");
    test::require(fl.over34 == 0 && fl.under_half == 0, "fixed grid: no lost vblank, no burst");
    bool catch_up = false;
    for (size_t i = 50; i + 1 < fl.presents.size(); ++i)
        if (fl.presents[i] - fl.presents[i - 1] > kP + 1000000)
            catch_up |= fl.presents[i + 1] - fl.presents[i] < kP - 1000000;
    test::require(catch_up, "fixed grid: the frame after a late one is short");
    // 3. Burst of 3 late frames every 100: the debt window (default 12 ms) carries the burst
    //    (each frame ~19 ms, no lost vblank), never a present faster than half a vblank, grid
    //    unmoved. With only the 4 ms grace as window the 2nd frame of a burst misses it.
    auto burst = [](int i) { return int64_t{i % 100 >= 97 ? 19000000 : 10000000}; };
    const auto fb = run_guest_loop(true, 60.0, 1200, 300000, burst, &drift);
    test::require(fb.over34 == 0 && fb.under_half == 0 && drift == 0 && fb.fps > 59.85,
                  "fixed grid: bursts of late frames keep the rate");
    const auto fb4 = run_guest_loop(true, 60.0, 1200, 300000, burst, nullptr, 4000000);
    test::require(fb4.fps < fb.fps && fb4.over34 == 0, "fixed grid: a 4 ms window loses vblanks in bursts");
    // 3b. Debt stays bounded: frames of 30 ms (over a whole vblank late each) still flip at
    //     most once per vblank and never faster than the grid.
    auto slow = [](int) { return int64_t{30000000}; };
    const auto fsl = run_guest_loop(true, 60.0, 600, 300000, slow, &drift);
    test::require(fsl.fps <= 59.95 && fsl.under_half == 0 && drift == 0, "fixed grid: slow frames bounded");
    // 4. 60 ms stall every 300: the frames after it are back on the original grid.
    auto stall = [](int i) { return int64_t{i % 300 == 299 ? 60000000 : 10000000}; };
    const auto fs = run_guest_loop(true, 60.0, 1200, 300000, stall, &drift);
    test::require(drift == 0 && fs.under_half == 0 && fs.fps > 59.0,
                  "fixed grid: long stall, no burst after it, grid unmoved");
    // 5. A cap below the vblank rate still binds on the fixed grid.
    const auto c30 = run_guest_loop(true, 30.0, 300, 300000, steady);
    test::require(c30.fps < 30.05, "fixed grid: 30 fps cap still applies");
    // Default (sliding) unchanged: the flag is off unless set.
    Fake a;
    auto p = a.make();
    test::require(!p->fixed_grid() && p->fixed_grace_hits() == 0, "fixed grid default off");
}

// NWIIU_PACE_LATE_SKIP: a vsync wait of a frame that is already late returns at once. Yoshi's frame end is
// work -> GX2WaitForVsync -> swap (guest 0x02BD9850), so the frame length is the work time once it exceeds the
// interval. Negative control: word off rounds every late frame up to a whole vblank.
std::vector<double> late_frame_lengths(int64_t work, bool late_skip, bool guest_path, uint64_t* skips = nullptr) {
    Fake f;
    auto p = f.make();
    p->set_late_skip(late_skip);
    p->swap(3);
    std::vector<double> out;
    int64_t last = f.now;
    for (int i = 0; i < 40; ++i) {
        f.now += work;
        if (guest_path) f.now += std::max<int64_t>(0, p->vsync_wait().remaining_ns());
        else p->wait_vsync();
        p->swap(3);
        if (i >= 4) out.push_back(static_cast<double>(f.now - last) / 1e6);
        last = f.now;
    }
    if (skips) *skips = p->late_skips();
    return out;
}

void test_late_skip_never_waits_when_late() {
    const std::pair<int, double> cases[] = {{40, 50.05}, {49, 50.05}, {51, 51.0}, {57, 57.0}, {70, 70.0}};
    for (bool guest_path : {false, true}) {
        for (const auto& [work_ms, want] : cases) {
            uint64_t skips = 0;
            for (double got : late_frame_lengths(work_ms * 1000000LL, true, guest_path, &skips))
                test::require(got > want - 0.2 && got < want + 0.2, "late skip: frame length");
            test::require((work_ms > 50) == (skips > 0), "late skip: counted only for late frames");
        }
        // control: word off quantises 51 / 57 ms to 4 vblanks
        for (double got : late_frame_lengths(57000000LL, false, guest_path))
            test::require(got > 66.0, "control: late skip off rounds up to a vblank");
    }
}

void test_late_skip_back_to_back_waits_block() {
    Fake f;
    auto p = f.make();
    p->set_late_skip(true);
    p->swap(3);
    f.now += 70000000LL;
    const int64_t start = f.now;
    p->wait_vsync();
    test::require(f.now == start, "late: first wait returns at once");
    p->wait_vsync();
    test::require(f.now - start == kP, "late: the next wait blocks one whole vblank");
    p->wait_vsync();
    test::require(f.now - start == 2 * kP, "late: one skip per flip only");
    test::require(p->late_skips() == 1, "one skip counted");
}

void test_late_skip_off_is_identical() {
    // Same irregular schedule with a default pacer and with the word explicitly off: same sleeps.
    Fake a, b;
    auto pa = a.make(), pb = b.make();
    pb->set_late_skip(false);
    pa->swap(2);
    pb->swap(2);
    const int64_t work[] = {10000000, 40000000, 33000000, 70000000, 1000000, 51000000};
    for (int i = 0; i < 60; ++i) {
        a.now += work[i % 6];
        b.now += work[i % 6];
        pa->wait_vsync();
        pb->wait_vsync();
        pa->swap(2);
        pb->swap(2);
    }
    test::require(a.slept_to == b.slept_to && a.now == b.now && pb->late_skips() == 0, "off = unchanged");
}

// nxcore2free: the guest-sleeper path (NWIIU_PACE_VSYNC_SLEEP=1) arms no sleep when the wait took the late skip
// (Wait::late). Frame = work -> vsync_wait (guest sleeps to deadline unless late) -> swap(interval).
std::vector<double> guest_frames(int64_t work, uint32_t interval, bool late_skip, int n = 40,
                                 uint64_t* late_waits = nullptr) {
    Fake f;
    auto p = f.make();
    p->set_late_skip(late_skip);
    p->set_vsync_grace_ns(8'000'000);  // the card's NWIIU_VSYNC_GRACE_US=8000
    p->swap(interval);
    std::vector<double> out;
    int64_t last = f.now;
    uint64_t lw = 0;
    for (int i = 0; i < n; ++i) {
        f.now += work;
        const auto w = p->vsync_wait();
        if (w.late) ++lw;
        else if (w.deadline_ns > f.now) f.now = w.deadline_ns;  // the guest sleeper
        p->swap(interval);
        if (i >= 4) out.push_back(static_cast<double>(f.now - last) / 1e6);
        last = f.now;
    }
    if (late_waits) *late_waits = lw;
    return out;
}

void test_late_skip_guest_path_interval2() {
    uint64_t lw = 0;
    // word off rounds a 46 ms frame at interval 2 up to the next vblank (3 x 16.68 = 50.05)
    for (double got : guest_frames(46'000'000, 2, false, 40, &lw))
        test::require(got > 49.8 && got < 50.3, "guest path, word off: 46 ms -> 50.05 ms");
    test::require(lw == 0, "word off: no late wait");
    for (double got : guest_frames(46'000'000, 2, true, 40, &lw))
        test::require(got > 45.8 && got < 46.2, "guest path, word on: 46 ms stays 46 ms");
    test::require(lw >= 36, "word on: every late frame takes the skip (Wait::late, no sleeper armed)");
    // a frame shorter than its interval still waits for its vblank
    for (double got : guest_frames(30'000'000, 2, true, 40, &lw))
        test::require(got > 33.1 && got < 33.6, "guest path, word on: 30 ms at interval 2 still waits to 33.37");
    test::require(lw == 0, "short frames never skip");
}

void test_late_skip_never_faster_than_real_time() {
    // Frames just under their interval (49.5 ms at interval 3 = 50.05) must not skip: a skip there would flip at
    // 49.5 ms and the game (one step per frame) would run 1.1 % faster than real time. Old rule (1 ms slack) did.
    for (const int64_t work : {49'200'000LL, 49'500'000LL, 50'000'000LL}) {
        uint64_t lw = 0;
        const auto fr = guest_frames(work, 3, true, 60, &lw);
        double sum = 0;
        for (double got : fr) {
            test::require(got >= 3 * kP / 1e6 - 0.01, "late skip: no frame shorter than its interval");
            sum += got;
        }
        test::require(sum / fr.size() >= 3 * kP / 1e6 - 0.01, "late skip: pace <= 1.0");
    }
    // and the grace window (GRACE_US) returns late = false (it is not a skip)
    Fake f;
    auto p = f.make();
    p->set_vsync_grace_ns(8'000'000);
    p->swap(1);
    f.now += kP + 2'000'000;
    const auto w = p->vsync_wait();
    test::require(!w.late && p->grace_hits() == 1, "grace hit is not a late skip");
}

void test_queued_vsync() {
    Fake f;
    const auto start = f.now;
    auto p = f.make();
    p->set_queued_wait_ns(2'000'000);
    test::require(p->tracks_owner(), "queued waits require an owner");
    p->swap(1, 7);
    p->wait_vsync(7);
    for (int i = 2; i <= 101; ++i) {
        f.now += 10'000'000;
        p->swap(1, 7);
        f.now = start + i * kP + (i % 3) * 1'000'000;
        if (i % 2)
            test::require(p->vsync_wait(7).remaining_ns() == 1, "guest claims its flip");
        else
            test::require(p->wait_vsync(7) == static_cast<uint64_t>(i), "host claims its flip");
    }
    test::require(p->phase_hits() == 100 && !p->grace_shift_ns(), "no accumulated delay");
    p->wait_vsync(7);
    test::require(f.now == start + 102*kP, "second wait goes to next absolute boundary");

    for (int test_case = 0; test_case < 11; ++test_case) {
        Fake g;
        auto q = g.make(test_case == 0 ? 60 : 0);
        q->set_queued_wait_ns(test_case == 1 ? 0 : 2'000'000);
        const unsigned owner = test_case == 2 ? 0 : 7;
        q->swap(test_case == 3 ? 0 : 1, owner);
        q->wait_vsync(test_case == 4 ? 8 : owner);
        g.now += 10'000'000;
        q->swap(test_case == 5 ? 2 : 1, owner);
        if (test_case == 6) q->reset_phase();
        if (test_case == 7) q->swap(1, owner);
        g.now = q->vblank_time(q->last_flip_vblank()) + 1'000'000;
        if (test_case == 8) g.now += 1'000'001;
        if (test_case == 9) g.now += kP;
        const auto wait = q->vsync_wait(test_case == 10 ? 8 : owner);
        test::require(wait.remaining_ns() > 1 && !q->grace_hits(),
                      "ineligible wait retains normal pacing");
    }
}

int main() {
    test_late_skip_guest_path_interval2();
    test_late_skip_never_faster_than_real_time();
    test_late_skip_never_waits_when_late();
    test_late_skip_back_to_back_waits_block();
    test_late_skip_off_is_identical();
    test_queued_vsync();
    test_phase_grace();
    test_cafe_timebase();
    test_display_refresh_independent();
    test_interval_rates();
    test_fast_host_40fps_is_capped_to_30();
    test_explicit_30fps_cap_does_not_add_a_vblank();
    test_no_bursts_and_no_debt();
    test_wait_for_vsync_wakes_on_vblank();
    test_counters_monotonic();
    test_interval_zero_flips_immediately();
    test_wait_then_swap_does_not_stack();
    test_fps_cap();
    test_clock_tie_ratio_slow_fast_host();
    test_clock_tie_never_backwards_when_guest_ahead();
    test_clock_tie_idle_jump_capped_by_wall();
    test_clock_tie_idle_heavy_ratio_10s();
    test_gx2_handlers_use_pacer();
    test_pace_deferred_for_skip();
    test_harvest_unpaced_switch();
    test_ns_to_next_vblank_and_tie_ticks();
    test_vsync_accounting_crosses_boundary();
    test_absolute_guest_deadlines();
    test_swap_wait_ns_matches_host_sleep_path();
    test_vsync_grace();
    test_vsync_grace_counts_each_vblank_once();
    test_vsync_grace_interval_limit();
    test_vsync_grace_recover();
    test_vsync_grid_fixed();
    return 0;
}
