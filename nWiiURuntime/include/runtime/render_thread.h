#pragma once
// csrender NWIIU_RENDER_THREAD (default off): live-read render thread.
//
// A single producer (cooperative scheduler or HLE-gate owner)
// hands each GX2 event to the render thread through a fixed ring of recycled
// slots. For inputs outside the configured snapshots, ordering
// against guest writes is kept by ticket fences instead:
//
//   ticket = ring.commit()      number of commands submitted so far
//   ring.wait(ticket)           producer blocks until that many are completed
//   ring.drain()                wait(submitted())
//
// Pure C++ (no SDL, no GX2) so the queue / fence / ordering rules are unit
// tested on synthetic command streams (tests/render_thread_test.cpp).

#include "runtime/frame_phases.h"  // nxcore2free
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include "runtime/thr_census.h"
#include "runtime/read32_census.h"
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <vector>

namespace nwii::runtime::rthread {

enum class Mode : uint8_t {
    off,
    on,      // producer and consumer overlap; fences only where required
    serial,  // stress / ordering proof: every command is waited for
};

// NWIIU_RENDER_THREAD: unset / "" / 0 / off = off, 1 / on = on, 2 / serial =
// serial. Anything else is off (an unknown value must not change rendering).
inline Mode parse_mode(const char* value) {
    if (value == nullptr) return Mode::off;
    const std::string_view text{value};
    if (text == "1" || text == "on") return Mode::on;
    if (text == "2" || text == "serial") return Mode::serial;
    return Mode::off;
}

// wwhd5 NWIIU_RENDER_THREAD_YIELD=1 (default off): the SDL main thread's ring
// consumer (WiiURenderer::live_service) returns after the command in progress
// when an interrupt() is pending, instead of first draining every queued
// command. The cooperative scheduler hands the guest host thread one
// instruction budget at a time (Machine::run_coop_async) and only starts the
// next one after main_service() returns; with a full ring (Wind Waker HD:
// 3000-7000 draws per frame, ring 2048) the guest sat idle until the whole
// ring was drained, which serialised guest and render work again. Order is
// unchanged (FIFO ring, the next main_service() call continues where this one
// stopped); only when the main thread notices the finished budget moves.
// "1" = on, anything else = off.
inline bool parse_yield(const char* value) {
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

// NWIIU_RENDER_THREAD_RING: slots in the command ring. Default 256; a value
// is clamped to 64..kMaxRingSlots (each slot holds a GX2 state copy, ~12.5 KB).
// With NWIIU_RENDER_THREAD_FRAMES=1 the ring bounds how far the render thread
// may lag, so it must hold a whole frame of commands to overlap one.
// wwhdperf 2026-12-08: the limit was 4096; a title whose display lists replay
// ~4700 draws per frame in one burst (sailing scenes) filled it and the guest
// waited for one free slot per command (`Ring::begin` ~20 % of the guest host
// thread) while the render thread idled later in the frame. 16384 slots
// (~200 MB) is the new ceiling; the default is unchanged.
inline constexpr size_t kMaxRingSlots = 16384;
inline size_t parse_ring_slots(const char* value, size_t fallback = 256) {
    if (value == nullptr || *value == 0) return fallback;
    size_t slots = 0;
    for (const char* c = value; *c != 0; ++c) {
        if (*c < '0' || *c > '9') return fallback;
        slots = slots * 10 + static_cast<size_t>(*c - '0');
        if (slots > 1u << 20) return kMaxRingSlots;
    }
    return slots < 64 ? 64 : slots > kMaxRingSlots ? kMaxRingSlots : slots;
}

// nxrender R1b NWIIU_RENDER_THREAD_REFILL (default off = 1 slot): how many
// slots must be free again before a producer that found the ring full goes
// on. Off, a full ring hands the guest one slot per completed command: one
// condition-variable round trip on both threads per command (Switch menu,
// hw17: 801 commands/frame, full=153820, ~557 waits/frame). "1" / "half" =
// capacity/2 (one park per half ring), a number = that many slots (clamped
// to 1..capacity). Order and fences are unchanged: the producer only waits
// longer before reusing slots that the consumer has already completed.
inline size_t parse_refill(const char* value, size_t capacity) {
    if (value == nullptr || *value == 0 || capacity == 0) return 1;
    const std::string_view text{value};
    if (text == "1" || text == "half") return capacity / 2 > 0 ? capacity / 2 : 1;
    size_t slots = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return 1;
        slots = slots * 10 + static_cast<size_t>(c - '0');
        if (slots > capacity) return capacity;
    }
    return slots == 0 ? 1 : slots;
}

inline void cpu_relax() {
#if defined(__aarch64__)
    __asm__ __volatile__("isb");
#elif defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#else
    std::this_thread::yield();
#endif
}

// 64-bit content hash of guest ranges (NWIIU_RENDER_THREAD_VERIFY). Not
// cryptographic; equal bytes in equal order give equal values.
struct RangeHash {
    uint64_t value{0x9E3779B97F4A7C15ull};
    void add(const uint8_t* data, size_t size) {
        uint64_t h = value ^ (uint64_t{size} * 0xFF51AFD7ED558CCDull);
        while (size >= 8) {
            uint64_t word;
            std::memcpy(&word, data, 8);
            h = (h ^ word) * 0xC4CEB9FE1A85EC53ull;
            h ^= h >> 29;
            data += 8;
            size -= 8;
        }
        uint64_t tail = 0;
        if (size != 0) std::memcpy(&tail, data, size);
        h = (h ^ tail) * 0xC4CEB9FE1A85EC53ull;
        h ^= h >> 32;
        value = h;
    }
};

// Single-producer / single-consumer ring of reusable slots with a ticket
// fence. Slots keep their storage between uses (no per-command allocation).
template <class T> class Ring {
public:
    struct Stats {
        uint64_t full_waits{};      // begin() found the ring full
        uint64_t producer_parks{};  // producer slept on the condition variable
        uint64_t consumer_parks{};  // consumer slept on the condition variable
        uint64_t max_depth{};
    };
    enum class Wake : uint8_t { work, interrupted, timeout };

    // capacity is rounded up to a power of two. spin = relax iterations
    // before either side parks (0 = park at once, used by tests).
    explicit Ring(size_t capacity = 1024, uint32_t spin = 2000)
        : spin_(spin) {
        size_t size = 2;
        while (size < capacity) size <<= 1;
        mask_ = size - 1;
        slots_ = std::make_unique<T[]>(size);
    }
    Ring(const Ring&) = delete;
    Ring& operator=(const Ring&) = delete;

    size_t capacity() const { return mask_ + 1; }
    // nxrender R1b: free slots a full ring waits for (parse_refill); 1 = legacy.
    void set_refill(size_t slots) {
        refill_ = slots < 1 ? 1 : slots > capacity() ? capacity() : slots;
    }
    size_t refill() const { return refill_; }

    // ---- producer ----
    // Slot for the next command. Blocks while the ring is full (back
    // pressure); after fail() it never blocks.
    T& begin() {
        const uint64_t head = head_.load(std::memory_order_relaxed);
        if (head - tail_.load(std::memory_order_acquire) >= capacity()) {
            full_waits_.fetch_add(1, std::memory_order_relaxed);
            if (!wait(head - capacity() + refill_)) {
                // Failed and still full: the command is dropped, the caller
                // gets a private slot so it never touches one in use.
                if (overflow_ == nullptr) overflow_ = std::make_unique<T>();
                dropping_ = true;
                return *overflow_;
            }
        }
        return slots_[head & mask_];
    }
    // Publishes the slot from begin(). Returns its ticket.
    uint64_t commit() {
        if (dropping_) {
            dropping_ = false;
            return head_.load(std::memory_order_relaxed);
        }
        const uint64_t ticket = head_.load(std::memory_order_relaxed) + 1;
        head_.store(ticket, std::memory_order_seq_cst);
        const uint64_t depth = ticket - tail_.load(std::memory_order_relaxed);
        if (depth > max_depth_.load(std::memory_order_relaxed))
            max_depth_.store(depth, std::memory_order_relaxed);
        if (consumer_parked_.load(std::memory_order_seq_cst)) {
            std::lock_guard lock(mutex_);
            work_cv_.notify_one();
        }
        return ticket;
    }
    uint64_t submitted() const { return head_.load(std::memory_order_acquire); }
    uint64_t completed() const { return tail_.load(std::memory_order_acquire); }
    // Ticket a producer is parked on (0 = none). yoshidraw NWIIU_SO_BATCH.
    uint64_t waiting_ticket() const { return waiting_ticket_.load(std::memory_order_seq_cst); }
    // Blocks until `ticket` commands are completed. False = the ring failed
    // (the consumer reported an error); the caller must not rely on order.
    bool wait(uint64_t ticket) {
        waitsite::SpinTimer spin_t(thrcensus::t_role, waitsite::kRing);  // yoshiwaits
        for (uint32_t i = 0;; ++i) {
            if (tail_.load(std::memory_order_seq_cst) >= ticket) return true;
            if (failed_.load(std::memory_order_acquire)) return false;
            if (i >= spin_) break;
            cpu_relax();
        }
        spin_t.stop();
        std::unique_lock lock(mutex_);
        ++producer_parks_;
        const thrcensus::Scope census(thrcensus::kRing);
        waiting_ticket_.store(ticket, std::memory_order_seq_cst);
        done_cv_.wait(lock, [&] {
            return tail_.load(std::memory_order_seq_cst) >= ticket ||
                   failed_.load(std::memory_order_acquire);
        });
        waiting_ticket_.store(0, std::memory_order_seq_cst);
        return tail_.load(std::memory_order_seq_cst) >= ticket;
    }
    bool drain() { return wait(submitted()); }
    // ddcemu NWIIU_DD_FAST=3: commands the consumer has dequeued (taken
    // ownership of with take(); every completed command counts as taken).
    uint64_t taken() const {
        return std::max(taken_.load(std::memory_order_seq_cst), tail_.load(std::memory_order_seq_cst));
    }
    // Blocks until `ticket` commands are dequeued (not executed). Does not
    // publish waiting_ticket(): a producer parked here must not make the
    // consumer finish deferred work early (yoshidraw SO_BATCH Idle rule).
    bool wait_taken(uint64_t ticket) {
        waitsite::SpinTimer spin_t(thrcensus::t_role, waitsite::kRing);  // yoshiwaits
        for (uint32_t i = 0;; ++i) {
            if (taken() >= ticket) return true;
            if (failed_.load(std::memory_order_acquire)) return false;
            if (i >= spin_) break;
            cpu_relax();
        }
        spin_t.stop();
        std::unique_lock lock(mutex_);
        ++producer_parks_;
        const thrcensus::Scope census(thrcensus::kRing);
        waiting_taken_.store(ticket, std::memory_order_seq_cst);
        done_cv_.wait(lock, [&] { return taken() >= ticket || failed_.load(std::memory_order_acquire); });
        waiting_taken_.store(0, std::memory_order_seq_cst);
        return taken() >= ticket;
    }

    // ---- consumer ----
    // Oldest unfinished command, or nullptr when the ring is empty.
    T* peek() {
        const uint64_t tail = tail_.load(std::memory_order_relaxed);
        if (tail == head_.load(std::memory_order_seq_cst)) return nullptr;
        return &slots_[tail & mask_];
    }
    // yoshidraw NWIIU_SO_HOIST: the i-th queued command after the oldest
    // (i = 0 is peek()), or nullptr past the newest published one. Consumer only;
    // the producer never writes a published slot before it is completed.
    T* peek_ahead(size_t i) {
        const uint64_t tail = tail_.load(std::memory_order_relaxed);
        if (tail + i >= head_.load(std::memory_order_seq_cst)) return nullptr;
        return &slots_[(tail + i) & mask_];
    }
    // nxresolve1 NWIIU_NX_RESOLVE_AHEAD: the queued command of `ticket` (1-based, as commit() returns it), or nullptr
    // unless it is published and not completed. For the resolve helper, which reads a slot only under the baton the
    // consumer must hold before it completes that ticket; the producer never rewrites a slot before it is completed.
    T* peek_ticket(uint64_t ticket) {
        if (ticket <= tail_.load(std::memory_order_seq_cst) || ticket > head_.load(std::memory_order_seq_cst))
            return nullptr;
        return &slots_[(ticket - 1) & mask_];
    }
    // ddcemu: the command from peek() is dequeued (the consumer owns it and
    // will execute it). Releases a wait_taken() for its ticket.
    void take() {
        const auto t = tail_.load(std::memory_order_relaxed) + 1;
        if (taken_.load(std::memory_order_relaxed) >= t) return;
        taken_.store(t, std::memory_order_seq_cst);
        if (waiting_taken_.load(std::memory_order_seq_cst) == t) {
            std::lock_guard lock(mutex_);
            done_cv_.notify_one();
        }
    }
    // Marks the command from peek() finished and releases its fence.
    void complete() {
        const auto completed = tail_.load(std::memory_order_relaxed) + 1;
        tail_.store(completed, std::memory_order_seq_cst);
        // ddcemu: a completion also counts as taken (take() skipped)
        if (const auto wt = waiting_taken_.load(std::memory_order_seq_cst); wt != 0 && wt <= completed) {
            std::lock_guard lock(mutex_);
            done_cv_.notify_one();
        }
        // A single producer waits for one exact ticket. Earlier completions
        // cannot satisfy it. The producer rechecks tail_ after publishing
        // its ticket so a completion racing with parking cannot be lost.
        if (waiting_ticket_.load(std::memory_order_seq_cst) == completed) {
            std::lock_guard lock(mutex_);
            done_cv_.notify_one();
        }
    }
    // Waits for a command, an interrupt() or the deadline.
    Wake wait_work(std::chrono::steady_clock::time_point deadline) {
        waitsite::SpinTimer spin_t(thrcensus::t_role, waitsite::kIdle);  // yoshiwaits
        for (uint32_t i = 0;; ++i) {
            if (take_interrupt())
                return Wake::interrupted;
            if (tail_.load(std::memory_order_relaxed) !=
                head_.load(std::memory_order_seq_cst))
                return Wake::work;
            if (i >= spin_) break;
            cpu_relax();
        }
        spin_t.stop();
        std::unique_lock lock(mutex_);
        ++consumer_parks_;
        const thrcensus::Scope census(thrcensus::kIdle);
        const framephases::RenderIdle fp_idle;  // nxcore2free NWIIU_NX_FRAME_PHASES: render idle vs main fork phases
        consumer_parked_.store(true, std::memory_order_seq_cst);
        const bool woke = work_cv_.wait_until(lock, deadline, [&] {
            return interrupt_.load(std::memory_order_seq_cst) ||
                   tail_.load(std::memory_order_relaxed) !=
                       head_.load(std::memory_order_seq_cst);
        });
        consumer_parked_.store(false, std::memory_order_seq_cst);
        if (take_interrupt())
            return Wake::interrupted;
        return woke ? Wake::work : Wake::timeout;
    }

    // ---- any thread ----
    // Consumer, between commands (NWIIU_RENDER_THREAD_YIELD): true once for a
    // pending interrupt(), which then no longer wakes the next wait_work().
    bool take_interrupt() {
        // The idle spin loop polls this on every iteration. An exchange
        // would request exclusive ownership even when there is no interrupt.
        return interrupt_.load(std::memory_order_seq_cst) &&
               interrupt_.exchange(false, std::memory_order_seq_cst);
    }
    // Makes the consumer's wait_work() return Wake::interrupted once.
    void interrupt() {
        interrupt_.store(true, std::memory_order_seq_cst);
        std::lock_guard lock(mutex_);
        work_cv_.notify_one();
    }
    // Consumer error: every current and later wait() returns false at once.
    void fail() {
        failed_.store(true, std::memory_order_release);
        std::lock_guard lock(mutex_);
        done_cv_.notify_all();
    }
    bool failed() const { return failed_.load(std::memory_order_acquire); }

    Stats stats() const {
        return {full_waits_.load(std::memory_order_relaxed),
                producer_parks_.load(), consumer_parks_.load(),
                max_depth_.load(std::memory_order_relaxed)};
    }
    void reset_max_depth() { max_depth_.store(0, std::memory_order_relaxed); }

private:
    std::unique_ptr<T[]> slots_;
    size_t mask_{};
    uint32_t spin_{};
    // Keep the two publishers on separate cache lines on Apple silicon.
    alignas(128) std::atomic<uint64_t> head_{0};  // submitted (producer writes)
    alignas(128) std::atomic<uint64_t> tail_{0};  // completed (consumer writes)
    alignas(128) std::atomic<bool> consumer_parked_{false};
    std::atomic<uint64_t> waiting_ticket_{0};
    std::atomic<uint64_t> taken_{0};          // ddcemu: dequeued (consumer writes)
    std::atomic<uint64_t> waiting_taken_{0};  // ddcemu: ticket a producer waits to be dequeued
    std::atomic<bool> interrupt_{false};
    std::atomic<bool> failed_{false};
    std::atomic<uint64_t> max_depth_{0};
    std::atomic<uint64_t> full_waits_{0};  // written by producer, sampled by consumer
    std::unique_ptr<T> overflow_;  // producer only
    bool dropping_{};              // producer only
    size_t refill_{1};             // producer only (set before use)
    std::atomic<uint64_t> producer_parks_{0};
    std::atomic<uint64_t> consumer_parks_{0};
    std::mutex mutex_;
    std::condition_variable work_cv_;
    std::condition_variable done_cv_;
};

// csrender stage 2b NWIIU_RENDER_THREAD_SURF_ASYNC=1 (default off): a surface
// request (copy / clear / depth copy) whose answer the guest only needs to
// pick between "done on the GPU" and "guest-RAM fallback" is queued without
// a fence when the last answer for the same request key was "handled". The
// key is a content hash of the request (kind, arguments, descriptor bytes).
// The render thread publishes every answer; an answer of "not handled" for a
// request that was queued without a wait is a misprediction: the render
// thread runs the guest-RAM fallback itself (in queue order) and the guest
// takes the synchronous path for that key from then on, until the GPU
// handles it again.
class SurfacePredictor {
public:
    // Guest thread: true = queue `key` without waiting for its answer.
    bool predict_handled(uint64_t key) {
        std::lock_guard lock(mutex_);
        const auto it = find(key);
        return it != nullptr && it->handled;
    }
    // nxtitle: the same prediction plus the number of consecutive "handled"
    // answers the render thread has published for `key` (0 when unknown or
    // the last answer was "not handled"; saturates at kStreakCap).
    bool predict_handled(uint64_t key, uint32_t& streak) {
        std::lock_guard lock(mutex_);
        const auto it = find(key);
        streak = it != nullptr && it->handled ? it->streak : 0u;
        return it != nullptr && it->handled;
    }
    static constexpr uint32_t kStreakCap = 1u << 20;
    // Render thread: the answer for one executed request. Returns true when
    // the request was queued without a wait and was not handled (the caller
    // must run the fallback).
    bool resolve(uint64_t key, bool queued_async, bool handled) {
        {
            std::lock_guard lock(mutex_);
            Entry* entry = find(key);
            if (entry == nullptr) {
                entry = &entries_[next_];
                next_ = (next_ + 1) % kEntries;
                entry->key = key;
                entry->streak = 0;  // a replaced slot starts a new streak
            }
            if (!handled) entry->streak = 0;
            else if (entry->streak < kStreakCap) ++entry->streak;
            entry->handled = handled;
        }
        if (queued_async && !handled) {
            mispredicts_.fetch_add(1, std::memory_order_release);
            return true;
        }
        return false;
    }
    uint64_t mispredicts() const { return mispredicts_.load(std::memory_order_acquire); }
    // Guest thread: true once for every new batch of mispredictions since
    // the last call (the caller drains the ring and logs).
    bool take_new_mispredicts() {
        const uint64_t now = mispredicts();
        if (now == seen_) return false;
        seen_ = now;
        return true;
    }

private:
    struct Entry {
        uint64_t key{};
        bool handled{};
        uint32_t streak{};  // consecutive handled answers (nxtitle surface trust)
    };
    // Small fixed table (a title issues a handful of distinct requests per
    // frame); round-robin replacement, so memory stays bounded.
    static constexpr size_t kEntries = 256;
    Entry* find(uint64_t key) {
        for (auto& entry : entries_)
            if (entry.key == key && key != 0) return &entry;
        return nullptr;
    }
    std::mutex mutex_;
    Entry entries_[kEntries]{};
    size_t next_{};
    std::atomic<uint64_t> mispredicts_{0};
    uint64_t seen_{};  // guest thread only
};

// NWIIU_RENDER_THREAD_SURF_ASYNC: 0 off (default, anything unknown), 1 clears
// only, 2 clears + copies + depth copies.
inline uint32_t parse_surf_async(const char* value) {
    if (value == nullptr || value[0] == 0 || value[1] != 0) return 0;
    return value[0] == '1' ? 1 : value[0] == '2' ? 2 : 0;
}

// The level the render thread runs with. Level 2 (copies and depth converts
// without the surface fence) is only correct when queued draws carry their
// inputs by value (NWIIU_RENDER_THREAD_SNAP >= 1): without the copies a
// title that rewrites draw inputs after GX2CopySurface returns (Color
// Splash: uniform blocks) reaches queued draws. So level 2 without
// snapshots runs as level 1; serial mode always fences.
inline uint32_t effective_surf_async(uint32_t level, uint32_t snap_level, bool serial) {
    if (serial) return 0;
    if (level >= 2 && snap_level == 0) return 1;
    return level;
}

// Key of a surface request: kind, argument words and the descriptor bytes.
// Never 0 (0 = "no key": always synchronous).
inline uint64_t surface_request_key(uint32_t kind, const uint32_t* words, size_t word_count,
                                    const uint8_t* bytes, size_t byte_count) {
    RangeHash hash;
    hash.add(reinterpret_cast<const uint8_t*>(&kind), sizeof kind);
    if (word_count != 0) hash.add(reinterpret_cast<const uint8_t*>(words), word_count * 4);
    if (byte_count != 0) hash.add(bytes, byte_count);
    return hash.value == 0 ? 1 : hash.value;
}

// pmfix (2026-12-07): the key of one renderer surface request
// (WiiURenderer::live_surface_request) from its by-value descriptor copies:
// kind, mode, sub-resource word, which descriptors are present, and their
// bytes, concatenated. The descriptor addresses are not part of it: the
// render thread answers from the copied bytes, so two requests with equal
// bytes get the same answer. A GX2CopySurface replayed from a display list
// (upstream e012ae8 records the copy) passes copies of its two GX2Surface
// descriptors stored in the list's replay block, behind the list's other
// payload (indices, uniforms), so their address moves whenever that payload
// changes size or the block moves. With the addresses in the key such a copy
// was rarely predicted, and each unpredicted one fenced on the whole queued
// frame (Color Splash: +1.1 ms route / +2.3 ms fountain main thread).
inline uint64_t surface_op_key(uint32_t kind, uint32_t mode, uint32_t sub_resource_args,
                               bool has_first, bool has_second, const uint8_t* bytes,
                               size_t byte_count) {
    const std::array<uint32_t, 3> words{
        mode, sub_resource_args, (has_first ? 1u : 0u) | (has_second ? 2u : 0u)};
    return surface_request_key(kind, words.data(), words.size(), bytes, byte_count);
}

// csrender stage 2c NWIIU_RENDER_THREAD_SNAP=1 (default off): by-value copy
// of the guest ranges a queued draw reads (uniform blocks, indices, vertex
// buffers, texture / sampler descriptors), taken when the draw is queued, so
// a guest write that overtakes the queued draw cannot change what it renders
// (the synchronous renderer reads them at that same point).
//
// The bytes live in one circular arena shared by all commands. A command's
// bytes are released when the render thread has completed its ticket; the
// producer reclaims space in ticket order and waits only when the arena is
// full of bytes still in flight.
struct SnapRange {
    uint32_t address{};  // guest address of the first byte
    uint32_t size{};
    uint64_t offset{};   // physical offset in the arena storage
};

class SnapArena {
public:
    struct Stats {
        uint64_t bytes{};       // bytes copied
        uint64_t ranges{};
        uint64_t waits{};       // allocations that had to wait for the consumer
        uint64_t overflow{};    // ranges that did not fit (read live instead)
    };

