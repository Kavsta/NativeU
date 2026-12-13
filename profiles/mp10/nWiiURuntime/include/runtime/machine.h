#pragma once

#include "runtime/cafe_coreinit.h"
#include "runtime/cafe_time.h"
#include "runtime/cafe_nfp.h"
#include "runtime/cafe_olv.h"
#include "runtime/cafe_filesystem.h"
#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "runtime/native_hooks.h"

#include <array>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace nwii::runtime {
inline constexpr uint64_t kSchedulerQuantum = 10000;

class Machine {
public:
    // `hle_hooks` maps a guest address to the name of a native replacement
    // (see native_hooks.h). It defaults to the WWHD set so that call sites
    // predating game profiles behave unchanged; an unknown name throws here
    // rather than quietly never firing.
    explicit Machine(
        ExecutionImage& image, std::filesystem::path title_root = {},
        std::optional<std::filesystem::path> save_root = std::nullopt,
        std::optional<std::filesystem::path> shared_font = std::nullopt,
        const std::map<uint32_t, std::string>& hle_hooks =
            default_hle_hooks());
    ~Machine();
    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;
    Machine(Machine&&) = delete;
    Machine& operator=(Machine&&) = delete;

    CPUContext& main_context();
    uint32_t main_thread_address() const;
    uint32_t add_thread(CPUContext context, int32_t priority);
    void add_suspended_thread(uint32_t address, CPUContext context,
                              int32_t priority, uint8_t affinity);
    bool has_thread(uint32_t address) const;
    void set_thread_affinity(uint32_t thread_address, uint8_t affinity);
    void resume_thread(uint32_t thread_address);
    CPUContext& context(uint32_t thread_address);
    const CPUContext& context(uint32_t thread_address) const;
    // Retire a joined, moribund thread from guest scheduling. The old record
    // stays allocated so an in-flight host worker never loses its Thread*;
    // a later OSCreateThread may append a fresh record for the same guest
    // OSThread address.
    bool retire_terminated_thread(uint32_t thread_address);

    ExecutionStop run(uint64_t global_instruction_budget,
                      uint64_t quantum);

    CafeCoreinit& coreinit() { return coreinit_; }
    const CafeCoreinit& coreinit() const { return coreinit_; }
    const CafeNfp& nfp() const { return nfp_; }
    CafeRuntime& cafe_runtime() { return cafe_runtime_; }
    const CafeRuntime& cafe_runtime() const { return cafe_runtime_; }
    Executor& executor() { return executor_; }

    uint32_t current_thread_address() const;
    uint32_t current_core_id() const;
    bool uses_host_threads() const { return host_thread_count_ != 0; }
    void pin_current_core();
    void unpin_current_core();
    int32_t current_thread_priority() const;
    uint64_t current_time_ticks() const;
    void start_display_clock();
    void wait_for_vblank();
    void queue_callback(uint32_t function, uint32_t argument,
                        bool external = false);
    bool return_from_callback();
    // Invoke a guest function from an HLE handler without recursively entering
    // the interpreter. `gpr_arguments` supplies r3 onward. The continuation
    // runs after the guest function returns, with `caller` restored and the
    // guest's full result context available as `callback_result`.
    HleAction invoke_guest_callback(
        CPUContext& caller, uint32_t function,
        std::span<const uint32_t> gpr_arguments,
        GuestCallbackContinuation continuation);
    void clear_active_callback() {
        pending_callbacks_.clear();
        scheduled_threads_.fill(0);
        scheduler_slot_ = 0;
        callback_saved_context_.reset();
        active_callback_.reset();
        callback_thread_address_ = 0;
    }
    void block_current(uint32_t wait_object);
    void sleep_current_on(uint32_t wait_object, uint64_t delta_ticks);
    bool is_waiting_on(uint32_t thread_address, uint32_t wait_object) const;
    void exit_current(int32_t value);
    void block_thread(uint32_t thread_address, uint32_t wait_object);
    void wake_thread(uint32_t thread_address);
    void wake_waiters(uint32_t wait_object);
    void sleep_current(uint64_t delta_ticks);
    void dump_threads(std::ostream& output) const;
    // Host threads running Cafe cores (NWIIU_HOST_THREADS); 0 = cooperative.
    uint32_t host_thread_count() const { return host_thread_count_; }
    // Host-thread mode: would OSYieldThread hand this core to another thread?
    bool yield_would_switch() const;

private:
    enum class ThreadState {
        suspended,
        ready,
        running,
        waiting,
        moribund,
        retired,
    };

