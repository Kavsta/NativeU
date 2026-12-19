#pragma once

#include "runtime/cafe_abi.h"
#include "runtime/dynamic_rpl.h"
#include "runtime/execution_image.h"
#include "runtime/executor.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <vector>

namespace nwii::runtime {
class CafeRuntime;
struct CafeLocale;
class Machine;

class CafeCoreinit {
public:
    explicit CafeCoreinit(
        ExecutionImage& image,
        std::optional<std::filesystem::path> shared_font = std::nullopt,
        const std::filesystem::path& title_root = {});
    CafeCoreinit(const CafeCoreinit&) = delete;
    CafeCoreinit& operator=(const CafeCoreinit&) = delete;
    CafeCoreinit(CafeCoreinit&&) = delete;
    CafeCoreinit& operator=(CafeCoreinit&&) = delete;

    void attach_machine(Machine& machine);
    void preload_cafe_libs(const std::filesystem::path& directory);
    void register_handlers(CafeRuntime& runtime, CafeLocale locale);

    uint32_t base_heap(uint32_t type, uint32_t pc = 0) const;
    uint32_t create_expanded_heap(uint32_t base, uint32_t size,
                                  uint32_t flags, uint32_t pc);
    uint32_t destroy_expanded_heap(uint32_t handle, uint32_t pc);
    uint32_t create_frame_heap(uint32_t base, uint32_t size, uint32_t flags,
                               uint32_t pc);
    uint32_t destroy_frame_heap(uint32_t handle, uint32_t pc);
    uint32_t create_unit_heap(uint32_t base, uint32_t size,
                              uint32_t block_size, uint32_t alignment,
                              uint32_t flags, uint32_t pc);
    uint32_t destroy_unit_heap(uint32_t handle, uint32_t pc);
    uint32_t allocate_unit(uint32_t handle, uint32_t pc);
    void free_unit(uint32_t handle, uint32_t address, uint32_t pc);
    uint32_t unit_free_count(uint32_t handle, uint32_t pc) const;
uint32_t init_block_heap(uint32_t handle, uint32_t start, uint32_t end,
                         uint32_t tracking, uint32_t tracking_size,
                         uint32_t flags, uint32_t pc);
int32_t add_block_heap_tracking(uint32_t handle, uint32_t tracking,
                                uint32_t tracking_size, uint32_t pc);
uint32_t allocate_block(uint32_t handle, uint32_t size,
                        int32_t alignment, uint32_t pc);
void free_block(uint32_t handle, uint32_t address, uint32_t pc);
uint32_t block_allocatable(uint32_t handle, int32_t alignment,
                           uint32_t pc) const;
    uint32_t allocate_frame(uint32_t handle, uint32_t size,
                            int32_t alignment, uint32_t pc);
    uint32_t frame_allocatable(uint32_t handle, int32_t alignment,
                               uint32_t pc) const;
    uint32_t allocate_expanded(uint32_t handle, uint32_t size,
                               int32_t alignment, uint32_t pc);
    void free_expanded(uint32_t handle, uint32_t address, uint32_t pc);
    // MEMResizeForMBlockExpHeap; returns the resulting block size, 0 on failure.
    uint32_t resize_expanded(uint32_t handle, uint32_t address,
                             uint32_t new_size, uint32_t pc);
    uint32_t expanded_allocatable(uint32_t handle, int32_t alignment,
                                  uint32_t pc) const;
    uint32_t expanded_total_free(uint32_t handle, uint32_t pc) const;

    void init_mutex(uint32_t address, uint32_t pc);
    void initialize_event(uint32_t address, uint32_t signaled,
                          uint32_t mode, uint32_t pc);
void init_fast_mutex(uint32_t address, uint32_t name, uint32_t pc);
    void initialize_thread(uint32_t address, uint16_t id, int32_t priority,
                           uint32_t stack_start, uint32_t stack_end);
    void set_thread_state(uint32_t address, uint8_t state);

    struct DueAlarm {
        uint32_t callback;
        uint32_t alarm;
    };
    static bool alarm_fire_enabled();
    std::vector<DueAlarm> take_due_alarms(uint64_t now);
    std::optional<uint64_t> next_alarm_tick() const;
    size_t armed_alarm_count() const { return armed_alarms_.size(); }