    // capacity in bytes, rounded up to 64. `extra` bytes after the circular
    // part are not managed by the arena (stage 2e: DescCache slots), so a
    // SnapRange can point there with offset >= capacity() and one SnapView
    // base serves both.
    explicit SnapArena(size_t capacity, size_t extra = 0)
        : capacity_(capacity < 64 ? 64 : (capacity + 63) & ~size_t{63}),
          extra_(extra),
          storage_(std::make_unique<uint8_t[]>(capacity_ + extra_)) {}
    SnapArena(const SnapArena&) = delete;
    SnapArena& operator=(const SnapArena&) = delete;

    size_t capacity() const { return capacity_; }
    const uint8_t* base() const { return storage_.get(); }
    // the unmanaged tail: [extra_offset(), extra_offset() + extra_size())
    uint8_t* extra() { return extra_ != 0 ? storage_.get() + capacity_ : nullptr; }
    uint64_t extra_offset() const { return capacity_; }
    size_t extra_size() const { return extra_; }
    uint64_t in_use() const { return head_ - tail_; }

    // Producer: room for `size` bytes owned by the command that will be
    // published with `ticket`. `completed()` returns the consumer's completed
    // count; `wait(t)` blocks until t commands are completed (false = the
    // consumer failed). Returns the storage or nullptr when the bytes cannot
    // fit (larger than everything not owned by `ticket` itself, or failure);
    // the caller then reads the range live.
    template <class Completed, class Wait>
    uint8_t* alloc(size_t size, uint64_t ticket, Completed&& completed, Wait&& wait,
                   uint64_t* offset) {
        if (size == 0 || size > capacity_) {
            ++stats_.overflow;
            return nullptr;
        }
        const uint64_t done = completed();
        while (count_ != 0 && front().ticket <= done) pop();
        bool waited = false;
        size_t pad = 0;
        for (;;) {
            const size_t pos = static_cast<size_t>(head_ % capacity_);
            pad = pos + size > capacity_ ? capacity_ - pos : 0;
            if (head_ + pad + size - tail_ <= capacity_) break;
            if (count_ == 0) {
                // nothing in flight: restart at the beginning of the storage
                head_ = tail_ = head_ + (capacity_ - pos);
                continue;
            }
            if (front().ticket >= ticket) {
                // only this command's own bytes are left: it cannot wait for
                // itself
                ++stats_.overflow;
                return nullptr;
            }
            if (!waited) {
                ++stats_.waits;
                waited = true;
            }
            if (!wait(front().ticket)) {
                ++stats_.overflow;
                return nullptr;
            }
            pop();
        }
        head_ += pad;
        const uint64_t start = head_ % capacity_;
        head_ += size;
        if (count_ != 0 && back().ticket == ticket) {
            back().end = head_;
        } else {
            push({head_, ticket});
        }
        stats_.bytes += size;
        ++stats_.ranges;
        *offset = start;
        return storage_.get() + start;
    }

