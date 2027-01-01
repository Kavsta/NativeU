// macyoshi-swhdcpu (2026-12-31): the SWHD CPU tier (runtime/swhd_cpu.h).
#if defined(__APPLE__) && defined(__aarch64__)  // the tier: macOS arm64 only (swhd_cpu.h)
#define NWIIU_SWHD 1
#include "../swhd/ppc.h"

#include "runtime/swhd_cpu.h"
#include "runtime/guest_cores.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics_inl.h"
#include "runtime/savestate.h"
#include "runtime/code_patch.h"
#include "runtime/fault_table.h"

#include <dlfcn.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

// ---------------------------------------------------------------------------------------------------------------
// Fiber context switch (arm64: callee-saved x19-x30 + d8-d15; anything else: ucontext).
#if defined(__aarch64__)
#if defined(__APPLE__)
#define NWII_SYM(x) "_" #x
#else
#define NWII_SYM(x) #x
#endif
extern "C" void nwii_swhd_switch(void** save_sp, void* load_sp);
extern "C" void nwii_swhd_fiber_start();
__asm__(
    ".text\n"
    ".p2align 4\n"
    ".globl " NWII_SYM(nwii_swhd_switch) "\n"
    NWII_SYM(nwii_swhd_switch) ":\n"
    "  sub sp, sp, #160\n"
    "  stp x19, x20, [sp, #0]\n"
    "  stp x21, x22, [sp, #16]\n"
    "  stp x23, x24, [sp, #32]\n"
    "  stp x25, x26, [sp, #48]\n"
    "  stp x27, x28, [sp, #64]\n"
    "  stp x29, x30, [sp, #80]\n"
    "  stp d8, d9, [sp, #96]\n"
    "  stp d10, d11, [sp, #112]\n"
    "  stp d12, d13, [sp, #128]\n"
    "  stp d14, d15, [sp, #144]\n"
    "  mov x9, sp\n"
    "  str x9, [x0]\n"
    "  mov sp, x1\n"
    "  ldp x19, x20, [sp, #0]\n"
    "  ldp x21, x22, [sp, #16]\n"
    "  ldp x23, x24, [sp, #32]\n"
    "  ldp x25, x26, [sp, #48]\n"
    "  ldp x27, x28, [sp, #64]\n"
    "  ldp x29, x30, [sp, #80]\n"
    "  ldp d8, d9, [sp, #96]\n"
    "  ldp d10, d11, [sp, #112]\n"
    "  ldp d12, d13, [sp, #128]\n"
    "  ldp d14, d15, [sp, #144]\n"
    "  add sp, sp, #160\n"
    "  ret\n"
    ".p2align 4\n"
    ".globl " NWII_SYM(nwii_swhd_fiber_start) "\n"
    NWII_SYM(nwii_swhd_fiber_start) ":\n"
    "  mov x0, x19\n"
    "  blr x20\n"
    "  brk #0\n");
#else
#include <ucontext.h>
#endif

