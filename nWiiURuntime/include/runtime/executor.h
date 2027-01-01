#pragma once
#include "runtime/hot_imports.h"

#include "runtime/ppc_semantics.h"  // RelocSite (nxleafblk --reloc-static)
#include "runtime/execution_image.h"
#include "runtime/block_chain.h"
#include "runtime/shard_abi.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace nwii::runtime {
enum class StopCategory {
    input_error,
    guest_fault,
    missing_hle,
    instruction_budget,
    guest_exit,
    deadlock,
};

inline constexpr size_t kHleTraceCapacity = 32;

struct HleCallTrace {
    uint32_t address{};
    uint32_t thread_id{};
    std::string_view module;
    std::string_view symbol;
    bool returned{};
};

struct ExecutionStop {
    StopCategory category{};
    std::string reason;
    uint32_t pc{};
    uint32_t lr{};
    uint64_t instruction_count{};
    std::array<uint32_t, 32> history{};
    size_t history_size{};
    uint32_t fault_address{};
    uint32_t fault_width{};
    MemoryAccess fault_access{};
    std::optional<uint32_t> raw_instruction;
    std::string module;
    std::string symbol;
    std::array<uint32_t, 8> argument_gprs{};
    uint32_t active_thread{};
    std::array<HleCallTrace, kHleTraceCapacity> hle_calls{};
    size_t hle_call_count{};
    bool hle_trace_truncated{};
};

// resume (nxslice, slice_inline.h): the handler replaced the context (cpu.pc is where the thread goes on) and the
// scheduler decided the thread keeps its core: continue at cpu.pc in the same slice, no slice end.
enum class HleAction { return_to_lr, reschedule, exit, resume };
enum class SliceCategory { quantum, reschedule, terminal };

struct ExecutionSlice {
    SliceCategory category{};
    std::optional<ExecutionStop> terminal;
};

// NativeThunk and PinnedBlock: runtime/shard_abi.h (buildsplit; generated shards include that header, not this one).

// Host-thread mode (NWIIU_HOST_THREADS): every HLE call runs inside this gate
// so Cafe OS state (scheduler, sync objects, heaps, FS, GX2) is only touched
// by one host thread at a time while recompiled guest code runs in parallel.
class HleGate {
public:
    virtual ~HleGate() = default;
    virtual void enter() = 0;
    virtual void leave() = 0;
};
using HleHandler = std::function<HleAction(CPUContext&, GuestMemory&)>;
struct ImportTls;  // nximport: executor.cpp, the per-host-thread import state