    Stats take_stats() {
        const Stats out = stats_;
        stats_ = {};
        return out;
    }

private:
    struct Owner {
        uint64_t end{};     // monotonic byte position after the command's bytes
        uint64_t ticket{};  // the command's ticket
    };
    // FIFO of owners (producer only), grows by doubling.
    Owner& front() { return owners_[first_ & (owner_cap_ - 1)]; }
    Owner& back() { return owners_[(first_ + count_ - 1) & (owner_cap_ - 1)]; }
    void pop() {
        tail_ = front().end;
        ++first_;
        --count_;
    }
    void push(Owner owner) {
        if (count_ == owner_cap_) {
            const size_t next = owner_cap_ == 0 ? 256 : owner_cap_ * 2;
            auto grown = std::make_unique<Owner[]>(next);
            for (size_t i = 0; i < count_; ++i)
                grown[i] = owners_[(first_ + i) & (owner_cap_ - 1)];
            owners_ = std::move(grown);
            owner_cap_ = next;
            first_ = 0;
        }
        owners_[(first_ + count_) & (owner_cap_ - 1)] = owner;
        ++count_;
    }

    size_t capacity_;
    size_t extra_{};
    std::unique_ptr<uint8_t[]> storage_;
    uint64_t head_{};  // monotonic: next byte to hand out
    uint64_t tail_{};  // monotonic: first byte still owned
    std::unique_ptr<Owner[]> owners_;
    size_t owner_cap_{}, first_{}, count_{};
    Stats stats_;
};

// csrender stage 2e NWIIU_RENDER_THREAD_SNAP_DESC=1 (with SNAP=2, default
// off): texture / sampler / colour / depth descriptors (<= 0xB0 bytes) are
// copied once and shared by every later command whose bytes at queue time are
// equal, instead of one arena copy per command (~19 k per frame at the
// fountain, a few hundred distinct).
//
// Guest-write-safe rule. A command may reference a slot only if the slot's
// bytes equal the live guest bytes at the moment the command is queued
// (checked with memcmp on every use, or the slot was just filled from them).
// So a command sees exactly what a stage 2d copy taken at the same point would
// hold, whatever the guest wrote before. A guest rewrite of a descriptor in
// the middle of a frame makes the next use compare unequal: that use gets a
// NEW slot with the new bytes and the address maps to it; the old slot keeps
// its bytes for the commands already queued. A slot is written only when it
// is free, and it becomes free only when (a) no address maps to it any more
// (no new references) and (b) the consumer completed the last ticket that
// referenced it (tickets are monotonic, so no queued command still reads it).
// The ring's completed count is an acquire load after the consumer's release,
// and slot bytes are written before the command is committed (release), so
// the render thread never reads a slot while the guest writes it.
//
// Per frame (end_frame at the swap) addresses not used in that frame are
// unmapped, so the table holds what the current scene binds. Producer
// (guest thread) only; the render thread just reads slot bytes through its
// SnapView. Table full / no free slot -> miss (the caller copies as stage 2d).
class DescCache {
public:
    static constexpr uint32_t kStride = 0xB0;  // largest descriptor (GX2DepthBuffer 0xAC)
    static constexpr uint64_t kMiss = ~uint64_t{0};
    struct Stats {
        uint64_t hits{};      // equal bytes: shared slot
        uint64_t fills{};     // new address: slot filled
        uint64_t rewrites{};  // same address, different bytes: new slot
        uint64_t misses{};    // no slot / table full / too large: caller copies
    };