    struct Thread {
        struct GuestCallFrame {
            CPUContext caller;
            GuestCallbackContinuation continuation;
        };
        CPUContext cpu;
        uint32_t address;
        int32_t priority;
        ThreadState state;
        uint8_t affinity;
        uint32_t wait_object{};
        uint64_t enqueue_sequence{};
        uint64_t wake_tick{};
        bool sleeping{};
        uint8_t pinned_core{0xFF};
        std::vector<GuestCallFrame> guest_call_frames;
    };
    struct PendingCallback {
        uint32_t function;
        uint32_t argument;
        uint32_t owner_thread;
    };


    Thread& thread(uint32_t address);
    const Thread& thread(uint32_t address) const;
    Thread* select_ready(uint32_t excluded_thread = 0);
    void enqueue(Thread& thread);
    void begin_callback(Thread& thread);
    HleAction return_from_guest_call(CPUContext& callback_result,
                                     GuestMemory& memory);
    void wake_elapsed_sleepers();
    void fire_due_alarms();
    void sleep_current_until(uint64_t deadline);
    bool wake_earliest_sleeper();
    ExecutionStop scheduler_stop(StopCategory category, const char* reason,
                                 uint64_t instruction_count) const;

    // Host-thread mode (machine_host_threads.cpp).
    struct HostThreads;
    struct HostThreadsDeleter {
        void operator()(HostThreads* host) const;
    };
    ExecutionStop run_host_threads(uint64_t global_instruction_budget,
                                   uint64_t quantum);
    void host_worker(uint32_t worker);
    Thread* select_for_core(uint32_t core);
    void notify_host_threads();
    // cooperative scheduler on a dedicated guest host thread while
    // the main thread renders (only when the renderer enabled async mode).
    struct CoopAsync;
    struct CoopAsyncDeleter {
        void operator()(CoopAsync* coop) const;
    };
    ExecutionStop run_coop_async(uint64_t global_instruction_budget,
                                 uint64_t quantum);
    static thread_local bool coop_guest_thread_;

    ExecutionImage& image_;
    std::filesystem::path code_root_;
    CafeCoreinit coreinit_;
    std::optional<GuestClockTie> display_clock_;
    uint64_t display_epoch_{};
    CafeNfp nfp_;
    CafeFilesystem filesystem_;
    CafeOlv olv_;
    CafeRuntime cafe_runtime_;
    Executor executor_;
    std::deque<Thread> threads_;
    // Appends preserve addresses. Scheduling still uses deque order.
    std::unordered_map<uint32_t, Thread*> live_threads_;
    // Cooperative mode only. Deque elements keep their address across
    // push_back. Retiring a guest thread never reuses its deque element.
    bool index_ready_{};
    bool verify_index_{};
    std::vector<Thread*> ready_;
    // A lock release often has no waiters. A false slot proves absence.
    // Collisions and stale flags only incur a scan, never a missed wake.
    std::array<bool, 1024> possible_waiters_{};
    bool& waiter_slot(uint32_t object) {
        return possible_waiters_[(object >> 2) % possible_waiters_.size()];
    }
    // May be earlier than the real minimum after an explicit wake. A stale
    // lower bound only costs one extra scan and cannot delay a wake.
    std::optional<uint64_t> next_wake_;
    void track_sleep(uint64_t tick);
    // Per host thread: in host-thread mode each host core thread runs its
    // own current Cafe thread. Cooperative mode only uses the main thread's.
    static thread_local Thread* current_;
    static thread_local uint64_t slice_start_instruction_count_;
    static thread_local uint32_t current_core_;
    static thread_local bool requeue_self_;
    uint32_t last_active_thread_{};
    uint32_t cross_core_wake_{};
    std::array<uint32_t, 3> scheduled_threads_{};
    std::array<uint32_t, 3> pinned_threads_{};
    uint8_t scheduler_slot_{};
    uint64_t enqueue_sequence_{};
    std::deque<PendingCallback> pending_callbacks_;
    std::optional<CPUContext> callback_saved_context_;
    std::optional<PendingCallback> active_callback_;
    uint32_t callback_thread_address_{};
    uint32_t callback_return_address_{};
    uint32_t host_thread_count_{};
    std::unique_ptr<HostThreads, HostThreadsDeleter> host_;
    std::unique_ptr<CoopAsync, CoopAsyncDeleter> coop_async_;
};
} // namespace nwii::runtime