class Executor {
public:
    explicit Executor(ExecutionImage& image);
    // `block`, when given, is the recompiled block function itself (no shard
    // dispatcher around it); NWIIU_NATIVE_CHAIN=2 enters it directly.
    void register_native(uint32_t address, uint64_t instruction_count,
                         NativeThunk thunk, NativeThunk block = nullptr);
    // pinregs: blocks generated with --pinned-args also hand over their
    // pinned-convention body. With NWIIU_PINNED_ENTRY=1 (default off) the
    // direct-entry paths (NWIIU_NATIVE_CHAIN=2) call it from the dispatch loop
    // instead of going through `block` (the standard entry, which pays
    // pin::enter's register saves on every dispatch). Same decisions, same
    // state at every return; without the word nothing changes.
    template<class Pinned>
    void register_native(uint32_t address, uint64_t instruction_count,
                         NativeThunk thunk, NativeThunk block, Pinned* pinned) {
        register_native_pinned(address, instruction_count, thunk, block,
                               reinterpret_cast<PinnedBlock>(pinned));
    }
    void register_native_pinned(uint32_t address, uint64_t instruction_count,
                                NativeThunk thunk, NativeThunk block,
                                PinnedBlock pinned);
    bool pinned_entry() const { return pinned_entry_; }
    void set_pinned_entry(bool enabled) { pinned_entry_ = enabled; }  // tests, before registration
    void register_patch(uint32_t address, NativeThunk thunk);
    // A native block starts at this (aligned) address.
    bool has_native(uint32_t address) const;
    bool is_patched(uint32_t address) const {
        return patched_addresses_.contains(address);
    }
    // Generated dispatchers chain blocks through a switch without returning
    // to the executor, so a patch is only honoured where the generator emitted
    // an is_patched test: at the start of each block whose address the profile
    // could hook ([hle_hooks], see native_hook_addresses). A generated module
    // declares that set here. From then on (and for patches registered
    // earlier) a patch outside the set is refused with std::runtime_error,
    // because recompiled code would run straight through it. Without a
    // declaration (hand-written dispatchers, tests, older modules that tested
    // every transition) any address is accepted.
    void declare_patch_coverage(std::span<const uint32_t> addresses);
    // nxleafblk --reloc-static: the generated registry hands over every
    // relocated branch site; g_reloc_static_ok is set when each word in this
    // image decodes to the baked target (relocated_branch_target), else the
    // blocks keep reading their words. Returns the result.
    bool arm_static_relocations(std::span<const RelocSite> sites);
    uint64_t native_dispatch_count() const {
        return native_dispatch_count_.load(std::memory_order_relaxed);
    }
    uint64_t native_fallback_count() const {
        return native_fallback_count_.load(std::memory_order_relaxed);
    }
    void set_hle_gate(HleGate* gate) { hle_gate_ = gate; }
    // NWIIU_NATIVE_CHAIN (cschain, default 0): after a native dispatch returns,
    // 1 = re-dispatch the next recompiled pc in a lean loop (same tests as the
    // full run_slice iteration, without its diagnostic preamble);
    // 2 = as 1, and enter the registered block function directly instead of
    // its shard dispatcher. Any per-dispatch diagnostic env keeps 0.
    int native_chain() const { return native_chain_; }
    void set_native_chain(int mode) { native_chain_ = mode; }  // tests
    // nxperf (setter only, NO env word: NWIIU_SLICE_SLACK=64 livelocked the Yoshi title in Ryujinx at start-up, not
    // root-caused; machine.cpp's budget bookkeeping (remaining = budget - executed) assumes exact slices). Default 0: a native block that is larger than the instructions
    // left in the slice still runs natively when it overshoots the slice end by at most n instructions, instead of
    // being interpreted one instruction at a time. The slice (and cpu.instruction_count) then ends up to n
    // instructions late; thread interleaving changes, so it is a per-profile switch, off for reference runs.
    void set_slice_slack(uint32_t instructions) { slice_slack_ = instructions; }
    // nxguest NWIIU_INDIRECT_CHAIN=1 (default off; forced off by any
    // per-dispatch diagnostic): publish the native table in cpu.chain_pages so
    // blocks generated with --indirect-chain tail-call bclr/bcctr targets
    // (block_chain.h indirect_target). Effective only with NWIIU_NATIVE_CHAIN=2.
    void set_indirect_chain(bool enabled) { indirect_chain_ = enabled; }
    bool indirect_chain() const { return indirect_chain_; }
    // nxguest NWIIU_EXIT_CAUSES=1: why the lean loop was re-entered or left,
    // per process (the bench prints them per window). Counting is off unless
    // enabled (one predictable branch per dispatch).
    struct ExitCauses {
        uint64_t ret{};        // re-dispatch at cpu.lr: a bclr (blr) return
        uint64_t ctr{};        // re-dispatch at cpu.ctr: a bcctr
        uint64_t after_import{};  // re-dispatch right after a lean import call
        uint64_t other{};      // any other unchained edge (non-target, guard)
        uint64_t imports{};    // import calls handled in the lean loop
        uint64_t end_budget{}; // loop left: slice end or block does not fit
        uint64_t end_other{};  // loop left: no native block, unaligned, bypass, pending import
        uint64_t bails{};      // nxguest --bail-miss: instructions handed to the interpreter
        uint64_t bail_class[5]{};  // GuestMemory::miss_class of the bailed access
        uint32_t bail_page{};      // most frequent bailed page in the window (sampled 1/16)
        uint64_t direct_imports{};  // nximport --direct-imports: imports run in place from a block
        uint64_t direct_misses{};   // pin::import_entry entered, import left to the executor
        uint64_t stale_entries{};   // nxctxkeep: lean-loop arrivals with chaining off by a passed endpoint
    };
    static void set_exit_causes(bool enabled);
    static ExitCauses exit_causes();
    static bool exit_causes_on();      // nximport: pin::import_entry's miss count
    static void note_direct_miss();
    void register_hle(uint32_t address, HleHandler handler);
    // macyoshi-swhdcpu: the loaded image (import slots, memory) for the SWHD tier's start checks.
    const ExecutionImage& image() const { return image_; }
    bool has_hle(uint32_t address) const { return hle_handlers_.contains(address); }
    // pmstall NWIIU_HOT_IMPORT (hot_imports.h): a gate-free fast handler tried before the registered handler on
    // the lean import path; it completes the call (true) or declines without side effects (false).
    void register_fast_hle(uint32_t address, FastHleBinding binding);
    const std::map<uint32_t, FastHleBinding>& fast_hle_handlers() const { return fast_hle_; }
    void set_trace_enabled(bool enabled) { trace_enabled_ = enabled; }
    void snapshot_trace(ExecutionStop& stop, uint32_t active_thread) const;
    void step(CPUContext& cpu);
    ExecutionStop run(CPUContext& cpu, uint64_t max_instructions);
    ExecutionSlice run_slice(CPUContext& cpu,
                             uint64_t absolute_instruction_endpoint);
    ExecutionSlice run_slice(CPUContext& cpu,
                             uint64_t absolute_instruction_endpoint,
                             uint32_t active_thread);
    // nximport --direct-imports (runtime/direct_import.h): run the import at
    // cpu.pc from inside a chain, as the lean loop would. Called by
    // pin::import_entry with the context flushed and the slice not exhausted.
    // True = handled and returned through lr (cpu.pc == cpu.lr), go on in
    // place; false = left to the executor (cpu.import_pending says why, 0 =
    // nothing was done).
    bool direct_import(CPUContext& cpu);
    // macyoshi-swhdcpu (runtime/swhd_cpu.h): the import at cpu.pc as the lean loop / run_slice's import arm run it
    // (lean path first when NWIIU_LEAN_IMPORT is on, then the gated handler). 0 = no import or no handler at cpu.pc
    // (nothing done); 1 = returned (cpu.pc = lr, or where a `resume` handler put it); 2 = reschedule (cpu.pc as the
    // handler left it); 3 = terminal (`stop` set: guest exit or a guest fault in the handler).
    int swhd_call_import(CPUContext& cpu, uint32_t active_thread, std::optional<ExecutionStop>& stop);
    // macyoshi-swhdcpu: the interpreter's single step with run_slice's fault handling (3 + stop on a fault).
    // budget: guest instructions the normal path may run (block boundaries; it stops earlier at a stop address).
    // A reschedule that stopped at a swhd_add_stops address counts as 1 (ran).
    int swhd_step(CPUContext& cpu, std::optional<ExecutionStop>& stop, uint32_t budget = 1);
    // macyoshi-swhdcpu: addresses where the normal path stops and hands back (the SWHD tier's return sentinels):
    // a page mapped there (execute) and an import whose handler reschedules with the pc left in place. Call once,
    // before the tier runs (the import map is not guarded).
    void swhd_add_stops(uint32_t base, uint32_t count, uint32_t stride);
    bool swhd_is_stop(uint32_t pc) const { return swhd_stops_.contains(pc); }

private:
    bool lean_import_one(CPUContext& cpu, bool leaf_imports, bool mem_ungated, bool mutex_thin, ImportTls& tls);
    ExecutionStop with_faulting_word(ExecutionStop stop) const;
    [[noreturn]] void unsupported(uint32_t pc, const char* reason);
    // nxguest: one layout with the generated code's view (block_chain.h).
    using RegisteredNative = ChainSlot;
    static_assert(std::is_same_v<NativeThunk, ChainThunk>);
    void lean_dispatch(CPUContext& cpu, uint64_t endpoint,
                       uint64_t& dispatches);
    using NativePage = std::array<RegisteredNative, 0x4000>;
    size_t trace_enter(uint32_t address, uint32_t thread_id,
                       const ImportTarget& import);
    void lookup_import_cached(uint32_t pc, const ImportTarget*& import,
                              const HleHandler*& handler) const;

