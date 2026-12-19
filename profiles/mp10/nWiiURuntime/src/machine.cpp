#include "runtime/flip_poll.h"
#include "runtime/machine.h"
#include "runtime/cafe_turn_budget.h"
#include "runtime/cafe_cores.h"
#include "runtime/wua_vfs.h"
#include "runtime/env_cache.h"
#include "runtime/mp10_import_bindings.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <chrono>
#include <thread>
#include <atomic>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace nwii::runtime {

namespace {
// The module loader and metadata readers require real paths. Keep the
// archive as the filesystem root so content stays compressed and seekable.
std::filesystem::path code_root(const std::filesystem::path& root) {
    if (!wua::is_wua_file(root)) return root;
    std::string error;
    const auto rpx = wua::extract_title_code(root, &error);
    if (!rpx) throw std::invalid_argument(".wua code: " + error);
    return rpx->parent_path().parent_path();
}

constexpr uint32_t kGuestCallReturnStub = 0xC1000008u;
constexpr const char* kGuestCallReturnModule = "runtime";
constexpr const char* kGuestCallReturnSymbol = "GuestCallReturn";
constexpr uint32_t kGuestCallFrameSize = 0x40u;
}

thread_local Machine::Thread* Machine::current_ = nullptr;
thread_local uint64_t Machine::slice_start_instruction_count_ = 0;
thread_local uint32_t Machine::current_core_ = 0;
thread_local bool Machine::requeue_self_ = false;

Machine::Machine(ExecutionImage& image, std::filesystem::path title_root,
                 std::optional<std::filesystem::path> save_root,
                 std::optional<std::filesystem::path> shared_font,
                 const std::map<uint32_t, std::string>& hle_hooks)
    : image_(image), code_root_(code_root(title_root)),
      coreinit_(image, std::move(shared_font), code_root_),
      nfp_(image, code_root_),
      filesystem_(image, std::move(title_root), std::move(save_root)),
      olv_(image), cafe_runtime_(image), executor_(image) {
    current_ = nullptr;
    slice_start_instruction_count_ = 0;
    current_core_ = 0;
    if (const char* host_threads = NWII_CACHED_GETENV("NWIIU_HOST_THREADS");
        host_threads != nullptr) {
        // 1 = on with one host thread per Cafe core (3); 2/3 = that many host
        // threads sharing the 3 cores; 0/unset = cooperative (reference).
        const unsigned long value = std::strtoul(host_threads, nullptr, 10);
        host_thread_count_ =
            value == 0 ? 0 : (value == 1 || value > 3 ? 3 : static_cast<uint32_t>(value));
    }
    if (const auto* option = std::getenv("NWIIU_GUEST_CLOCK");
        host_thread_count_ == 0 && option && std::string_view(option) == "1") {
        using Clock = std::chrono::steady_clock;
        using Ns = std::chrono::nanoseconds;
        display_clock_.emplace(
            [] { return std::chrono::duration_cast<Ns>(
                        Clock::now().time_since_epoch()).count(); },
            [](int64_t ns) { std::this_thread::sleep_until(
                                std::chrono::time_point<Clock, Ns>(Ns(ns))); });
    }
    if (const char* mode = std::getenv("NWIIU_SCHED_INDEX");
        !host_thread_count_ && mode) {
        verify_index_ = std::string_view(mode) == "verify";
        index_ready_ = verify_index_ || std::string_view(mode) == "1";
    }
    coreinit_.attach_machine(*this);
    nfp_.attach_machine(*this);
    cafe_runtime_.attach_machine(*this);
    coreinit_.register_handlers(cafe_runtime_, filesystem_.locale());
    filesystem_.register_handlers(cafe_runtime_);
    olv_.register_handlers(cafe_runtime_);
    nfp_.register_handlers(cafe_runtime_);
    const auto [return_stub, inserted_return_stub] = image_.imports.try_emplace(
        kGuestCallReturnStub,
        ImportTarget{kGuestCallReturnModule, kGuestCallReturnSymbol});
    if (!inserted_return_stub &&
        (return_stub->second.module != kGuestCallReturnModule ||
         return_stub->second.symbol != kGuestCallReturnSymbol)) {
        throw std::invalid_argument(
            "guest-call return stub address is already in use");
    }
    cafe_runtime_.register_handler(
        kGuestCallReturnModule, kGuestCallReturnSymbol,
        [this](CPUContext& cpu, GuestMemory& memory) {
            return return_from_guest_call(cpu, memory);
        });
    if (const char* directory = std::getenv("NWIIU_CAFE_LIBS");
        directory != nullptr && *directory != '\0') {
        coreinit_.preload_cafe_libs(directory);
    }
    cafe_runtime_.register_imports(executor_);
    for (const auto& [address, name] : hle_hooks) {
        const NativeThunk thunk = find_native_hook(name);
        if (thunk == nullptr) {
            throw std::runtime_error("unknown HLE hook '" + name + "'");
        }
        executor_.register_patch(address, thunk);
    }

    CPUContext main;
    initialize_cpu(image_, main);
    threads_.push_back(
        // Cafe starts the RPX entry point on core 1. Letting the main thread
        // migrate to core 0 or 2 breaks core-mask rendezvous: guest code uses
        // the logical core ID as its rendezvous slot.
        {main, coreinit_.main_thread_address(), 16, ThreadState::ready,
         kCafeMainAffinity, 0, enqueue_sequence_++});
    live_threads_.emplace(threads_.back().address, &threads_.back());
    if (index_ready_) ready_.push_back(&threads_.back());
    coreinit_.initialize_thread(coreinit_.main_thread_address(), 1, 16,
                                image_.stack_top, image_.stack_base);
    abi::write_u8(image_.memory, coreinit_.main_thread_address(),
                  abi::kOsThreadAttrOffset, kCafeMainAffinity, 0);

    const auto add_default_thread = [&](uint32_t address, uint8_t core,
                                        uint32_t stack_bottom,
                                        uint32_t stack_top) {
        for (uint32_t offset = 0; offset < abi::kOsThreadSize; ++offset) {
            image_.memory.write8(address + offset, 0, 0);
        }
        coreinit_.initialize_thread(address, 0x8000, 16, stack_top,
                                    stack_bottom);
        // Match the guest-visible affinity to the suspended scheduler slot.
        const auto affinity = static_cast<uint8_t>(1u << core);
        abi::write_u8(image_.memory, address, abi::kOsThreadAttrOffset,
                      affinity, 0);
        coreinit_.set_thread_state(address, 0);
        CPUContext context;
        initialize_cpu(image_, context);
        context.pc = 0;
        context.lr = 0;
        context.gpr[1] = (stack_top & ~uint32_t{7}) - 8;
        context.gpr[2] = main.gpr[2];
        context.gpr[13] = main.gpr[13];
        add_suspended_thread(address, std::move(context), 16, affinity);
    };
    add_default_thread(abi::kDefaultThreadCore0, 0,
                       abi::kDefaultThreadCore0StackBottom,
                       abi::kDefaultThreadCore0StackTop);
    add_default_thread(abi::kDefaultThreadCore2, 2,
                       abi::kDefaultThreadCore2StackBottom,
                       abi::kDefaultThreadCore2StackTop);
}