    // `storage` = slots * kStride bytes, `base_offset` = its offset from the
    // SnapView base (SnapArena::extra_offset()).
    DescCache(uint8_t* storage, uint64_t base_offset, uint32_t slots)
        : storage_(storage), base_offset_(base_offset), meta_(slots) {
        uint32_t cap = 16;
        while (cap < slots * 2u) cap *= 2;
        table_.assign(cap, Entry{});
        free_.reserve(slots);
        for (uint32_t i = slots; i-- > 0;) free_.push_back(i);
    }
    static size_t storage_bytes(uint32_t slots) { return size_t{slots} * kStride; }

    // Offset (from the view base) of a slot holding exactly `live[0, size)`
    // for guest `address`, referenced by the command with `ticket`, or kMiss.
    // `completed` = the consumer's completed count (read once per command).
    uint64_t get(uint32_t address, uint32_t size, const uint8_t* live, uint64_t ticket,
                 uint64_t completed) {
        if (size == 0 || size > kStride || address == 0) {
            ++stats_.misses;
            return kMiss;
        }
        const uint64_t key = (uint64_t{size} << 32) | address;
        Entry* e = find(key);
        if (e != nullptr && e->slot != kNone) {
            Meta& m = meta_[e->slot];
            if (std::memcmp(slot(e->slot), live, size) == 0) {
                m.last_ticket = ticket;
                m.frame = frame_;
                ++stats_.hits;
                return offset(e->slot);
            }
            // the guest rewrote it: queued commands keep the old slot
            retire(e->slot);
            e->slot = kNone;
            ++stats_.rewrites;
            const uint32_t n = take(completed);
            if (n == kNone) {
                ++stats_.misses;
                return kMiss;
            }
            fill(n, live, size, ticket);
            e->slot = n;
            return offset(n);
        }
        if (e == nullptr) {
            if ((used_ + 1) * 2 > table_.size()) {
                ++stats_.misses;
                return kMiss;
            }
            e = insert(key);
        }
        const uint32_t n = take(completed);
        if (n == kNone) {
            ++stats_.misses;
            return kMiss;
        }
        fill(n, live, size, ticket);
        e->slot = n;
        ++stats_.fills;
        return offset(n);
    }