namespace nwii::runtime::swhd {

Fiber::Fiber(Entry entry, void* arg, size_t stack_bytes) : entry_(entry), arg_(arg) {
    const size_t page = static_cast<size_t>(::getpagesize());
    stack_bytes_ = (stack_bytes + page - 1) / page * page + page;  // + guard page at the bottom
    void* p = ::mmap(nullptr, stack_bytes_, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (p == MAP_FAILED) throw std::bad_alloc();
    ::mprotect(p, page, PROT_NONE);
    stack_ = p;
#if defined(__aarch64__)
    auto* top = reinterpret_cast<uint64_t*>(static_cast<uint8_t*>(p) + stack_bytes_);
    uint64_t* frame = top - 20;  // 160 bytes, the layout nwii_swhd_switch restores
    std::memset(frame, 0, 160);
    frame[0] = reinterpret_cast<uint64_t>(this);                          // x19
    frame[1] = reinterpret_cast<uint64_t>(&Fiber::trampoline);            // x20
    frame[10] = 0;                                                          // x29
    frame[11] = reinterpret_cast<uint64_t>(&nwii_swhd_fiber_start);       // x30
    fiber_sp_ = frame;
#endif
}

Fiber::~Fiber() {
    if (stack_ != nullptr) ::munmap(stack_, stack_bytes_);
}

void Fiber::trampoline(void* self) {
    auto* f = static_cast<Fiber*>(self);
    f->entry_(f->arg_);
    f->finished_ = true;
    f->running_ = false;
#if defined(__aarch64__)
    void* dead = nullptr;
    nwii_swhd_switch(&dead, f->owner_sp_);
#endif
    std::abort();  // never resumed
}

void Fiber::resume() {
    if (finished_ || running_) std::abort();
    running_ = true;
#if defined(__aarch64__)
    nwii_swhd_switch(&owner_sp_, fiber_sp_);
#else
    std::abort();  // only arm64 hosts (macOS, Horizon) run the tier
#endif
}

void Fiber::yield() {
    running_ = false;
#if defined(__aarch64__)
    nwii_swhd_switch(&fiber_sp_, owner_sp_);
#endif
}

// ---------------------------------------------------------------------------------------------------------------
namespace {

using Clock = std::chrono::steady_clock;
inline uint64_t now_ns() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count());
}

bool word(const char* name, bool fallback) {
    const char* v = std::getenv(name);
    if (v == nullptr || v[0] == '\0') return fallback;
    return !(v[0] == '0' && v[1] == '\0');
}
double word_num(const char* name, double fallback) {
    const char* v = std::getenv(name);
    if (v == nullptr || v[0] == '\0') return fallback;
    char* end = nullptr;
    const double d = std::strtod(v, &end);
    return end != v && d > 0 ? d : fallback;
}

// Sentinel pcs (never guest code: guest code is word aligned below 0x10000000 here; HLE stubs are not up there).
constexpr uint32_t kNever = 0x00000001u;               // the fiber's top level: no return point
constexpr uint32_t kPreemptBase = kStopPagePreempt;     // + 8 * depth (+4: a loop yield)
constexpr uint32_t kDynamicBase = kStopPageDynamic;     // + 4 * depth: return point of a dynamic HLE call
constexpr uint32_t kMaxDepth = kStopMaxDepth;           // sentinels up to this depth are stop addresses (add_stops)

// Counters of one fiber: written only by the worker running it (relaxed load + store, no read-modify-write
// contention), read by anyone for the line. Fiber code never touches thread_locals: a fiber resumes on whichever
// worker runs its guest thread's next slice.
struct FiberStats {
    std::atomic<uint64_t> slices{}, yields_wait{}, yields_quantum{}, yields_loop{}, imports{}, calls{},
        interp_steps{}, injected{}, nested_max{}, step_ns{};
};
inline void bump(std::atomic<uint64_t>& a, uint64_t n = 1) {
    a.store(a.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
}

struct ThreadFiber {
    uint32_t thread{};
    CPUContext* ctx{};
    // the dispatch loop's last events (kind, a, b, r1): 1 = module call (fn, lr), 2 = its return (pc, lr),
    // 3 = normal-path step (pc before, pc after). Printed when the interpreter stops the thread.
    std::array<std::array<uint32_t, 4>, 48> recent{};
    unsigned recent_n{};
    Cpu cpu{};
    std::unique_ptr<Fiber> fiber;
    std::atomic<bool> dead{};
    std::atomic<bool> running{};  // inside run_slice on some worker
    uint32_t depth{};
    int slot{};                   // the running worker's ticker slot (set by run_slice before each resume)
    FiberStats st;
    // per slice
    uint64_t slice_t0{};
    uint64_t slice_count0{};
    int outcome{};  // 1 quantum, 2 reschedule, 3 terminal
    std::optional<ExecutionStop> stop;
    std::exception_ptr error;
};

struct State {
    std::vector<void (*)(Cpu*)> table;  // (pc - lo) / 4; filled at module registration, read-only afterwards
    uint32_t lo{}, hi{};
    const NwiiSwhdModule* module{};
    // fibers, graveyard, freed: under g_fib_mutex (any worker starts, ends and frees fibers)
    std::unordered_map<uint32_t, std::unique_ptr<ThreadFiber>> fibers;
    std::vector<std::unique_ptr<ThreadFiber>> graveyard;  // dead fibers to free outside them
    Stats freed{};                                        // counters of freed fibers
    std::atomic<uint64_t> fibers_made{}, fibers_freed{};
    Executor* executor{};  // set by on() before g_decided = 1 (release), read after
    int forced{-1};
    double ipns{1.0};  // guest instructions credited per host ns
    uint64_t loop_grace_ns{2000000};
    size_t stack_bytes{8u << 20};
    bool native_rows{};
    uint32_t step_budget{256};  // NWIIU_SWHD_STEP: instructions per normal-path step (it stops at a sentinel)
    uint32_t step_max{256};     // NWIIU_SWHD_STEP_MAX: steps double up to this while no module entry is reached
    bool parallel{};            // NWIIU_SWHD_PARALLEL=1 with parallel host workers
    bool import_quantum{true};  // NWIIU_SWHD_IMPORT_QUANTUM (default 1): a quantum also ends at an import past the deadline
    std::atomic<uint64_t> next_line_ns{};
};
State& st() {
    static State s;
    return s;
}

// Fibers, graveyard and the freed totals. Never destroyed (static destruction vs. a detached ticker / workers).
std::mutex& g_fib_mutex = *new std::mutex;
// The current fiber of this worker: run_slice only (outside any fiber), for nested-slice detection.
thread_local ThreadFiber* t_current = nullptr;

// The ticker: sets each running fiber's preempt byte at its deadline (1) and after the loop grace (2). One slot per
// worker thread that ever ran a slice (serial: one).
struct TickSlot {
    std::atomic<Cpu*> cpu{nullptr};
    std::atomic<uint64_t> deadline{0}, loop_deadline{0};
};
constexpr int kSlots = 16;
TickSlot g_slots[kSlots];
std::atomic<int> g_slot_count{0};
// Slots of exited worker threads are reused (workers are created per host run).
std::mutex& g_slot_mutex = *new std::mutex;
std::vector<int>& g_free_slots = *new std::vector<int>;
struct SlotOwner {
    int index{-1};
    ~SlotOwner() {
        if (index < 0) return;
        g_slots[index].cpu.store(nullptr, std::memory_order_release);
        std::lock_guard<std::mutex> hold(g_slot_mutex);
        g_free_slots.push_back(index);
    }
};
thread_local SlotOwner t_slot;  // run_slice only
int my_slot() {
    if (t_slot.index < 0) {
        std::lock_guard<std::mutex> hold(g_slot_mutex);
        if (!g_free_slots.empty()) {
            t_slot.index = g_free_slots.back();
            g_free_slots.pop_back();
        } else {
            t_slot.index = g_slot_count.load(std::memory_order_relaxed);
            if (t_slot.index >= kSlots) {
                std::fprintf(stderr, "SWHD-CPU: more than %d worker threads run slices at once\n", kSlots);
                std::abort();
            }
            g_slot_count.store(t_slot.index + 1, std::memory_order_release);
        }
    }
    return t_slot.index;
}
std::once_flag g_ticker_once;
// Held by the ticker across its load of a slot's Cpu and the store to it, and by every free of a fiber (whose Cpu
// a slot may have pointed at): no store into a freed ThreadFiber.
// Never destroyed: the detached ticker may still take it during static destruction.
std::mutex& g_tick_mutex = *new std::mutex;
void start_ticker() {
    std::call_once(g_ticker_once, [] {
        const double us = word_num("NWIIU_SWHD_TICK_US", 200);
        std::thread([us] {
            const auto period = std::chrono::nanoseconds(static_cast<int64_t>(us * 1000));
            for (;;) {
                std::this_thread::sleep_for(period);
                const int n = std::min(g_slot_count.load(std::memory_order_acquire), kSlots);
                std::lock_guard<std::mutex> hold(g_tick_mutex);
                const uint64_t t = now_ns();
                for (int i = 0; i < n; ++i) {
                    TickSlot& sl = g_slots[i];
                    Cpu* c = sl.cpu.load(std::memory_order_acquire);
                    if (c == nullptr) continue;
                    if (t >= sl.loop_deadline.load(std::memory_order_relaxed))
                        __atomic_store_n(&c->preempt, 2, __ATOMIC_RELAXED);
                    else if (t >= sl.deadline.load(std::memory_order_relaxed) &&
                             __atomic_load_n(&c->preempt, __ATOMIC_RELAXED) == 0)
                        __atomic_store_n(&c->preempt, 1, __ATOMIC_RELAXED);
                }
            }
        }).detach();
    });
}

inline void (*lookup(uint32_t pc))(Cpu*) {
    State& s = st();
    if (pc < s.lo || pc >= s.hi || (pc & 3) != 0) return nullptr;
    return s.table[(pc - s.lo) >> 2];
}

void print_recent(const ThreadFiber* tf, unsigned most = 48) {
    const unsigned n = std::min<unsigned>({tf->recent_n, static_cast<unsigned>(tf->recent.size()), most});
    for (unsigned i = 0; i < n; ++i) {
        const auto& e = tf->recent[(tf->recent_n - n + i) % tf->recent.size()];
        static const char* const kinds[] = {"?", "call fn/lr", "ret pc/c.lr", "step pc/after"};
        std::fprintf(stderr, "SWHD-CPU recent %u/%u: thread %08X %s %08X %08X r1 %08X\n", i + 1, n, tf->thread,
                     kinds[e[0] < 4 ? e[0] : 0], e[1], e[2], e[3]);
    }
}

[[noreturn]] void die(ThreadFiber* tf) {
    tf->dead = true;
    tf->outcome = 3;
    tf->fiber->yield();
    std::abort();  // a dead fiber is never resumed
}

// Guest instructions of this slice so far (host time x IPNS), at least what the interpreter counted.
void sync_count(ThreadFiber* tf) {
    CPUContext& ctx = *tf->ctx;
    const uint64_t t = now_ns();
    const uint64_t credit =
        static_cast<uint64_t>(static_cast<double>(t - std::min(tf->slice_t0, t)) * st().ipns);
    const uint64_t at = tf->slice_count0 + credit;
    if (at > ctx.instruction_count) ctx.instruction_count = at;
}

// Time inside an HLE handler (GX2, waits on the host) is not guest execution: it moves the slice start (credit)
// and the deadlines later.
void exclude_host_time(ThreadFiber* tf, uint64_t dt) {
    tf->slice_t0 += dt;
    TickSlot& sl = g_slots[tf->slot];
    sl.deadline.fetch_add(dt, std::memory_order_relaxed);
    sl.loop_deadline.fetch_add(dt, std::memory_order_relaxed);
}

void yield_with(ThreadFiber* tf, int outcome) {
    tf->outcome = outcome;
    g_slots[tf->slot].cpu.store(nullptr, std::memory_order_release);
    tf->fiber->yield();
    // resumed by run_slice (it set tf->ctx, tf->slot, the slice clock and the slot's Cpu)
}

void run_until(ThreadFiber* tf, uint32_t sentinel);

// A yield inside a SWHD function (function entry or loop back-edge): the context the scheduler sees gets the
// registers as Cpu has them and a sentinel pc; a callback the scheduler starts on this thread meanwhile runs
// until the context is back at the sentinel.
void preempt_yield(Cpu* c, bool loop) {
    auto* tf = static_cast<ThreadFiber*>(c->thread);
    bump(loop ? tf->st.yields_loop : tf->st.yields_quantum);
    c->preempt = 0;
    CPUContext& ctx = *tf->ctx;
    from_cpu(c, ctx);
    // At a loop back-edge of a module built before swhd_glue's PPC_LOOP_WB rewrite, r1 in Cpu is the value at function
    // entry (the frame lies below it); with the rewrite it is exact. A callback's frames stay 8 KiB below either way
    // (one rule for both module forms; the margin costs 8 KiB of the parked thread's stack). At a function entry it is
    // exact.
    if (loop) ctx.gpr[1] = (ctx.gpr[1] - 0x2000u) & ~0xFu;
    if (tf->depth >= kMaxDepth) std::abort();  // deeper than the stop addresses (add_stops)
    const uint32_t sentinel = kPreemptBase + 8u * tf->depth + (loop ? 4u : 0u);
    ctx.pc = sentinel;
    sync_count(tf);
    yield_with(tf, 1);
    if (tf->ctx->pc != sentinel) {
        bump(tf->st.injected);
        Cpu saved;
        std::memcpy(&saved, c, sizeof saved);
        ++tf->depth;
        run_until(tf, sentinel);
        --tf->depth;
        const uint8_t pre = c->preempt;
        std::memcpy(c, &saved, sizeof saved);
        c->preempt = pre;
    }
}

// HLE at the context's pc (import / dynamic target): 0 none, 1 done (moved on), else does not return (dies) or
// yields and returns 1 after the reschedule (the loop looks at the pc again).
struct TaskSite {
    uint32_t hook;
    uint32_t trampoline;
    std::function<bool(const CPUContext&)> enter;
};
std::vector<TaskSite>& task_sites() {
    static auto* v = new std::vector<TaskSite>;
    return *v;
}


int hle_at(ThreadFiber* tf) {
    State& s = st();
    sync_count(tf);
    CPUContext& ctx = *tf->ctx;
    const uint64_t h0 = now_ns();
    const int r = s.executor->swhd_call_import(ctx, tf->thread, tf->stop);
    const uint64_t h1 = now_ns();
    exclude_host_time(tf, h1 - h0);
    if (r == 0) return 0;
    bump(tf->st.imports);
    if (r == 3) die(tf);
    if (r == 2) {
        bump(tf->st.yields_wait);
        yield_with(tf, 2);
        return 1;
    }
    // asa-mac-swhdcpu: the quantum ends at the first import past the deadline (imports come every ~1 us in ASA),
    // not at the ticker's next pass (200 us: quanta of 10k instructions = 10 us ran up to 20x long, and a thread that
    // became ready waited that long on one core). The pc is past the import: a callback the scheduler starts here
    // runs from the loop, as at the loop's own quantum stop.
    if (s.import_quantum && h1 >= g_slots[tf->slot].deadline.load(std::memory_order_relaxed)) {
        tf->cpu.preempt = 0;
        bump(tf->st.yields_quantum);
        // pc and lr: the import may itself have started a callback (pc = its entry), and an injected one can start
        // at the same entry; a callback start always sets lr to its return stub
        const uint32_t at = ctx.pc, at_lr = ctx.lr;
        yield_with(tf, 1);
        if (tf->ctx->pc != at || tf->ctx->lr != at_lr) bump(tf->st.injected);
    }
    return 1;
}

// The dispatch loop: run guest code on this fiber until the context is at `sentinel`.
void run_until(ThreadFiber* tf, uint32_t sentinel) {
    State& s = st();
    // Multi-block steps only when the normal path stops at the return point by itself (a registered stop) or
    // there is none (the fiber's top level). A real guest address (a direct import's caller) is noticed only
    // between steps, so those runs take one block per step: an import that returns, or a callback that ends in a
    // handler resuming the caller, must not run on into the caller's code.
    const bool multi = sentinel == kNever || s.executor->swhd_is_stop(sentinel);
    const uint32_t budget = multi ? s.step_budget : 1u;
    // Adaptive: one block at a time after a module call (the next function entry runs translated), doubling up to
    // NWIIU_SWHD_STEP_MAX while the normal path stays local (step_stays_local) (a loaded state's call-free loop runs chained, as the
    // block path runs it: w51's loaded decompressor took 86 M one-block steps, 570-600 ms frames).
    const uint32_t cap = multi ? s.step_max : 1u;
    uint32_t cur = budget;
    if (tf->depth > tf->st.nested_max.load(std::memory_order_relaxed))
        tf->st.nested_max.store(tf->depth, std::memory_order_relaxed);
    uint32_t steps = 0;
    for (;;) {
        CPUContext& ctx = *tf->ctx;
        const uint32_t pc = ctx.pc;
        if (pc == sentinel) return;
        if (!ctx.running) {
            tf->stop = ExecutionStop{};
            tf->stop->category = StopCategory::guest_exit;
            tf->stop->reason = "guest requested exit";
            tf->stop->pc = pc;
            die(tf);
        }
        if (auto* fn = lookup(pc)) {
            const uint32_t ret = ctx.lr;
            tf->recent[tf->recent_n++ % tf->recent.size()] = {1, pc, ret, ctx.gpr[1]};
            if (!plausible_return(ret, sentinel)) {
                static std::atomic<int> told{};
                if (told.fetch_add(1, std::memory_order_relaxed) < 4)
                    std::fprintf(stderr, "SWHD-CPU odd return: thread %08X enters %08X with LR %08X (r1 %08X, depth %u)\n",
                                 tf->thread, pc, ret, ctx.gpr[1], tf->depth);
            }
            to_cpu(ctx, &tf->cpu);
            tf->cpu.pc = pc;
            bump(tf->st.calls);
            ++tf->depth;
            fn(&tf->cpu);
            --tf->depth;
            cur = budget;
            CPUContext& after = *tf->ctx;
            from_cpu(&tf->cpu, after);
            // Go on where the function's blr went: c->lr (desktop builds keep it exact, PPC_SET_LR). Not the LR
            // at entry: normal-path code also reaches module entries by a plain b, e.g. an epilogue helper
            // (restore registers, pop the caller's frame, mtlr, blr) that returns to the caller's caller
            // (d2-w56-C: b 02D098C0 with LR 02D011EC returned to 02D0129C; resuming at 02D011EC = blr to 3F800000).
            after.pc = after.lr;
            (void)ret;
            tf->recent[tf->recent_n++ % tf->recent.size()] = {2, after.pc, tf->cpu.lr, after.gpr[1]};
            continue;
        }
        if (hle_at(tf) != 0) continue;
        // Not translated and not HLE: the interpreter, one instruction (counted; a slice end checks time).
        bump(tf->st.interp_steps);
        sync_count(tf);
        const uint64_t s0 = now_ns();
        const int r = s.executor->swhd_step(ctx, tf->stop, cur);
        tf->recent[tf->recent_n++ % tf->recent.size()] = {3, pc, ctx.pc, ctx.gpr[1]};
        bump(tf->st.step_ns, now_ns() - s0);  // normal-path time (a loaded state's unfinished functions + their callees)
        if (r == 3) {
            print_recent(tf);
            die(tf);
        }
        if (r == 2) {
            bump(tf->st.yields_wait);
            yield_with(tf, 2);
            continue;
        }
        // The time check every step once a step is a run of blocks (every 64 single-block steps).
        // Grow while the step stays local: it ended within 4 KiB of where it started, either way (a loop body's
        // forward branches count too: w51's loaded decompressor at 02BBBAD8-02BBBBC0 has one back-edge per 5
        // blocks, so back-edge-only growth never passed 2 and its load finished ~1000 frames late). A step that
        // leaves (a call into interpreted code far away, a return to a distant caller) goes back to one block.
        // Module entries end multi-block steps by themselves (Executor::swhd_step entry stop), so calls into the
        // module are never run through.
        if (step_stays_local(pc, ctx.pc))
            cur = std::min(cap, cur * 2);
        else
            cur = budget;
        if (cur > 16 || (++steps & 63u) == 0) {
            const Cpu* c = &tf->cpu;
            if (c->preempt != 0 || now_ns() >= g_slots[tf->slot].deadline.load(std::memory_order_relaxed)) {
                tf->cpu.preempt = 0;
                bump(tf->st.yields_quantum);
                const uint32_t at = tf->ctx->pc;
                yield_with(tf, 1);
                // A callback the scheduler started here runs from the loop (it returns through its own lr).
                if (tf->ctx->pc != at) bump(tf->st.injected);
            }
        }
    }
}

void fiber_main(void* arg) {
    auto* tf = static_cast<ThreadFiber*>(arg);
    try {
        run_until(tf, kNever);
    } catch (...) {
        tf->error = std::current_exception();
    }
    tf->dead = true;
    tf->outcome = 3;
}

Stats sum_stats();

void print_line(bool force) {
    State& s = st();
    const uint64_t t = now_ns();
    uint64_t next = s.next_line_ns.load(std::memory_order_relaxed);
    if (!force && t < next) return;
    if (!s.next_line_ns.compare_exchange_strong(next, t + 2000000000ull, std::memory_order_relaxed)) return;
    const Stats x = sum_stats();
    std::fprintf(stderr,
                 "SWHD-CPU slices=%llu wait=%llu quantum=%llu loop=%llu imports=%llu calls=%llu interp=%llu "
                 "injected=%llu nested_max=%llu fibers=%llu freed=%llu workers=%d step_ms=%llu task_rows=%zu\n",
                 (unsigned long long)x.slices, (unsigned long long)x.yields_wait,
                 (unsigned long long)x.yields_quantum, (unsigned long long)x.yields_loop,
                 (unsigned long long)x.imports, (unsigned long long)x.calls, (unsigned long long)x.interp_steps,
                 (unsigned long long)x.injected, (unsigned long long)x.nested_max, (unsigned long long)x.fibers,
                 (unsigned long long)x.fibers_freed, g_slot_count.load(std::memory_order_relaxed),
                 (unsigned long long)(x.step_ns / 1000000ull), task_sites().size());
    // Threads that live on the normal path (a loaded state's call-free loop never reaches a module entry): which
    // code. Racy reads of the event ring (diagnostics only).
    std::lock_guard<std::mutex> hold(g_fib_mutex);
    int told = 0;
    for (const auto& [id, tf] : s.fibers) {
        if (!tf || told >= 3 || tf->running.load(std::memory_order_acquire)) continue;  // its ring is being written
        const uint64_t n = tf->st.interp_steps.load(std::memory_order_relaxed);
        if (n < 5000000) continue;
        ++told;
        uint32_t lo = 0xFFFFFFFFu, hi = 0;
        for (const auto& e : tf->recent)
            if (e[0] == 3) {
                lo = std::min(lo, e[1]);
                hi = std::max(hi, e[1]);
            }
        std::fprintf(stderr, "SWHD-CPU normal-path thread %08X: steps=%llu step pcs %08X-%08X (last 48 events)\n", id,
                     (unsigned long long)n, lo, hi);
        if (told == 1) print_recent(tf.get(), 12);
    }
}

void add_into(Stats& to, const FiberStats& f) {
    const auto r = [](const std::atomic<uint64_t>& a) { return a.load(std::memory_order_relaxed); };
    to.slices += r(f.slices);
    to.yields_wait += r(f.yields_wait);
    to.yields_quantum += r(f.yields_quantum);
    to.yields_loop += r(f.yields_loop);
    to.imports += r(f.imports);
    to.calls += r(f.calls);
    to.interp_steps += r(f.interp_steps);
    to.injected += r(f.injected);
    to.nested_max = std::max(to.nested_max, r(f.nested_max));
    to.step_ns += r(f.step_ns);
}

Stats sum_stats() {
    State& s = st();
    std::lock_guard<std::mutex> hold(g_fib_mutex);
    Stats x = s.freed;
    for (const auto& [id, tf] : s.fibers)
        if (tf) add_into(x, tf->st);
    x.fibers = s.fibers_made.load(std::memory_order_relaxed);
    x.fibers_freed = s.fibers_freed.load(std::memory_order_relaxed);
    return x;
}

// Under g_fib_mutex: a dead fiber's counters go into the totals and the fiber to the graveyard.
void bury_locked(std::unique_ptr<ThreadFiber> tf) {
    State& s = st();
    add_into(s.freed, tf->st);
    s.fibers_freed.fetch_add(1, std::memory_order_relaxed);
    s.graveyard.push_back(std::move(tf));
}

void build_table(const NwiiSwhdEntry* funcs, unsigned count) {
    State& s = st();
    s.table.clear();
    if (count == 0) return;
    uint32_t lo = UINT32_MAX, hi = 0;
    for (unsigned i = 0; i < count; ++i) {
        lo = std::min(lo, funcs[i].addr);
        hi = std::max(hi, funcs[i].addr + 4);
    }
    s.lo = lo & ~3u;
    s.hi = hi;
    s.table.assign((s.hi - s.lo) >> 2, nullptr);
    for (unsigned i = 0; i < count; ++i)
        if ((funcs[i].addr & 3) == 0) s.table[(funcs[i].addr - s.lo) >> 2] = funcs[i].fn;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
void to_cpu(const CPUContext& f, Cpu* t) {
    std::memcpy(t->r, f.gpr.data(), sizeof t->r);
    static_assert(sizeof(t->f) == sizeof(f.fpr), "FPR layouts differ");
    std::memcpy(t->f, f.fpr.data(), sizeof t->f);
    for (int i = 0; i < 8; ++i) {
        const uint8_t n = f.cr[i];
        t->cr[4 * i + 0] = (n >> 3) & 1;
        t->cr[4 * i + 1] = (n >> 2) & 1;
        t->cr[4 * i + 2] = (n >> 1) & 1;
        t->cr[4 * i + 3] = n & 1;
    }
    ppc_mtxer(t, f.xer);
    t->lr = f.lr;
    t->ctr = f.ctr;
    t->fpscr = f.fpscr;
    std::memcpy(t->gqr, f.gqr.data(), sizeof t->gqr);
    t->pc = f.pc;
    // A reservation never survives a boundary (an import, a yield): the next stwcx. fails and the guest retries.
    t->res_addr = 1;
    t->res_val = 0;
}

void from_cpu(const Cpu* t, CPUContext& f) {
    std::memcpy(f.gpr.data(), t->r, sizeof t->r);
    std::memcpy(f.fpr.data(), t->f, sizeof t->f);
    for (int i = 0; i < 8; ++i) {
        f.cr[i] = static_cast<uint8_t>(((t->cr[4 * i + 0] & 1) << 3) | ((t->cr[4 * i + 1] & 1) << 2) |
                                       ((t->cr[4 * i + 2] & 1) << 1) | (t->cr[4 * i + 3] & 1));
    }
    f.xer = ppc_mfxer(t);
    f.lr = t->lr;
    f.ctr = t->ctr;
    f.fpscr = t->fpscr;
    std::memcpy(f.gqr.data(), t->gqr, sizeof t->gqr);
    f.reservation_valid = false;
    f.reservation_address = 0xFFFFFFFFu;
}

namespace {
void load_words() {
    State& s = st();
    s.ipns = word_num("NWIIU_SWHD_IPNS", 1.0);
    s.loop_grace_ns = static_cast<uint64_t>(word_num("NWIIU_SWHD_LOOP_US", 2000) * 1000);
    s.stack_bytes = static_cast<size_t>(word_num("NWIIU_SWHD_STACK_KB", 8192)) * 1024;
    s.native_rows = word("NWIIU_SWHD_NATIVE", false);
    // 1: the normal path (a loaded state's unfinished functions) hands back to the module at the next block
    // boundary, so the next function entry it reaches runs translated (e1-w56-C: step_ms 5457 -> 57 of ~29 s).
    s.step_budget = static_cast<uint32_t>(word_num("NWIIU_SWHD_STEP", 1));
    s.import_quantum = word("NWIIU_SWHD_IMPORT_QUANTUM", true);
    s.step_max = std::max(s.step_budget, static_cast<uint32_t>(word_num("NWIIU_SWHD_STEP_MAX", 256)));
}

// The return sentinels the normal path can reach (a blr to a preempt / dynamic return point): there it stops and
// hands back to run_until (Executor::swhd_add_stops), so a step can be a run of blocks.
void add_stops(Executor& executor) {
    executor.swhd_add_stops(kPreemptBase, 2 * kMaxDepth, 4);
    executor.swhd_add_stops(kDynamicBase, kMaxDepth, 4);
}
}  // namespace

std::atomic<int> g_decided{-1};
std::mutex& g_on_mutex = *new std::mutex;

bool linked() { return st().module != nullptr; }

bool prepare_memory(GuestMemory& memory) {
    // idempotent per memory; not skipped on the process-wide flag (another memory may have set it) (review)
    return memory.visit_bytes(0, 0, 0, fault::FaultActivate{});
}

bool active() { return g_decided.load(std::memory_order_acquire) == 1; }

// Task sites (register_task_site): hook -> trampoline, filled at machine construction, read-only afterwards.
std::atomic<uint64_t> g_task_site_runs{0};

void prepare_executor(Executor& executor) { add_stops(executor); }

std::vector<std::string> unsited_rows(const NwiiSwhdModule* module) {
    std::vector<uint32_t> have;
    if (module != nullptr && module->sites != nullptr) have.assign(module->sites, module->sites + module->site_count);
    const auto has = [&](uint32_t a) { return std::find(have.begin(), have.end(), a) != have.end(); };
    std::vector<std::string> out;
    char buf[160];
    for (const code_patch::Word& w : code_patch::installed())
        if (!has(w.address)) {
            std::snprintf(buf, sizeof buf, "code patch word at %08X (the module has no site there: swhd_glue.py --sites)",
                          w.address);
            out.emplace_back(buf);
        }
    for (const TaskSite& t : task_sites())
        if (t.trampoline != 0 && !has(t.hook)) {
            std::snprintf(buf, sizeof buf, "task row at %08X (the module has no site there: swhd_glue.py --sites)", t.hook);
            out.emplace_back(buf);
        }
    return out;
}

bool is_module_entry(uint32_t pc) { return lookup(pc) != nullptr; }

void register_task_site(uint32_t hook, uint32_t trampoline, std::function<bool(const CPUContext&)> enter) {
    auto& v = task_sites();
    for (auto& t : v)
        if (t.hook == hook) {
            t.trampoline = trampoline;
            t.enter = std::move(enter);
            return;
        }
    v.push_back(TaskSite{hook, trampoline, std::move(enter)});
}

bool on(Executor& executor, GuestMemory& memory) {
    State& s = st();
    if (s.forced >= 0) {
        if (s.forced == 1 && s.executor != &executor) {
            std::lock_guard<std::mutex> decide(g_on_mutex);
            if (s.executor != &executor) {
                load_words();
                add_stops(executor);
                if (uint8_t* p = memory.checked_span(0x02000000u, 4, 0, MemoryAccess::read))
                    if (s.module != nullptr && s.module->mem_base != nullptr) *s.module->mem_base = p - 0x02000000u;
                std::atomic_thread_fence(std::memory_order_release);
                s.executor = &executor;
            }
        }
        return s.forced == 1 && t_current == nullptr;
    }
    {
        const int d = g_decided.load(std::memory_order_acquire);
        if (d >= 0) return d == 1 && t_current == nullptr;
    }
    std::lock_guard<std::mutex> decide(g_on_mutex);  // workers may arrive together: one decides
    {
        const int d = g_decided.load(std::memory_order_acquire);
        if (d >= 0) return d == 1 && t_current == nullptr;
    }
    if (!word("NWIIU_SWHD_CPU", false)) {
        g_decided.store(0, std::memory_order_release);
        return false;
    }
    const char* why = nullptr;
    uint8_t* base = nullptr;
    std::string lib;
    if (!linked()) {
        const char* w = std::getenv("NWIIU_SWHD_LIB");
        if (w != nullptr && w[0] != '\0') {
            lib = w;
        } else {
            Dl_info info{};
            if (::dladdr(reinterpret_cast<void*>(&nwii_swhd_register), &info) != 0 && info.dli_fname != nullptr) {
                lib = info.dli_fname;
                const auto slash = lib.rfind('/');
                lib = (slash == std::string::npos ? std::string{} : lib.substr(0, slash + 1)) + "swhd-game.dylib";
            }
        }
        if (!lib.empty() && ::dlopen(lib.c_str(), RTLD_NOW | RTLD_LOCAL) == nullptr)
            std::fprintf(stderr, "SWHD-CPU: dlopen %s: %s\n", lib.c_str(), ::dlerror());
    }
    if (!linked()) why = "no SWHD module (NWIIU_SWHD_LIB / swhd-game.dylib next to the exe; tools/swhd_lib.sh)";
    else if (st().module->mem_base == nullptr) why = "module without a memory base slot";
    else if (guestcores::host_threads_from(std::getenv("NWIIU_GUEST_CORES"), std::getenv("NWIIU_HOST_THREADS")) != 0 &&
             !word("NWIIU_SWHD_PARALLEL", false))
        why = "parallel host workers (NWIIU_GUEST_CORES / NWIIU_HOST_THREADS) without NWIIU_SWHD_PARALLEL=1";
    // A state LOADS at boot, before any guest code (savestate.cpp at_run_boundary; a later load relaunches the
    // process), so loading is fine. A SAVE would write the contexts of preempted fibers, which are not complete
    // (registers live in C locals): saves are refused while the tier runs (savestate::request_save checks).
    else if (std::getenv("NWIIU_STATE_SAVE_AT") != nullptr)
        why = "NWIIU_STATE_SAVE_AT is set (a fiber's registers are not in the saved context)";
    else if ((base = memory.checked_span(0x02000000u, 4, 0, MemoryAccess::read)) == nullptr)
        why = "no guest arena (NWIIU_GMEM_FAST)";
    if (why != nullptr) {
        std::fprintf(stderr, "SWHD-CPU off: %s\n", why);
        g_decided.store(0, std::memory_order_release);
        return false;
    }
    // Every function import the glue binds must be an import of the loaded image at the same address, else its calls
    // would reach the interpreter at a stub address.
    if (s.module != nullptr && s.module->import_slots != nullptr) {
        unsigned missing = 0;
        uint32_t first = 0;
        for (unsigned i = 0; i < s.module->import_count; ++i) {
            const uint32_t slot = s.module->import_slots[i];
            if (!executor.image().imports.contains(slot) || !executor.has_hle(slot)) {
                if (missing++ == 0) first = slot;
            }
        }
        if (missing != 0)
            std::fprintf(stderr, "SWHD-CPU note: %u of %u imports have no HLE handler at their slot (first %08X)\n",
                         missing, s.module->import_count, first);
    }
    *s.module->mem_base = base - 0x02000000u;
    // The generated code reads and writes the arena directly, never marking a page touched; the runtime's checked
    // accessors read an untouched page as zeros (memory.cpp page()). ASA: the first FSOpenFileAsync read its async
    // data, built on a fresh page of the main stack by the generated code, as 0 ("invalid FS async callback").
    // Fault-mode coherence (the rules of generated code with unchecked accesses) marks every mapped page touched,
    // now and at each later map().
    if (!prepare_memory(memory)) {
        std::fprintf(stderr, "SWHD-CPU off: the arena cannot take unchecked accesses (external / flat memory)\n");
        g_decided.store(0, std::memory_order_release);
        return false;
    }
    // Data imports: the module reads them at NativeU's slot (swhd_glue.py --rewrite). Say what each slot holds.
    if (s.module->data_imports != nullptr) {
        for (unsigned i = 0; i < s.module->data_count; ++i) {
            const uint32_t slot = s.module->data_imports[2 * i];
            const auto it = executor.image().imports.find(slot);
            uint32_t v = 0;
            bool ok = true;
            try {
                v = memory.read32(slot, 0);
            } catch (const GuestFault&) {
                ok = false;
            }
            const uint8_t* raw = *s.module->mem_base + slot;
            const uint32_t rv = (uint32_t(raw[0]) << 24) | (uint32_t(raw[1]) << 16) | (uint32_t(raw[2]) << 8) | raw[3];
            std::fprintf(stderr, "SWHD-CPU data import %08X %s.%s value %08X%s raw %08X\n", slot,
                         it == executor.image().imports.end() ? "?" : it->second.module.c_str(),
                         it == executor.image().imports.end() ? "?" : it->second.symbol.c_str(), v,
                         ok ? "" : " (unreadable)", rv);
        }
    }
    s.executor = &executor;
    load_words();
    s.parallel = guestcores::host_threads_from(std::getenv("NWIIU_GUEST_CORES"), std::getenv("NWIIU_HOST_THREADS")) != 0;
    // Stop addresses: registered at executor construction (prepare_executor), before any worker ran; a repeat
    // here only checks (no map change once present).
    add_stops(executor);
    start_ticker();
    for (const std::string& w : unsited_rows(s.module)) std::fprintf(stderr, "SWHD-CPU not honoured: %s\n", w.c_str());
    g_decided.store(1, std::memory_order_release);
    std::fprintf(stderr,
                 "SWHD-CPU on (%s): %zu functions %08X-%08X, variant \"%s\", rpx %.16s, ipns %.2f, stack %zu KB, "
                 "native rows %s, %s; code patches / rewrites / save states are not honoured in this mode\n",
                 lib.empty() ? "linked" : lib.c_str(), static_cast<size_t>(s.module->func_count), s.lo, s.hi,
                 s.module && s.module->variant ? s.module->variant : "-",
                 s.module && s.module->rpx_sha256 ? s.module->rpx_sha256 : "-", s.ipns, s.stack_bytes >> 10,
                 s.native_rows ? "on" : "off", s.parallel ? "parallel workers" : "serial");
    return true;
}

ExecutionSlice run_slice(Executor& executor, CPUContext& cpu, uint64_t endpoint, uint32_t thread) {
    State& s = st();
    const int slot_index = my_slot();
    ThreadFiber* tf = nullptr;
    {
        std::lock_guard<std::mutex> hold(g_fib_mutex);
        // Fibers that ended (exit / finished elsewhere): free them here, on a scheduler stack, none running.
        if (!s.graveyard.empty()) {
            std::lock_guard<std::mutex> tick(g_tick_mutex);
            s.graveyard.erase(std::remove_if(s.graveyard.begin(), s.graveyard.end(),
                                             [](const std::unique_ptr<ThreadFiber>& f) {
                                                 return !f->running.load(std::memory_order_acquire);
                                             }),
                              s.graveyard.end());
        }
        auto& slot = s.fibers[thread];
        if (slot && slot->dead.load(std::memory_order_acquire)) bury_locked(std::move(slot));
        if (!slot) {
            slot = std::make_unique<ThreadFiber>();
            slot->thread = thread;
            slot->cpu.thread = slot.get();
            slot->fiber = std::make_unique<Fiber>(&fiber_main, slot.get(), s.stack_bytes);
            s.fibers_made.fetch_add(1, std::memory_order_relaxed);
        }
        tf = slot.get();
        if (tf->running.exchange(true, std::memory_order_acq_rel)) {
            std::fprintf(stderr, "SWHD-CPU: thread %08X started on two workers at once\n", thread);
            std::abort();
        }
    }
    tf->ctx = &cpu;
    tf->stop.reset();
    tf->outcome = 0;
    tf->slot = slot_index;
    bump(tf->st.slices);
    const uint64_t allowance = endpoint > cpu.instruction_count ? endpoint - cpu.instruction_count : 1;
    const uint64_t t0 = now_ns();
    tf->slice_t0 = t0;
    tf->slice_count0 = cpu.instruction_count;
    const uint64_t budget_ns = static_cast<uint64_t>(static_cast<double>(allowance) / s.ipns) + 1;
    TickSlot& sl = g_slots[slot_index];
    sl.deadline.store(t0 + budget_ns, std::memory_order_relaxed);
    sl.loop_deadline.store(t0 + budget_ns + s.loop_grace_ns, std::memory_order_relaxed);
    tf->cpu.preempt = 0;
    sl.cpu.store(&tf->cpu, std::memory_order_release);
    ThreadFiber* const outer = t_current;
    t_current = tf;
    tf->fiber->resume();
    t_current = outer;
    sl.cpu.store(nullptr, std::memory_order_release);
    // Credit the slice's guest instructions (host time x IPNS, at least 1).
    const uint64_t t1 = now_ns();
    const uint64_t credit = static_cast<uint64_t>(static_cast<double>(t1 - std::min(tf->slice_t0, t1)) * s.ipns);
    const uint64_t at = tf->slice_count0 + std::max<uint64_t>(credit, 1);
    if (at > cpu.instruction_count) cpu.instruction_count = at;
    print_line(false);
    std::exception_ptr error = tf->error;
    const bool ended = error || tf->dead.load(std::memory_order_acquire) || tf->outcome == 3;
    std::optional<ExecutionStop> stop;
    const int outcome = tf->outcome;
    if (ended) stop = std::move(tf->stop);
    if (stop) print_line(true);  // pmcs-mac-swhdcpu 8b1002d4: the counters at a fault / exit, not only every 2 s
    {
        std::lock_guard<std::mutex> hold(g_fib_mutex);
        // thread_finished may have marked it dead after the look above (it left the fiber to us: running)
        const bool bury = ended || tf->dead.load(std::memory_order_acquire);
        if (bury) {
            const auto it = s.fibers.find(thread);
            if (it != s.fibers.end() && it->second.get() == tf) {
                bury_locked(std::move(it->second));
                s.fibers.erase(it);
            }
        }
        tf->running.store(false, std::memory_order_release);  // from here another worker may free it
    }
    if (error) std::rethrow_exception(error);
    if (ended) {
        if (stop) return ExecutionSlice{SliceCategory::terminal, std::move(stop)};
        // The thread ended inside a handler that rescheduled (OSExitThread): the scheduler moves on.
        return ExecutionSlice{SliceCategory::reschedule, std::nullopt};
    }
    if (outcome == 2) return ExecutionSlice{SliceCategory::reschedule, std::nullopt};
    return ExecutionSlice{SliceCategory::quantum, std::nullopt};
}

void thread_finished(uint32_t thread) {
    State& s = st();
    std::lock_guard<std::mutex> hold(g_fib_mutex);
    const auto it = s.fibers.find(thread);
    if (it == s.fibers.end()) return;
    it->second->dead.store(true, std::memory_order_release);
    // A running fiber (it finished itself, or another worker runs it): its run_slice buries it when it yields.
    if (it->second->running.load(std::memory_order_acquire)) return;
    bury_locked(std::move(it->second));
    s.fibers.erase(it);
}

void reset_all() {
    State& s = st();
    std::lock_guard<std::mutex> hold(g_fib_mutex);
    for (const auto& [id, tf] : s.fibers)
        if (tf && tf->running.load()) std::abort();
    std::lock_guard<std::mutex> tick(g_tick_mutex);
    s.fibers.clear();
    s.graveyard.clear();
}

Stats stats() { return sum_stats(); }

void test_reset() {
    State& s = st();
    {
        std::lock_guard<std::mutex> hold(g_fib_mutex);
        std::lock_guard<std::mutex> tick(g_tick_mutex);
        s.fibers.clear();
        s.graveyard.clear();
        s.freed = {};
        s.fibers_made = 0;
        s.fibers_freed = 0;
    }
    s.table.clear();
    s.module = nullptr;
    task_sites().clear();
    s.lo = s.hi = 0;
    s.executor = nullptr;
    s.parallel = false;
    g_decided.store(-1);
    s.forced = -1;
    s.ipns = 1.0;
    s.loop_grace_ns = 2000000;
    s.stack_bytes = 1u << 20;
}

void test_force_on(bool enabled) {
    st().forced = enabled ? 1 : 0;
    if (enabled) start_ticker();
}

}  // namespace nwii::runtime::swhd

// ---------------------------------------------------------------------------------------------------------------
// The runtime side of swhd/ppc.h and of the generated tables.
using namespace nwii::runtime;
using namespace nwii::runtime::swhd;
// The module (swhd-game.dylib, -undefined dynamic_lookup) binds these from the exe at dlopen: keep them exported
// through LTO / dead stripping (a PGO + ThinLTO exe dropped them: "symbol not found in flat namespace").
#define NWII_SWHD_EXPORT __attribute__((used, visibility("default")))

extern "C" {

NWII_SWHD_EXPORT void nwii_swhd_register(const NwiiSwhdModule* module) {
    st().module = module;
    build_table(module->funcs, module->func_count);
}

NWII_SWHD_EXPORT void nwii_swhd_import(Cpu* c, uint32_t slot) {
    auto* tf = static_cast<ThreadFiber*>(c->thread);
    CPUContext& ctx = *tf->ctx;
    from_cpu(c, ctx);  // the generated code wrote every live register back before the call
    const uint32_t ret = c->lr;  // set by the generated code: the call's real return address
    ctx.pc = slot;
    run_until(tf, ret);
    const uint8_t pre = c->preempt;
    to_cpu(*tf->ctx, c);
    c->preempt = pre;
}

NWII_SWHD_EXPORT NwiiSwhdFn nwii_swhd_rt_lookup(uint32_t pc) { return lookup(pc); }

// An indirect call / jump to something that is not a translated function entry (an import slot, an HLE stub, code
// outside the table): run it through the dispatch loop until it returns.
NWII_SWHD_EXPORT void nwii_swhd_rt_dynamic(Cpu* c) {
    auto* tf = static_cast<ThreadFiber*>(c->thread);
    CPUContext& ctx = *tf->ctx;
    from_cpu(c, ctx);
    const uint32_t real_lr = c->lr;  // the call's return address (bctrl): lr after the callee's blr
    if (c->pc < 0x01000000u) [[unlikely]] {  // a null / garbage function pointer: say where it came from
        std::fprintf(stderr, "SWHD-CPU dynamic call to %08X from lr %08X (ctr %08X r3 %08X r12 %08X thread %08X)\n",
                     c->pc, real_lr, c->ctr, c->r[3], c->r[12], tf->thread);
    }
    if (tf->depth >= kMaxDepth) std::abort();  // deeper than the stop addresses (add_stops)
    const uint32_t ret = kDynamicBase + 4u * tf->depth;
    ctx.pc = c->pc;
    ctx.lr = ret;
    ++tf->depth;
    run_until(tf, ret);
    --tf->depth;
    const uint8_t pre = c->preempt;
    to_cpu(*tf->ctx, c);
    c->preempt = pre;
    c->lr = real_lr;
}

NWII_SWHD_EXPORT void nwii_swhd_rt_yield(Cpu* c, int loop) { preempt_yield(c, loop != 0); }

// Site hooks: the installed code-patch words the tier can honour (forced_cr), built at the first site call (patches
// install at boot, before guest code; save states, which revert / reapply them, are refused while the tier runs).
NWII_SWHD_EXPORT void nwii_swhd_site(Cpu* c, uint32_t addr) {
    for (const TaskSite& t : task_sites()) {
        const uint32_t hook = t.hook, tramp = t.trampoline;
        if (hook != addr || tramp == 0) continue;
        // The row's trampoline on this thread's context (registers as the generated code last wrote them back;
        // the rows read memory): it parks (reschedule, pc stays on it) or signals, and ends by setting pc = hook.
        auto* tf = static_cast<ThreadFiber*>(c->thread);
        if (tf == nullptr) return;
        CPUContext& ctx = *tf->ctx;
        from_cpu(c, ctx);
        if (t.enter && !t.enter(ctx)) return;  // work queued: the generated code goes on (no turn given up)
        ctx.pc = tramp;
        ++tf->depth;
        run_until(tf, hook);
        --tf->depth;
        const uint8_t pre = c->preempt;
        to_cpu(*tf->ctx, c);
        c->preempt = pre;
        if (g_task_site_runs.fetch_add(1, std::memory_order_relaxed) == 0)
            std::fprintf(stderr, "SWHD-SITE %08X: task row honoured (trampoline %08X)\n", addr, tramp);
        return;
    }
    struct Row {
        uint32_t address;
        std::optional<ForcedCr> force;
        mutable std::atomic<bool> logged{false};
    };
    static const std::vector<std::unique_ptr<Row>>& rows = *[] {
        auto* v = new std::vector<std::unique_ptr<Row>>;
        for (const code_patch::Word& w : code_patch::installed()) {
            auto r = std::make_unique<Row>();
            r->address = w.address;
            r->force = forced_cr(w.address, w.old_word, w.new_word);
            v->push_back(std::move(r));
        }
        return v;
    }();
    for (const auto& r : rows) {
        if (r->address != addr) continue;
        if (r->force) c->cr[r->force->bit] = r->force->value;
        if (!r->logged.exchange(true, std::memory_order_relaxed)) {
            if (r->force)
                std::fprintf(stderr, "SWHD-SITE %08X: code patch honoured (cr bit %u = %u before the branch)\n", addr,
                             r->force->bit, r->force->value);
            else
                std::fprintf(stderr, "SWHD-SITE %08X: code patch NOT honoured (not a one-bit bc -> b / nop)\n", addr);
        }
        return;
    }
}

// kind 0 unimplemented instruction, 1 trap, 2 failed check (abort)
NWII_SWHD_EXPORT void nwii_swhd_rt_fault(Cpu* c, int kind, uint32_t addr, uint32_t insn) {
    auto* tf = static_cast<ThreadFiber*>(c->thread);
    std::fprintf(stderr, "SWHD-CPU %s at %08X insn %08X (thread %08X)\n",
                 kind == 0 ? "unimplemented instruction" : kind == 1 ? "guest trap" : "check failed", addr, insn,
                 tf ? tf->thread : 0);
    if (kind >= 2 || tf == nullptr) std::abort();
    tf->stop = ExecutionStop{};
    tf->stop->category = StopCategory::guest_fault;
    tf->stop->reason = kind == 0 ? "SWHD: unimplemented instruction" : "SWHD: guest trap";
    tf->stop->pc = addr;
    tf->stop->raw_instruction = insn;
    die(tf);
}

NWII_SWHD_EXPORT int nwii_swhd_rt_native_rows(void) { return st().native_rows ? 1 : 0; }

NWII_SWHD_EXPORT uint64_t nwii_swhd_rt_timebase(void) {
    // The Espresso timebase (bus clock / 4) from host time; the OS layer's clock stays the guest's reference.
    return static_cast<uint64_t>(static_cast<double>(now_ns()) * (248625000.0 / 4.0 / 1e9));
}

// fres / frsqrte: the Espresso estimates of the interpreter and the shards (ppc_semantics_inl.h, Dolphin's tables;
// the generated code rounds fres to single itself, as the fork's espresso_fp.c expects).
NWII_SWHD_EXPORT double nwii_swhd_rt_fres(double x) { return nwii::runtime::ppc::approximate_reciprocal(x); }
NWII_SWHD_EXPORT double nwii_swhd_rt_frsqrte(double x) { return nwii::runtime::ppc::approximate_rsqrt(x); }

}  // extern "C"
#endif  // __APPLE__ && __aarch64__