CPUContext& Machine::main_context() { return threads_.front().cpu; }

uint32_t Machine::main_thread_address() const {
    return coreinit_.main_thread_address();
}

uint32_t Machine::add_thread(CPUContext context, int32_t priority) {
    if (priority < 0 || priority > 31) {
        throw std::invalid_argument("thread priority must be 0..31");
    }
    // One extra thread slot (kSecondThread). The two suspended default threads
    // added by the constructor no longer count against it.
    if (has_thread(abi::kSecondThread)) {
        throw std::runtime_error("Cafe runtime thread metadata exhausted");
    }
    const uint32_t address = abi::kSecondThread;
    threads_.push_back({std::move(context), address, priority,
                        ThreadState::ready, 7, 0, enqueue_sequence_++});
    live_threads_.emplace(threads_.back().address, &threads_.back());
    if (index_ready_) ready_.push_back(&threads_.back());
    coreinit_.initialize_thread(address, 2, priority,
                                threads_.back().cpu.gpr[1], 0);
    return address;
}
void Machine::add_suspended_thread(uint32_t address, CPUContext context,
                                   int32_t priority, uint8_t affinity) {
    if (priority < 0 || priority > 31) {
        throw std::invalid_argument("thread priority must be 0..31");
    }
    if (affinity == 0 || (affinity & ~uint8_t{7}) != 0) {
        throw std::invalid_argument("thread affinity must select a Cafe core");
    }
    if (has_thread(address)) {
        throw std::invalid_argument("duplicate Cafe thread");
    }
    threads_.push_back({std::move(context), address, priority,
                        ThreadState::suspended, affinity, 0, 0});
    live_threads_.emplace(threads_.back().address, &threads_.back());
}

bool Machine::has_thread(uint32_t address) const {
    return live_threads_.contains(address);
}
void Machine::set_thread_affinity(uint32_t thread_address, uint8_t affinity) {
    thread(thread_address).affinity = affinity & 7;
}
void Machine::resume_thread(uint32_t thread_address) {
    auto& resumed = thread(thread_address);
    if (resumed.state == ThreadState::suspended) {
        enqueue(resumed);
    }
}

bool Machine::retire_terminated_thread(uint32_t thread_address) {
    if (!has_thread(thread_address)) {
        return false;
    }
    auto& terminated = thread(thread_address);
    if (terminated.state != ThreadState::moribund || terminated.wait_object != 0 ||
        terminated.sleeping || !terminated.guest_call_frames.empty() ||
        current_ == &terminated || callback_thread_address_ == thread_address) {
        return false;
    }

    // Keep the old deque element alive: a host worker can still hold its
    // address after the exit HLE returned. Marking it retired makes that
    // worker skip requeueing it; a subsequent create appends a new generation.
    if (index_ready_) std::erase(ready_, &terminated);
    // A recreated OSThread at this address must get its own context.
    live_threads_.erase(thread_address);
    terminated.state = ThreadState::retired;
    terminated.wait_object = 0;
    terminated.wake_tick = 0;
    terminated.sleeping = false;
    terminated.pinned_core = 0xFF;
    for (auto& scheduled : scheduled_threads_) {
        if (scheduled == thread_address) {
            scheduled = 0;
        }
    }
    for (auto& pinned : pinned_threads_) {
        if (pinned == thread_address) {
            pinned = 0;
        }
    }
    if (cross_core_wake_ == thread_address) {
        cross_core_wake_ = 0;
    }
    std::erase_if(pending_callbacks_, [thread_address](const auto& callback) {
        return callback.owner_thread == thread_address;
    });
    if (host_ != nullptr) {
        notify_host_threads();
    }
    return true;
}




extern std::atomic<bool> nwii_ring_dump_req;
static std::atomic<bool> g_dump_threads_req{false};
void Machine::dump_threads(std::ostream& output) const {
    for (const auto& item : threads_) {
        output << "THREAD address=0x" << std::hex << item.address
               << " pc=0x" << item.cpu.pc << " lr=0x" << item.cpu.lr
               << " entry=0x"
               << image_.memory.read32(item.address + abi::kOsThreadEntryOffset,
                                       item.cpu.pc)
               << " priority=" << std::dec << item.priority
               << " affinity=" << unsigned(item.affinity)
               << " state=" << static_cast<int>(item.state)
               << " wait=0x" << std::hex << item.wait_object
               << " sleeping=" << item.sleeping << '\n';
    }
}

Machine::Thread& Machine::thread(uint32_t address) {
    const auto found = live_threads_.find(address);
    if (found == live_threads_.end()) {
        throw std::invalid_argument("unknown Cafe thread");
    }
    return *found->second;
}

const Machine::Thread& Machine::thread(uint32_t address) const {
    const auto found = live_threads_.find(address);
    if (found == live_threads_.end()) {
        throw std::invalid_argument("unknown Cafe thread");
    }
    return *found->second;
}

CPUContext& Machine::context(uint32_t thread_address) {
    return thread(thread_address).cpu;
}

const CPUContext& Machine::context(uint32_t thread_address) const {
    return thread(thread_address).cpu;
}