    // Frame boundary: unmap addresses not used since the last call (their
    // slots free once their last command completes) and start a new frame.
    void end_frame() {
        std::vector<Entry> keep;
        keep.reserve(used_);
        for (auto& e : table_) {
            if (e.key == 0) continue;
            if (e.slot != kNone && meta_[e.slot].frame == frame_) {
                keep.push_back(e);
            } else if (e.slot != kNone) {
                retire(e.slot);
            }
            e = Entry{};
        }
        used_ = 0;
        for (const auto& e : keep) insert(e.key)->slot = e.slot;
        ++frame_;
    }

    const uint8_t* slot_bytes_at(uint64_t view_offset) const {
        return storage_ + (view_offset - base_offset_);
    }
    // NWIIU_NX_SNAP_TARGETS: reference the slot at `view_offset` again (from an earlier get()) without a
    // lookup. True when the slot is not on the free list and its bytes equal `live` now: it is then pinned
    // to `ticket` like a get() hit (not written before that ticket completes) and stays mapped this frame.
    bool pin(uint64_t view_offset, const uint8_t* live, uint32_t size, uint64_t ticket) {
        const uint64_t n = (view_offset - base_offset_) / kStride;
        if (view_offset < base_offset_ || n >= meta_.size() || size > kStride) return false;
        Meta& m = meta_[static_cast<size_t>(n)];
        if (m.free || std::memcmp(slot(static_cast<uint32_t>(n)), live, size) != 0) return false;
        m.last_ticket = ticket;
        m.frame = frame_;
        return true;
    }
    size_t mapped() const { return used_; }
    size_t free_slots() const { return free_.size(); }
    size_t retired_slots() const { return retired_.size(); }
    Stats take_stats() {
        const Stats out = stats_;
        stats_ = {};
        return out;
    }

private:
    static constexpr uint32_t kNone = ~uint32_t{0};
    struct Entry {
        uint64_t key{};  // 0 = empty (address 0 is never cached)
        uint32_t slot{kNone};
    };
    struct Meta {
        uint64_t last_ticket{};
        uint64_t frame{~uint64_t{0}};
        bool free{true};
    };
    uint8_t* slot(uint32_t i) { return storage_ + size_t{i} * kStride; }
    uint64_t offset(uint32_t i) const { return base_offset_ + uint64_t{i} * kStride; }
    static uint64_t mix(uint64_t k) {
        k ^= k >> 29;
        k *= 0xBF58476D1CE4E5B9ull;
        return k ^ (k >> 32);
    }
    Entry* find(uint64_t key) {
        const size_t mask = table_.size() - 1;
        for (size_t i = mix(key) & mask;; i = (i + 1) & mask) {
            if (table_[i].key == key) return &table_[i];
            if (table_[i].key == 0) return nullptr;
        }
    }
    Entry* insert(uint64_t key) {
        const size_t mask = table_.size() - 1;
        size_t i = mix(key) & mask;
        while (table_[i].key != 0) i = (i + 1) & mask;
        table_[i] = {key, kNone};
        ++used_;
        return &table_[i];
    }
    void fill(uint32_t n, const uint8_t* live, uint32_t size, uint64_t ticket) {
        std::memcpy(slot(n), live, size);
        meta_[n].last_ticket = ticket;
        meta_[n].frame = frame_;
    }
    void retire(uint32_t n) { retired_.push_back(n); }
    // a free slot: from the free list, else every retired slot whose last
    // command has completed
    uint32_t take(uint64_t completed) {
        if (free_.empty()) {
            for (size_t i = 0; i < retired_.size();) {
                if (meta_[retired_[i]].last_ticket <= completed) {
                    meta_[retired_[i]].free = true;
                    free_.push_back(retired_[i]);
                    retired_[i] = retired_.back();
                    retired_.pop_back();
                } else {
                    ++i;
                }
            }
        }
        if (free_.empty()) return kNone;
        const uint32_t n = free_.back();
        free_.pop_back();
        meta_[n].free = false;
        return n;
    }

