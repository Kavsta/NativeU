#pragma once
// best6 nxspin: one stall-spinner tick that never waits for game GPU work.
//
// HW 12-23 (5c/5d): the spinner presented through Presenter::present_rgba on the SDL_GPU shim's queue. That call
// starts with dkQueueWaitIdle(shared queue) and ran under g_present_mutex + nx_gpu_lock: with the GPU at its FastLoad
// minimum clock it waited for the game's whole backlog, so the spinner froze AND the game's next present waited on
// the mutex. 5d stopped ticking under the boost, which the USER saw as a hang ("spinner still stuck").
//
// Now (any boost state):
//  - the present mutex is only try-locked: a busy mutex = the game is presenting = skip this tick;
//  - spinner frames go through the presenter's own queue (aux queue) from one of two staging buffers; a buffer whose
//    fence has not signalled is still in flight, both in flight = skip the frame (never wait);
//  - the held picture is read back on the aux queue too (GPU-side wait for the last game present's fence, CPU polls
//    the readback fence on later ticks); until it lands the spinner draws nothing.
// The Backend owns every device call; it has no blocking method by construction (see nx_spinner_tick_test).
#include <cstdint>

namespace nwii::nx::spin {

enum class Held : uint8_t { none, pending, ready };
enum class Result : uint8_t { idle, presented, skip_lock, skip_inflight, skip_held_pending, skip_no_source };

struct State {
    Held held{Held::none};
    uint64_t frames{}, skip_lock{}, skip_inflight{}, skip_held{};
};

// Backend:
//   bool try_lock();  void unlock();                 present mutex, try only
//   bool want_frame(); bool take_began();            stall/splash state (under the lock)
//   bool splash_source();                            the splash picture is the source (no readback needed)
//   bool need_readback();                            stall began over a game frame: read the held frame back
//   void start_readback();                           queue it on the aux queue (no wait)
//   bool poll_readback();                            readback fence signalled -> copied into the held picture
//   bool held_valid();                               a held picture exists
//   int  free_staging();                             staging buffer whose fence signalled, -1 = both in flight
//   void present(int staging, bool splash);          compose + submit + present on the aux queue (no wait)
template <class Backend>
Result tick(State& st, Backend& b) {
    if (!b.try_lock()) { ++st.skip_lock; return Result::skip_lock; }
    struct Unlock { Backend& b; ~Unlock() { b.unlock(); } } unlock{b};
    if (!b.want_frame()) return Result::idle;
    const bool splash = b.splash_source();
    if (b.take_began()) {
        st.held = Held::none;
        if (!splash && b.need_readback()) { b.start_readback(); st.held = Held::pending; }
    }
    if (!splash) {
        if (st.held == Held::pending) {
            if (!b.poll_readback()) { ++st.skip_held; return Result::skip_held_pending; }
            st.held = Held::ready;
        }
        if (!b.held_valid()) return Result::skip_no_source;
    }
    const int i = b.free_staging();
    if (i < 0) { ++st.skip_inflight; return Result::skip_inflight; }
    b.present(i, splash);
    ++st.frames;
    return Result::presented;
}

}  // namespace nwii::nx::spin
