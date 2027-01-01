#include "runtime/slice_inline.h"
#include "runtime/executor.h"
#include "runtime/swhd_cpu.h"  // macyoshi-swhdcpu
#include "runtime/code_patch_cover.h"
#include "runtime/fault_table.h"
#include "runtime/native_lookup.h"
#include "runtime/ax_ungated.h"
#include "runtime/import_cache.h"
#include "runtime/import_slots.h"
#include "runtime/mp_ungated.h"  // yoshigate NWIIU_NX_MP_UNGATED
#include "runtime/feat_registry.h"
#include "runtime/gx2_gate.h"
#include "runtime/exit_fast.h"
#include "runtime/exec_profile.h"
#include "runtime/exec_counters.h"
#include "runtime/guest_cores.h"
#include "runtime/fallback_profile.h"
#include "runtime/heap_oplog.h"
#include "runtime/block_chain.h"
#include "runtime/env_cache.h"
#include "runtime/gx2_lean.h"
#include "runtime/frame_cost.h"
#include "runtime/host_pc_sample.h"
#include "runtime/spike_sample.h"
#include "runtime/hle_time_profile.h"
#include "runtime/lean_import.h"
#include "runtime/leaf_imports.h"
#include "runtime/slice_probe.h"
#include "runtime/gate_cost.h"
#include "runtime/startup_trace.h"
#include "runtime/patch_bypass.h"
#include "runtime/pc_log.h"
#include "runtime/fallback_log.h"
#include "runtime/direct_import.h"

#include "nwiiu/analyzer/ppc_instruction.h"
#include "runtime/interp_chain.h"
#include "runtime/ppc_semantics.h"
#include "runtime/pinned_args.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <csignal>
#include <exception>
#include <type_traits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <unordered_map>