    uint8_t* storage_;
    uint64_t base_offset_;
    std::vector<Meta> meta_;
    std::vector<Entry> table_;
    std::vector<uint32_t> free_, retired_;
    size_t used_{};
    uint64_t frame_{};
    Stats stats_;
};

// Render-thread view of one command's copies: guest range -> copied bytes.
// A read is served from a copy only when it lies wholly inside one range;
// anything else reads live memory (exactly as without the copy).
class SnapView {
public:
    // Sorted lookup entry (render-thread scratch, see the constructor).
    struct Sorted {
        uint64_t start{}, end{};  // [start, end) guest bytes
        uint64_t max_end{};       // largest end of this and every earlier entry
        uint32_t index{};
    };
    SnapView() = default;
    // Use a bit per range for ordinary draws. Reserve the interval sort
    // for draws with more than 64 ranges. Without scratch, keep the
    // linear reference path used by verification and tests.
    // `extra` (NWIIU_NX_SNAP_TARGETS): a few more ranges over the same base, searched after `ranges` and
    // kept out of the page bits / interval sort. Any range covering an address holds its queue-time bytes.
    // nxsnapview NWIIU_NX_SNAPVIEW_FAST (default on, =0 off): the `extra` ranges join the page bits after
    // `ranges` (bit count + j), so a miss no longer scans every extra range. Same order, same pointer.
    static bool fast_default() {
        static const bool on = [] {
            const char* v = std::getenv("NWIIU_NX_SNAPVIEW_FAST");
            return v == nullptr || *v == 0 || std::string_view(v) != "0";
        }();
        return on;
    }
    SnapView(const SnapRange* ranges, size_t count, const uint8_t* base,
             std::vector<Sorted>* scratch = nullptr, const SnapRange* extra = nullptr, size_t extra_count = 0)
        : SnapView(ranges, count, base, scratch, extra, extra_count, fast_default()) {}
    // `fast` explicit: tests run both modes in one process.
    SnapView(const SnapRange* ranges, size_t count, const uint8_t* base, std::vector<Sorted>* scratch,
             const SnapRange* extra, size_t extra_count, bool fast)
        : ranges_(ranges), count_(count), base_(base), extra_(extra), extra_count_(extra_count), fast_(fast) {
        if (scratch == nullptr || count <= 4) return;
        // Local to the consumer's pair of views. No per-ring-slot storage.
        if (count <= 64) {
            pages_.emplace();
            const size_t total = fast && count + extra_count <= 64 ? count + extra_count : count;
            extra_in_bits_ = total > count;
            for (size_t i = 0; i < total; ++i) {
                const auto& r = i < count ? ranges[i] : extra[i - count];
                if (!r.size) continue;
                const auto first = r.address >> kPageShift;
                const auto last = (uint64_t{r.address} + r.size - 1) >> kPageShift;
                const uint64_t bit = uint64_t{1} << i;
                // Bound setup for large index/vertex streams. Every lookup
                // considers those ranges regardless of its page.
                if (last - first >= 8) {
                    wide_ |= bit;
                } else {
                    for (auto page = first; page <= last; ++page)
                        (*pages_)[bucket(page)] |= bit;
                }
            }
            return;
        }
        scratch->resize(count);
        for (size_t i = 0; i < count; ++i)
            (*scratch)[i] = {ranges[i].address, uint64_t{ranges[i].address} + ranges[i].size, 0,
                             static_cast<uint32_t>(i)};
        std::sort(scratch->begin(), scratch->end(),
                  [](const Sorted& a, const Sorted& b) { return a.start < b.start; });
        uint64_t max_end = 0;
        for (auto& e : *scratch) {
            max_end = std::max(max_end, e.end);
            e.max_end = max_end;
        }
        sorted_ = scratch->data();
    }
    bool empty() const { return count_ == 0 && extra_count_ == 0; }
    // A failed find() only excludes full coverage. Even one captured
    // word in the middle of a program precludes a bulk live shader read.
    bool overlaps(uint32_t address, uint64_t size) const {
        if (!size) return false;
        if (size > (uint64_t{1} << 32) - address) return true;
        const uint64_t end = address + size;
        for (size_t i = 0; i < count_; ++i) {
            const auto& r = ranges_[i];
            if (r.size && r.address < end && uint64_t{r.address} + r.size > address)
                return true;
        }
        return extra_overlaps(address, end);
    }
    // True when no captured range covers any byte of [address, address + size).
    // nxF3a: a range inside the cached gap is answered without the linear scan.
    bool clear_of(uint32_t address, uint64_t size) const {
        // the cached gap is a gap of `ranges` only
        if (size && address >= gap_begin_ && address + size <= gap_end_)
            return !extra_overlaps(address, uint64_t{address} + size);
        return !overlaps(address, size);
    }
    // index of the range that served the last successful find()
    size_t last() const { return last_; }
    const uint8_t* find(uint32_t address, uint64_t size) const {
        if (rd32census::on()) [[unlikely]] return find_counted(address, size);
        return fast_ ? find_t<true>(address, size) : find_t<false>(address, size);
    }
    // nxsnapspan NWIIU_NX_READ32_CENSUS: count (and 1 in 64 time) every find per site tag.
    const uint8_t* find_counted(uint32_t address, uint64_t size) const {
        const bool sample = rd32census::find_sample();
        const uint64_t t0 = sample ? rd32census::now_ns() : 0;
        const uint8_t* p = fast_ ? find_t<true>(address, size) : find_t<false>(address, size);
        rd32census::count_find(p != nullptr, sample ? (rd32census::now_ns() - t0) << rd32census::kSampleShift : 0);
        return p;
    }

private:
    // kFast = NWIIU_NX_SNAPVIEW_FAST. Off: the reference search (unchanged). On, in front of it, three shortcuts
    // that only return what the reference search would return:
    //  - the extra range that served last, when no range and no earlier extra overlaps it ("alone"): no range
    //    can hold the read and no earlier extra either, so the reference also ends on this extra;
    //  - a cached gap: an address covered by no range and no extra is a miss for every size;
    //  - extras in the page bits after the ranges (same visiting order as the reference).
    template <bool kFast>
    const uint8_t* find_t(uint32_t address, uint64_t size) const {
        if constexpr (kFast) {
            if (last_extra_ >= 0)
                if (const uint8_t* p = in(extra_[last_extra_], address, size)) return p;
            if (address >= miss_lo_ && address < miss_hi_) return nullptr;
        }
        if (const uint8_t* p = find_ranges<kFast>(address, size)) return p;
        if (!(kFast && extra_in_bits_)) {  // else find_ranges already tried them, in this order
            for (size_t i = 0; i < extra_count_; ++i)
                if (const uint8_t* p = in(extra_[i], address, size)) {
                    if constexpr (kFast) note_extra(i);
                    return p;
                }
        }
        if constexpr (kFast) note_miss(address);
        return nullptr;
    }
    static bool touches(const SnapRange& r, uint64_t lo, uint64_t hi) {
        return r.size && r.address < hi && uint64_t{r.address} + r.size > lo;
    }
    // FAST: remember extra `j` for find()'s first check when it is alone (worked out once per extra per view).
    void note_extra(size_t j) const {
        if (j >= 64) return;
        const uint64_t bit = uint64_t{1} << j;
        if (!(alone_known_ & bit)) {
            alone_known_ |= bit;
            const auto& e = extra_[j];
            const uint64_t lo = e.address, hi = lo + e.size;
            bool alone = e.size != 0;
            for (size_t i = 0; alone && i < count_; ++i) alone = !touches(ranges_[i], lo, hi);
            for (size_t k = 0; alone && k < j; ++k) alone = !touches(extra_[k], lo, hi);
            if (alone) alone_ |= bit;
        }
        last_extra_ = (alone_ & bit) ? static_cast<int32_t>(j) : -1;
    }
    // FAST: after the second miss in one 1 KiB page, cache the largest gap around the address that no range and
    // no extra covers (one scan; isolated misses skip it). Covered address (miss only by size): nothing cached.
    void note_miss(uint32_t address) const {
        const uint32_t page = address >> kPageShift;
        if (page != miss_page_) {
            miss_page_ = page;
            return;
        }
        uint64_t lo = 0, hi = uint64_t{1} << 32;
        const auto fold = [&](const SnapRange& r) {
            if (!r.size) return true;
            const uint64_t b = r.address, e = b + r.size;
            if (address >= b && address < e) return false;
            if (e <= address) lo = std::max(lo, e);
            else hi = std::min(hi, b);
            return true;
        };
        for (size_t i = 0; i < count_; ++i)
            if (!fold(ranges_[i])) return;
        for (size_t i = 0; i < extra_count_; ++i)
            if (!fold(extra_[i])) return;
        miss_lo_ = lo;
        miss_hi_ = hi;
    }
    bool extra_overlaps(uint64_t address, uint64_t end) const {
        for (size_t i = 0; i < extra_count_; ++i) {
            const auto& r = extra_[i];
            if (r.size && r.address < end && uint64_t{r.address} + r.size > address) return true;
        }
        return false;
    }
    template <bool kFast>
    const uint8_t* find_ranges(uint32_t address, uint64_t size) const {
        if (count_ == 0) return nullptr;
        // sequential word reads hit the same range: try the last hit first
        if (const uint8_t* p = in(ranges_[last_], address, size)) return p;
        if (sorted_ != nullptr) {
            // Shader words and texture data are often sequential reads in
            // the gaps between snapshots. Only cache a gap in the union of
            // all intervals, never a miss due to the requested read size.
            if (address >= gap_begin_ && address < gap_end_) return nullptr;
            // last entry starting at or below the address, then back while
            // an earlier entry may still reach past it
            // Halve the search span independently of the comparison result.
            // Check the final candidate separately for a leading gap.
            size_t lo = 0;
            for (size_t n = count_; n > 1; n -= n / 2) {
                const size_t mid = lo + n / 2;
                lo = sorted_[mid].start <= address ? mid : lo;
            }
            lo += sorted_[lo].start <= address;
            const uint64_t covered_end = lo ? sorted_[lo - 1].max_end : 0;
            if (covered_end <= address) {
                gap_begin_ = covered_end;
                gap_end_ = lo < count_ ? sorted_[lo].start : uint64_t{1} << 32;
                return nullptr;
            }
            const uint64_t end = uint64_t{address} + size;
            for (size_t i = lo; i-- > 0;) {
                if (sorted_[i].max_end < end) return nullptr;
                if (sorted_[i].end >= end) {
                    last_ = sorted_[i].index;
                    return in(ranges_[last_], address, size);
                }
            }
            return nullptr;
        }
        if (pages_) {
            // A whole read can only fit in a range covering its first
            // page. Hash collisions add candidates, never false hits.
            // Visit overlaps in capture order like the reference scan.
            // FAST with extra_in_bits_: bits >= count_ are extras (no last_ update, as in find()).
            uint64_t bits = (*pages_)[bucket(address >> kPageShift)] | wide_;
            while (bits) {
                const size_t i = std::countr_zero(bits);
                if constexpr (kFast) {
                    if (i >= count_) [[unlikely]] {
                        if (const uint8_t* p = in(extra_[i - count_], address, size)) {
                            note_extra(i - count_);
                            return p;
                        }
                        bits &= bits - 1;
                        continue;
                    }
                }
                if (const uint8_t* p = in(ranges_[i], address, size)) {
                    last_ = i;
                    return p;
                }
                bits &= bits - 1;
            }
            return nullptr;
        }
        for (size_t i = 0; i < count_; ++i) {
            if (const uint8_t* p = in(ranges_[i], address, size)) {
                last_ = i;
                return p;
            }
        }
        return nullptr;
    }

private:
    const uint8_t* in(const SnapRange& r, uint32_t address, uint64_t size) const {
        const uint32_t off = address - r.address;  // wraps when below
        if (off >= r.size || size > uint64_t{r.size} - off) return nullptr;
        return base_ + r.offset + off;
    }
    const SnapRange* ranges_{};
    size_t count_{};
    const uint8_t* base_{};
    const SnapRange* extra_{};
    size_t extra_count_{};
    static constexpr unsigned kPageShift = 10;
    static size_t bucket(uint32_t page) { return (page ^ (page >> 6)) & 63u; }
    std::optional<std::array<uint64_t, 64>> pages_;
    uint64_t wide_{};
    bool extra_in_bits_{};
    bool fast_{};
    mutable int32_t last_extra_{-1};
    mutable uint64_t alone_known_{}, alone_{};
    mutable uint64_t miss_lo_{}, miss_hi_{};
    mutable uint32_t miss_page_{0xFFFFFFFFu};
    const Sorted* sorted_{};
    mutable size_t last_{};
    mutable uint64_t gap_begin_{}, gap_end_{};
};

// VERIFY only. A whole-binding hash may sample live RAM when only part of
// the binding was copied. Compare those live reads and the actual stored
// subranges independently against the immutable record-time shadow.
struct SnapshotAudit {
    uint64_t compared{}, changed{}, outside{};
    uint32_t live_mask{};
    void compare_copy(const SnapView& shadow, const SnapRange& r, const uint8_t* base) {
        const auto* original = shadow.find(r.address, r.size);
        if (!original) {
            ++outside;  // e.g. a render target outside the input shadow
            return;
        }
        ++compared;
        changed += std::memcmp(original, base + r.offset, r.size) != 0;
    }
    void compare_live(size_t kind, const uint8_t* original, const uint8_t* now, size_t size) {
        if (original && std::memcmp(original, now, size) != 0)
            live_mask |= 1u << kind;
    }
};

// NWIIU_RENDER_THREAD_SNAP: 0 off (default, anything unknown), 1 every bound
// range (stage 2c), 2 only what the shaders read (stage 2d, snap_plan.h).
// NWIIU_SNAP_FLIP_FULL=<n>: a shader address triple whose program content changed n times is planned as a full copy.
inline bool flips_make_full(uint32_t flips, uint32_t threshold) { return threshold != 0 && flips >= threshold; }
inline uint32_t parse_snap(const char* value) {
    if (value == nullptr || value[0] == 0 || value[1] != 0) return 0;
    return value[0] == '1' ? 1 : value[0] == '2' ? 2 : 0;
}

// Multiple guest workers can hand off the producer role only inside the
// machine HLE gate. Require explicit opt-in and draw input snapshots.
// Keep the cooperative path available without any extra settings.
inline bool host_compatible(const char* host, const char* parallel, const char* snap) {
    if (!host || !*host || std::string_view(host) == "0") return true;
    return std::string_view(host).size() == 1 && host[0] >= '1' && host[0] <= '3' &&
           parallel && std::string_view(parallel) == "1" && parse_snap(snap) == 2;
}

// csrender stage 2d VERIFY (NWIIU_RENDER_THREAD_VERIFY=1 with SNAP=2): every
// renderer read of a queued draw is compared with a record-time copy of the
// draw's whole by-reference ranges (the stage 2c set, the "shadow"). A read
// lying inside a shadow range whose bytes differ = the render thread saw a
// byte the synchronous renderer would not have seen (counted per class). A
// read inside a shadow range not served by the narrowed copies = a coverage
// miss (the narrowing missed a range the renderer reads; harmless while the
// bytes are unchanged, but it means the copy plan is incomplete).
class ReadCheck {
public:
    static constexpr size_t kKinds = 5;
    // `shadow` ranges with one kind per range (SnapKind order).
    void begin(const SnapView* shadow, const uint8_t* kinds) {
        shadow_ = shadow;
        kinds_ = kinds;
        bad_ = 0;
        miss_ = 0;
        ++draws_;
    }
    void end() {
        for (size_t k = 0; k < kKinds; ++k) {
            bad_draws_[k] += (bad_ >> k) & 1u;
            miss_draws_[k] += (miss_ >> k) & 1u;
        }
        shadow_ = nullptr;
    }
    bool active() const { return shadow_ != nullptr; }
    // One renderer read: `bytes` are what it got, `from_copy` = served by the
    // command's narrowed copies.
    void read(uint32_t address, uint64_t size, const uint8_t* bytes, bool from_copy) {
        if (shadow_ == nullptr || size == 0) return;
        const uint8_t* want = shadow_->find(address, size);
        if (want == nullptr) return;  // not a by-reference range of the draw
        const uint32_t kind = kinds_[shadow_->last()];
        ++checked_;
        read_bytes_[kind] += size;
        if (!from_copy) miss_ |= 1u << kind;
        if (std::memcmp(want, bytes, static_cast<size_t>(size)) != 0) {
            bad_ |= 1u << kind;
            if (first_bad_ == 0) first_bad_ = address;
        }
    }
    uint64_t draws() const { return draws_; }
    uint64_t checked() const { return checked_; }
    uint64_t bad(size_t kind) const { return bad_draws_[kind]; }
    uint64_t miss(size_t kind) const { return miss_draws_[kind]; }
    // bytes the renderer read inside the class's ranges (repeats counted)
    uint64_t read_bytes(size_t kind) const { return read_bytes_[kind]; }
    uint32_t first_bad_address() const { return first_bad_; }
    void reset_counts() {
        draws_ = checked_ = 0;
        bad_draws_ = {};
        miss_draws_ = {};
        read_bytes_ = {};
    }

private:
    const SnapView* shadow_{};
    const uint8_t* kinds_{};
    uint32_t bad_{}, miss_{}, first_bad_{};
    uint64_t draws_{}, checked_{};
    std::array<uint64_t, kKinds> bad_draws_{}, miss_draws_{}, read_bytes_{};
};

// Positive decimal size with a fallback (NWIIU_RENDER_THREAD_SNAP_MB /
// _VTX_KB); clamped to [lo, hi].
inline size_t parse_size(const char* value, size_t fallback, size_t lo, size_t hi) {
    if (value == nullptr || *value == 0) return fallback;
    size_t n = 0;
    for (const char* c = value; *c != 0; ++c) {
        if (*c < '0' || *c > '9') return fallback;
        n = n * 10 + static_cast<size_t>(*c - '0');
        if (n > hi) return hi;
    }
    return n < lo ? lo : n;
}

// Fence kinds, for the RT-STATS line.
enum FenceKind : int {
    kFenceSerial = 0,
    kFenceDrawDone,
    kFenceSwap,
    kFenceSurface,
    kFenceListRerecord,
    kFenceBlockReuse,
    kFenceSnap,
    kFenceKinds,
};
inline const char* fence_name(int kind) {
    static constexpr const char* names[kFenceKinds] = {
        "serial", "drawdone", "swap", "surface", "rerecord", "blockreuse", "snap"};
    return kind >= 0 && kind < kFenceKinds ? names[kind] : "?";
}

} // namespace nwii::runtime::rthread
