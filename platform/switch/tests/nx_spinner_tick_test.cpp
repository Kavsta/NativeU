// best6 nxspin: the stall-spinner tick never blocks on game GPU work. A fake device whose game queue never drains
// (GPU at its minimum clock, seconds of backlog): the spinner keeps presenting from its own fences, skips frames
// instead of waiting, and a held present mutex is a skip, not a wait.
#undef NDEBUG
#include "nx/spinner_tick.h"

#include <cstdio>

using namespace nwii::nx::spin;
static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

struct FakeDevice {
    // game side
    bool game_queue_idle = false;   // never true in these tests: any wait on it would hang
    bool mutex_held_by_game = false;
    // spinner side
    bool stalled = true, began = false, splash = false, game_frame_last = true;
    bool readback_queued = false, readback_done = false, held = false;
    bool aux_done[2] = {true, true};  // aux fences
    bool locked = false;
    int presents = 0, last_staging = -1;
    int waits = 0;  // any blocking call would bump this

    bool try_lock() { if (mutex_held_by_game) return false; locked = true; return true; }
    void unlock() { CHECK(locked); locked = false; }
    bool want_frame() { CHECK(locked); return stalled; }
    bool take_began() { const bool b = began; began = false; return b; }
    bool splash_source() { return splash; }
    bool need_readback() { return game_frame_last; }
    void start_readback() { CHECK(locked); readback_queued = true; held = false; }
    bool poll_readback() { if (readback_queued && readback_done) { held = true; readback_queued = false; return true; } return false; }
    bool held_valid() { return held; }
    int free_staging() { for (int i = 0; i < 2; ++i) if (aux_done[i]) return i; return -1; }
    void present(int i, bool) { CHECK(locked); CHECK(aux_done[i]); aux_done[i] = false; ++presents; last_staging = i; }
};

static void test_never_waits_on_game_queue() {
    FakeDevice d;
    State st;
    d.began = true;
    // stall begins: readback queued, nothing drawn yet, tick returned (did not wait)
    CHECK(tick(st, d) == Result::skip_held_pending);
    CHECK(d.readback_queued && !d.locked);
    CHECK(tick(st, d) == Result::skip_held_pending);
    // readback fence lands (aux queue only; the game queue is still busy)
    d.readback_done = true;
    CHECK(tick(st, d) == Result::presented && d.last_staging == 0);
    CHECK(tick(st, d) == Result::presented && d.last_staging == 1);
    // both spinner frames still in flight: skip, never wait
    CHECK(tick(st, d) == Result::skip_inflight);
    CHECK(st.skip_inflight == 1);
    d.aux_done[1] = true;
    CHECK(tick(st, d) == Result::presented && d.last_staging == 1);
    CHECK(!d.game_queue_idle && d.waits == 0 && !d.locked);
    CHECK(st.frames == 3);
}

static void test_present_mutex_busy_is_a_skip() {
    FakeDevice d;
    State st;
    d.held = true;
    d.mutex_held_by_game = true;
    for (int i = 0; i < 100; ++i) CHECK(tick(st, d) == Result::skip_lock);
    CHECK(st.skip_lock == 100 && d.presents == 0);
    d.mutex_held_by_game = false;
    CHECK(tick(st, d) == Result::presented);
}

static void test_splash_needs_no_readback() {
    FakeDevice d;
    State st;
    d.splash = true;
    d.began = true;
    CHECK(tick(st, d) == Result::presented);
    CHECK(!d.readback_queued);
}

static void test_idle_and_no_source() {
    FakeDevice d;
    State st;
    d.stalled = false;
    CHECK(tick(st, d) == Result::idle && !d.locked);
    d.stalled = true;
    d.game_frame_last = false;  // stall over a spinner/synthetic frame: no readback, nothing held
    d.began = true;
    CHECK(tick(st, d) == Result::skip_no_source);
    CHECK(!d.readback_queued && d.presents == 0);
}

static void test_new_stall_drops_old_held() {
    FakeDevice d;
    State st;
    d.held = true;
    CHECK(tick(st, d) == Result::presented);
    d.began = true;  // a new stall: the old held picture is stale, read back again
    d.readback_done = false;
    CHECK(tick(st, d) == Result::skip_held_pending);
    CHECK(st.held == Held::pending);
}

int main() {
    test_never_waits_on_game_queue();
    test_present_mutex_busy_is_a_skip();
    test_splash_needs_no_readback();
    test_idle_and_no_source();
    test_new_stall_drops_old_held();
    if (g_failures) { std::fprintf(stderr, "nx_spinner_tick_test: %d failures\n", g_failures); return 1; }
    std::puts("nx_spinner_tick_test ok");
    return 0;
}