Machine::Thread* Machine::select_ready(uint32_t excluded_thread) {
    const auto schedule = [this](Thread& thread, uint32_t core) {
        if (NWII_CACHED_GETENV("NWIIU_SCHED_TRACE") != nullptr) {
            static uint64_t selection_count = 0;
            const uint64_t sequence = selection_count++;
            if (sequence < 120 || sequence % 2048 == 0) {
                std::fprintf(stderr,
                             "SCHED sequence=%llu thread=%08X pc=%08X "
                             "priority=%d affinity=%02X core=%u "
                             "pinned=%u\n",
                             static_cast<unsigned long long>(sequence),
                             thread.address, thread.cpu.pc, thread.priority,
                             thread.affinity, core, thread.pinned_core);
            }
        }
        current_core_ = core;
        scheduled_threads_[scheduler_slot_++] = thread.address;
        if (scheduler_slot_ == scheduled_threads_.size()) {
            scheduler_slot_ = 0;
            scheduled_threads_.fill(0);
        }
        return &thread;
    };

    const auto core_available = [this](const Thread& thread, uint32_t core) {
        const uint32_t pinned_address = pinned_threads_[core];
        if (pinned_address == 0 || pinned_address == thread.address) {
            return true;
        }
        const auto& pinned = this->thread(pinned_address);
        // A blocked pin owner cannot make progress until another thread gets
        // the core; the owner remains restricted to this core when awakened.
        return pinned.state == ThreadState::waiting ||
               pinned.state == ThreadState::suspended ||
               pinned.state == ThreadState::moribund;
    };
    if (cross_core_wake_ != 0 && cross_core_wake_ != excluded_thread) {
        auto& woken = thread(cross_core_wake_);
        if (woken.state == ThreadState::ready && woken.affinity != 0) {
            cross_core_wake_ = 0;
            if (woken.pinned_core < 3 &&
                core_available(woken, woken.pinned_core)) {
                return schedule(woken, woken.pinned_core);
            }
            for (uint32_t core = 0; core < 3; ++core) {
                if ((woken.affinity & (1u << core)) != 0 &&
                    core != current_core_ && core_available(woken, core)) {
                    return schedule(woken, core);
                }
            }
            if (core_available(woken, current_core_)) {
                return schedule(woken, current_core_);
            }
        }
        cross_core_wake_ = 0;
    }

    constexpr std::array<uint32_t, 3> core_order{1, 0, 2};
    for (uint32_t tried = 0; tried < 6; ++tried) {
        const uint32_t core = core_order[scheduler_slot_ % core_order.size()];
        Thread* selected = nullptr;
        const auto consider = [&](Thread& candidate) {
            if (candidate.state != ThreadState::ready ||
                (candidate.affinity & (1u << core)) == 0 ||
                (candidate.pinned_core < 3 &&
                 candidate.pinned_core != core) ||
                !core_available(candidate, core) ||
                candidate.address == excluded_thread ||
                std::find(scheduled_threads_.begin(),
                          scheduled_threads_.end(),
                          candidate.address) != scheduled_threads_.end()) {
                return;
            }
            if (selected == nullptr ||
                candidate.priority < selected->priority ||
                (candidate.priority == selected->priority &&
                 candidate.enqueue_sequence < selected->enqueue_sequence)) {
                selected = &candidate;
            }
        };
        if (index_ready_) {
            for (auto* candidate : ready_) consider(*candidate);
        }
        if (!index_ready_ || verify_index_) {
            Thread* indexed = selected;
            selected = nullptr;
            for (auto& candidate : threads_) consider(candidate);
            if (verify_index_ && selected != indexed) {
                throw std::logic_error("Cafe ready index disagrees with full scan");
            }
        }
        if (selected != nullptr) {
            return schedule(*selected, core);
        }
        scheduled_threads_[scheduler_slot_++] = 0;
        if (scheduler_slot_ == scheduled_threads_.size()) {
            scheduler_slot_ = 0;
            scheduled_threads_.fill(0);
        }
    }
    return nullptr;
}

void Machine::enqueue(Thread& candidate) {
    if (index_ready_ && candidate.state != ThreadState::ready) {
        ready_.push_back(&candidate);
    }
    candidate.state = ThreadState::ready;
    candidate.wait_object = 0;
    candidate.sleeping = false;
    candidate.enqueue_sequence = enqueue_sequence_++;
    coreinit_.set_thread_state(candidate.address, abi::kThreadReady);
    if (host_ != nullptr) {
        notify_host_threads();
    }
}
void Machine::queue_callback(uint32_t function, uint32_t argument,
                             bool external) {
    if (function == 0) {
        return;
    }
    if (callback_return_address_ == 0) {
        const auto found = std::find_if(
            image_.imports.begin(), image_.imports.end(),
            [](const auto& item) {
                return item.second.module == "coreinit" &&
                       item.second.symbol == "OSExitThread";
            });
        if (found == image_.imports.end()) {
            throw std::logic_error("guest callback requires OSExitThread");
        }
        callback_return_address_ = found->first;
    }
    pending_callbacks_.push_back(
        {function, argument,
         external || current_ == nullptr ? 0 : current_->address});
}

void Machine::begin_callback(Thread& candidate) {
    const auto callback = pending_callbacks_.front();
    pending_callbacks_.pop_front();
    cafe_runtime_.prepare_audio_frame(callback.argument);
    if (NWII_CACHED_GETENV("NWIIU_CALLBACK_TRACE") != nullptr) {
        std::fprintf(stderr,
                     "CALLBACK begin function=%08X thread=%08X saved_pc=%08X "
                     "sp=%08X r3=%08X\n",
                     callback.function, candidate.address, candidate.cpu.pc,
                     candidate.cpu.gpr[1], candidate.cpu.gpr[3]);
    }
    callback_saved_context_ = candidate.cpu;
    active_callback_ = callback;
    callback_thread_address_ = candidate.address;
    // a callback borrows a guest thread at an arbitrary instruction,
    // possibly inside a function prologue (LR already stored in the caller
    // frame slot 4(r1), stwu not yet run). The callback prologue would
    // overwrite that slot, so the interrupted function later returned into the
    // exit stub (thread died, main hung waiting for it). Real hardware runs
    // callbacks on a separate context; give it a fresh frame below the
    // interrupted stack (gap), restored by return_from_callback.
    if (NWII_CACHED_GETENV("NWIIU_CALLBACK_SHARED_STACK") == nullptr) {
        const uint32_t sp = (candidate.cpu.gpr[1] - 0x400u) & ~0xFu;
        image_.memory.write32(sp, 0, candidate.cpu.pc);
        candidate.cpu.gpr[1] = sp;
    }
    candidate.cpu.pc = callback.function;
    candidate.cpu.lr = callback_return_address_;
    candidate.cpu.gpr[3] = callback.argument;
}