namespace nwii::runtime {
// nxleafblk --so-static (runtime/ppc_semantics.h).
bool g_so_static = false;
void so_static_violation(uint32_t pc) {
    std::fprintf(stderr,
                 "nwiiu: --so-static violated: XER[SO] set at pc %08X (an OE form ran); the recompiled "
                 "code assumes SO == 0. Regenerate without --so-static.\n",
                 pc);
    std::fflush(stderr);
    std::abort();
}

namespace {
// code_patch_cover.h: publish_chain_bound zeroed the bound only because a patch exists (gate on, executor set),
// and every published patch is declared: chained code cannot reach one.
inline bool cover_chain_bound_ok() {
    return g_patch_any && g_chain_gate.enabled && cpcover::declared() && !cpcover::uncovered();
}
// asa (Mono checked arithmetic): XO-form OE variants run as their base form after XER[OV]
// (and sticky SO) is set from the operands, so a record form copies the new SO into CR0.
// Returns the base extended opcode, or `xo` unchanged for forms handled elsewhere
// (addze/addme/subfze/subfme/divw carry their own OE argument).
uint32_t apply_overflow_enable(CPUContext& cpu, const nwiiu::analyzer::PpcInstruction& instruction, uint32_t xo) {
    if ((xo & 0x200) == 0) return xo;
    const uint32_t base = xo & 0x1FF;
    const uint32_t a = cpu.gpr[instruction.ra()];
    const uint32_t b = cpu.gpr[instruction.rb()];
    const uint32_t ca = (cpu.xer & ppc::kXerCa) != 0 ? 1u : 0u;
    const auto sum_ov = [](uint32_t x, uint32_t y, uint32_t carry) {
        const int64_t r = int64_t{static_cast<int32_t>(x)} + static_cast<int32_t>(y) + carry;
        return r < INT32_MIN || r > INT32_MAX;
    };
    bool ov = false;
    switch (base) {
    case 266: case 10: ov = sum_ov(a, b, 0); break;             // addo, addco
    case 138: ov = sum_ov(a, b, ca); break;                     // addeo
    case 40: case 8: ov = sum_ov(~a, b, 1); break;              // subfo, subfco: b + ~a + 1
    case 136: ov = sum_ov(~a, b, ca); break;                    // subfeo
    case 104: ov = a == 0x80000000u; break;                     // nego
    case 235: {                                                 // mullwo
        const int64_t p = int64_t{static_cast<int32_t>(a)} * static_cast<int32_t>(b);
        ov = p < INT32_MIN || p > INT32_MAX;
        break;
    }
    case 459: ov = b == 0; break;                               // divwuo
    default: return xo;
    }
    ppc::set_ov(cpu, ov);
    return base;
}

inline bool native_patch_overlap(uint32_t pc, uint32_t count) {
    return g_patch_any && range_has_patch(pc, count);
}
} // namespace
std::atomic<bool> nwii_ring_dump_req{false};

namespace {
struct PatchBypass {
    const CPUContext* cpu = nullptr;
    uint32_t pc = 0;
};
} // namespace
// nximport: the executor's per-host-thread state used on every import, in one
// block (one TLS address per function; NWIIU_NX_TLS_CACHE=1 publishes it in
// cpu.import_tls once per slice, runtime/direct_import.h).
struct ImportTls {
    // gx2lean import cache: shared by lookup_import_cached and the lean import
    // path (which also reads the binding's leaf class).
    ImportCache<1024, 2> cache;
    uint64_t lean_calls = 0;    // imports handled inside lean_dispatch / direct_import
    uint64_t leaf_calls = 0;    // nximport NWIIU_LEAF_IMPORT: of them without the gate
    uint64_t direct_calls = 0;  // nximport --direct-imports: of them run in place from a block
    uint64_t mem_ungated_calls = 0;  // nxmemfree
    uint64_t mutex_thin_calls = 0;   // nxmutex
    // An import handled inside lean_dispatch that must end the slice leaves its
    // action here for run_slice (1 = guest exit, 2 = reschedule); cpu.pc is still
    // the import address, as after the full iteration's early returns.
    uint8_t pending = 0;
    PatchBypass bypass;  // request_patch_bypass (patch_bypass.h)
    // Set by run_slice when it arms the direct path on this thread: the lean
    // loop's leaf_imports / mem_ungated / mutex_thin decisions and this
    // thread's exit counters.
    bool direct_leaf = false;
    bool direct_mem = false;
    bool direct_mutex = false;
    execcount::Local* exits = nullptr;
    // nximports NWIIU_NX_IMPORT_SLOTS (import_slots.h): this thread's current table and its counts.
    const importslots::Table* slots = nullptr;
    uint64_t slot_hits = 0;
    uint64_t slot_verified = 0;
};
namespace {
// Trivially destructible on purpose: a thread_local with a destructor (or a
// dynamic initialiser) is reached through a TLS wrapper with a guard test.
thread_local ImportTls t_import_tls;
// Set by swhd_step only (this host thread, this call): run_slice ends the slice when a block after the first starts
// at a module function entry, so multi-block normal-path steps hand calls back to the SWHD module.
thread_local bool (*t_swhd_entry_stop)(uint32_t) = nullptr;
static_assert(std::is_trivially_destructible_v<ImportTls>);
// A direct import's handler threw (cpu.import_pending 3); rare path only.
thread_local std::exception_ptr t_direct_error;
// NWIIU_NX_TLS_CACHE: the block published for this slice, else this thread's.
inline ImportTls& import_tls(const CPUContext& cpu) {
    return cpu.import_tls != nullptr ? *static_cast<ImportTls*>(cpu.import_tls) : t_import_tls;
}
std::atomic<int> g_direct_import_override{-1};
std::atomic<int> g_tls_cache_override{-1};
bool env_word_on(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0' && !(value[0] == '0' && value[1] == '\0');
}
} // namespace

bool g_direct_imports = false;

bool direct_imports_enabled() {
    const int forced = g_direct_import_override.load(std::memory_order_relaxed);
    if (forced >= 0) return forced != 0;
    if (!g_direct_imports) return false;
    static const bool killed = [] {
        const char* value = std::getenv("NWIIU_NX_DIRECT_IMPORT");
        return value != nullptr && value[0] == '0' && value[1] == '\0';
    }();
    return !killed;
}
void set_direct_import_override(int mode) { g_direct_import_override.store(mode, std::memory_order_relaxed); }
bool tls_cache_enabled() {
    const int forced = g_tls_cache_override.load(std::memory_order_relaxed);
    if (forced >= 0) return forced != 0;
    static const bool on = env_word_on("NWIIU_NX_TLS_CACHE");
    return on;
}
void set_tls_cache_override(int mode) { g_tls_cache_override.store(mode, std::memory_order_relaxed); }

namespace {
// pm19 NWIIU_LEAN_IMPORT. -1 = follow the environment.
std::atomic<int> g_lean_import_override{-1};
// Every per-dispatch diagnostic the full run_slice iteration honours before an
// import call keeps the full path (the lean path does none of them).
bool lean_import_diag_clear() {
    static const bool env_clear = [] {
        for (const char* name :
             {"NWIIU_DISPATCH_RING", "NWIIU_WATCH_RANGE", "NWIIU_OPEN_TRACE",
              "NWIIU_OPEN_PROFILE", "NWIIU_IMPORT_TRACE", "NWIIU_STOP_CONTEXT"}) {
            if (std::getenv(name) != nullptr) return false;
        }
        return true;
    }();
    return env_clear && !framecost::hle_census_on() &&
           !framecost::guest_census_on() && !hle_time_profile::enabled();
}
using nwiiu::analyzer::PpcInstruction;

struct HleTimingTotals {
    struct Entry { std::string name; uint64_t calls{}, wait{}, wall{}, held{}, maximum{}; };
    std::map<uint32_t, Entry> entries;
    uint64_t started{hle_time_profile::now()}, report{started};
    uint32_t reports{};
    void add(uint32_t pc, uint32_t thread, const ImportTarget& import,
             uint64_t wait, uint64_t wall, uint64_t held) {
        const uint64_t current = hle_time_profile::now();
        static const uint64_t delay = [] {
            const char* text = NWII_CACHED_GETENV("NWIIU_HLE_TIME_START_MS");
            return text ? std::strtoull(text, nullptr, 10) * 1000000ull : 0ull;
        }();
        if (current - started < delay || reports >= 32) { report = current; return; }
        auto& entry = entries[pc];
        if (entry.name.empty()) entry.name = import.module + "::" + import.symbol;
        ++entry.calls; entry.wait += wait; entry.wall += wall; entry.held += held;
        entry.maximum = std::max(entry.maximum, held);
        if (current - report < 2000000000ull) return;
        std::vector<std::pair<uint64_t, uint32_t>> sorted;
        for (const auto& [address, e] : entries) sorted.emplace_back(e.held, address);
        std::sort(sorted.begin(), sorted.end(), std::greater<>{});
        for (size_t i = 0; i < std::min<size_t>(12, sorted.size()); ++i) {
            const auto address = sorted[i].second;
            const auto& e = entries[address];
            std::fprintf(stderr, "HLE-TIME thread=%08X pc=%08X name=%s window_ms=%.1f calls=%llu wait_ms=%.3f wall_ms=%.3f held_ms=%.3f max_held_ms=%.3f\n",
                thread, address, e.name.c_str(), (current-report)/1e6,
                static_cast<unsigned long long>(e.calls), e.wait/1e6,
                e.wall/1e6, e.held/1e6, e.maximum/1e6);
        }
        entries.clear(); report = current; ++reports;
    }
};

ExecutionStop make_stop(StopCategory category, const char* reason,
                        const CPUContext& cpu) {
    ExecutionStop stop;
    stop.category = category;
    stop.reason = reason;
    stop.pc = cpu.pc;
    stop.lr = cpu.lr;
    stop.instruction_count = cpu.instruction_count;
    stop.history_size = cpu.history_size;
    const size_t oldest =
        (cpu.history_cursor + cpu.pc_history.size() - cpu.history_size) %
        cpu.pc_history.size();
    for (size_t index = 0; index < cpu.history_size; ++index) {
        stop.history[index] =
            cpu.pc_history[(oldest + index) % cpu.pc_history.size()];
    }
    return stop;
}

ExecutionStop make_guest_fault_stop(const GuestFault& fault,
                                    const CPUContext& cpu) {
    if (NWII_CACHED_GETENV("NWIIU_STOP_CONTEXT") != nullptr) {
        std::fprintf(stderr, "FAULT_REGS pc=%08X", cpu.pc);
        for (size_t index = 0; index < cpu.gpr.size(); ++index) {
            std::fprintf(stderr, " r%zu=%08X", index, cpu.gpr[index]);
        }
        std::fputc('\n', stderr);
    }
    auto stop =
        make_stop(StopCategory::guest_fault, fault.what(), cpu);
    stop.pc = fault.pc;
    stop.fault_address = fault.address;
    stop.fault_width = fault.width;
    stop.fault_access = fault.access;
    stop.raw_instruction = cpu.current_instruction;
    return stop;
}
} // namespace

// Recompiled blocks do not record the raw instruction word on the hot path:
// that cost a store on every guest instruction for a field only a fault report
// reads. Recover it from the image at the faulting PC instead.
ExecutionStop Executor::with_faulting_word(ExecutionStop stop) const {
    // A failed fetch has no instruction context by definition: the word could
    // not be read, which is the fault. Only data faults get the word back.
    if (!stop.raw_instruction.has_value() &&
        stop.fault_access != MemoryAccess::execute) {
        try {
            stop.raw_instruction = image_.memory.read32(stop.pc, stop.pc);
        } catch (const GuestFault&) {
            // leave it absent rather than reporting a second fault
        }
    }
    return stop;
}

bool lean_import_enabled() {
    const int forced = g_lean_import_override.load(std::memory_order_relaxed);
    if (forced >= 0) return forced != 0;
    static const bool on = [] {
        const char* value = std::getenv("NWIIU_LEAN_IMPORT");
        return value != nullptr && value[0] != '\0' &&
               !(value[0] == '0' && value[1] == '\0');
    }();
    return on;
}

uint64_t lean_import_calls() { return t_import_tls.lean_calls; }

void set_lean_import_override(int mode) {
    g_lean_import_override.store(mode, std::memory_order_relaxed);
}

namespace {
// nxleafblk --lean-chain: absent pages of chain_directory_ point here (all slots empty: block null), so the lean
// indirect exit (pin::indirect_lean) needs no null-page test. The other readers test slot.block either way.
const ChainSlot* empty_chain_page() {
    static const std::array<ChainSlot, 0x4000> page{};
    return page.data();
}

// pinregs NWIIU_PINNED_ENTRY: pin::enter inlined into the dispatch loops. The
// loop function saves the host registers once; a dispatch is then the argument
// loads and an indirect call.
inline void call_pinned(NativeThunk block, CPUContext& cpu,
                        GuestMemory& memory) {
    ::nwii::runtime::fault::ensure(memory);  // nxfault (fault_table.h)
    pin::g_memory.store(&memory, std::memory_order_relaxed);
    uint8_t* const attr = memory.pinned_attr();
    if (pin::g_leaf_entry) {  // nxleafblk: armed entry (pinned_args.h leaf_call)
        pin::leaf_call(reinterpret_cast<pin::BlockPointer>(block), cpu, attr);
        return;
    }
    reinterpret_cast<pin::BlockPointer>(block)(
        cpu, attr, attr + GuestMemory::kPinnedAttrBytes,
        pin::entry_budget(cpu), pin::load_gpr(cpu, 0), pin::load_gpr(cpu, 1),
        pin::load_gpr(cpu, 2), pin::load_gpr(cpu, 3), pin::load_gpr(cpu, 4));
}
} // namespace

Executor::Executor(ExecutionImage& image)
    : image_(image), native_pages_(0x10000), chain_directory_(0x10000, empty_chain_page()) {
    // macyoshi-swhdcpu: the tier's stop addresses before any worker runs (the import map is not guarded).
    if (const char* w = std::getenv("NWIIU_SWHD_CPU"); w != nullptr && w[0] != '\0' && !(w[0] == '0' && w[1] == '\0'))
        swhd::prepare_executor(*this);
    if (const char* indirect = std::getenv("NWIIU_INDIRECT_CHAIN");
        indirect != nullptr && indirect[0] == '1' && !dispatch_diagnostics_enabled()) {
        indirect_chain_ = true;
    }
    if (const char* cover = std::getenv("NWIIU_PATCH_COVER_CHAIN"); cover != nullptr && cover[0] == '1') {
        cover_chain_ = true;
    }
    if (const char* causes = std::getenv("NWIIU_EXIT_CAUSES"); causes != nullptr && causes[0] == '1') {
        set_exit_causes(true);
    }
    if (const char* mode = std::getenv("NWIIU_NATIVE_CHAIN");
        mode != nullptr && !dispatch_diagnostics_enabled()) {
        const long value = std::strtol(mode, nullptr, 10);
        native_chain_ = value < 0 ? 0 : (value > 2 ? 2 : static_cast<int>(value));
    }
    // nxspeed: NWIIU_SLICE_SLACK=<n> back (nxperf removed it after the livelock, fixed above in run_slice).
    if (const char* slack = std::getenv("NWIIU_SLICE_SLACK"); slack != nullptr) {
        const long value = std::strtol(slack, nullptr, 10);
        slice_slack_ = value < 0 ? 0 : (value > 1024 ? 1024 : static_cast<uint32_t>(value));
    }
    if (const char* word = std::getenv("NWIIU_PINNED_ENTRY");
        word != nullptr && word[0] == '1' && word[1] == '\0') {
        pinned_entry_ = true;
    }
}

// buildsplit: the registration entry points of generated shards (runtime/shard_abi.h).
void shard_register_native(Executor& executor, uint32_t address, uint64_t instruction_count,
                           NativeThunk thunk, NativeThunk block) {
    executor.register_native(address, instruction_count, thunk, block);
}

void shard_register_native_pinned(Executor& executor, uint32_t address, uint64_t instruction_count,
                                  NativeThunk thunk, NativeThunk block, PinnedBlock pinned) {
    executor.register_native_pinned(address, instruction_count, thunk, block, pinned);
}

bool shard_is_patched(const Executor& executor, uint32_t address) { return executor.is_patched(address); }

void Executor::register_native_pinned(uint32_t address,
                                      uint64_t instruction_count,
                                      NativeThunk thunk, NativeThunk block,
                                      PinnedBlock pinned) {
    if (!pinned_entry_ || pinned == nullptr || block == nullptr) {
        register_native(address, instruction_count, thunk, block);
        return;
    }
    if (plain_blocks_) {
        throw std::logic_error(
            "NWIIU_PINNED_ENTRY: plain and pinned blocks in one module");
    }
    pinned_blocks_ = false;  // the plain overload refuses mixing
    register_native(address, instruction_count, thunk,
                    reinterpret_cast<NativeThunk>(pinned));
    plain_blocks_ = false;
    pinned_blocks_ = true;
}

bool Executor::has_native(uint32_t address) const {
    return (address & 3u) == 0 && aligned_native(native_pages_, address) != nullptr;
}

void Executor::register_native(uint32_t address, uint64_t instruction_count,
                               NativeThunk thunk, NativeThunk block) {
    if (instruction_count == 0) {
        throw std::invalid_argument(
            "native thunk instruction count must be positive");
    }
    if (block != nullptr && pinned_blocks_) {
        throw std::logic_error(
            "NWIIU_PINNED_ENTRY: plain and pinned blocks in one module");
    }
    if (image_.imports.contains(address) ||
        patched_addresses_.contains(address)) {
        return;
    }
    if ((address & 3) != 0) {
        unaligned_native_thunks_.insert_or_assign(
            address, RegisteredNative{instruction_count, thunk, nullptr});
        return;
    }
    if (block != nullptr) plain_blocks_ = true;
    // code_patch_cover.h: a block over a declared code-patch address is never a chain target, direct (generator)
    // or indirect (no `block` here: the dispatcher enters it through the thunk, whose patch test applies).
    if (block != nullptr && cpcover::declared() && cpcover::covers_range(address, instruction_count)) block = nullptr;
    auto& page = native_pages_[address >> 16];
    if (page == nullptr) {
        page = std::make_unique<NativePage>();
        chain_directory_[address >> 16] = page->data();
    }
    (*page)[(address & 0xFFFF) >> 2] = {instruction_count, thunk, block};
}

void request_patch_bypass(const CPUContext& cpu, uint32_t pc) {
    t_import_tls.bypass = {&cpu, pc};
}

bool consume_patch_bypass(const CPUContext& cpu, uint32_t pc) {
    PatchBypass& bypass = t_import_tls.bypass;
    if (bypass.cpu != &cpu || bypass.pc != pc) {
        return false;
    }
    bypass = {};
    return true;
}

namespace {
std::string uncovered_patch_message(uint32_t address) {
    char text[64];
    std::snprintf(text, sizeof text, "%08X", address);
    return std::string("native patch at ") + text +
           " is not covered by the recompiled code: the generator emits patch "
           "tests only at the hook addresses of the profile it was given "
           "([hle_hooks]) that start a block. Regenerate with the profile that "
           "names this hook.";
}
} // namespace

bool g_reloc_static_ok = false;

bool Executor::arm_static_relocations(std::span<const RelocSite> sites) {
    size_t bad = 0;
    uint32_t first_bad = 0;
    for (const RelocSite& site : sites) {
        if (ppc::relocated_branch_target(image_.memory, site.address, site.original, site.target) !=
            site.target) {
            if (bad++ == 0) first_bad = site.address;
        }
    }
    g_reloc_static_ok = bad == 0;
    if (bad == 0)
        std::fprintf(stderr, "nwiiu: reloc-static: %zu relocated branch sites checked, targets constant\n",
                     sites.size());
    else
        std::fprintf(stderr,
                     "nwiiu: reloc-static: %zu of %zu relocated branch sites differ (first %08X); "
                     "blocks keep reading their words\n",
                     bad, sites.size(), first_bad);
    return g_reloc_static_ok;
}

void Executor::declare_patch_coverage(std::span<const uint32_t> addresses) {
    std::set<uint32_t> coverage(addresses.begin(), addresses.end());
    for (const uint32_t address : patched_addresses_) {
        if (!coverage.contains(address)) {
            throw std::runtime_error(uncovered_patch_message(address));
        }
    }
    patch_coverage_ = std::move(coverage);
}

void Executor::register_patch(uint32_t address, NativeThunk thunk) {
    if ((address & 3) != 0) {
        throw std::invalid_argument("patch address must be word aligned");
    }
    if (patch_coverage_ && !patch_coverage_->contains(address)) {
        throw std::runtime_error(uncovered_patch_message(address));
    }
    if (!patched_addresses_.insert(address).second) {
        throw std::invalid_argument("patch address already registered");
    }
    auto& page = native_pages_[address >> 16];
    if (page == nullptr) {
        page = std::make_unique<NativePage>();
        chain_directory_[address >> 16] = page->data();
    }
    (*page)[(address & 0xFFFF) >> 2] = {1, thunk, nullptr};
}

void Executor::register_hle(uint32_t address, HleHandler handler) {
    if (!hle_handlers_.emplace(address, std::move(handler)).second) {
        throw std::invalid_argument("HLE address already registered");
    }
}

void Executor::register_fast_hle(uint32_t address, FastHleBinding binding) {
    if (binding.fn == nullptr) return;
    fast_hle_.insert_or_assign(address, binding);
}

// gx2lean NWIIU_GX2_LEAN=import: direct-mapped, per host thread cache of the
// two map lookups. Both maps only grow (entries are never erased, std::map
// nodes never move), so a slot stays valid while both sizes are unchanged;
// any registration invalidates every slot, misses included.
namespace {
// pmstall NWIIU_HOT_IMPORT: fast handlers taken / declined on this host thread.
thread_local uint64_t t_hot_fast_calls = 0;
thread_local uint64_t t_hot_fast_declines = 0;
} // namespace

uint64_t importslots::hits() { return t_import_tls.slot_hits; }
uint64_t leaf_import_calls() { return t_import_tls.leaf_calls; }
uint64_t mem_ungated_calls() { return t_import_tls.mem_ungated_calls; }
uint64_t mutex_thin_calls() { return t_import_tls.mutex_thin_calls; }
uint64_t direct_import_calls() { return t_import_tls.direct_calls; }
uint64_t hotimport::fast_calls() { return t_hot_fast_calls; }
uint64_t hotimport::fast_declines() { return t_hot_fast_declines; }

void Executor::lookup_import_cached(uint32_t pc, const ImportTarget*& import,
                                    const HleHandler*& handler) const {
    const auto* binding = t_import_tls.cache.lookup(pc, image_.imports, hle_handlers_, import_cache_id_, &fast_hle_);
    import = binding ? binding->target : nullptr;
    handler = binding ? binding->handler : nullptr;
    // nxgate: the import's GX2 gate kind for the HleGate::enter() that follows (gx2_gate.h)
    gx2gate::t_kind = binding ? binding->gx2 : gx2gate::kNone;
    gx2gate::t_pc = pc;
}

size_t Executor::trace_enter(uint32_t address, uint32_t thread_id,
                             const ImportTarget& import) {
    if (!trace_enabled_) {
        return kHleTraceCapacity;
    }
    const size_t slot = hle_trace_cursor_;
    hle_trace_[slot] =
        {address, thread_id, import.module, import.symbol, false};
    hle_trace_cursor_ = (hle_trace_cursor_ + 1) % kHleTraceCapacity;
    if (hle_trace_size_ < kHleTraceCapacity) {
        ++hle_trace_size_;
    } else {
        hle_trace_truncated_ = true;
    }
    return slot;
}

void Executor::snapshot_trace(ExecutionStop& stop,
                              uint32_t active_thread) const {
    stop.active_thread = active_thread;
    if (!trace_enabled_) {
        return;
    }
    stop.hle_call_count = hle_trace_size_;
    stop.hle_trace_truncated = hle_trace_truncated_;
    const size_t oldest =
        (hle_trace_cursor_ + kHleTraceCapacity - hle_trace_size_) %
        kHleTraceCapacity;
    for (size_t index = 0; index < hle_trace_size_; ++index) {
        stop.hle_calls[index] =
            hle_trace_[(oldest + index) % kHleTraceCapacity];
    }
}

[[noreturn]] void Executor::unsupported(uint32_t pc, const char* reason) {
    throw GuestFault(reason, pc, 4, pc, MemoryAccess::execute);
}

void Executor::step(CPUContext& cpu) {
    cpu.current_instruction.reset();
    const uint32_t pc = cpu.pc;
    const uint32_t raw = image_.memory.fetch32(pc);

    ppc::trace_instruction(cpu, raw);
    const PpcInstruction instruction{raw};
    const uint32_t opcode = instruction.opcode();
    const uint32_t xo = instruction.extended_opcode();

    switch (opcode) {
    case 4:
        if (instruction.rc()) {
            unsupported(pc, "reserved paired-single record bit");
        }
        if (instruction.xo5() == 6 || instruction.xo5() == 7) {
            if ((xo & 32u) && !instruction.ra()) unsupported(pc, "reserved indexed paired update");
            break;
        }
        switch (instruction.xo5()) {
        case 12: // ps_muls0
        case 13: // ps_muls1
        case 25: // ps_mul
            if (instruction.rb() != 0) {
                unsupported(pc, "reserved paired-single FRB field");
            }
            break;
        case 18: // ps_div
        case 20: // ps_sub
        case 21: // ps_add
            if (instruction.frc() != 0) {
                unsupported(pc, "reserved paired-single FRC field");
            }
            break;
        case 10: // ps_sum0
        case 11: // ps_sum1
        case 14: // ps_madds0
        case 15: // ps_madds1
        case 23: // ps_sel
        case 28: // ps_msub
        case 29: // ps_madd
            break;
        case 30: // ps_nmsub
        case 31: // ps_nmadd
            break;
        default:
            if ((xo == 26 || xo == 24) && instruction.ra() == 0) {
                break;  // ps_rsqrte / ps_res
            }
            if (xo == 32) { // ps_cmpo0
                if ((instruction.rt() & 3) != 0) {
                    unsupported(pc, "reserved paired-single compare bits");
                }
            } else if (xo == 40) { // ps_neg
                if (instruction.ra() != 0) {
                    unsupported(pc, "reserved paired-single FRA field");
                }
            } else if (xo == 72 || xo == 136 || xo == 264) {
                // ps_mr / ps_nabs / ps_abs: FRA is reserved.
                if (instruction.ra() != 0) {
                    unsupported(pc, "reserved paired-single FRA field");
                }
            } else if (xo != 528 && xo != 560 && xo != 592 && xo != 624) {
                unsupported(pc, "unsupported PowerPC instruction");
            }
        }
        break;
    case 7:
        break;
    case 8:
        break;
    case 10:
    case 11:
        if ((instruction.rt() & 0x3) != 0) {
            unsupported(pc, "reserved compare bits");
        }
        break;
    case 12:
    case 13:
    case 14:
    case 15:
    case 16:
    case 18:
    case 20:
    case 21:
    case 24:
    case 25:
    case 26:
    case 27:
    case 28:
    case 23:
    case 29:
    case 32:
    case 33:
    case 34:
    case 35:
    case 36:
    case 37:
    case 38:
    case 39:
    case 40:
    case 41:
    case 42:
    case 44:
    case 45:
    case 46:
    case 47:
    case 48:
    case 49:
    case 50:
    case 51:
    case 52:
    case 53:
    case 54:
    case 55:
        break;
    case 43:
        if (instruction.ra() == 0 || instruction.ra() == instruction.rt()) {
            unsupported(pc, "reserved update load form");
        }
        break;
    case 57:
        if (instruction.ra() == 0) {
            unsupported(pc, "reserved paired-single update load form");
        }
        break;
    case 56:
    case 60:
        break;  // any GQR: type and scale come from cpu.gqr
    case 61:
        if (instruction.ra() == 0) {
            unsupported(pc, "reserved paired-single update store form");
        }
        break;
    case 19:
        if (xo != 16 && xo != 150 && xo != 193 && xo != 289 && xo != 528) {
            unsupported(pc, "unsupported PowerPC instruction");
        }
        if (xo == 150 &&
            (instruction.bo() != 0 || instruction.bi() != 0 ||
             instruction.rb() != 0 || instruction.link())) {
            unsupported(pc, "reserved isync bits");
        }
        if ((xo == 193 || xo == 289) && instruction.link()) {
            unsupported(pc, "reserved condition-register logic bit");
        }
        if ((xo == 16 || xo == 528) &&
            (instruction.rb() & 0x1C) != 0) {
            unsupported(pc, "reserved branch hint bits");
        }
        if (xo == 528 && (instruction.bo() & 0x04) == 0) {
            unsupported(pc, "bcctr cannot decrement CTR");
        }
        break;
    case 31:
        switch (xo) {
        case 0:
        case 4:
        case 23:
        case 87:
        case 32:
        case 151:
        case 343:
        case 215:
        case 407:
        case 339:
        case 467:
        case 597:
        case 725:
        case 663:
        case 983:
        case 19:
        case 279:
        case 311:
        case 535:
        case 567:
        case 631:
        case 727:
        case 759:
        case 599:
        case 55:
        case 183:
        case 695:
        case 1014:
        case 20:
        case 54:
        case 86:
        case 982:  // icbi
        case 119:
        case 247:
        case 375:
        case 439:
        case 534:
        case 662:
        case 790:
        case 918:
            if (instruction.rc() ||
                ((xo == 0 || xo == 32) &&
                 (instruction.rt() & 0x3) != 0)) {
                unsupported(pc, "reserved opcode-31 bit");
            }
            break;
        case 24:
        case 26:
            break;
        case 10:
        case 11:
        case 75:
        case 8:
        case 28:
        case 40:
        case 60:
        case 104:
        case 124:
        case 476:
        case 284:
        case 136:
        case 138:
        case 412:
        case 232:
        case 744:
        case 200:
        case 712:
        case 202:
        case 714:
        case 234:
        case 746:
        case 235:
        case 536:
        case 266:
        case 316:
        case 444:
        case 824:
        case 792:
        case 459:
        case 491:
        case 1003:
        case 922:
        case 954:
        // asa: OE forms (apply_overflow_enable): addo, addco, addeo, subfo, subfco, subfeo,
        // nego, mullwo, divwuo.
        case 778:
        case 522:
        case 650:
        case 552:
        case 520:
        case 648:
        case 616:
        case 747:
        case 971:
            break;
        case 598:  // sync, lwsync
        case 854:  // eieio
            if (instruction.rt() > (xo == 598 ? 1u : 0u) ||
                instruction.ra() || instruction.rb() || instruction.rc()) {
                unsupported(pc, "reserved memory barrier bits");
            }
            break;
        case 150:
            if (!instruction.rc()) {
                unsupported(pc, "stwcx. requires record bit");
            }
            break;
        default:
            unsupported(pc, "unsupported PowerPC instruction");
        }
        if ((xo == 26 || xo == 104 || xo == 922 || xo == 954) &&
            instruction.rb() != 0) {
            unsupported(pc, "reserved opcode-31 RB field");
        }
        if ((xo == 200 || xo == 202 || xo == 712 || xo == 714 ||
             xo == 232 || xo == 744 || xo == 234 || xo == 746) &&
            instruction.rb() != 0) {
            unsupported(pc, "reserved zero-operand RB field");
        }
        if (xo == 19 &&
            (instruction.ra() != 0 || instruction.rb() != 0)) {
            unsupported(pc, "reserved mfcr field");
        }
        if (xo == 311 &&
            (instruction.ra() == 0 || instruction.ra() == instruction.rt())) {
            unsupported(pc, "reserved update load form");
        }
        if ((xo == 567 || xo == 631) && instruction.ra() == 0) {
            unsupported(pc, "reserved update load form");
        }
        if (xo == 55 &&
            (instruction.ra() == 0 || instruction.ra() == instruction.rt())) {
            unsupported(pc, "reserved update load form");
        }
        if ((xo == 183 || xo == 695 || xo == 759) && instruction.ra() == 0) {
            unsupported(pc, "reserved update store form");
        }
        if ((xo == 119 || xo == 375) &&
            (instruction.ra() == 0 || instruction.ra() == instruction.rt())) {
            unsupported(pc, "reserved update load form");
        }
        if ((xo == 247 || xo == 439) && instruction.ra() == 0) {
            unsupported(pc, "reserved update store form");
        }
        if ((xo == 54 || xo == 86) && instruction.rt() != 0) {
            unsupported(pc, "reserved cache instruction field");
        }
        if (xo == 1014 && instruction.rt() != 0) {
            unsupported(pc, "reserved dcbz field");
        }
        if ((xo == 339 || xo == 467) && instruction.spr() != 8 &&
            instruction.spr() != 9 && instruction.spr() != 1 &&  // asa: XER (Mono OE checks)
            !ppc::spr_is_gqr(instruction.spr())) {
            unsupported(pc, "unsupported SPR");
        }
        if (xo == 597 &&
            !ppc::valid_lswi_form(instruction.rt(), instruction.ra(),
                                  instruction.rb())) {
            unsupported(pc, "reserved lswi register overlap");
        }
        break;
    case 59:
        if (((instruction.xo5() != 18 && instruction.xo5() != 20 &&
              instruction.xo5() != 21 && instruction.xo5() != 25 &&
              instruction.xo5() != 28 && instruction.xo5() != 29 &&
              instruction.xo5() != 30) &&
             xo != 24) ||
            instruction.rc()) {
            unsupported(pc, "unsupported PowerPC instruction");
        }
        if ((instruction.xo5() == 18 || instruction.xo5() == 20 ||
             instruction.xo5() == 21) &&
            instruction.frc() != 0) {
            unsupported(pc, "reserved binary floating-point FRC field");
        }
        if (instruction.xo5() == 25 && instruction.rb() != 0) {
            unsupported(pc, "reserved fmuls FRB field");
        }
        if (xo == 24 && instruction.ra() != 0) {
            unsupported(pc, "reserved fres FRA field");
        }
        break;
    case 63:
        if (instruction.rc()) {
            unsupported(pc, "reserved floating-point record bit");
        }
        if (instruction.xo5() == 18 && instruction.frc() == 0) {
            break;
        }
        if (instruction.xo5() == 20) {
            break;
        }
        if (instruction.xo5() == 21 && instruction.frc() == 0) {
            break;
        }
        if (instruction.xo5() == 25 && instruction.rb() == 0) {
            break;
        }
        if (instruction.xo5() == 29) {
            break;
        }
        if (instruction.xo5() == 30) {
            break;
        }
        if (instruction.xo5() == 28) {
            break;
        }
        if (instruction.xo5() == 23) {
            break;
        }
        if (xo == 0 || xo == 32) {  // fcmpu, fcmpo (asa: Mono)
            if ((instruction.rt() & 0x3) != 0) {
                unsupported(pc, "reserved floating-point compare bits");
            }
            break;
        }
        if ((xo == 136 || xo == 264) && instruction.ra() == 0) {
            break;
        }
        if (xo == 14 && instruction.ra() == 0) {
            break;
        }
        if (xo == 26 && instruction.ra() == 0) {
            break;
        }
        if ((xo == 12 || xo == 15 || xo == 40 || xo == 72) &&
            instruction.ra() == 0) {
            break;
        }
        unsupported(pc, "unsupported PowerPC instruction");
        break;
    default:
        unsupported(pc, "unsupported PowerPC instruction");
    }

    switch (opcode) {
    case 4:
        if (instruction.xo5() == 6 || instruction.xo5() == 7) {
            // XW form: W and I are in bits 10 and 7..9. Read RB before
            // writeback, including the case where RA and RB alias.
            const auto op = (xo & 1u) ? ((xo & 32u) ? ppc::psq_stu : ppc::psq_st)
                                     : ((xo & 32u) ? ppc::psq_lu : ppc::psq_l);
            op(cpu, image_.memory, instruction.rt(), instruction.ra(),
               (raw >> 10) & 1u, (raw >> 7) & 7u,
               static_cast<int32_t>(cpu.gpr[instruction.rb()]));
            return;
        }
        if (xo == 528) {
            ppc::ps_merge00(cpu, instruction.rt(), instruction.ra(),
                            instruction.rb());
        } else if (xo == 592) {
            ppc::ps_merge10(cpu, instruction.rt(), instruction.ra(),
                            instruction.rb());
        } else if (xo == 560) {
            ppc::ps_merge01(cpu, instruction.rt(), instruction.ra(),
                            instruction.rb());
        } else if (xo == 624) {
            ppc::ps_merge11(cpu, instruction.rt(), instruction.ra(),
                            instruction.rb());
        } else if (xo == 40) {
            ppc::ps_neg(cpu, instruction.rt(), instruction.rb());
        } else if (xo == 72) {
            ppc::ps_mr(cpu, instruction.rt(), instruction.rb());
        } else if (xo == 136) {
            ppc::ps_nabs(cpu, instruction.rt(), instruction.rb());
        } else if (xo == 264) {
            ppc::ps_abs(cpu, instruction.rt(), instruction.rb());
        } else if (xo == 32) {
            ppc::ps_cmpo0(cpu, instruction.bf(), instruction.ra(),
                          instruction.rb());
        } else if (xo == 26) {
            ppc::ps_rsqrte(cpu, instruction.rt(), instruction.rb());
        } else if (xo == 24) {
            ppc::ps_res(cpu, instruction.rt(), instruction.rb());
        } else if (instruction.xo5() == 25) {
            ppc::ps_mul(cpu, instruction.rt(), instruction.ra(),
                        instruction.frc());
        } else if (instruction.xo5() == 29) {
            ppc::ps_madd(cpu, instruction.rt(), instruction.ra(),
                         instruction.frc(), instruction.rb());
        } else if (instruction.xo5() == 10) {
            ppc::ps_sum0(cpu, instruction.rt(), instruction.ra(),
                         instruction.frc(), instruction.rb());
        } else if (instruction.xo5() == 11) {
            ppc::ps_sum1(cpu, instruction.rt(), instruction.ra(),
                         instruction.frc(), instruction.rb());
        } else if (instruction.xo5() == 14) {
            ppc::ps_madds0(cpu, instruction.rt(), instruction.ra(),
                           instruction.frc(), instruction.rb());
        } else if (instruction.xo5() == 15) {
            ppc::ps_madds1(cpu, instruction.rt(), instruction.ra(),
                           instruction.frc(), instruction.rb());
        } else if (instruction.xo5() == 23) {
            ppc::ps_sel(cpu, instruction.rt(), instruction.ra(),
                        instruction.frc(), instruction.rb());
        } else if (instruction.xo5() == 18) {
            ppc::ps_div(cpu, instruction.rt(), instruction.ra(),
                        instruction.rb());
        } else if (instruction.xo5() == 21) {
            ppc::ps_add(cpu, instruction.rt(), instruction.ra(),
                        instruction.rb());
        } else if (instruction.xo5() == 20) {
            ppc::ps_sub(cpu, instruction.rt(), instruction.ra(),
                        instruction.rb());
        } else if (instruction.xo5() == 28) {
            ppc::ps_msub(cpu, instruction.rt(), instruction.ra(),
                         instruction.frc(), instruction.rb());
        } else if (instruction.xo5() == 13) {
            ppc::ps_muls1(cpu, instruction.rt(), instruction.ra(),
                          instruction.frc());
        } else if (instruction.xo5() == 30) {
            ppc::ps_nmsub(cpu, instruction.rt(), instruction.ra(),
                          instruction.frc(), instruction.rb());
        } else if (instruction.xo5() == 31) {
            ppc::ps_nmadd(cpu, instruction.rt(), instruction.ra(),
                          instruction.frc(), instruction.rb());
        } else {
            ppc::ps_muls0(cpu, instruction.rt(), instruction.ra(),
                          instruction.frc());
        }
        return;
    case 7:
        ppc::mulli(cpu, instruction.rt(), instruction.ra(),
                   instruction.simm());
        return;
    case 8:
        ppc::subfic(cpu, instruction.rt(), instruction.ra(),
                    instruction.simm());
        return;
    case 10:
        ppc::cmpli(cpu, instruction.bf(), instruction.ra(),
                   instruction.uimm());
        return;
    case 11:
        ppc::cmpi(cpu, instruction.bf(), instruction.ra(),
                  instruction.simm());
        return;
    case 12:
    case 13:
        ppc::addic(cpu, instruction.rt(), instruction.ra(),
                   instruction.simm(), opcode == 13);
        return;
    case 14:
        ppc::addi(cpu, instruction.rt(), instruction.ra(), instruction.simm());
        return;
    case 15:
        ppc::addis(cpu, instruction.rt(), instruction.ra(),
                   instruction.simm());
        return;
    case 16: {
        const auto override = image_.branch_overrides.find(pc);
        const uint32_t target = override == image_.branch_overrides.end()
                                    ? instruction.branch_target(pc)
                                    : override->second;
        ppc::bc(cpu, target, instruction.bo(), instruction.bi(),
                instruction.link());
        return;
    }
    case 18: {
        const auto override = image_.branch_overrides.find(pc);
        const uint32_t target = override == image_.branch_overrides.end()
                                    ? instruction.branch_target(pc)
                                    : override->second;
        ppc::b(cpu, target, instruction.link());
        return;
    }
    case 19:
        if (xo == 16) {
            ppc::bclr(cpu, instruction.bo(), instruction.bi(),
                      instruction.link());
        } else if (xo == 528) {
            ppc::bcctr(cpu, instruction.bo(), instruction.bi(),
                       instruction.link());
        } else if (xo == 193) {
            ppc::crxor(cpu, instruction.bo(), instruction.bi(),
                       instruction.rb());
        } else if (xo == 289) {
            ppc::creqv(cpu, instruction.bo(), instruction.bi(),
                       instruction.rb());
        } else {
            ppc::isync(cpu);
        }
        return;
    case 20:
        ppc::rlwimi(cpu, instruction.ra(), instruction.rs(),
                    instruction.sh(), instruction.mb(), instruction.me(),
                    instruction.rc());
        return;
    case 21:
        ppc::rlwinm(cpu, instruction.ra(), instruction.rs(),
                    instruction.sh(), instruction.mb(), instruction.me(),
                    instruction.rc());
        return;
    case 23:
        ppc::rlwnm(cpu, instruction.ra(), instruction.rs(), instruction.rb(),
                   instruction.mb(), instruction.me(), instruction.rc());
        return;
    case 24:
        ppc::ori(cpu, instruction.ra(), instruction.rs(), instruction.uimm());
        return;
    case 25:
        ppc::ori(cpu, instruction.ra(), instruction.rs(),
                 instruction.uimm() << 16);
        return;
    case 26:
        ppc::xori(cpu, instruction.ra(), instruction.rs(),
                  instruction.uimm());
        return;
    case 27:
        ppc::xori(cpu, instruction.ra(), instruction.rs(),
                  instruction.uimm() << 16);
        return;
    case 28:
        ppc::andi_dot(cpu, instruction.ra(), instruction.rs(),
                      instruction.uimm());
        return;
    case 29:
        ppc::andi_dot(cpu, instruction.ra(), instruction.rs(),
                      instruction.uimm() << 16);
        return;
    case 31:
        switch (apply_overflow_enable(cpu, instruction, xo)) {
        case 0:
            ppc::cmp(cpu, instruction.bf(), instruction.ra(),
                     instruction.rb());
            return;
        case 4:
            ppc::tw(cpu, instruction.rt(), instruction.ra(), instruction.rb());
            return;
        case 19:
            ppc::mfcr(cpu, instruction.rt());
            return;
        case 23:
            ppc::lwzx(cpu, image_.memory, instruction.rt(), instruction.ra(),
                      instruction.rb());
            return;
        case 87:
            ppc::lbzx(cpu, image_.memory, instruction.rt(), instruction.ra(),
                      instruction.rb());
            return;
        case 343:
            ppc::lhax(cpu, image_.memory, instruction.rt(), instruction.ra(),
                      instruction.rb());
            return;
        case 279:
            ppc::lhzx(cpu, image_.memory, instruction.rt(), instruction.ra(),
                      instruction.rb());
            return;
        case 311:
            ppc::lhzux(cpu, image_.memory, instruction.rt(), instruction.ra(),
                       instruction.rb());
            return;
        case 535:
            ppc::lfsx(cpu, image_.memory, instruction.rt(), instruction.ra(),
                      instruction.rb());
            return;
                case 567:
            ppc::lfsux(cpu, image_.memory, instruction.rt(), instruction.ra(),
                       instruction.rb());
            return;

        case 631:
            ppc::lfdux(cpu, image_.memory, instruction.rt(), instruction.ra(),
                      instruction.rb());
            return;
        case 727:
            ppc::stfdx(cpu, image_.memory, instruction.rs(), instruction.ra(),
                      instruction.rb());
            return;
        case 759:
            ppc::stfdux(cpu, image_.memory, instruction.rs(), instruction.ra(),
                      instruction.rb());
            return;
        case 599:
            ppc::lfdx(cpu, image_.memory, instruction.rt(), instruction.ra(),
                      instruction.rb());
            return;
        case 55:
            ppc::lwzux(cpu, image_.memory, instruction.rt(), instruction.ra(),
                       instruction.rb());
            return;
        case 20:
            ppc::lwarx(cpu, image_.memory, instruction.rt(), instruction.ra(),
                       instruction.rb());
            return;
        case 119:
            ppc::lbzux(cpu, image_.memory, instruction.rt(), instruction.ra(),
                       instruction.rb());
            return;
        case 375:
            ppc::lhaux(cpu, image_.memory, instruction.rt(), instruction.ra(),
                       instruction.rb());
            return;
        case 534:
            ppc::lwbrx(cpu, image_.memory, instruction.rt(), instruction.ra(),
                       instruction.rb());
            return;
        case 183:
            ppc::stwux(cpu, image_.memory, instruction.rs(), instruction.ra(),
                       instruction.rb());
            return;
        case 695:
            ppc::stfsux(cpu, image_.memory, instruction.rs(), instruction.ra(),
                        instruction.rb());
            return;
        case 150:
            ppc::stwcx(cpu, image_.memory, instruction.rs(), instruction.ra(),
                       instruction.rb());
            return;
        case 247:
            ppc::stbux(cpu, image_.memory, instruction.rs(), instruction.ra(),
                       instruction.rb());
            return;
        case 439:
            ppc::sthux(cpu, image_.memory, instruction.rs(), instruction.ra(),
                       instruction.rb());
            return;
        case 662:
            ppc::stwbrx(cpu, image_.memory, instruction.rs(), instruction.ra(),
                        instruction.rb());
            return;
        case 790: {  // lhbrx
            const uint32_t address = (instruction.ra() == 0 ? 0 : cpu.gpr[instruction.ra()]) +
                                     cpu.gpr[instruction.rb()];
            cpu.gpr[instruction.rt()] =
                static_cast<uint16_t>(__builtin_bswap16(image_.memory.read16(address, cpu.pc)));
            cpu.pc += 4;
            return;
        }
        case 918: {  // sthbrx
            const uint32_t address = (instruction.ra() == 0 ? 0 : cpu.gpr[instruction.ra()]) +
                                     cpu.gpr[instruction.rb()];
            image_.memory.write16(address,
                                  static_cast<uint16_t>(__builtin_bswap16(
                                      static_cast<uint16_t>(cpu.gpr[instruction.rs()]))),
                                  cpu.pc);
            cpu.pc += 4;
            return;
        }
        case 1014:
            ppc::dcbz(cpu, image_.memory, instruction.ra(), instruction.rb());
            return;
        case 598:
        case 854:
            ppc::memory_barrier(cpu);
            return;
        case 54:
            ppc::dcbst(cpu);
            return;
        case 86:
            ppc::dcbf(cpu);
            return;
        case 982:  // icbi: no instruction cache to invalidate; advances pc like dcbst
            ppc::dcbst(cpu);
            return;
        case 32:
            ppc::cmpl(cpu, instruction.bf(), instruction.ra(),
                      instruction.rb());
            return;
        case 8:
            ppc::subfc(cpu, instruction.rt(), instruction.ra(),
                       instruction.rb(), instruction.rc());
            return;
        case 24:
            ppc::slw(cpu, instruction.ra(), instruction.rs(),
                     instruction.rb(), instruction.rc());
            return;
        case 26:
            ppc::cntlzw(cpu, instruction.ra(), instruction.rs(),
                        instruction.rc());
            return;
        case 28:
            ppc::and_(cpu, instruction.ra(), instruction.rs(),
                      instruction.rb(), instruction.rc());
            return;
        case 40:
            ppc::subf(cpu, instruction.rt(), instruction.ra(),
                      instruction.rb(), instruction.rc());
            return;
        case 60:
            ppc::andc(cpu, instruction.ra(), instruction.rs(),
                      instruction.rb(), instruction.rc());
            return;
        case 104:
            ppc::neg(cpu, instruction.rt(), instruction.ra(),
                     instruction.rc());
            return;
        case 124:
            ppc::nor_(cpu, instruction.ra(), instruction.rs(),
                      instruction.rb(), instruction.rc());
            return;
        case 476:
            ppc::nand_(cpu, instruction.ra(), instruction.rs(),
                       instruction.rb(), instruction.rc());
            return;

        case 284:
            ppc::eqv(cpu, instruction.ra(), instruction.rs(),
                     instruction.rb(), instruction.rc());
            return;
        case 136:
            ppc::subfe(cpu, instruction.rt(), instruction.ra(),
                       instruction.rb(), instruction.rc());
            return;
        case 151:
            ppc::stwx(cpu, image_.memory, instruction.rs(), instruction.ra(),
                      instruction.rb());
            return;
        case 215:
            ppc::stbx(cpu, image_.memory, instruction.rs(), instruction.ra(),
                      instruction.rb());
            return;
        case 10:
            ppc::addc(cpu, instruction.rt(), instruction.ra(),
                      instruction.rb(), instruction.rc());
            return;
        case 232:
        case 744:
            ppc::subfme(cpu, instruction.rt(), instruction.ra(), xo == 744,
                        instruction.rc());
            return;
        case 200:
        case 712:
            ppc::subfze(cpu, instruction.rt(), instruction.ra(), xo == 712,
                        instruction.rc());
            return;
        case 202:
        case 714:
            ppc::addze(cpu, instruction.rt(), instruction.ra(), xo == 714,
                       instruction.rc());
            return;
        case 234:
        case 746:
            ppc::addme(cpu, instruction.rt(), instruction.ra(), xo == 746,
                       instruction.rc());
            return;
        case 138:
            ppc::adde(cpu, instruction.rt(), instruction.ra(),
                      instruction.rb(), false, instruction.rc());
            return;
        case 412:
            ppc::orc(cpu, instruction.ra(), instruction.rs(),
                     instruction.rb(), instruction.rc());
            return;
        case 407:
            ppc::sthx(cpu, image_.memory, instruction.rs(), instruction.ra(),
                      instruction.rb());
            return;
        case 11:
            ppc::mulhwu(cpu, instruction.rt(), instruction.ra(),
                        instruction.rb(), instruction.rc());
            return;
        case 75:
            ppc::mulhw(cpu, instruction.rt(), instruction.ra(),
                       instruction.rb(), instruction.rc());
            return;
        case 235:
            ppc::mullw(cpu, instruction.rt(), instruction.ra(),
                       instruction.rb(), instruction.rc());
            return;
        case 266:
            ppc::add(cpu, instruction.rt(), instruction.ra(),
                     instruction.rb(), instruction.rc());
            return;
        case 339:
            if (instruction.spr() == 1) {  // mfxer (interpreter only; recompiled code has none)
                cpu.gpr[instruction.rt()] = cpu.xer;
                cpu.pc += 4;
                return;
            }
            ppc::mfspr(cpu, instruction.rt(), instruction.spr());
            return;
        case 316:
            ppc::xor_(cpu, instruction.ra(), instruction.rs(),
                      instruction.rb(), instruction.rc());
            return;
        case 444:
            ppc::or_(cpu, instruction.ra(), instruction.rs(),
                     instruction.rb(), instruction.rc());
            return;
        case 459:
            ppc::divwu(cpu, instruction.rt(), instruction.ra(),
                       instruction.rb(), instruction.rc());
            return;
        case 491:
        case 1003:
            ppc::divw(cpu, instruction.rt(), instruction.ra(),
                      instruction.rb(), xo == 1003, instruction.rc());
            return;
        case 467:
            if (instruction.spr() == 1) {  // mtxer: SO, OV, CA and the string byte count
                const uint32_t value = cpu.gpr[instruction.rs()] & 0xE000007Fu;
                if ((value & ppc::kXerSo) != 0) ppc::set_ov(cpu, true);  // keeps the SO-static guard honest
                cpu.xer = value;
                cpu.pc += 4;
                return;
            }
            ppc::mtspr(cpu, instruction.rs(), instruction.spr());
            return;
        case 536:
            ppc::srw(cpu, instruction.ra(), instruction.rs(),
                     instruction.rb(), instruction.rc());
            return;
        case 597:
            ppc::lswi(cpu, image_.memory, instruction.rt(), instruction.ra(),
                      instruction.rb());
            return;
        case 725:
            ppc::stswi(cpu, image_.memory, instruction.rs(), instruction.ra(),
                       instruction.rb());
            return;
        case 824:
            ppc::srawi(cpu, instruction.ra(), instruction.rs(),
                       instruction.sh(), instruction.rc());
            return;
        case 792:
            ppc::sraw(cpu, instruction.ra(), instruction.rs(),
                      instruction.rb(), instruction.rc());
            return;
        case 922:
            ppc::extsh(cpu, instruction.ra(), instruction.rs(),
                       instruction.rc());
            return;
        case 954:
            ppc::extsb(cpu, instruction.ra(), instruction.rs(),
                       instruction.rc());
            return;
        case 983:
            ppc::stfiwx(cpu, image_.memory, instruction.rs(),
                        instruction.ra(), instruction.rb());
            return;
        case 663:
            ppc::stfsx(cpu, image_.memory, instruction.rs(),
                       instruction.ra(), instruction.rb());
            return;
        }
        break;
    case 32:
        ppc::lwz(cpu, image_.memory, instruction.rt(), instruction.ra(),
                 instruction.simm());
        return;
    case 33:
        ppc::lwzu(cpu, image_.memory, instruction.rt(), instruction.ra(),
                  instruction.simm());
        return;
    case 34:
        ppc::lbz(cpu, image_.memory, instruction.rt(), instruction.ra(),
                 instruction.simm());
        return;
    case 35:
        ppc::lbzu(cpu, image_.memory, instruction.rt(), instruction.ra(),
                  instruction.simm());
        return;
    case 36:
        ppc::stw(cpu, image_.memory, instruction.rs(), instruction.ra(),
                 instruction.simm());
        return;
    case 37:
        ppc::stwu(cpu, image_.memory, instruction.rs(), instruction.ra(),
                  instruction.simm());
        return;
    case 38:
        ppc::stb(cpu, image_.memory, instruction.rs(), instruction.ra(),
                 instruction.simm());
        return;
    case 39:
        ppc::stbu(cpu, image_.memory, instruction.rs(), instruction.ra(),
                  instruction.simm());
        return;
    case 40:
        ppc::lhz(cpu, image_.memory, instruction.rt(), instruction.ra(),
                 instruction.simm());
        return;
    case 41:
        ppc::lhzu(cpu, image_.memory, instruction.rt(), instruction.ra(),
                  instruction.simm());
        return;
    case 42:
        ppc::lha(cpu, image_.memory, instruction.rt(), instruction.ra(),
                 instruction.simm());
        return;
    case 43:
        ppc::lhau(cpu, image_.memory, instruction.rt(), instruction.ra(),
                  instruction.simm());
        return;
    case 44:
        ppc::sth(cpu, image_.memory, instruction.rs(), instruction.ra(),
                 instruction.simm());
        return;
    case 45:
        ppc::sthu(cpu, image_.memory, instruction.rs(), instruction.ra(),
                  instruction.simm());
        return;
    case 46:
        ppc::lmw(cpu, image_.memory, instruction.rt(), instruction.ra(),
                 instruction.simm());
        return;
    case 47:
        ppc::stmw(cpu, image_.memory, instruction.rs(), instruction.ra(),
                  instruction.simm());
        return;
    case 48:
        ppc::lfs(cpu, image_.memory, instruction.rt(), instruction.ra(),
                 instruction.simm());
        return;
    case 49:
        ppc::lfsu(cpu, image_.memory, instruction.rt(), instruction.ra(),
                  instruction.simm());
        return;
    case 50:
        ppc::lfd(cpu, image_.memory, instruction.rt(), instruction.ra(),
                 instruction.simm());
        return;
    case 51:
        ppc::lfdu(cpu, image_.memory, instruction.rt(), instruction.ra(),
                  instruction.simm());
        return;
    case 52:
        ppc::stfs(cpu, image_.memory, instruction.rs(), instruction.ra(),
                  instruction.simm());
        return;
    case 53:
        ppc::stfsu(cpu, image_.memory, instruction.rs(), instruction.ra(),
                   instruction.simm());
        return;
    case 54:
        ppc::stfd(cpu, image_.memory, instruction.rs(), instruction.ra(),
                  instruction.simm());
        return;
    case 55:
        ppc::stfdu(cpu, image_.memory, instruction.rs(), instruction.ra(),
                   instruction.simm());
        return;
    case 56:
        ppc::psq_l(cpu, image_.memory, instruction.rt(), instruction.ra(),
                   instruction.ps_w(), instruction.ps_i(),
                   instruction.ps_displacement());
        return;
    case 60:
        ppc::psq_st(cpu, image_.memory, instruction.rs(), instruction.ra(),
                    instruction.ps_w(), instruction.ps_i(),
                    instruction.ps_displacement());
        return;
    case 57:
        ppc::psq_lu(cpu, image_.memory, instruction.rt(), instruction.ra(),
                    instruction.ps_w(), instruction.ps_i(),
                    instruction.ps_displacement());
        return;
    case 61:
        ppc::psq_stu(cpu, image_.memory, instruction.rs(), instruction.ra(),
                     instruction.ps_w(), instruction.ps_i(),
                     instruction.ps_displacement());
        return;
    case 59:
        if (xo == 24) {
            ppc::fres(cpu, instruction.rt(), instruction.rb());
        } else if (instruction.xo5() == 18) {
            ppc::fdivs(cpu, instruction.rt(), instruction.ra(),
                       instruction.rb());
        } else if (instruction.xo5() == 25) {
            ppc::fmuls(cpu, instruction.rt(), instruction.ra(),
                       instruction.frc());
        } else if (instruction.xo5() == 29) {
            ppc::fmadds(cpu, instruction.rt(), instruction.ra(),
                        instruction.rb(), instruction.frc());
        } else if (instruction.xo5() == 30) {
            ppc::fnmsubs(cpu, instruction.rt(), instruction.ra(),
                         instruction.rb(), instruction.frc());
        } else if (instruction.xo5() == 28) {
            ppc::fmsubs(cpu, instruction.rt(), instruction.ra(),
                        instruction.rb(), instruction.frc());
        } else if (instruction.xo5() == 21) {
            ppc::fadds(cpu, instruction.rt(), instruction.ra(),
                       instruction.rb());
        } else {
            ppc::fsubs(cpu, instruction.rt(), instruction.ra(),
                       instruction.rb());
        }
        return;
    case 63:
        if (instruction.xo5() == 18) {
            ppc::fdiv(cpu, instruction.rt(), instruction.ra(),
                      instruction.rb());
        } else if (instruction.xo5() == 20) {
            ppc::fsub(cpu, instruction.rt(), instruction.ra(),
                      instruction.rb());
        } else if (instruction.xo5() == 21) {
            ppc::fadd(cpu, instruction.rt(), instruction.ra(),
                      instruction.rb());
        } else if (instruction.xo5() == 25) {
            ppc::fmul(cpu, instruction.rt(), instruction.ra(),
                      instruction.frc());
        } else if (instruction.xo5() == 28) {
            ppc::fmsub(cpu, instruction.rt(), instruction.ra(),
                       instruction.rb(), instruction.frc());
        } else if (instruction.xo5() == 29) {
            ppc::fmadd(cpu, instruction.rt(), instruction.ra(),
                       instruction.rb(), instruction.frc());
        } else if (instruction.xo5() == 30) {
            ppc::fnmsub(cpu, instruction.rt(), instruction.ra(),
                        instruction.rb(), instruction.frc());
        } else if (instruction.xo5() == 23) {
            ppc::fsel(cpu, instruction.rt(), instruction.ra(),
                      instruction.frc(), instruction.rb());
        } else if (xo == 0 || xo == 32) {
            // fcmpo = fcmpu for the CR field; VXVC (FPSCR) is not modelled, as for fcmpu.
            ppc::fcmpu(cpu, instruction.bf(), instruction.ra(),
                       instruction.rb());
        } else if (xo == 12) {
            ppc::frsp(cpu, instruction.rt(), instruction.rb());
        } else if (xo == 14) {
            ppc::fctiw(cpu, instruction.rt(), instruction.rb());
        } else if (xo == 15) {
            ppc::fctiwz(cpu, instruction.rt(), instruction.rb());
        } else if (xo == 40) {
            ppc::fneg(cpu, instruction.rt(), instruction.rb());
        } else if (xo == 264) {
            ppc::fabs(cpu, instruction.rt(), instruction.rb());
        } else if (xo == 136) {
            ppc::fnabs(cpu, instruction.rt(), instruction.rb());
        } else if (xo == 26) {
            ppc::frsqrte(cpu, instruction.rt(), instruction.rb());
        } else {
            ppc::fmr(cpu, instruction.rt(), instruction.rb());
        }
        return;
    }
}

ExecutionStop Executor::run(CPUContext& cpu, uint64_t max_instructions) {
    const auto slice = run_slice(cpu, max_instructions);
    if (slice.terminal) {
        return *slice.terminal;
    }
    auto stop = make_stop(
        StopCategory::instruction_budget,
        slice.category == SliceCategory::quantum
            ? "instruction budget exhausted"
            : "execution rescheduled without scheduler",
        cpu);
    snapshot_trace(stop, 0);
    return stop;
}

namespace {
// nxguest NWIIU_EXIT_CAUSES: plain counters (the guest runs on one host thread
// in the Switch build; with host threads the numbers are approximate).
bool g_exit_causes_on = false;
Executor::ExitCauses g_exit_causes{};
} // namespace

void Executor::set_exit_causes(bool enabled) { g_exit_causes_on = enabled; }
Executor::ExitCauses Executor::exit_causes() { return g_exit_causes; }
bool Executor::exit_causes_on() { return g_exit_causes_on; }
void Executor::note_direct_miss() { ++g_exit_causes.direct_misses; }

namespace {
// nxsmallcpy: with the copy census on (slice_probe.h) the in-place copies are counted like handler calls.
bool run_small_copy(uint8_t kind, CPUContext& cpu, GuestMemory& memory) {
    if (kind != smallcpy::kMemset && sliceprobe::on()) [[unlikely]] {
        if (cpu.gpr[5] > smallcpy::kMaxBytes) return false;
        sliceprobe::CopyScope probe(kind == smallcpy::kMemcpy    ? sliceprobe::kMemcpy
                                    : kind == smallcpy::kMemmove ? sliceprobe::kMemmove
                                                                 : sliceprobe::kBlockMove,
                                    cpu.gpr[5], false);
        return smallcpy::try_run(kind, cpu, memory);
    }
    return smallcpy::try_run(kind, cpu, memory);
}
}  // namespace

namespace {
// nximports: the pre-bound slot of pc, else null (word off, no table, not an import).
inline const ImportBinding* import_slot(ImportTls& tls, uint32_t pc, uint64_t owner,
                                        const decltype(ExecutionImage::imports)& imports,
                                        const std::map<uint32_t, HleHandler>& handlers,
                                        const std::map<uint32_t, FastHleBinding>& fast) {
    const importslots::Table* table = tls.slots;
    if (table == nullptr || !table->current(owner, imports.size(), handlers.size(), fast.size())) [[unlikely]] {
        table = tls.slots = importslots::bind(owner, imports, handlers, fast);
        feat::use(feat::import_slot_tables);  // featlog evidence (thread rebinds)
    }
    const ImportBinding* slot = table->find(pc);
    if (slot != nullptr && (++tls.slot_hits & 0x3FF) == 0) feat::use(feat::import_slot_hits, 0x400);  // featlog
    return slot;
}
// NWIIU_NX_IMPORT_SLOTS=verify: the slot against the cache's binding of the same pc.
void verify_slot(ImportTls& tls, uint32_t pc, const ImportBinding* slot, const ImportBinding* cached) {
    const bool same = slot == nullptr || cached == nullptr
        ? slot == cached
        : slot->pc == cached->pc && slot->target == cached->target && slot->handler == cached->handler &&
              slot->leaf == cached->leaf && slot->gx2 == cached->gx2 && slot->memfree == cached->memfree &&
              slot->mutexthin == cached->mutexthin && slot->small == cached->small &&
              slot->fast.fn == cached->fast.fn && slot->fast.context == cached->fast.context &&
              slot->classes == cached->classes;
    if (!same && importslots::mismatches().fetch_add(1, std::memory_order_relaxed) < 8)
        std::fprintf(stderr, "nximport-slots: MISMATCH pc %08X slot %s cache %s\n", pc,
                     slot != nullptr ? slot->target->symbol.c_str() : "-",
                     cached != nullptr ? cached->target->symbol.c_str() : "-");
    if ((++tls.slot_verified & 0xFFFFF) == 0)
        std::fprintf(stderr, "nximport-slots: verify calls=%llu mismatches=%llu\n",
                     static_cast<unsigned long long>(tls.slot_verified),
                     static_cast<unsigned long long>(importslots::mismatches().load(std::memory_order_relaxed)));
}
}  // namespace

// One import call at cpu.pc, the steps the full run_slice iteration makes for
// it when every per-dispatch diagnostic is off (lookup, gate, handler, action,
// return through lr), in the same order. True = handled and returned through
// lr (keep going); false = not handled here (nothing was touched) or the
// action ends the slice (tls.pending set, cpu.pc still the import).
// nximport: shared by the lean loop and the direct path (direct_import).
bool Executor::lean_import_one(CPUContext& cpu, bool leaf_imports, bool mem_ungated, bool mutex_thin,
                               ImportTls& tls) {
    const ImportTarget* import_target = nullptr;
    const HleHandler* import_handler = nullptr;
    bool gate_free = false;
    bool copy_free = false;
    uint8_t thin_kind = mutexthin::kNone;
    uint8_t small_kind = smallcpy::kNone;
    uint8_t import_kind = gx2gate::kNone;
    bool ax_free = false;
    if (gx2lean::on(gx2lean::kImport)) {
        const importslots::Mode slot_mode = importslots::mode();
        const ImportBinding* binding = nullptr;
        if (slot_mode == importslots::Mode::on)
            binding = import_slot(tls, cpu.pc, import_cache_id_, image_.imports, hle_handlers_, fast_hle_);
        if (binding == nullptr) {
            binding = tls.cache.lookup(cpu.pc, image_.imports, hle_handlers_, import_cache_id_, &fast_hle_);
            if (slot_mode == importslots::Mode::verify) [[unlikely]]
                verify_slot(tls, cpu.pc,
                            import_slot(tls, cpu.pc, import_cache_id_, image_.imports, hle_handlers_, fast_hle_),
                            binding);
        }
        if (binding != nullptr) {
            import_target = binding->target;
            import_handler = binding->handler;
            import_kind = binding->gx2;
            // nximports: a pre-bound slot with no special class goes straight to gate + handler below.
            if (slot_mode != importslots::Mode::on || binding->classes != 0) {
                ax_free = (binding->classes & kClassAx) != 0 && binding->handler != nullptr && axungated::enabled() &&
                          !startup_trace::enabled();
                gate_free = binding->leaf == leafimport::Kind::gate_free &&
                            leaf_imports;
                copy_free = mem_ungated && binding->memfree == memfree::kCopy &&
                            binding->handler != nullptr &&
                            !memfree::copy_needs_gate(cpu.gpr[3], cpu.gpr[4], cpu.gpr[5]);
                if (mutex_thin && binding->handler != nullptr) thin_kind = binding->mutexthin;
                // nxsmallcpy: a copy needs the MEM_UNGATED verdict (no list page); memset touches no table.
                if (binding->small != smallcpy::kNone && binding->handler != nullptr && smallcpy::enabled() &&
                    (binding->small == smallcpy::kMemset ? !startup_trace::enabled() : copy_free))
                    small_kind = binding->small;
                // pmstall NWIIU_HOT_IMPORT (hot_imports.h): gate-free fast handlers, same preconditions as the leaf
                // imports (they bypass the handler wrappers). One fast path per import: where an nx word
                // (MUTEX_THIN / SMALLCPY / MEM_UNGATED) already takes this import, that word wins (pmcs25).
                if (binding->fast.fn != nullptr && binding->handler != nullptr &&
                    (hotimport::any() || mpungated::on()) &&
                    !startup_trace::enabled() && thin_kind == mutexthin::kNone && small_kind == smallcpy::kNone &&
                    !(mem_ungated && binding->memfree == memfree::kCopy)) {
                    // Completed: the same return through lr as return_to_lr; declined: nothing was touched, the
                    // gated handler runs.
                    if (binding->fast.fn(binding->fast.context, cpu, image_.memory)) {
                        cpu.current_instruction.reset();
                        ++tls.lean_calls;
                        ++t_hot_fast_calls;
                        framecost::census_hit(cpu.lr);
                        cpu.pc = cpu.lr;
                        return true;
                    }
                    ++t_hot_fast_declines;
                }
            }
        }
    } else if (const auto import = image_.imports.find(cpu.pc);
               import != image_.imports.end()) {
        import_target = &import->second;
        if (const auto handler = hle_handlers_.find(cpu.pc);
            handler != hle_handlers_.end()) {
            import_handler = &handler->second;
        }
        ax_free = import_handler != nullptr && axungated::enabled() && !startup_trace::enabled() &&
                  axungated::free_import(import_target->module, import_target->symbol);
    }
    if (import_target == nullptr || import_handler == nullptr) {
        return false;
    }
    cpu.current_instruction.reset();
    ++tls.lean_calls;
    const uint32_t import_pc = cpu.pc;  // nxprobes: handlers may move cpu.pc
    HleAction action;
    if (exitfast::try_fast(cpu, import_pc)) {
        // nxmpexit NWIIU_NX_EXIT_FAST: an MP task end (sync return) without the gate; the caller goes on at cpu.pc.
        action = HleAction::resume;
    } else if (thin_kind != mutexthin::kNone && mutexthin::try_fast(thin_kind, cpu)) {
        // nxmutex: handled on the thin word (no waiters, no hand-off, no park wait on it).
        ++tls.mutex_thin_calls;
        action = HleAction::return_to_lr;
    } else if (small_kind != smallcpy::kNone && run_small_copy(small_kind, cpu, image_.memory)) {
        // nxsmallcpy (small_copy.h): <= 64 B between plain pages, done here.
        if (small_kind != smallcpy::kMemset) ++tls.mem_ungated_calls;
        action = HleAction::return_to_lr;
    } else if (gate_free) {
        // nximport NWIIU_LEAF_IMPORT (leaf_imports.h): no gate-protected
        // state, never blocks or reschedules: call it without the HLE gate.
        ++tls.leaf_calls;
        if (gatecost::on()) gatecost::note_leaf();
        action = (*import_handler)(cpu, image_.memory);
    } else if (ax_free) {
        // nximports NWIIU_NX_AX_UNGATED (ax_ungated.h): voice state only, under the handler's AX lock.
        axungated::calls().fetch_add(1, std::memory_order_relaxed);
        action = (*import_handler)(cpu, image_.memory);
    } else if (copy_free) {
        // nxmemfree: no list page in either range: bytes + nxgen bump
        // without the gate; the handler skips on_guest_copy (a no-op here).
        ++tls.mem_ungated_calls;
        const memfree::SkipTable skip;
        action = (*import_handler)(cpu, image_.memory);
    } else {
        struct Gate {
            HleGate* gate;
            explicit Gate(HleGate* g) : gate(g) {
                if (gate != nullptr) gate->enter();
            }
            ~Gate() {
                if (gate != nullptr) gate->leave();
            }
        };
        // nxgate: the GX2 gate kind of this import (cached per slot) for HleGate::enter()
        gx2gate::t_kind = import_kind;
        gx2gate::t_pc = cpu.pc;
        Gate gate{hle_gate_};
        framecost::census_hit(cpu.lr);
        action = (*import_handler)(cpu, image_.memory);
    }
    if (!cpu.running || action == HleAction::exit) {
        cpu.running = false;
        tls.pending = 1;
        return false;
    }
    if (action == HleAction::reschedule) {
        sliceprobe::t_end_import = import_pc;
        tls.pending = 2;
        return false;
    }
    if (action != HleAction::resume) cpu.pc = cpu.lr;  // nxslice: resume = go on at cpu.pc
    return true;
}

namespace {
// nximport: a direct import (pin::import_entry) that ended the chain left its
// outcome in cpu.import_pending; turn it into the lean loop's state at the
// same point. 1 / 2 = the pending action (run_slice ends the slice), 3 = the
// handler's exception, thrown from here as the lean loop would have let it
// through (run_slice's GuestFault arm, or out of run_slice).
inline void take_import_pending(CPUContext& cpu, ImportTls& tls) {
    const uint8_t pending = cpu.import_pending;
    cpu.import_pending = 0;
    if (pending == 3) {
        std::exception_ptr error = std::move(t_direct_error);
        t_direct_error = nullptr;
        std::rethrow_exception(error);
    }
    tls.pending = pending;
}
} // namespace

bool Executor::direct_import(CPUContext& cpu) {
    ImportTls& tls = import_tls(cpu);
    // The lean loop's tests before an import, in order: the slice is not
    // exhausted (import_entry checked the budget), no bail, aligned, and no
    // registered native at this address (a patch on the import runs instead).
    if (cpu.native_bail || (cpu.pc & 3) != 0 || aligned_native(native_pages_, cpu.pc) != nullptr) {
        if (g_exit_causes_on) ++g_exit_causes.direct_misses;
        return false;
    }
    // Guest code a handler runs on this context re-arms its own entries; the
    // chain this call returns to needs its own back.
    void* const leaf_jmp = cpu.leaf_jmp;
    Executor* const armed = cpu.import_direct;
    void* const tls_block = cpu.import_tls;
    cpu.import_direct = nullptr;
    bool handled = false;
    try {
        handled = lean_import_one(cpu, tls.direct_leaf, tls.direct_mem, tls.direct_mutex, tls);
    } catch (...) {
        cpu.leaf_jmp = leaf_jmp;
        cpu.import_direct = armed;
        cpu.import_tls = tls_block;
        t_direct_error = std::current_exception();
        cpu.import_pending = 3;
        if (sliceinline::pending_stop()) cpu.native_instruction_endpoint = cpu.instruction_count;  // yoshirdv
        if (g_exit_causes_on) ++g_exit_causes.direct_misses;
        return false;
    }
    cpu.leaf_jmp = leaf_jmp;
    cpu.import_direct = armed;
    cpu.import_tls = tls_block;
    if (!handled) {
        // No handler: nothing was done, the executor reaches the same import
        // and reports it. Exit / reschedule: hand the action over.
        cpu.import_pending = tls.pending;
        tls.pending = 0;
        // yoshirdv (slice_inline.h): an outcome that ends the chain also ends a generated shard dispatcher's loop
        // (count < native_instruction_endpoint), which does not look at import_pending; pc may name a block of its
        // shard (a handler moved it, e.g. a released OSWaitRendezvous).
        if (cpu.import_pending != 0 && sliceinline::pending_stop()) {
            cpu.native_instruction_endpoint = cpu.instruction_count;
            sliceinline::counters().pending_stops.fetch_add(1, std::memory_order_relaxed);
        }
        if (g_exit_causes_on) ++g_exit_causes.direct_misses;
        return false;
    }
    ++tls.exits->exits[execcount::kImport];
    ++tls.direct_calls;
    if (g_exit_causes_on) {
        ++g_exit_causes.imports;
        ++g_exit_causes.direct_imports;
    }
    // The lean loop's next iteration returns to run_slice while a patch bypass
    // is pending; so does the chain.
    return tls.bypass.cpu == nullptr;
}

int Executor::swhd_call_import(CPUContext& cpu, uint32_t active_thread, std::optional<ExecutionStop>& stop) {
    (void)active_thread;
    cpu.import_tls = tls_cache_enabled() ? static_cast<void*>(&t_import_tls) : nullptr;
    ImportTls& tls = import_tls(cpu);
    if ((cpu.pc & 3) != 0) return 0;
    // The lean loop's import path (GX2 lean bindings, hot fast handlers, mutex thin, small copies, leaf imports),
    // with the same per-thread decisions as lean_dispatch.
    const bool imports = lean_import_enabled() && !trace_enabled_ && lean_import_diag_clear();
    if (imports) {
        const bool leaf_imports = leafimport::enabled() && !startup_trace::enabled();
        const bool mem_ungated = memfree::enabled() && !startup_trace::enabled();
        const bool mutex_thin = mutexthin::enabled() && !startup_trace::enabled();
        tls.pending = 0;
        bool handled = false;
        try {
            handled = lean_import_one(cpu, leaf_imports, mem_ungated, mutex_thin, tls);
        } catch (const GuestFault& fault) {
            tls.pending = 0;
            stop = with_faulting_word(make_guest_fault_stop(fault, cpu));
            return 3;
        }
        if (handled) {
            ++execcount::local().exits[execcount::kImport];
            return 1;
        }
        const uint8_t pending = tls.pending;
        tls.pending = 0;
        if (pending == 1) {
            stop = make_stop(StopCategory::guest_exit, "guest requested exit", cpu);
            return 3;
        }
        if (pending == 2) return 2;
    }
    // The full path (no lean binding, or the lean path is off).
    const ImportTarget* import_target = nullptr;
    const HleHandler* import_handler = nullptr;
    lookup_import_cached(cpu.pc, import_target, import_handler);  // also the import's GX2 gate kind (nxgate)
    if (import_target == nullptr || import_handler == nullptr) return 0;
    cpu.current_instruction.reset();
    struct Gate {
        HleGate* gate;
        explicit Gate(HleGate* g) : gate(g) {
            if (gate != nullptr) gate->enter();
        }
        ~Gate() {
            if (gate != nullptr) gate->leave();
        }
    };
    HleAction action;
    {
        Gate gate{hle_gate_};
        framecost::census_hit(cpu.lr);
        try {
            action = (*import_handler)(cpu, image_.memory);
        } catch (const GuestFault& fault) {
            stop = with_faulting_word(make_guest_fault_stop(fault, cpu));
            return 3;
        }
    }
    ++execcount::local().exits[execcount::kImport];
    if (!cpu.running || action == HleAction::exit) {
        cpu.running = false;
        stop = make_stop(StopCategory::guest_exit, "guest requested exit", cpu);
        return 3;
    }
    if (action == HleAction::reschedule) return 2;
    if (action != HleAction::resume) cpu.pc = cpu.lr;
    return 1;
}

int Executor::swhd_step(CPUContext& cpu, std::optional<ExecutionStop>& stop, uint32_t budget) {
    // Up to `budget` instructions of the normal path (shards, else the interpreter): code the module has no entry
    // for, e.g. the rest of a function a loaded state stopped in. It ends at a block boundary past the budget or at
    // a stop address (a tier sentinel). thread 0: the SWHD hook stays out. 1 ran, 2 reschedule, 3 terminal.
    // A registered native block at pc (a native hook such as BpeLoop / TaskWait, or a native-TU block) must fit the
    // step, or run_slice hands it to the interpreter: with one-block steps (NWIIU_SWHD_STEP=1) every hook on the
    // normal path was skipped (w51: the loaded job poller decompressed through BpeLoop 02BBBB04 in the interpreter,
    // 86 M steps, 570-600 ms frames; its TaskWait hook never parked). A block admitted by the wider budget still
    // ends the slice right after it (run_slice: endpoint = count + that block).
    uint64_t step = budget == 0 ? 1 : budget;
    // Not when a bypass is pending for this pc: run_slice then hands the block to the interpreter, which must not
    // get the wider budget (a one-block run must not pass a real-address sentinel).
    const PatchBypass& pending = t_import_tls.bypass;
    if ((cpu.pc & 3) == 0 && !(pending.cpu == &cpu && pending.pc == cpu.pc))
        if (const auto* native = aligned_native(native_pages_, cpu.pc);
            native != nullptr && native->instruction_count > step)
            step = native->instruction_count;
    struct EntryStop {
        explicit EntryStop(bool on) { t_swhd_entry_stop = on ? &swhd::is_module_entry : nullptr; }
        ~EntryStop() { t_swhd_entry_stop = nullptr; }
    } entry_stop{step > 1};
    auto slice = run_slice(cpu, cpu.instruction_count + step, 0);
    if (slice.category == SliceCategory::terminal) {
        stop = std::move(slice.terminal);
        if (!stop) stop = make_stop(StopCategory::guest_exit, "guest requested exit", cpu);
        return 3;
    }
    if (slice.category == SliceCategory::reschedule) return swhd_stops_.contains(cpu.pc) ? 1 : 2;
    return 1;
}

void Executor::swhd_add_stops(uint32_t base, uint32_t count, uint32_t stride) {
    if (swhd_stops_.contains(base)) return;  // done (prepare_executor at construction, then on())
    const uint32_t page = base & ~0xFFFu;
    const uint32_t end = (base + count * stride + 0xFFFu) & ~0xFFFu;
    try {
        image_.memory.map(page, end - page, MemoryPermissions{true, false, true});
    } catch (const std::exception&) {
        // already mapped (a second call for a neighbouring range)
    }
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t a = base + i * stride;
        if (!swhd_stops_.insert(a).second) continue;
        if (!image_.imports.emplace(a, ImportTarget{"swhd", "stop"}).second ||
            !hle_handlers_.emplace(a, [](CPUContext&, GuestMemory&) { return HleAction::reschedule; }).second)
            throw std::logic_error("SWHD stop address collides with an import or HLE handler");
    }
}

