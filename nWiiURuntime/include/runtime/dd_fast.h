#pragma once
// ddfast (2026-12-22): NWIIU_DD_FAST, GX2DrawDone waits only for the newest
// queued command the guest could observe (default off).
//
// Today (live render thread, RENDER_THREAD_FRAMES=0) every GX2DrawDone waits
// until EVERYTHING queued has executed. A queued draw copies its inputs at
// queue time (stage 2c/2d snapshots), so a pending draw is invisible to the
// guest unless it
//   so       WRITES guest memory when executed (stream-out records),
//   surface  is an async surface request (copy / clear / depth copy) whose
//            misprediction fallback writes guest RAM on the render thread,
//   query    is a visibility query (result written to guest memory),
//   liveread READS guest memory at execute time instead of from its snapshot
//            (vertex buffer over the copy limit, snapshot arena overflow,
//            unmapped range, index range not copied, cube mask fault, any
//            command at all when snapshots are off),
//   soread   reads ONLY stream-out target ranges live (NWIIU_STREAM_OUT_LIVE).
// Sync surface requests (readbacks included) already block the guest in
// live_surface_request, they are never pending at a DrawDone.
//
// The tracker keeps the newest queued ticket per reason. =1 waits for the
// newest of all five; =2 exempts so + soread (needs NWIIU_SO_GUEST_SYNC=1,
// which makes a real guest access to a pending target wait). The swap fence
// is not touched (it drains everything).
//
// ddcemu =3 (Cemu's GX2DrawDone: wait until the command processor has READ
// what was queued, not until it ran): DrawDone returns once the render thread
// has dequeued (taken ownership of, Ring::take) every command queued before
// the call. Commands are self-contained at queue time (snapshots), so only
// those whose results the guest really observes still wait for execution:
// surface (async surface op, guest-RAM fallback), query (visibility result),
// liveread (input read live at execute time). Stream-out (so + soread) is
// GPU-only (Cemu keeps SO records in a GPU mirror and fills guest RAM with
// filler; the game is fine), so it needs no NWIIU_SO_GUEST_SYNC.
// NWIIU_DD_SO_SYNC=1 (debug) makes so + soread wait for execution again.
// Not routed through the render thread at all (nothing to wait for):
// GX2SaveStreamOutContext (offset tracked on the guest thread), timestamps
// (DMAE stub), occlusion results (polled, GX2QueryGetOcclusionResult),
// sync surface requests / readbacks (already wait in live_surface_request).
// The event-1 callback fires at DrawDone return, as at =1/=2.
// Timestamps: upstream NativeU (kavsta/main 4fc67197) adds GX2WaitTimeStamp /
// GX2GetLastSubmittedTimeStamp; its wait goes through the same
// live_frame_fence(kFenceDrawDone) as GX2DrawDone, so it gets exactly the same
// semantics at every mode (at =3: retired = the render thread has dequeued
// everything submitted, guest-visible kinds executed). This is Cemu's model,
// where GX2DrawDone IS GX2WaitTimeStamp(last submitted) and a timestamp
// retires when the CP has parsed it. Keep both on the one fence after the
// rebase (tests: test_timestamp_same_fence).
//
// Pure logic: tests/dd_fast_test.cpp.

#include <algorithm>
#include <array>
#include <cstdint>