bool Machine::return_from_callback() {
    if (current_ == nullptr || !callback_saved_context_ ||
        current_->address != callback_thread_address_) {
        return false;
    }
    if (NWII_CACHED_GETENV("NWIIU_CALLBACK_TRACE") != nullptr) {
        std::fprintf(stderr,
                     "CALLBACK return thread=%08X callback_pc=%08X "
                     "restore_pc=%08X sp=%08X r3=%08X\n",
                     current_->address, current_->cpu.pc,
                     callback_saved_context_->pc,
                     callback_saved_context_->gpr[1],
                     callback_saved_context_->gpr[3]);
    }
    cafe_runtime_.capture_audio_frame(active_callback_->argument);
    const uint64_t instruction_count = current_->cpu.instruction_count;
    current_->cpu = std::move(*callback_saved_context_);
    current_->cpu.instruction_count = instruction_count;
    callback_saved_context_.reset();
    active_callback_.reset();
    callback_thread_address_ = 0;
    enqueue(*current_);
    return true;
}

HleAction Machine::invoke_guest_callback(
    CPUContext& caller, uint32_t function,
    std::span<const uint32_t> gpr_arguments,
    GuestCallbackContinuation continuation) {
    if (current_ == nullptr || &caller != &current_->cpu) {
        throw std::logic_error(
            "guest callback must be invoked from the current thread's HLE");
    }
    if (function == 0 || (function & 3u) != 0) {
        throw GuestFault("invalid guest callback address", function, 4,
                         caller.pc, MemoryAccess::execute);
    }
    if (gpr_arguments.size() > 8) {
        throw std::invalid_argument(
            "guest callback supports at most eight GPR arguments");
    }
    if (!continuation) {
        throw std::invalid_argument(
            "guest callback requires a return continuation");
    }
    if (!image_.imports.contains(function)) {
        image_.memory.validate(function, 4, caller.pc, MemoryAccess::execute);
    }
    const uint32_t caller_stack = caller.gpr[1];
    if (caller_stack < kGuestCallFrameSize) {
        throw GuestFault("guest callback stack underflow", caller_stack,
                         kGuestCallFrameSize, caller.pc,
                         MemoryAccess::write);
    }
    const uint32_t callback_stack =
        (caller_stack - kGuestCallFrameSize) & ~uint32_t{0xFu};
    const uint32_t callback_frame_size = caller_stack - callback_stack;
    image_.memory.validate_range(callback_stack, callback_frame_size,
                                 caller.pc, MemoryAccess::write);

    image_.memory.write32(callback_stack, caller_stack, caller.pc);
    current_->guest_call_frames.push_back(
        Thread::GuestCallFrame{caller, std::move(continuation)});
    caller.pc = function;
    caller.lr = kGuestCallReturnStub;
    caller.gpr[1] = callback_stack;
    caller.current_instruction.reset();
    for (size_t index = 0; index < gpr_arguments.size(); ++index) {
        caller.gpr[index + 3] = gpr_arguments[index];
    }
    return HleAction::guest_call;
}

HleAction Machine::return_from_guest_call(CPUContext& callback_result,
                                         GuestMemory& memory) {
    if (current_ == nullptr || current_->guest_call_frames.empty()) {
        throw GuestFault("unexpected guest-call return", callback_result.pc,
                         4, callback_result.pc, MemoryAccess::execute);
    }

    CPUContext result = callback_result;
    auto frame = std::move(current_->guest_call_frames.back());
    current_->guest_call_frames.pop_back();

    // The callback ran on the same guest thread and stack. Restore the HLE
    // caller's registers and PC, but retain execution progress and the CPU's
    // reservation state from the callback that just returned.
    callback_result = std::move(frame.caller);
    callback_result.instruction_count = result.instruction_count;
    callback_result.time_base_offset = result.time_base_offset;
    callback_result.pc_history = result.pc_history;
    callback_result.history_size = result.history_size;
    callback_result.history_cursor = result.history_cursor;
    callback_result.reservation_address = result.reservation_address;
    callback_result.reservation_value = result.reservation_value;
    callback_result.reservation_valid = result.reservation_valid;
    callback_result.running = result.running;
    callback_result.native_instruction_endpoint =
        result.native_instruction_endpoint;
    callback_result.native_executor = result.native_executor;
    callback_result.current_instruction.reset();
    return frame.continuation(callback_result, memory, result);
}