    uint32_t main_thread_address() const { return abi::kMainThread; }
    uint64_t ticks() const { return ticks_; }
    void advance_ticks(uint64_t delta) { ticks_ += delta; }
    bool home_button_menu_enabled() const {
        return home_button_menu_enabled_;
    }

    friend struct CafeCoreinitTestAccess;

private:
    struct FrameHeap {
        uint32_t handle;
        uint32_t start;
        uint32_t end;
        uint32_t head;
        uint32_t tail;
        uint32_t flags;
    };

    struct FreeBlock {
        uint32_t address;
        uint32_t size;
    };

    struct ExpandedAllocation {
        uint32_t raw_address;
        uint32_t raw_size;
        uint32_t size;
        bool from_end;
    };

    struct ExpandedHeap {
        uint32_t handle;
        uint32_t start;
        uint32_t end;
        std::vector<FreeBlock> free;
        std::map<uint32_t, ExpandedAllocation> allocated;
        uint32_t flags;
        bool mirror_blocks;
    };
    struct UnitHeap {
        uint32_t handle;
        uint32_t start;
        uint32_t end;
        uint32_t block_size;
        uint32_t free_head;
        uint32_t flags;
        std::map<uint32_t, bool> allocated;
    };
    struct BlockHeap {
        uint32_t handle;
        uint32_t start;
        uint32_t end;
        uint32_t flags;
    };
struct DynloadNotifyCallback {
    uint32_t callback;
    uint32_t user_context;
};
    struct MutexWaiter {
        uint32_t thread;
        int32_t priority;
        uint64_t sequence;
    };

    struct MutexState {
        uint32_t owner{};
        uint32_t recursion{};
        uint32_t granted{};
        std::vector<MutexWaiter> waiters;
    };
struct FastMutexState {
    uint32_t owner{};
    uint32_t recursion{};
    uint32_t granted{};
    std::vector<MutexWaiter> waiters;
};
    struct MessageQueueState {
        // ponytail: ring first/used/size live only in the guest-mirrored
        // OSMessageQueue fields; host state is the waiter bookkeeping.
        std::vector<MutexWaiter> send_waiters;
        std::vector<MutexWaiter> recv_waiters;
    };

    struct EventState {
        std::vector<MutexWaiter> waiters;
        std::vector<uint32_t> granted;
        std::map<uint32_t, uint64_t> timed_wait_deadlines;
    };
    struct SemaphoreState {
        std::vector<MutexWaiter> waiters;
    };

    [[noreturn]] void fault(const char* reason, uint32_t address,
                            uint32_t width, uint32_t pc,
                            MemoryAccess access = MemoryAccess::read) const;
    static uint32_t alignment_magnitude(int32_t alignment, uint32_t pc,
                                        uint32_t address);
    static uint32_t align_up(uint32_t value, uint32_t alignment,
                             uint32_t pc, uint32_t address);
    static uint32_t align_down(uint32_t value, uint32_t alignment);
    void validate_range(uint32_t address, uint32_t size, uint32_t pc,
                        MemoryAccess access) const;
    bool& interrupt_state(uint32_t pc);
    FrameHeap& frame_heap(uint32_t handle, uint32_t pc);
    const FrameHeap& frame_heap(uint32_t handle, uint32_t pc) const;
    ExpandedHeap& expanded_heap(uint32_t handle, uint32_t pc);
    const ExpandedHeap& expanded_heap(uint32_t handle, uint32_t pc) const;
    MutexState& mutex(uint32_t address, uint32_t pc);
FastMutexState& fast_mutex(uint32_t address, uint32_t pc);
void mirror_fast_mutex(uint32_t address, const FastMutexState& state,
                       uint32_t pc);
HleAction lock_fast_mutex(uint32_t address, CPUContext& cpu);
HleAction unlock_fast_mutex(uint32_t address, CPUContext& cpu);
    void mirror_frame(const FrameHeap& heap);
    bool incremental_heap_mirror_{};
    void mirror_expanded(const ExpandedHeap& heap, uint32_t pc,
                         uint32_t changed = 0, size_t free_index = 0);
    void mirror_mutex(uint32_t address, const MutexState& state, uint32_t pc);
    HleAction lock_mutex(uint32_t address, CPUContext& cpu);
    HleAction unlock_mutex(uint32_t address, CPUContext& cpu);
    HleAction try_lock_mutex(uint32_t address, CPUContext& cpu);
    uint32_t pointer_to_mutex(CPUContext& cpu, GuestMemory& memory) const;
    MessageQueueState& message_queue(uint32_t address, uint32_t pc);
    void mirror_thread_queue(uint32_t base, uint32_t head_offset,
                             const std::vector<MutexWaiter>& waiters,
                             uint32_t pc);
    HleAction send_message(CPUContext& cpu);
    HleAction receive_message(CPUContext& cpu);
    EventState& event(uint32_t address, uint32_t pc);
    SemaphoreState& semaphore(uint32_t address, uint32_t pc);
    HleAction wait_event(CPUContext& cpu);
    HleAction wait_event_with_timeout(CPUContext& cpu);
    uint64_t event_pair_argument(const CPUContext& cpu) const;
    HleAction signal_event(CPUContext& cpu, bool all);
    HleAction wait_semaphore(CPUContext& cpu);
    HleAction signal_semaphore(CPUContext& cpu);
    static bool waiter_before(const MutexWaiter& left,
                              const MutexWaiter& right);