namespace nwii::runtime::ddfast {

enum Reason : int { kSo = 0, kSoRead, kSurface, kQuery, kLiveRead, kReasons };
inline const char* reason_name(int r) {
    static constexpr const char* names[kReasons] = {"so", "soread", "surface", "query", "liveread"};
    return r >= 0 && r < kReasons ? names[r] : "none";
}

// "1" strict, "2" stream-out exempt, "3" Cemu dequeue-ack (ddcemu),
// anything else off.
inline int parse_mode(const char* v) {
    if (v == nullptr || v[0] == '\0' || v[1] != '\0') return 0;
    return v[0] == '1' ? 1 : v[0] == '2' ? 2 : v[0] == '3' ? 3 : 0;
}

// nxtitle NWIIU_DD_SURFACE_TRUST=N (default off, needs DD_FAST>=1 and
// NWIIU_RENDER_THREAD_SURF_ASYNC=2): an async surface request (copy / clear /
// depth copy) whose request key the render thread has answered "handled"
// (done on the GPU, no guest-RAM write) at least N times in a row is not a
// DrawDone blocker. A handled request never writes guest RAM, so waiting for
// it gives the guest nothing; only the misprediction fallback (the GPU did
// not handle it after all) writes guest RAM, and that is what the kSurface
// blocker waits for today. Cemu never writes a copy result to guest RAM, so a
// trusted request is Cemu's model. Measured on Switch hardware (Yoshi title,
// hw19/hw22): the guest sat 44-150 ms per frame in these waits for the render
// thread to reach the copy, with 0 mispredictions in every run.
// Values: decimal 1..1000000; anything else is off (0).
inline uint32_t parse_surface_trust(const char* v) {
    if (v == nullptr || v[0] == '\0') return 0;
    uint32_t n = 0;
    for (const char* p = v; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9' || p - v >= 7) return 0;
        n = n * 10u + static_cast<uint32_t>(*p - '0');
    }
    return n <= 1000000u ? n : 0u;
}
// True: queue this async surface request without noting it as a blocker.
// streak = consecutive handled answers for its key (SurfacePredictor).
inline bool surface_trusted(uint32_t trust, uint32_t streak, bool is_query) {
    return trust != 0 && !is_query && streak >= trust;
}

// so_sync: NWIIU_DD_SO_SYNC=1 at =3 (stream-out waits for execution again).
inline bool exempt(int mode, int reason, bool so_sync = false) {
    if (mode == 3 && so_sync) return false;
    return mode >= 2 && (reason == kSo || reason == kSoRead);
}

struct Plan {
    uint64_t ticket{};  // wait until this many commands executed
    int reason{-1};     // blocking command class (-1: nothing guest-visible pending)
    uint64_t take{};    // =3: wait until this many commands dequeued (0: none)
};

class Tracker {
public:
    void note(int reason, uint64_t ticket) {
        if (reason < 0 || reason >= kReasons) return;
        last_[static_cast<size_t>(reason)] = std::max(last_[static_cast<size_t>(reason)], ticket);
    }
    uint64_t newest(int reason) const { return last_[static_cast<size_t>(reason)]; }
    // mode 0: today's rule (everything queued, `now`). Otherwise the newest
    // non-exempt guest-visible ticket, never above `now`.
    // pipe (nxsync NWIIU_DD_PIPE, =3 only): no dequeue wait (take stays 0).
    Plan plan(int mode, uint64_t now, bool so_sync = false, bool pipe = false) const {
        if (mode <= 0) return {now, -1};
        Plan best{0, -1};
        for (int r = 0; r < kReasons; ++r) {
            if (exempt(mode, r, so_sync)) continue;
            const uint64_t t = last_[static_cast<size_t>(r)];
            if (t > best.ticket) best = {t, r};
        }
        best.ticket = std::min(best.ticket, now);
        if (mode == 3 && !pipe) best.take = now;
        return best;
    }
    void reset() { last_.fill(0); }

private:
    std::array<uint64_t, kReasons> last_{};
};

// gx2async NWIIU_DD_SWAP=1 (default off, needs =3): GX2SwapScanBuffers no
// longer drains the ring. Today the swap fence waits for everything queued, so
// at =3 the wait a DrawDone saved moves to the swap whenever the render thread
// is behind (nucps2 / ddfast measured exactly that). With the word the swap
// waits only for
//   - everything up to the PREVIOUS swap (at most one frame in flight; the
//     ring size bounds it further), and
//   - every non-exempt guest-visible command (the same Plan as =3's DrawDone:
//     surface / query / liveread; stream-out GPU-only unless DD_SO_SYNC),
// never for the dequeue. Inputs are self-contained at queue time (snapshots),
// so the render thread finishing frame N while the guest builds frame N+1 is
// only visible through presentation timing. A pending save state (savestate
// armed) drains as before (wiiu_renderer.h dd_swap_fence).
inline bool parse_swap(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }
// Ticket the swap fence waits for (commands executed), never above `now`.
// `prev_swap` = tickets up to and including the previous frame's swap command.
inline uint64_t swap_ticket(const Plan& p, uint64_t prev_swap, uint64_t now) {
    return std::min(std::max(p.ticket, prev_swap), now);
}

// nxsync NWIIU_DD_PIPE=1 (default off, needs =3; switches DD_SWAP on): the
// guest builds frame N+1 while the render thread still executes frame N.
// hw22 (Switch, best4, =3): the one non-fast GX2DrawDone per frame waits
// 17-23 ms/f at the hub/level only for the render thread to DEQUEUE (take)
// what the guest queued; nothing guest-visible is pending (blockers 0). The
// dequeue gives the guest nothing it can observe (inputs are snapshots), it
// is pacing: it serialises guest frame N+1 behind the render thread.
// With the word:
//   GX2DrawDone / GX2Flush+callback / GX2WaitTimeStamp: wait only for the
//     non-exempt guest-visible commands (surface, query, liveread; so+soread
//     with DD_SO_SYNC), as =3 already does, and NOT for the dequeue;
//   GX2SwapScanBuffers: DD_SWAP's rule (previous frame's swap executed +
//     guest-visible commands), so at most one finished frame is queued
//     behind the one being built; the ring (RENDER_THREAD_RING) and the
//     snapshot arena (overflow -> liveread -> waits) bound it further.
// Steady frame = max(guest, render) instead of guest + render tail.
// What may observe the overlap and is NOT covered by the blockers: texture
// bytes read live at first use (texture cache, evicted at swap), shader code
// (content hash at translate). A guest that rewrites those in place right
// after DrawDone would show new bytes one frame early: rig picture check
// (frame N bit identity) is the gate, VERIFY's read check counts the rest.
// Save states drain (dd_swap_fence).
inline bool parse_pipe(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }

enum class Outcome { fast, partial, full, take };
// fast: nothing to wait for; partial: waited for an older ticket than
// everything queued; full: waited for everything queued; take (=3): only
// waited for the render thread to dequeue what was queued.
// `taken` = commands dequeued (>= completed); only read when p.take != 0.
inline Outcome classify(const Plan& p, uint64_t completed, uint64_t now, uint64_t taken = 0) {
    if (completed >= p.ticket) return taken >= p.take || completed >= p.take ? Outcome::fast : Outcome::take;
    return p.ticket < now ? Outcome::partial : Outcome::full;
}

struct Stats {
    uint64_t calls{}, fast{}, partial{}, full{}, take{};
    uint64_t take_ns{};  // =3: part of wait_ns spent waiting for the dequeue
    uint64_t wait_ns{};
    uint64_t inflight_sum{}, inflight_max{};
    std::array<uint64_t, kReasons> block_n{}, block_ns{};  // by blocking reason
    uint64_t full_n{}, full_ns{};                         // waits for everything queued (mode 0 / liveread==now)
    // waited_ns = whole wait; take_waited_ns = the part spent waiting for
    // the dequeue (=3) after the execution wait.
    void record(const Plan& p, Outcome o, uint64_t waited_ns, uint64_t inflight_at_return,
                uint64_t take_waited_ns = 0) {
        ++calls;
        (o == Outcome::fast ? fast : o == Outcome::partial ? partial : o == Outcome::take ? take : full) += 1;
        wait_ns += waited_ns;
        take_ns += take_waited_ns;
        inflight_sum += inflight_at_return;
        inflight_max = std::max(inflight_max, inflight_at_return);
        if (o == Outcome::fast || o == Outcome::take) return;  // nothing guest-visible waited for
        const uint64_t exec_ns = waited_ns - std::min(waited_ns, take_waited_ns);
        if (p.reason >= 0) {
            ++block_n[static_cast<size_t>(p.reason)];
            block_ns[static_cast<size_t>(p.reason)] += exec_ns;
        } else {
            ++full_n;
            full_ns += exec_ns;
        }
    }
};

}  // namespace nwii::runtime::ddfast