// cschain F1 (NWIIU_NATIVE_CHAIN): the next transfer after a native dispatch,
// without the diagnostic preamble of a full run_slice iteration. Every test the
// full iteration makes before a native dispatch is made here in the same order
// (running, budget, registered native, patch bypass, block fits); anything
// else (import, interpreter fallback, unaligned pc, pending bypass, a dispatch
// that made no progress) returns to run_slice, which decides exactly as before.
// So instruction_count at every block boundary and every slice end is
// unchanged. Callers hold the GuestFault try region.
void Executor::lean_dispatch(CPUContext& cpu, uint64_t endpoint,
                             uint64_t& dispatches) {
    // NWIIU_NX_TLS_CACHE: cpu.import_tls (published by run_slice), else TLS.
    ImportTls& tls = import_tls(cpu);
    // nximport: the block run_slice entered ended in a direct import that ends
    // the chain (cpu.import_pending): same state as this loop handling it.
    if (cpu.import_pending != 0) [[unlikely]] {
        take_import_pending(cpu, tls);
        return;
    }
    const PatchBypass& bypass = tls.bypass;
    const bool direct = native_chain_ >= 2;
    const bool pinned_direct = pinned_blocks_;
    GuestMemory& memory = image_.memory;
    // pm19 NWIIU_LEAN_IMPORT: an import call is handled in this loop with the
    // same steps, in the same order, as the full run_slice iteration makes for
    // it when every per-dispatch diagnostic is off (running, budget, lookup,
    // gate, handler, action, return through lr). Anything else (no handler,
    // unaligned pc, the interpreter) still returns to run_slice.
    const bool imports = lean_import_enabled() && !trace_enabled_ &&
                         lean_import_diag_clear();
    // nximport: gate-free leaf imports need the import cache (the binding
    // carries the class) and no handler wrapper that records shared state.
    const bool leaf_imports = imports && leafimport::enabled() &&
                              !startup_trace::enabled();
    // nxmemfree NWIIU_NX_MEM_UNGATED (mem_ungated.h): copies that cannot
    // touch the recorded display-list table run without the gate.
    const bool mem_ungated = imports && memfree::enabled() &&
                             !startup_trace::enabled();
    // nxmutex NWIIU_NX_MUTEX_THIN (mutex_thin.h): uncontended mutex lock / unlock / trylock without the gate.
    const bool mutex_thin = imports && mutexthin::enabled() && !startup_trace::enabled();
    const bool causes = g_exit_causes_on;
    auto& local_counts = execcount::local();
    auto& ec = local_counts.exits;
    bool after_import = false;
    while (cpu.running) {
        const uint64_t count = cpu.instruction_count;
        const uint32_t pc = cpu.pc;
        // Exits that return to run_slice (slice end, no fit, unknown pc, bypass) are counted there once.
        // nxguest --bail-miss: the last block left before an access it could
        // not do inline; run_slice interprets that instruction.
        if (count >= endpoint || (pc & 3) != 0 || cpu.native_bail) {
            if (causes) ++(count >= endpoint ? g_exit_causes.end_budget : g_exit_causes.end_other);
            return;
        }
        const auto* entry = aligned_native(native_pages_, pc);
        if (!entry) {
            if (imports && lean_import_one(cpu, leaf_imports, mem_ungated, mutex_thin, tls)) {
                ++ec[execcount::kImport];
                if (causes) ++g_exit_causes.imports;
                after_import = true;
                continue;
            }
            if (causes) ++g_exit_causes.end_other;
            return;
        }
        const auto& next = *entry;
        if (next.instruction_count > endpoint - count ||
            bypass.cpu != nullptr) {
            if (causes) ++(bypass.cpu == nullptr ? g_exit_causes.end_budget : g_exit_causes.end_other);
            return;
        }
        ++ec[execcount::classify_arrival(pc, cpu.lr, cpu.ctr)];
        ++dispatches;
        // nxctxkeep: the slice has room (tested above) but the context's published endpoint is passed, so the
        // block runs unchained (pin::entry_budget = kNoChain): a context restore put a stale one back.
        const bool stale = count >= cpu.native_instruction_endpoint;
        local_counts.stale += stale;
        if (causes) {
            g_exit_causes.stale_entries += stale;
            ++(after_import ? g_exit_causes.after_import
               : pc == cpu.lr ? g_exit_causes.ret
               : pc == cpu.ctr ? g_exit_causes.ctr : g_exit_causes.other);
            after_import = false;
        }
        cpu.current_instruction.reset();
        // The shard dispatcher's own entry tests for this block: a runtime
        // patch in its range sends it back (the dispatcher returns), a hook
        // address is a patch entry without `block`, and the relocated-word
        // checks only apply without an executor.
        const auto target = select_native_entry(
            direct && !trace_enabled_, pc, next.instruction_count, next.block,
            native_patch_overlap, [&] { return next.thunk; });
        if (pinned_direct && target == next.block)
            call_pinned(target, cpu, memory);
        else
            target(cpu, memory);
        if (cpu.import_pending != 0) [[unlikely]] {  // nximport: a direct import ended the chain
            if (causes) ++g_exit_causes.end_other;
            take_import_pending(cpu, tls);
            return;
        }
        if (cpu.pc == pc && cpu.instruction_count == count) {
            return;
        }
    }
}