ExecutionStop Machine::scheduler_stop(StopCategory category, const char* reason,
                                      uint64_t instruction_count) const {
    ExecutionStop stop;
    stop.category = category;
    stop.reason = reason;
    stop.instruction_count = instruction_count;
    if (!threads_.empty()) {
        const auto& cpu = last_active_thread_ == 0
                              ? threads_.front().cpu
                              : thread(last_active_thread_).cpu;
        if (NWII_CACHED_GETENV("NWIIU_STOP_CONTEXT") != nullptr) {
            static uint64_t next_report = 250'000'000;
            if (cpu.instruction_count >= next_report) {
                uint32_t ready_threads = 0;
                uint32_t waiting_threads = 0;
                for (const auto& candidate : threads_) {
                    ready_threads += candidate.state == ThreadState::ready;
                    waiting_threads +=
                        candidate.state == ThreadState::waiting;
                }
                const uint32_t wait_object = cpu.gpr[31];
                uint32_t nested_object = 0;
                uint8_t wait_flag = 0xFF;
                uint8_t nested_wait_flag = 0xFF;
                try {
                    wait_flag = image_.memory.read8(wait_object + 0x77,
                                                    cpu.pc);
                    nested_object = image_.memory.read32(wait_object,
                                                         cpu.pc);
                    if (nested_object != 0) {
                        nested_wait_flag = image_.memory.read8(
                            nested_object + 0x77, cpu.pc);
                    }
                } catch (const GuestFault&) {
                }
                std::fprintf(stderr,
                             "GUEST_PROGRESS thread=%08X pc=%08X lr=%08X "
                             "r3=%08X r4=%08X r5=%08X r6=%08X r7=%08X "
                             "r8=%08X r9=%08X r10=%08X "
                             "priority=%d ready=%u waiting=%u "
                             "wait_object=%08X flag=%02X nested=%08X "
                             "nested_flag=%02X instructions=%llu\n",
                             last_active_thread_, cpu.pc, cpu.lr, cpu.gpr[3],
                             cpu.gpr[4], cpu.gpr[5], cpu.gpr[6], cpu.gpr[7],
                             cpu.gpr[8], cpu.gpr[9], cpu.gpr[10],
                             thread(last_active_thread_).priority,
                             ready_threads, waiting_threads, wait_object,
                             wait_flag, nested_object, nested_wait_flag,
                             static_cast<unsigned long long>(
                                 cpu.instruction_count));
                const auto& gpu = cafe_runtime_.gx2().state();
                std::fprintf(
                    stderr,
                    "GUEST_GPU draws=%llu swaps=%u flips=%u vsync=%llu\n",
                    static_cast<unsigned long long>(gpu.draw_count),
                    gpu.swap_count, gpu.flip_count,
                    static_cast<unsigned long long>(gpu.vsync_wait_count));
                const auto& color = gpu.color_buffers[0];
                const auto& attribute = gpu.attribute_buffers[0];
                std::fprintf(
                    stderr,
                    "GUEST_GPU_STATE color=%u/%08X+%08X attribute=%u/"
                    "%08X+%08X/%u shaders=%08X,%08X,%08X "
                    "draw=%u/%u/%u scan_copy=%llu/%u/%08X\n",
                    color.valid, color.args[0], color.args[1],
                    attribute.valid, attribute.address, attribute.size,
                    attribute.stride, gpu.vertex_shader_address,
                    gpu.pixel_shader_address, gpu.fetch_shader_address,
                    gpu.last_draw.valid, gpu.last_draw.mode,
                    gpu.last_draw.count,
                    static_cast<unsigned long long>(gpu.scan_copy_count),
                    gpu.last_scan_copy.valid, gpu.last_scan_copy.args[0]);
                for (const auto& candidate : threads_) {
                    const uint32_t event_address =
                        candidate.wait_object != 0
                            ? candidate.wait_object
                            : candidate.cpu.gpr[3];
                    uint32_t event_value = 0xFFFFFFFF;
                    uint32_t event_mode = 0xFFFFFFFF;
                    if (event_address != 0 &&
                        (candidate.wait_object != 0 ||
                         candidate.cpu.pc == 0xC00047C0)) {
                        try {
                            event_value = image_.memory.read32(
                                event_address + 0x0C, candidate.cpu.pc);
                            event_mode = image_.memory.read32(
                                event_address + 0x20, candidate.cpu.pc);
                        } catch (const GuestFault&) {
                        }
                    }
                    std::fprintf(
                        stderr,
                        "GUEST_THREAD address=%08X priority=%d state=%u "
                        "pc=%08X lr=%08X r3=%08X r29=%08X r30=%08X "
                        "r31=%08X entry=%08X wait=%08X "
                        "event=%08X value=%08X mode=%08X affinity=%02X\n",
                        candidate.address, candidate.priority,
                        static_cast<unsigned>(candidate.state),
                        candidate.cpu.pc, candidate.cpu.lr,
                        candidate.cpu.gpr[3], candidate.cpu.gpr[29],
                        candidate.cpu.gpr[30], candidate.cpu.gpr[31],
                        image_.memory.read32(
                            candidate.address + abi::kOsThreadEntryOffset,
                            candidate.cpu.pc),
                        candidate.wait_object,
                        event_address, event_value, event_mode,
                        candidate.affinity);
                    if (candidate.cpu.pc >= 0x025E1F04 &&
                        candidate.cpu.pc <= 0x025E2130) {
                        uint32_t queue_head = 0;
                        uint8_t queue_flag = 0xFF;
                        try {
                            queue_head = image_.memory.read32(
                                candidate.cpu.gpr[31], candidate.cpu.pc);
                            if (queue_head != 0) {
                                queue_flag = image_.memory.read8(
                                    queue_head + 0x77, candidate.cpu.pc);
                            }
                        } catch (const GuestFault&) {
                        }
                        std::fprintf(
                            stderr,
                            "GUEST_SPIN_QUEUE thread=%08X object=%08X "
                            "head=%08X flag=%02X\n",
                            candidate.address, candidate.cpu.gpr[31],
                            queue_head, queue_flag);
                    }
                    if (candidate.cpu.lr == 0x02379AC0) {
                        uint32_t condition_object = 0;
                        uint8_t condition_ready = 0xFF;
                        uint8_t condition_pending = 0xFF;
                        uint32_t phase_a = 0xFFFFFFFF;
                        uint32_t phase_b = 0xFFFFFFFF;
                        try {
                            condition_object = image_.memory.read32(
                                candidate.cpu.gpr[29], candidate.cpu.pc);
                            if (condition_object != 0) {
                                condition_ready = image_.memory.read8(
                                    condition_object, candidate.cpu.pc);
                                condition_pending = image_.memory.read8(
                                    condition_object + 1, candidate.cpu.pc);
                            }
                            phase_a = image_.memory.read32(
                                candidate.cpu.gpr[30] + 0x80,
                                candidate.cpu.pc);
                            phase_b = image_.memory.read32(
                                candidate.cpu.gpr[30] + 0x84,
                                candidate.cpu.pc);
                        } catch (const GuestFault&) {
                        }
                        std::fprintf(
                            stderr,
                            "GUEST_WAIT_CONTEXT thread=%08X obj=%08X "
                            "flags=%02X/%02X phase=%08X/%08X\n",
                            candidate.address, condition_object,
                            condition_ready, condition_pending, phase_a,
                            phase_b);
                        std::fprintf(stderr,
                                     "GUEST_WAIT_WORDS thread=%08X",
                                     candidate.address);
                        for (uint32_t offset = 0; offset < 0x80;
                             offset += 4) {
                            uint32_t word = 0xFFFFFFFF;
                            try {
                                word = image_.memory.read32(
                                    condition_object + offset,
                                    candidate.cpu.pc);
                            } catch (const GuestFault&) {
                            }
                            std::fprintf(stderr, " %08X", word);
                        }
                        std::fprintf(stderr, "\n");
                    }
                }
                next_report += 250'000'000;
            }
        }
        stop.pc = cpu.pc;
        stop.lr = cpu.lr;
        stop.history_size = cpu.history_size;
        const size_t oldest =
            (cpu.history_cursor + cpu.pc_history.size() - cpu.history_size) %
            cpu.pc_history.size();
        for (size_t index = 0; index < cpu.history_size; ++index) {
            stop.history[index] =
                cpu.pc_history[(oldest + index) % cpu.pc_history.size()];
        }
    }
    executor_.snapshot_trace(stop, last_active_thread_);
    return stop;
}