    ExecutionImage& image_;
    GuestMemory& memory_;
    Machine* machine_{};
    std::map<uint32_t, FrameHeap> frame_heaps_;
    std::map<uint32_t, ExpandedHeap> expanded_heaps_;
    std::map<uint32_t, UnitHeap> unit_heaps_;
std::map<uint32_t, BlockHeap> block_heaps_;
    std::map<uint32_t, MutexState> mutexes_;
std::map<uint32_t, FastMutexState> fast_mutexes_;
    std::map<uint32_t, MessageQueueState> message_queues_;
    struct ArmedAlarm {
        uint64_t next;
        uint64_t period;
        uint32_t callback;
    };
    std::map<uint32_t, ArmedAlarm> armed_alarms_;
    // Lower bound only. Cancelling or postponing an alarm can cause one
    // early scan. next_alarm_tick() still returns the exact idle deadline.
    uint64_t alarm_check_tick_{UINT64_MAX};
    void arm_alarm(uint32_t alarm, uint64_t next, uint64_t period,
                   uint32_t callback);
    std::map<uint32_t, std::vector<MutexWaiter>> thread_queues_;
    std::vector<uint8_t> shared_font_;
    uint32_t dynload_alloc_{};
    uint32_t dynload_free_{};
    struct MountedRpl {
        std::string name;
        uint32_t entry_point{};
        uint32_t references{};
        bool calling_entry{};
    };
    std::filesystem::path title_code_;
    RplLoadLayout rpl_layout_{
        .code_base = 0x04000000,
        .code_limit = 0x08000000,
        .data_base = 0x08000000,
        .data_limit = 0x0C000000,
        .loader_base = 0x0C000000,
        .loader_limit = 0x10000000,
        .occupied_ranges = {},
    };
    std::map<std::string, RplExports, std::less<>> rpl_providers_;
    std::map<std::string, uint32_t> rpl_handles_;
    std::map<uint32_t, MountedRpl> mounted_rpls_;
    void prepare_main_rpl_exports();
    uint32_t mount_rpl(RplLinkedModule module, CafeRuntime* runtime);
    HleAction acquire_title_rpl(CPUContext& cpu, CafeRuntime& runtime);
    HleAction find_title_rpl_export(CPUContext& cpu);
    HleAction release_title_rpl(CPUContext& cpu);

std::vector<DynloadNotifyCallback> dynload_notify_callbacks_;
    uint32_t shared_font_address_{};
    std::array<uint32_t, 15> exception_callbacks_{};
    uint16_t next_thread_id_{2};
    uint64_t ticks_{};
    bool wait_timeout_abi_{true};
    std::map<uint32_t, EventState> events_;
    std::map<uint32_t, SemaphoreState> semaphores_;
    uint64_t wait_sequence_{};
    bool home_button_menu_enabled_{true};
    bool dim_enabled_{true};
    // ponytail: models the mask only; dispatch pending IRQs when devices emit
    // guest interrupts.
    std::array<bool, 3> interrupts_enabled_{true, true, true};
};
} // namespace nwii::runtime