ExecutionSlice Executor::run_slice(
    CPUContext& cpu, uint64_t absolute_instruction_endpoint) {
    return run_slice(cpu, absolute_instruction_endpoint, 0);
}

ExecutionSlice Executor::run_slice(
    CPUContext& cpu, uint64_t absolute_instruction_endpoint,
    uint32_t active_thread) {
    // macyoshi-swhdcpu NWIIU_SWHD_CPU=1 (runtime/swhd_cpu.h): the thread runs the SWHD translation on its fiber.
    if (swhd::maybe() && active_thread != 0) [[unlikely]] {
        if (swhd::on(*this, image_.memory))
            return swhd::run_slice(*this, cpu, absolute_instruction_endpoint, active_thread);
    }
    static std::unordered_map<uint32_t, uint64_t> opening_profile;
    const bool profile_opening =
        NWII_CACHED_GETENV("NWIIU_OPEN_PROFILE") != nullptr;
    const auto terminal = [this, active_thread,
                           profile_opening](ExecutionStop stop) {
        snapshot_trace(stop, active_thread);
        if (profile_opening) {
            std::vector<std::pair<uint64_t, uint32_t>> profile;
            profile.reserve(opening_profile.size());
            for (const auto& [pc, count] : opening_profile) {
                profile.emplace_back(count, pc);
            }
            std::ranges::sort(profile, std::greater{});
            std::fprintf(stderr, "OPEN PROFILE\n");
            for (size_t i = 0; i < std::min<size_t>(64, profile.size()); ++i) {
                std::fprintf(stderr, " %08X %llu\n", profile[i].second,
                             static_cast<unsigned long long>(profile[i].first));
            }
        }
        return ExecutionSlice{SliceCategory::terminal, std::move(stop)};
    };
    // Counted locally and published once per slice: a shared counter bumped
    // per block would bounce a cache line between host core threads.
    struct CountFlush {
        Executor& self;
        const CPUContext& cpu;
        uint32_t thread;
        uint64_t start_instructions;
        uint64_t dispatches{};
        uint64_t fallbacks{};
        uint64_t hle_calls{};   // cshotspot NWIIU_GUEST_CENSUS
        uint64_t interp_steps{};
        uint64_t gx2_ns{};
        uint64_t hle_other_ns{};
        ~CountFlush() {
            if (execcount::batch_on().load(std::memory_order_relaxed)) {  // nxswhd49 NWIIU_NX_SLICE_BATCH
                execcount::flush_slice_batched(self.native_dispatch_count_, self.native_fallback_count_, dispatches,
                                               fallbacks, thread, cpu.instruction_count - start_instructions,
                                               interp_steps);
            } else {
                self.native_dispatch_count_.fetch_add(dispatches, std::memory_order_relaxed);
                self.native_fallback_count_.fetch_add(fallbacks, std::memory_order_relaxed);
                execcount::flush_slice(thread, cpu.instruction_count - start_instructions, interp_steps);
            }
            if (framecost::guest_census_on()) {
                framecost::guest_census().add(
                    thread, {cpu.instruction_count - start_instructions,
                             dispatches, fallbacks, hle_calls, interp_steps,
                             1, gx2_ns, hle_other_ns});
            }
        }
    } counts{*this, cpu, active_thread, cpu.instruction_count};
    framecost::PcSampleScope sample_scope;
    struct HostPcThread {  // cshotspot NWIIU_HOSTPC_SAMPLE: tag samples with the guest thread
        bool on;
        HostPcThread(uint32_t thread) : on(hostpc::configured()) {
            if (on) hostpc::current_guest_thread().store(thread, std::memory_order_relaxed);
        }
        ~HostPcThread() {
            if (on) hostpc::current_guest_thread().store(0, std::memory_order_relaxed);
        }
    } host_pc_thread{active_thread};
    struct SpikeSampleThread {  // lock60b NWIIU_SPIKE_SAMPLE: the guest thread this host thread runs
        bool on;
        SpikeSampleThread(uint32_t thread, const CPUContext& c) : on(spikesample::configured()) {
            if (on) spikesample::on_slice(thread, &c.pc, &c.lr);
        }
        ~SpikeSampleThread() {
            if (on) spikesample::on_slice(0);
        }
    } spike_sample_thread{active_thread, cpu};
    // wwhd2 NWIIU_EXEC_PROFILE: per-PC dispatch counts (runtime/exec_profile.h).
    static execprofile::ExecProfile* const exec_profile = execprofile::global();
    // hotcold NWIIU_EXEC_PROFILE_BLOCKS: one block per dispatch (complete counts).
    static const bool profile_blocks = execprofile::per_block();
    static execprofile::FallbackProfile fallback(
        std::getenv("NWIIU_FALLBACK_PROFILE"), std::getenv("NWIIU_FALLBACK_WINDOW"),
        guestcores::parallel() ? "1" : "0");
    auto* interpreted = fallback.enabled()
        ? fallback.begin_slice(oplog::swap_counter().load(std::memory_order_relaxed))
        : nullptr;
    // cschain F1: per-slice, so a test can flip the mode between slices.
    const bool lean = native_chain_ != 0 && !sample_scope.enabled &&
                      !profile_opening && exec_profile == nullptr;
    // Keep the existing interpreter and guest accounting. Skip the outer
    // diagnostics/import dispatch only while each next PC is provably ordinary.
    // asa-unityperf: 1 = below the first import, 2 = every import-free span (interp_chain.h).
    const int chain_mode = interpchain::mode();
    const bool chain_steps = chain_mode != 0 && lean && !trace_enabled_ &&
                             lean_import_diag_clear() && !pclog::config().enabled();
    const uint64_t swhd_first_count = cpu.instruction_count;
    while (true) {
        // Enablement is process-cached; avoid the helper call and argument
        // loads on every dispatched block when PC sampling is disabled.
        if (sample_scope.enabled) {
            framecost::pc_sample_target(cpu.pc, cpu.lr, active_thread);
        }
        if (exec_profile != nullptr) [[unlikely]] {
            exec_profile->hit(cpu.pc);
            exec_profile->maybe_write(execprofile::global_path());
        }
        if (!cpu.running) {
            return terminal(make_stop(StopCategory::guest_exit,
                                      "guest requested exit", cpu));
        }
        if (cpu.instruction_count >= absolute_instruction_endpoint) {
            ++execcount::local().exits[execcount::kSliceEnd];
            return {SliceCategory::quantum, std::nullopt};
        }
        if (t_swhd_entry_stop != nullptr && cpu.instruction_count != swhd_first_count && t_swhd_entry_stop(cpu.pc)) [[unlikely]]
            return {SliceCategory::quantum, std::nullopt};  // a SWHD normal-path step reached a module entry
        // NWIIU_DISPATCH_RING=1 keeps the last 6000 dispatches
        // and prints them when a guest fault stops execution.
        {
            static const bool ring_on =
                NWII_CACHED_GETENV("NWIIU_DISPATCH_RING") != nullptr;
            if (ring_on) {
                struct Entry {
                    uint32_t pc, r1, lr, r3, r23, r24, r25, thread;
                    uint32_t r9, r28, r29, r31;
                };
                static const bool signal_installed = [] {
                    return std::signal(SIGUSR1, [](int) {
                               nwii_ring_dump_req.store(
                                   true, std::memory_order_relaxed);
                           }) != SIG_ERR;
                }();
                static_cast<void>(signal_installed);
                static thread_local Entry ring[6000];
                static thread_local uint32_t head = 0;
                static thread_local bool dumped = false;
                ring[head++ % 6000] = {cpu.pc,      cpu.gpr[1],  cpu.lr,
                                       cpu.gpr[3],  cpu.gpr[23], cpu.gpr[24],
                                       cpu.gpr[25], active_thread,
                                       cpu.gpr[9],  cpu.gpr[28], cpu.gpr[29],
                                       cpu.gpr[31]};
                if (nwii_ring_dump_req.exchange(false,
                                                std::memory_order_relaxed)) {
                    std::fprintf(stderr, "SIGDUMP pc=%08X lr=%08X th=%u\n", cpu.pc, cpu.lr, active_thread);
                    if (const char* dr = std::getenv("NWIIU_DUMP_RANGE")) {
                        unsigned lo = 0, hi = 0;
                        if (std::sscanf(dr, "%x-%x", &lo, &hi) == 2 && hi >= lo)
                            for (uint64_t a = lo; a < hi; a += 16) {
                                std::fprintf(stderr, "DUMP %08X:",
                                             static_cast<uint32_t>(a));
                                for (uint32_t k = 0; k < 16 && a + k < hi; ++k) std::fprintf(stderr, " %02X", image_.memory.read8(static_cast<uint32_t>(a + k), 0));
                                std::fputc(10, stderr);
                            }
                    }
                    uint32_t n = cpu.gpr[29] ? image_.memory.read32(cpu.gpr[29], cpu.pc) : 0;
                    for (int k = 0; k < 40 && n; ++k) { std::fprintf(stderr, "LIST node=%08X next=%08X ent=%08X\n", n, image_.memory.read32(n + 4, cpu.pc), image_.memory.read32(n + 8, cpu.pc)); n = image_.memory.read32(n + 4, cpu.pc); }
                    for (uint32_t i = 0; i < 6000; ++i) {
                        const Entry& entry = ring[(head + i) % 6000];
                        std::fprintf(stderr,
                                     "SRING pc=%08X r1=%08X lr=%08X "
                                     "r3=%08X r9=%08X r28=%08X r29=%08X "
                                     "r31=%08X th=%u\n",
                                     entry.pc, entry.r1, entry.lr, entry.r3,
                                     entry.r9, entry.r28, entry.r29,
                                     entry.r31, entry.thread);
                    }
                }
                if (cpu.pc == 0 && !dumped) {
                    dumped = true;
                    if (const char* dr = std::getenv("NWIIU_DUMP_RANGE")) {
                        unsigned lo = 0, hi = 0;
                        if (std::sscanf(dr, "%x-%x", &lo, &hi) == 2 && hi >= lo) {
                            for (uint64_t a = lo; a < hi; a += 16) {
                                std::fprintf(stderr, "DUMP %08X:",
                                             static_cast<uint32_t>(a));
                                for (uint32_t k = 0; k < 16 && a + k < hi; ++k)
                                    std::fprintf(stderr, " %02X", image_.memory.read8(static_cast<uint32_t>(a + k), 0));
                                std::fputc('\n', stderr);
                            }
                        }
                    }
                    for (uint32_t i = 0; i < 6000; ++i) {
                        const Entry& entry = ring[(head + i) % 6000];
                        std::fprintf(stderr,
                                     "RING pc=%08X r1=%08X lr=%08X "
                                     "r3=%08X r23=%08X r24=%08X r25=%08X "
                                     "th=%u\n",
                                     entry.pc, entry.r1, entry.lr, entry.r3,
                                     entry.r23, entry.r24, entry.r25,
                                     entry.thread);
                    }
                }
            }
        }
        // NWIIU_WATCH_RANGE=lo-hi (hex) reports every change to the
        // words in the range with the PC of the dispatch that caused it.
        {
            static thread_local uint32_t w_lo = 0, w_hi = 0;
            static thread_local bool w_init = false;
            static thread_local uint32_t w_prev[256];
            static thread_local uint32_t w_prev_pc = 0, w_count = 0;
            if (!w_init) {
                w_init = true;
                if (const char* e = std::getenv("NWIIU_WATCH_RANGE")) {
                    unsigned lo = 0, hi = 0;
                    if (std::sscanf(e, "%x-%x", &lo, &hi) == 2 && hi > lo &&
                        (hi - lo) / 4 <= 256) {
                        w_lo = lo; w_hi = hi;
                        for (uint32_t a = lo; a < hi; a += 4)
                            w_prev[(a - lo) / 4] = image_.memory.read32(a, 0);
                    }
                }
            }
            if (w_hi != 0) {
                for (uint32_t a = w_lo; a < w_hi; a += 4) {
                    const uint32_t v = image_.memory.read32(a, cpu.pc);
                    if (v != w_prev[(a - w_lo) / 4]) {
                        if (w_count++ < 4000) {
                            std::fprintf(stderr,
                                "WATCH addr=%08X %08X->%08X prev_entry_pc=%08X pc=%08X lr=%08X r1=%08X insn=%llu\n",
                                a, w_prev[(a - w_lo) / 4], v, w_prev_pc, cpu.pc, cpu.lr, cpu.gpr[1],
                                static_cast<unsigned long long>(cpu.instruction_count));
                        }
                        w_prev[(a - w_lo) / 4] = v;
                    }
                }
                w_prev_pc = cpu.pc;
            }
        }
        // zgfx2 NWIIU_PC_LOG (runtime/pc_log.h): registers + guest backtrace
        // at listed PCs.
        {
            static const pclog::Config& pl = pclog::config();
            if (pl.enabled()) [[unlikely]] {
                if (const int idx = pl.index_of(cpu.pc); idx >= 0) {
                    static std::array<std::atomic<uint64_t>, 16> pl_hits{};
                    const uint64_t n = pl_hits[static_cast<size_t>(idx)].fetch_add(
                                           1, std::memory_order_relaxed) + 1;
                    if (pl.should_log(n)) {
                        pclog::Hit hit;
                        hit.pc = cpu.pc; hit.lr = cpu.lr; hit.thread = active_thread;
                        hit.n = n; hit.gpr = cpu.gpr.data();
                        const auto& mem = image_.memory;
                        const std::string line = pclog::format(
                            pl, hit,
                            [&mem](uint32_t a) -> uint32_t {
                                try { return mem.read32(a, 0); } catch (...) { return 0; }
                            },
                            [&mem](uint32_t a) -> uint8_t {
                                try { return mem.read8(a, 0); } catch (...) { return 0; }
                            });
                        std::fprintf(stderr, "%s\n", line.c_str());
                    }
                }
            }
        }
        static thread_local std::unordered_map<uint32_t, uint64_t>
            logo_phase_calls;
        if (NWII_CACHED_GETENV("NWIIU_OPEN_TRACE") != nullptr &&
            (cpu.pc == 0x025AC1D4 || cpu.pc == 0x025AC3B8 ||
             cpu.pc == 0x025AC494 || cpu.pc == 0x025AC5E0)) {
            const uint64_t calls = ++logo_phase_calls[cpu.pc];
            if (calls == 1 || calls % 64 == 0) {
                std::fprintf(stderr,
                             "LOGO-PHASE pc=%08X call=%llu object=%08X"
                             " phase=%08X\n",
                             cpu.pc, static_cast<unsigned long long>(calls),
                             cpu.gpr[3],
                             image_.memory.read32(cpu.gpr[3] + 0x1C8,
                                                  cpu.pc));
            }
        }
        static thread_local uint64_t logo_phase_returns = 0;
        if (NWII_CACHED_GETENV("NWIIU_OPEN_TRACE") != nullptr &&
            cpu.pc == 0x02019FAC) {
            const uint64_t calls = logo_phase_returns++;
            if (calls < 10 || calls % 4096 == 0) {
                std::fprintf(stderr,
                             "LOGO-RETURN n=%llu value=%u request=%08X"
                             " table=%08X index=%u\n",
                             static_cast<unsigned long long>(calls),
                             cpu.gpr[3], cpu.gpr[31],
                             image_.memory.read32(cpu.gpr[31], cpu.pc),
                             image_.memory.read32(cpu.gpr[31] + 4, cpu.pc));
            }
        }

        if (profile_opening && cpu.current_instruction &&
            (*cpu.current_instruction & 0xFC0007FEu) == 0x4C000420u &&
            cpu.pc >= 0x02000000 && cpu.pc < 0x02900000) {
            if (++opening_profile[cpu.pc] == 64) {
                const size_t previous =
                    (cpu.history_cursor + cpu.pc_history.size() - 1) %
                    cpu.pc_history.size();
                std::fprintf(stderr, "INDIRECT %08X from=%08X\n", cpu.pc,
                             cpu.pc_history[previous]);
            }
        }
        RegisteredNative* native = nullptr;
        if ((cpu.pc & 3) == 0) {
            native = aligned_native(native_pages_, cpu.pc);
        } else if (const auto found = unaligned_native_thunks_.find(cpu.pc);
                   found != unaligned_native_thunks_.end()) {
            native = &found->second;
        }
        if (native != nullptr && consume_patch_bypass(cpu, cpu.pc)) {
            native = nullptr;  // a hook handed this dispatch to the guest code
        }
        if (cpu.native_bail) {  // nxguest --bail-miss: this instruction goes to the interpreter
            cpu.native_bail = 0;
            if (g_exit_causes_on) {
                ++g_exit_causes.bails;
                const int cls = image_.memory.miss_class(cpu.bail_address, cpu.bail_access & 0x7Fu,
                                                         (cpu.bail_access & 0x80u) != 0);
                ++g_exit_causes.bail_class[cls];
                static uint32_t page_votes[64]{};
                static uint32_t page_keys[64]{};
                if ((g_exit_causes.bails & 15) == 0) {
                    const uint32_t page = cpu.bail_address >> 12;
                    auto& key = page_keys[page & 63];
                    if (key != page) { key = page; page_votes[page & 63] = 0; }
                    if (++page_votes[page & 63] > page_votes[g_exit_causes.bail_page & 63] ||
                        page_keys[g_exit_causes.bail_page & 63] != g_exit_causes.bail_page)
                        g_exit_causes.bail_page = page;
                }
            }
            native = nullptr;
        }
        const uint64_t slice_left = absolute_instruction_endpoint - cpu.instruction_count;
        if (native != nullptr &&
            native->instruction_count <= slice_left + slice_slack_) {
            ++counts.dispatches;
            const uint32_t entry_pc = cpu.pc;
            const uint64_t entry_count = cpu.instruction_count;
            ++execcount::local().exits[execcount::classify_arrival(cpu.pc, cpu.lr, cpu.ctr)];
            cpu.current_instruction.reset();
            // nxspeed: a block admitted by NWIIU_SLICE_SLACK gets an endpoint that covers exactly that block.
            // The plain generator's shard dispatcher re-tests `size > endpoint - count` and returned without
            // running anything when only the executor knew about the slack: same pc, same count, dispatched
            // again, for ever (the nxperf start-up livelock). Ending at count + size also stops chained tails
            // and the dispatcher loop right after that one block.
            cpu.native_instruction_endpoint =
                native->instruction_count > slice_left
                    ? cpu.instruction_count + native->instruction_count
                    : absolute_instruction_endpoint;
            cpu.native_executor = this;
            // nxguest: --fast-guard bound and --indirect-chain table for this
            // dispatch (block_chain.h chain_fast / indirect_target).
            publish_chain_bound(cpu);
            if (cover_chain_ && cpu.chain_endpoint == 0 && cover_chain_bound_ok()) {
                cpu.chain_endpoint = cpu.native_instruction_endpoint;
            }
            cpu.chain_pages = indirect_chain_ && lean && native_chain_ >= 2 &&
                                      !trace_enabled_ && cpu.chain_endpoint != 0
                                  ? static_cast<const void*>(chain_directory_.data())
                                  : nullptr;
            // nxcode: the directory holds pinned bodies exactly when this
            // executor registered them (NWIIU_PINNED_ENTRY=1, pinned build).
            // nxtsantri: every host worker stores here at each dispatch, all the same value (one module per
            // process); relaxed atomic (the same strb/ldrb on arm64) so the concurrent stores are not a data race.
            __atomic_store_n(&pin::g_table_pinned, pinned_blocks_, __ATOMIC_RELAXED);
            cpu.chain_pinned = pinned_blocks_ ? cpu.chain_pages : nullptr;  // nxleafblk --lean-chain
            // nximport NWIIU_NX_TLS_CACHE: this thread's import state for the
            // lean loop and the direct path of this dispatch.
            cpu.import_tls = tls_cache_enabled() ? static_cast<void*>(&t_import_tls) : nullptr;
            ImportTls& tls = import_tls(cpu);
            // nximport --direct-imports: blocks may run an import in place
            // exactly while the lean loop below would handle it (lean import
            // path on, pinned direct entry with the table published: the
            // chain's indirect exits are the loop's own decisions). Disarmed
            // when this dispatch ends, so no other caller of a block sees it.
            struct DirectArm {
                CPUContext& cpu;
                ~DirectArm() { cpu.import_direct = nullptr; }
            } direct_arm{cpu};
            cpu.import_direct = cpu.chain_pinned != nullptr && direct_imports_enabled() &&
                                        lean_import_enabled() && lean_import_diag_clear()
                                    ? this
                                    : nullptr;
            if (cpu.import_direct != nullptr) {
                tls.direct_leaf = leafimport::enabled() && !startup_trace::enabled();
                tls.direct_mem = memfree::enabled() && !startup_trace::enabled();
                tls.direct_mutex = mutexthin::enabled() && !startup_trace::enabled();
                tls.exits = &execcount::local();
            }
            try {
                // Apply the same guard at slice entry as at every successor.
                const auto target = select_native_entry(
                    ((lean && native_chain_ >= 2) || profile_blocks) &&
                        !trace_enabled_ &&
                        !(cpu.pc & 3) && tls.bypass.cpu == nullptr,
                    cpu.pc, native->instruction_count, native->block,
                    native_patch_overlap, [&] { return native->thunk; });
                if (pinned_blocks_ && target == native->block)
                    call_pinned(target, cpu, image_.memory);
                else
                    target(cpu, image_.memory);
                if (lean) {
                    lean_dispatch(cpu, absolute_instruction_endpoint,
                                  counts.dispatches);
                    if (tls.pending != 0) {
                        const uint8_t pending = tls.pending;
                        tls.pending = 0;
                        if (pending == 1) {
                            return terminal(make_stop(
                                StopCategory::guest_exit,
                                "guest requested exit", cpu));
                        }
                        return {SliceCategory::reschedule, std::nullopt};
                    }
                }
            } catch (const GuestFault& fault) {
                if (NWII_CACHED_GETENV("NWIIU_STOP_CONTEXT") != nullptr) {
                    for (const uint32_t base : {cpu.gpr[10], cpu.gpr[12]}) {
                        std::fprintf(stderr, "FAULT_MEMORY base=%08X", base);
                        const uint32_t start = base & ~uint32_t{0x1F};
                        for (uint32_t offset = 0; offset < 0x60; offset += 4) {
                            uint32_t value = 0;
                            try {
                                value = image_.memory.read32(start + offset,
                                                             cpu.pc);
                            } catch (const GuestFault&) {
                                break;
                            }
                            std::fprintf(stderr, " %08X:%08X", start + offset,
                                         value);
                        }
                        std::fputc('\n', stderr);
                    }
                    uint32_t frame = cpu.gpr[1];
                    for (uint32_t depth = 0; depth < 12; ++depth) {
                        try {
                            const uint32_t caller =
                                image_.memory.read32(frame, cpu.pc);
                            if (caller <= frame || caller - frame > 0x100000) {
                                break;
                            }
                            const uint32_t return_address =
                                image_.memory.read32(caller + 4, cpu.pc);
                            std::fprintf(stderr,
                                         "FAULT_STACK depth=%u frame=%08X "
                                         "caller=%08X return=%08X\n",
                                         depth, frame, caller, return_address);
                            if (depth == 0) {
                                std::fprintf(stderr,
                                             "FAULT_CALLER_WORDS base=%08X",
                                             caller);
                                for (uint32_t offset = 0; offset < 0x50;
                                     offset += 4) {
                                    const uint32_t value =
                                        image_.memory.read32(caller + offset,
                                                             cpu.pc);
                                    std::fprintf(stderr, " %08X:%08X",
                                                 caller + offset, value);
                                }
                                std::fputc('\n', stderr);
                            }
                            frame = caller;
                        } catch (const GuestFault&) {
                            break;
                        }
                    }
                }
                return terminal(with_faulting_word(
                    make_guest_fault_stop(fault, cpu)));
            }
            // map60: a block whose range holds a runtime code patch
            // (patch_guard.h) refuses at entry and makes no progress. With a
            // host that interprets refused blocks (the Cemu static module)
            // that is enough; here the loop would re-dispatch the same
            // refusing block forever (P1_on hang 2026-12-22). Fall through to
            // the interpreter for this pc instead. A hook that handed the
            // dispatch back (request_patch_bypass) keeps its own path.
            if (!(cpu.running && cpu.pc == entry_pc &&
                  cpu.instruction_count == entry_count &&
                  t_import_tls.bypass.cpu == nullptr &&
                  native_patch_overlap(entry_pc,
                                       static_cast<uint32_t>(
                                           native->instruction_count)))) {
                continue;
            }
        }
        if (native != nullptr) {
            ++counts.fallbacks;
            ++execcount::local().exits[execcount::kNoFit];
        }

        const ImportTarget* import_target = nullptr;
        const HleHandler* import_handler = nullptr;
        if (gx2lean::on(gx2lean::kImport)) {
            lookup_import_cached(cpu.pc, import_target, import_handler);
        } else if (const auto import = image_.imports.find(cpu.pc);
                   import != image_.imports.end()) {
            gx2gate::t_kind = gx2gate::kNone;
            import_target = &import->second;
            if (const auto handler = hle_handlers_.find(cpu.pc);
                handler != hle_handlers_.end()) {
                import_handler = &handler->second;
            }
        }
        if (import_target != nullptr) {
            if (import_handler == nullptr) {
                auto stop = make_stop(StopCategory::missing_hle,
                                      "unimplemented Cafe import", cpu);
                stop.module = (*import_target).module;
                stop.symbol = (*import_target).symbol;
                std::copy_n(cpu.gpr.begin() + 3, stop.argument_gprs.size(),
                            stop.argument_gprs.begin());
                return terminal(std::move(stop));
            }
            cpu.current_instruction.reset();
            // nxmpexit NWIIU_NX_EXIT_FAST: an MP task end (sync return) without the gate (exit_fast.h).
            if (exitfast::return_pc().load(std::memory_order_relaxed) == cpu.pc) {
                bool taken = false;
                try {
                    taken = exitfast::try_fast(cpu, cpu.pc);
                } catch (const GuestFault& fault) {
                    return terminal(with_faulting_word(make_guest_fault_stop(fault, cpu)));
                }
                if (taken) {
                    ++counts.hle_calls;
                    ++execcount::local().exits[execcount::kImport];
                    continue;
                }
            }
            struct GateScope {
                HleGate* gate;
                uint32_t pc, thread;
                const ImportTarget& import;
                bool profile;
                uint64_t start{}, acquired{}, ownership{};
                GateScope(HleGate* g, uint32_t address, uint32_t tid,
                          const ImportTarget& target)
                    : gate(g), pc(address), thread(tid), import(target),
                      profile(g != nullptr && hle_time_profile::enabled()) {
                    if (profile) start = hle_time_profile::now();
                    if (gate != nullptr) gate->enter();
                    if (profile) {
                        acquired = hle_time_profile::now();
                        ownership = hle_time_profile::ownership_time();
                    }
                }
                ~GateScope() {
                    uint64_t wall = 0, held = 0;
                    if (profile) {
                        wall = hle_time_profile::now() - acquired;
                        held = hle_time_profile::ownership_time() - ownership;
                    }
                    if (gate != nullptr) gate->leave();
                    if (profile) {
                        static thread_local HleTimingTotals totals;
                        totals.add(pc, thread, import, acquired-start, wall, held);
                    }
                }
            } gate_scope{[&]() -> HleGate* {
                             // nximports NWIIU_NX_AX_UNGATED: the same voice calls as the lean path, no gate.
                             if (hle_gate_ == nullptr || !axungated::enabled() || trace_enabled_ ||
                                 startup_trace::enabled() ||
                                 !axungated::free_import(import_target->module, import_target->symbol))
                                 return hle_gate_;
                             gx2gate::t_kind = gx2gate::kNone;
                             axungated::calls().fetch_add(1, std::memory_order_relaxed);
                             return nullptr;
                         }(),
                         cpu.pc, active_thread, (*import_target)};
            ++counts.hle_calls;
            ++execcount::local().exits[execcount::kImport];
            framecost::census_hit(cpu.lr);  // NWIIU_IMPORT_CENSUS (off: one compare)
            // NWIIU_IMPORT_TRACE=1 logs the first call of every import
            // (thread, lr) and a per-import call count table at exit.
            {
                static const bool import_trace =
                    NWII_CACHED_GETENV("NWIIU_IMPORT_TRACE") != nullptr;
                if (import_trace) {
                    struct Counts {
                        std::unordered_map<std::string, uint64_t> map;
                        ~Counts() {
                            for (const auto& e : map)
                                std::fprintf(stderr, "IMPCOUNT %s %llu\n",
                                             e.first.c_str(),
                                             static_cast<unsigned long long>(e.second));
                        }
                    };
                    static Counts counts;
                    const std::string key =
                        (*import_target).module + "::" + (*import_target).symbol;
                    if (counts.map[key]++ == 0) {
                        std::fprintf(stderr, "IMPFIRST %s thread=%u lr=%08X insn=%llu\n",
                                     key.c_str(), active_thread, cpu.lr,
                                     static_cast<unsigned long long>(cpu.instruction_count));
                    }
                }
            }
            const size_t trace_slot =
                trace_enter(cpu.pc, active_thread, (*import_target));
            HleAction action;
            const uint32_t import_pc = cpu.pc;  // nxprobes: handlers may move cpu.pc
            // cshotspot NWIIU_GUEST_CENSUS: wall time inside the handler
            struct HleTime {
                uint64_t* total;
                uint64_t t0;
                ~HleTime() {
                    if (total != nullptr) *total += framecost::now_ns() - t0;
                }
            } hle_time{nullptr, 0};
            // gx2lean NWIIU_HLE_CENSUS: per-import wall + draw time inside
            struct HleCensusScope {
                uint32_t thread = 0, pc = 0;
                const char* name = nullptr;
                uint64_t t0 = 0, d0 = 0;
                ~HleCensusScope() {
                    if (name != nullptr)
                        framecost::hle_census().add(thread, pc, name,
                                                    framecost::now_ns() - t0,
                                                    framecost::draw_ns_now() - d0);
                }
            } hle_census_scope;
            if (framecost::hle_census_on()) {
                hle_census_scope.thread = active_thread;
                hle_census_scope.pc = cpu.pc;
                hle_census_scope.name = (*import_target).symbol.c_str();
                hle_census_scope.d0 = framecost::draw_ns_now();
                hle_census_scope.t0 = framecost::now_ns();
            }
            if (framecost::guest_census_on()) {
                hle_time.total = (*import_target).module == "gx2"
                                     ? &counts.gx2_ns
                                     : &counts.hle_other_ns;
                hle_time.t0 = framecost::now_ns();
            }
            try {
                action = (*import_handler)(cpu, image_.memory);
            } catch (const GuestFault& fault) {
                return terminal(with_faulting_word(
                    make_guest_fault_stop(fault, cpu)));
            }
            if (!cpu.running || action == HleAction::exit) {
                cpu.running = false;
                return terminal(make_stop(StopCategory::guest_exit,
                                          "guest requested exit", cpu));
            }
            if (action == HleAction::reschedule) {
                sliceprobe::t_end_import = import_pc;
                return {SliceCategory::reschedule, std::nullopt};
            }
            if (trace_slot < kHleTraceCapacity) {
                hle_trace_[trace_slot].returned = true;
            }
            if (action != HleAction::resume) cpu.pc = cpu.lr;  // nxslice: resume = go on at cpu.pc
            continue;
        }


        ++execcount::local().exits[execcount::kOther];
        if (fallback_log::on()) fallback_log::step(cpu.pc, native != nullptr);  // nxperf
        try {
            ++counts.interp_steps;
            if (interpreted) [[unlikely]] interpreted->hit(cpu.pc);
            step(cpu);
            if (chain_steps) {
                // An import may change the table, so recompute its lower bound
                // after each trip through the full dispatcher. Never fold a
                // native boundary, even when its instruction budget is short.
                interpchain::Span span = chain_mode >= 2
                    ? interpchain::import_free_span(image_.imports, cpu.pc)
                    : interpchain::below_first_import(image_.imports);
                uint64_t chained = 0;
                while (cpu.running && cpu.instruction_count < absolute_instruction_endpoint &&
                       !(cpu.pc & 3u) && t_import_tls.bypass.cpu == nullptr) {
                    if (!span.contains(cpu.pc)) {
                        // Rule 2 follows a branch into another import-free span (a call into
                        // another module); an import address itself has an empty span.
                        if (chain_mode < 2) break;
                        span = interpchain::import_free_span(image_.imports, cpu.pc);
                        if (!span.contains(cpu.pc)) break;
                    }
                    if (aligned_native(native_pages_, cpu.pc)) break;
                    ++counts.interp_steps;
                    ++execcount::local().exits[execcount::kOther];
                    if (fallback_log::on()) fallback_log::step(cpu.pc, false);
                    if (interpreted) [[unlikely]] interpreted->hit(cpu.pc);
                    ++chained;
                    step(cpu);
                }
                if (chained != 0)
                    interpchain::chained_steps().fetch_add(chained, std::memory_order_relaxed);
            }
        } catch (const GuestFault& fault) {
            return terminal(with_faulting_word(
                make_guest_fault_stop(fault, cpu)));
        }
    }
}
} // namespace nwii::runtime