ExecutionStop Machine::run(uint64_t global_instruction_budget,
                           uint64_t quantum) {
    if (quantum == 0) {
        throw std::invalid_argument("scheduler quantum must be positive");
    }
    if (host_thread_count_ != 0) {
        return run_host_threads(global_instruction_budget, quantum);
    }
    if (!coop_guest_thread_ && cafe_runtime_.gx2().async_render()) {
        return run_coop_async(global_instruction_budget, quantum);
    }
    const GuestTimebaseScope clock_scope(display_clock_ ? &*display_clock_ : nullptr);
    const char* carry = NWII_CACHED_GETENV("NWIIU_CORE_BUDGET");
    const bool share_budget = carry && std::string_view(carry) == "1";
    CafeTurnBudget turns;
    const auto* backoff = NWII_CACHED_GETENV("NWIIU_FLIP_BACKOFF");
    FlipPoll poll(display_clock_ && (!backoff || std::string_view(backoff) != "0"));
    uint64_t executed = 0;
    const bool sync_trace = NWII_CACHED_GETENV("NWIIU_CS_SYNC_TRACE") != nullptr;
    constexpr std::array<uint32_t, 12> sync_watch_addresses{
        0x2C5A23C3u, 0x4DEA63E8u, 0x4DEA63E9u,
        0x4DEA6424u, 0x4DEA6448u, 0x4DEA6498u,
        0x1054CA5Cu, 0x1054CA80u, 0x1054CA84u, 0x1054CA88u,
        0x1054CA8Cu, 0x10130744u};
    constexpr std::array<uint8_t, 12> sync_watch_widths{
        1, 1, 1, 4, 4, 4, 4, 4, 4, 4, 4, 4};
    std::array<uint32_t, sync_watch_addresses.size()> previous_sync_values{};
    previous_sync_values.fill(std::numeric_limits<uint32_t>::max());
    if (global_instruction_budget == 0) {
        return scheduler_stop(StopCategory::instruction_budget,
                              "global instruction budget exhausted", 0);
    }

    std::optional<Mp10ImportBindings> import_bindings;
    if (const char* option = NWII_CACHED_GETENV("NWIIU_MP10_BINDINGS");
        option == nullptr || std::string_view(option) != "0") {
        import_bindings.emplace(executor_);
    }
    static const bool sig_dump_on = [] {
        if (NWII_CACHED_GETENV("NWIIU_DISPATCH_RING") != nullptr)
            std::signal(SIGUSR2, [](int) { g_dump_threads_req.store(true); });
        return true; }();
    (void)sig_dump_on;
    while (executed < global_instruction_budget) {
        if (g_dump_threads_req.exchange(false)) { std::cerr << "THREADDUMP\n"; dump_threads(std::cerr); std::cerr << std::dec; }
        wake_elapsed_sleepers();
        fire_due_alarms();
        current_ = select_ready();
        if (current_ == nullptr) {
            if (wake_earliest_sleeper()) {
                continue;
            }
            return scheduler_stop(StopCategory::deadlock,
                                  "Cafe scheduler deadlock", executed);
        }
        if (!pending_callbacks_.empty() && !callback_saved_context_) {
            const uint32_t owner = pending_callbacks_.front().owner_thread;
            const bool owner_blocked =
                owner == 0 || !has_thread(owner) ||
                (thread(owner).state != ThreadState::ready &&
                 thread(owner).state != ThreadState::running);
            if (owner_blocked) {
                const auto displaced_core = current_core_;
                if (auto* callback_thread = select_ready(owner)) {
                    if (share_budget && current_ != callback_thread &&
                        current_->affinity == (1u << displaced_core) &&
                        !pinned_threads_[displaced_core]) {
                        turns.displaced(displaced_core, current_->address);
                    }
                    current_ = callback_thread;
                    begin_callback(*current_);
                }
            }
        }
        // A callback may have selected a different thread since the first
        // lookup. Remove only the one that actually starts running.
        if (index_ready_) std::erase(ready_, current_);
        current_->state = ThreadState::running;
        coreinit_.set_thread_state(current_->address, abi::kThreadRunning);
        last_active_thread_ = current_->address;

        const uint64_t remaining = global_instruction_budget - executed;
        const auto core = current_core_;
        const bool eligible = share_budget && current_->affinity == (1u << core) &&
                           !pinned_threads_[core] && current_->address != callback_thread_address_;
        const uint64_t allowance = turns.allowance(
            core, current_->address, quantum, remaining, eligible);
        const uint64_t before = current_->cpu.instruction_count;
        slice_start_instruction_count_ = before;
        current_->cpu.time_base_offset = coreinit_.ticks() - before;
        const uint64_t endpoint =
            before > std::numeric_limits<uint64_t>::max() - allowance
                ? std::numeric_limits<uint64_t>::max()
                : before + allowance;
        poll.begin_slice(current_->address);
        auto slice = import_bindings
            ? import_bindings->run_slice(current_->cpu, endpoint, current_->address)
            : executor_.run_slice(current_->cpu, endpoint, current_->address);
        const uint64_t delta = current_->cpu.instruction_count - before;
        if (eligible && slice.category == SliceCategory::reschedule) {
            turns.rescheduled(core, current_->address, delta, quantum);
        }
        executed += delta;
        if (display_clock_ && display_clock_->started()) {
            const auto wall = display_clock_->target_ticks();
            if (wall > coreinit_.ticks()) coreinit_.advance_ticks(wall - coreinit_.ticks());
        } else {
            coreinit_.advance_ticks(delta);
        }

        if (sync_trace) {
            static uint32_t last_sync_method_sample =
                std::numeric_limits<uint32_t>::max();
            const uint32_t sync_vtable_entry =
                image_.memory.read32(0x10130744u, current_->cpu.pc);
            if (sync_vtable_entry != 0) {
                const uint32_t dispatch_object = image_.memory.read32(
                    sync_vtable_entry + 4, current_->cpu.pc);
                if (dispatch_object != 0) {
                    const uint32_t method = image_.memory.read32(
                        dispatch_object + 20, current_->cpu.pc);
                    if (method != 0 && method != last_sync_method_sample) {
                        std::fprintf(stderr,
                                     "CS_SYNC_METHOD_SAMPLE thread=%08X pc=%08X "
                                     "vtable=%08X dispatch=%08X "
                                     "method=%08X\n",
                                     current_->address, current_->cpu.pc,
                                     sync_vtable_entry, dispatch_object,
                                     method);
                        last_sync_method_sample = method;
                    }
                }
            }
            for (size_t index = 0; index < sync_watch_addresses.size();
                 ++index) {
                const uint32_t address = sync_watch_addresses[index];
                uint32_t value = 0;
                try {
                    value = sync_watch_widths[index] == 1
                                ? image_.memory.read8(address, current_->cpu.pc)
                                : image_.memory.read32(address,
                                                       current_->cpu.pc);
                } catch (const GuestFault&) {
                    continue;
                }
                if (value != previous_sync_values[index]) {
                    std::fprintf(stderr,
                                 "CS_SYNC_STATE thread=%08X pc=%08X "
                                 "address=%08X width=%u value=%08X\n",
                                 current_->address, current_->cpu.pc, address,
                                 sync_watch_widths[index], value);
                    previous_sync_values[index] = value;
                }
            }
        }

        if (slice.category == SliceCategory::terminal) {
            if (slice.terminal->category == StopCategory::guest_exit) {
                current_->state = ThreadState::moribund;
                coreinit_.set_thread_state(current_->address,
                                           abi::kThreadMoribund);
                wake_waiters(current_->address + abi::kOsThreadExitValueOffset);
            }
            current_ = nullptr;
            slice.terminal->instruction_count = executed;
            return *slice.terminal;
        }
        if (current_->state == ThreadState::running) {
            enqueue(*current_);
        }
        if (poll.record(current_->address, delta) && pending_callbacks_.empty() &&
            !callback_saved_context_ && display_clock_ && display_clock_->started()) {
            bool pending = false, ready = false;
            auto wake = std::numeric_limits<uint64_t>::max();
            for (const auto& t : threads_) {
                if (t.state == ThreadState::ready && !poll.sampled(t.address)) {
                    ready = true;
                    break;
                }
                if (t.state == ThreadState::waiting && t.sleeping) {
                    pending |= t.address == poll.presenter();
                    wake = std::min(wake, t.wake_tick);
                }
            }
            if (pending && !ready) {
                if (CafeCoreinit::alarm_fire_enabled()) {
                    if (auto alarm = coreinit_.next_alarm_tick())
                        wake = std::min(wake, *alarm);
                }
                const auto now = display_clock_->target_ticks();
                const auto end = FlipPoll::deadline(now, wake, abi::kTimerClockSpeed);
                if (end > now) {
                    display_clock_->idle_to(now, end);
                    const auto actual = display_clock_->target_ticks();
                    if (actual > coreinit_.ticks())
                        coreinit_.advance_ticks(actual - coreinit_.ticks());
                }
            }
        }
        // NWIIU_IDLE_SKIP=1 (default off). Guest worker threads that
        // poll a flag with OSYieldThread never block, so virtual time (one
        // tick per executed instruction) only advances by burning host CPU on
        // their spin loops while the game sleeps in GX2WaitForVsync / OSSleep.
        // When every runnable thread keeps ending tiny slices, nothing makes
        // progress: jump virtual time to the earliest sleeper instead.
        {
            static const bool idle_skip =
                NWII_CACHED_GETENV("NWIIU_IDLE_SKIP") != nullptr;
            if (idle_skip && !(display_clock_ && display_clock_->started())) {
                static uint32_t spin_streak = 0;
                if (slice.category == SliceCategory::reschedule && delta < 600) {
                    uint32_t live = 0;
                    for (const auto& t : threads_) {
                        if (t.state != ThreadState::waiting &&
                            t.state != ThreadState::moribund &&
                            t.state != ThreadState::retired) {
                            ++live;
                        }
                    }
                    if (++spin_streak >= 4 * (live == 0 ? 1 : live)) {
                        spin_streak = 0;
                        Thread* earliest = nullptr;
                        for (auto& t : threads_) {
                            if (t.state == ThreadState::waiting && t.sleeping &&
                                (earliest == nullptr ||
                                 t.wake_tick < earliest->wake_tick)) {
                                earliest = &t;
                            }
                        }
                        auto target = coreinit_.next_alarm_tick();
                        if (earliest != nullptr &&
                            (!target || earliest->wake_tick < *target)) {
                            target = earliest->wake_tick;
                        }
                        if (target && *target > coreinit_.ticks()) {
                            coreinit_.advance_ticks(*target - coreinit_.ticks());
                        }
                    }
                } else {
                    spin_streak = 0;
                }
            }
        }
        current_ = nullptr;
    }

    return scheduler_stop(StopCategory::instruction_budget,
                          "global instruction budget exhausted", executed);
}