    ExecutionImage& image_;
    std::vector<std::unique_ptr<NativePage>> native_pages_;
    // nxguest: raw page pointers (same pages) for cpu.chain_pages.
    std::vector<const ChainSlot*> chain_directory_;
    std::map<uint32_t, RegisteredNative> unaligned_native_thunks_;
    std::set<uint32_t> patched_addresses_;
    std::optional<std::set<uint32_t>> patch_coverage_;
    std::atomic<uint64_t> native_dispatch_count_{};
    std::atomic<uint64_t> native_fallback_count_{};
    HleGate* hle_gate_{};
    // gx2lean import cache owner tag: unique per executor for the process
    // lifetime (an address can be reused by a later executor).
    uint64_t import_cache_id_{next_import_cache_id()};
    static uint64_t next_import_cache_id() {
        static std::atomic<uint64_t> next{1};
        return next.fetch_add(1, std::memory_order_relaxed);
    }
    std::map<uint32_t, HleHandler> hle_handlers_;
    std::set<uint32_t> swhd_stops_;  // macyoshi-swhdcpu swhd_add_stops
    std::array<HleCallTrace, kHleTraceCapacity> hle_trace_{};
    size_t hle_trace_size_{};
    size_t hle_trace_cursor_{};
    bool hle_trace_truncated_{};
    bool trace_enabled_{};
    int native_chain_{};
    uint32_t slice_slack_{};
    bool indirect_chain_{};
    // macyoshi-recompimpl NWIIU_PATCH_COVER_CHAIN=1: keep the --fast-guard chain bound while every published code
    // patch lies in the export's declared cover (runtime/code_patch_cover.h). Default off.
    bool cover_chain_{};
    // pinregs NWIIU_PINNED_ENTRY: RegisteredNative::block holds the pinned
    // body (bit-cast) for every block registered with one. A build is either
    // all pinned or all plain, so one flag describes every `block`.
    bool pinned_entry_{};
    bool pinned_blocks_{};
    bool plain_blocks_{};
    // Last member: shard objects built against the previous header keep every other offset (runtime-only relinks).
    std::map<uint32_t, FastHleBinding> fast_hle_;
};
} // namespace nwii::runtime