uint32_t Machine::current_thread_address() const {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    return current_->address;
}

uint32_t Machine::current_core_id() const {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    return current_core_;
}

void Machine::pin_current_core() {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    if ((current_->pinned_core < 3 &&
         current_->pinned_core != current_core_) ||
        (pinned_threads_[current_core_] != 0 &&
         pinned_threads_[current_core_] != current_->address)) {
        throw std::logic_error("Cafe core already pinned");
    }
    current_->pinned_core = static_cast<uint8_t>(current_core_);
    pinned_threads_[current_core_] = current_->address;
}

void Machine::unpin_current_core() {
    if (current_ == nullptr || current_->pinned_core != current_core_ ||
        pinned_threads_[current_core_] != current_->address) {
        throw std::logic_error("Cafe thread is not pinned to this core");
    }
    pinned_threads_[current_core_] = 0;
    current_->pinned_core = 0xFF;
}

int32_t Machine::current_thread_priority() const {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    return current_->priority;
}

void Machine::start_display_clock() {
    if (display_clock_ && !display_clock_->started()) {
        display_epoch_ = current_time_ticks();
        display_clock_->start(display_epoch_);
    }
}

void Machine::wait_for_vblank() {
    if (!display_clock_ || !display_clock_->started()) {
        sleep_current(abi::kTimerClockSpeed / 60);
        return;
    }
    // All waiters share the same grid, independent of presentation speed.
    const uint64_t now = current_time_ticks();
    const uint64_t deadline = display_epoch_ +
        next_vblank_tick(now - display_epoch_, abi::kTimerClockSpeed, 60);
    sleep_current_until(deadline);
}

uint64_t Machine::current_time_ticks() const {
    if (display_clock_ && display_clock_->started()) return display_clock_->target_ticks();
    if (current_ == nullptr) {
        return coreinit_.ticks();
    }
    return coreinit_.ticks() +
           (current_->cpu.instruction_count -
            slice_start_instruction_count_);
}

void Machine::block_current(uint32_t wait_object) {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    block_thread(current_->address, wait_object);
}

void Machine::sleep_current_on(uint32_t wait_object, uint64_t delta_ticks) {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    current_->state = ThreadState::waiting;
    current_->wait_object = wait_object;
    if (index_ready_) waiter_slot(wait_object) = true;
    current_->sleeping = true;
    const uint64_t now = current_time_ticks();
    current_->wake_tick =
        delta_ticks > std::numeric_limits<uint64_t>::max() - now
            ? std::numeric_limits<uint64_t>::max()
            : now + delta_ticks;
    track_sleep(current_->wake_tick);
    coreinit_.set_thread_state(current_->address, abi::kThreadWaiting);
}

bool Machine::is_waiting_on(uint32_t thread_address,
                            uint32_t wait_object) const {
    const auto found = live_threads_.find(thread_address);
    return found != live_threads_.end() &&
           found->second->state == ThreadState::waiting &&
           found->second->wait_object == wait_object;
}

void Machine::exit_current(int32_t value) {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    image_.memory.write32(
        current_->address + abi::kOsThreadExitValueOffset,
        static_cast<uint32_t>(value), current_->cpu.pc);
    if (NWII_CACHED_GETENV("NWIIU_THREAD_TRACE") != nullptr)
        std::fprintf(stderr, "THREAD-EXIT addr=%08X entry=%08X lr=%08X val=%d\n", current_->address,
                     image_.memory.read32(current_->address + abi::kOsThreadEntryOffset, current_->cpu.pc),
                     current_->cpu.lr, value);
    if (const char* tt = NWII_CACHED_GETENV("NWIIU_THREAD_TRACE"); tt != nullptr && tt[0] == 50)
        nwii_ring_dump_req.store(true);
    current_->state = ThreadState::moribund;
    coreinit_.set_thread_state(current_->address, abi::kThreadMoribund);
    wake_waiters(current_->address + abi::kOsThreadExitValueOffset);
}

void Machine::block_thread(uint32_t thread_address, uint32_t wait_object) {
    auto& blocked = thread(thread_address);
    if (blocked.state == ThreadState::moribund) {
        throw std::invalid_argument("cannot block moribund Cafe thread");
    }
    if (index_ready_ && blocked.state == ThreadState::ready) {
        std::erase(ready_, &blocked);
    }
    blocked.state = ThreadState::waiting;
    blocked.wait_object = wait_object;
    if (index_ready_) waiter_slot(wait_object) = true;
    coreinit_.set_thread_state(blocked.address, abi::kThreadWaiting);
}

void Machine::wake_thread(uint32_t thread_address) {
    auto& woken = thread(thread_address);
    if (woken.state != ThreadState::waiting) {
        throw std::invalid_argument("Cafe thread is not waiting");
    }
    const bool can_run_on_another_core =
        current_ != nullptr &&
        (woken.affinity &
         static_cast<uint8_t>(7u & ~(1u << current_core_id()))) != 0;
    enqueue(woken);
    if (can_run_on_another_core && cross_core_wake_ == 0) {
        cross_core_wake_ = thread_address;
    }
}

void Machine::wake_waiters(uint32_t wait_object) {
    // Always check object zero, which includes plain timed sleeps.
    const bool indexed = index_ready_ && wait_object != 0;
    const bool skip = indexed && !waiter_slot(wait_object);
    if (skip && !verify_index_) return;

    bool collision = false;
    for (auto& candidate : threads_) {
        if (candidate.state != ThreadState::waiting) continue;
        if (candidate.wait_object == wait_object) {
            if (skip) throw std::logic_error("Cafe index missed a waiter");
            enqueue(candidate);
        } else if (indexed && &waiter_slot(candidate.wait_object) == &waiter_slot(wait_object)) {
            collision = true;
        }
    }
    if (indexed) waiter_slot(wait_object) = collision;
}

void Machine::sleep_current(uint64_t delta_ticks) {
    sleep_current_until(current_time_ticks() + delta_ticks);
}

void Machine::sleep_current_until(uint64_t deadline) {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    current_->state = ThreadState::waiting;
    current_->wait_object = 0;
    current_->sleeping = true;
    current_->wake_tick = deadline;
    track_sleep(current_->wake_tick);
    coreinit_.set_thread_state(current_->address, abi::kThreadWaiting);
}

void Machine::fire_due_alarms() {
    if (!CafeCoreinit::alarm_fire_enabled() || coreinit_.armed_alarm_count() == 0) {
        return;
    }
    for (const auto& due : coreinit_.take_due_alarms(coreinit_.ticks())) {
        queue_callback(due.callback, due.alarm, true);
    }
}

void Machine::track_sleep(uint64_t tick) {
    if (index_ready_ && (!next_wake_ || tick < *next_wake_)) {
        next_wake_ = tick;
    }
}

void Machine::wake_elapsed_sleepers() {
    const uint64_t now = coreinit_.ticks();
    const bool skip = index_ready_ && (!next_wake_ || now < *next_wake_);
    if (skip && !verify_index_) return;
    if (index_ready_) next_wake_.reset();
    for (auto& candidate : threads_) {
        if (candidate.state != ThreadState::waiting || !candidate.sleeping) continue;
        if (candidate.wake_tick <= now) {
            if (skip) throw std::logic_error("Cafe wake deadline missed a sleeper");
            enqueue(candidate);
        } else {
            track_sleep(candidate.wake_tick);
        }
    }
}

bool Machine::wake_earliest_sleeper() {
    Thread* earliest = nullptr;
    for (auto& candidate : threads_) {
        if (candidate.state == ThreadState::waiting && candidate.sleeping &&
            (earliest == nullptr ||
             candidate.wake_tick < earliest->wake_tick)) {
            earliest = &candidate;
        }
    }
    if (earliest == nullptr) {
        return false;
    }
    if (display_clock_ && display_clock_->started()) {
        uint64_t deadline = earliest->wake_tick;
        if (CafeCoreinit::alarm_fire_enabled()) {
            if (const auto alarm = coreinit_.next_alarm_tick()) {
                deadline = std::min(deadline, *alarm);
            }
        }
        display_clock_->idle_to(coreinit_.ticks(), deadline);
        const auto now = display_clock_->target_ticks();
        if (now > coreinit_.ticks()) coreinit_.advance_ticks(now - coreinit_.ticks());
        return true; // Recheck all sleepers and alarms after the host wait.
    }
    if (earliest->wake_tick > coreinit_.ticks()) {
        coreinit_.advance_ticks(earliest->wake_tick - coreinit_.ticks());
    }
    enqueue(*earliest);
    return true;
}
} // namespace nwii::runtime
