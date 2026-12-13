#include "runtime/executor.h"
#include "runtime/native_lookup.h"
#include "runtime/patch_guard.h"
#include "runtime/mp10_import_bindings.h"
#include "runtime/mp10_execution_profile.h"
#include "runtime/rpl_blocks.h"
#include "runtime/env_cache.h"

#include "nwiiu/analyzer/ppc_instruction.h"
#include "runtime/ppc_semantics.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <csignal>
#include <ctime>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <time.h>
#include <utility>
#include <unordered_map>
#include <vector>

namespace nwii::runtime {
std::atomic<bool> nwii_ring_dump_req{false};
namespace {
constexpr uint64_t kGuestProfileSamplePeriod = 128;
constexpr size_t kGuestProfileMaxEdges = 2048;
constexpr size_t kGuestProfileMaxImports = 1024;
constexpr size_t kGuestProfileMaxModules = 128;
constexpr size_t kGuestProfilePrintEdges = 12;
constexpr size_t kGuestProfilePrintImports = 12;
constexpr size_t kGuestProfilePrintModules = 12;

struct GuestCodeRange {
    uint32_t begin{};
    uint64_t end{};
    std::string module;
};

std::vector<GuestCodeRange> guest_code_ranges;

enum class GuestExitReason : size_t {
    next_native,
    import,
    interpreter,
    budget,
    unaligned,
    guest_exit,
    diagnostic_guard,
    native_too_large,
    guest_fault,
    changed_block,
    missing_hle,
    guest_import_redirect,
    count,
};

constexpr std::array<const char*,
                     static_cast<size_t>(GuestExitReason::count)>
    kGuestExitNames{
        "next_native", "import", "interpreter", "budget", "unaligned",
        "guest_exit", "diagnostic_guard", "native_too_large", "guest_fault",
        "changed_block", "missing_hle", "guest_import_redirect"};

struct GuestModuleSample {
    uint64_t native_cpu_ns{};
    uint64_t native_guest_instructions{};
    uint64_t native_samples{};
    uint64_t interpreter_cpu_ns{};
    uint64_t interpreter_samples{};
};

struct GuestImportSample {
    uint64_t calls{};
    uint64_t cpu_ns{};
    uint64_t wall_ns{};
};

struct GuestProfileWindow {
    uint64_t slices{};
    uint64_t dispatches{};
    uint64_t native_entries{};
    uint64_t direct_entries{};
    uint64_t shard_entries{};
    uint64_t interpreter_steps{};
    uint64_t interpreter_samples{};
    uint64_t import_calls{};
    uint64_t import_samples{};
    uint64_t import_returns{};
    uint64_t import_reschedules{};
    uint64_t import_guest_calls{};
    uint64_t import_exits{};
    uint64_t guest_import_redirects{};
    uint64_t edge_samples{};
    uint64_t edge_drops{};
    uint64_t module_drops{};
    uint64_t window_wall_start_ns{};
    std::array<uint64_t, static_cast<size_t>(GuestExitReason::count)> exits{};
    std::unordered_map<std::string, GuestModuleSample> modules;
    std::unordered_map<uint64_t, uint64_t> edges;
    // Keys are "module\x1fsymbol" so table insertion is only done for samples.
    std::unordered_map<std::string, GuestImportSample> imports;
};

struct GuestProfileState {
    GuestProfileWindow window;
    uint64_t window_id{};
    uint64_t import_rng{0x8EBC6AF09C88C6E3ull};
    uint64_t edge_rng{0x589965CC75374CC3ull};
    uint64_t native_rng{0x1D8E4E27C47D124Full};
    uint64_t interpreter_rng{0xEB44ACCAB455D165ull};
};

bool guest_profile_enabled() {
    static const bool enabled = [] {
        const char* value = NWII_CACHED_GETENV("NWIIU_MP10_PROFILE");
        if (!value || std::string_view(value) != "1") return false;
        const char* threads = std::getenv("NWIIU_HOST_THREADS");
        if (threads && std::strtoul(threads, nullptr, 10) != 0) {
            std::fprintf(stderr, "Guest CPU profiling requires the cooperative scheduler\n");
            return false;
        }
        return true;
    }();
    return enabled;
}

GuestProfileState& guest_profile_state() {
    static thread_local GuestProfileState state;
    return state;
}

uint64_t guest_profile_clock_ns(clockid_t clock) {
    timespec value{};
    if (clock_gettime(clock, &value) != 0) {
        return 0;
    }
    return static_cast<uint64_t>(value.tv_sec) * 1'000'000'000ull +
           static_cast<uint64_t>(value.tv_nsec);
}

uint64_t guest_profile_thread_cpu_ns() {
#if defined(CLOCK_THREAD_CPUTIME_ID)
    return guest_profile_clock_ns(CLOCK_THREAD_CPUTIME_ID);
#else
    return 0;
#endif
}

// Estimate back-to-back clock cost once per calling thread. Aggregate before
// subtraction so an under-resolved individual tick does not bias short blocks.
uint64_t guest_profile_net_ns(uint64_t elapsed, uint64_t calls) {
    static thread_local const uint64_t overhead = [] {
        std::array<uint64_t, 129> probes{};
        for (auto& ns : probes) {
            const auto begin = guest_profile_thread_cpu_ns();
            const auto end = guest_profile_thread_cpu_ns();
            if (end >= begin) ns = end - begin;
        }
        std::ranges::sort(probes);
        return probes[probes.size() / 2];
    }();
    const uint64_t adjustment = calls * overhead;
    return elapsed > adjustment ? elapsed - adjustment : 0;
}

uint64_t guest_profile_wall_ns() {
#if defined(CLOCK_MONOTONIC)
    return guest_profile_clock_ns(CLOCK_MONOTONIC);
#else
    return 0;
#endif
}

std::string_view guest_module_for_pc(uint32_t pc) {
    for (auto range = guest_code_ranges.rbegin();
         range != guest_code_ranges.rend(); ++range) {
        if (pc >= range->begin && static_cast<uint64_t>(pc) < range->end) {
            return range->module;
        }
    }
    return "unregistered";
}

bool guest_profile_sample(uint64_t& rng) {
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (rng & (kGuestProfileSamplePeriod - 1)) == 0;
}

void guest_profile_record_module_sample(GuestProfileState* state,
                                        uint32_t pc,
                                        uint64_t guest_instructions,
                                        uint64_t cpu_ns,
                                        bool native_entry) {
    if (state == nullptr) {
        return;
    }
    const std::string_view owner = guest_module_for_pc(pc);
    const std::string module(owner);
    if (state->window.modules.size() >= kGuestProfileMaxModules &&
        !state->window.modules.contains(module)) {
        ++state->window.module_drops;
        return;
    }
    auto& sample = state->window.modules[module];
    if (native_entry) {
        sample.native_cpu_ns += cpu_ns;
        sample.native_guest_instructions += guest_instructions;
        ++sample.native_samples;
    } else {
        sample.interpreter_cpu_ns += cpu_ns;
        ++sample.interpreter_samples;
        ++state->window.interpreter_samples;
    }
}

void guest_profile_record_exit(GuestProfileState* state,
                               GuestExitReason reason) {
    if (state != nullptr) {
        ++state->window.exits[static_cast<size_t>(reason)];
    }
}

void guest_profile_record_edge(GuestProfileState* state, uint32_t from,
                               uint32_t to) {
    if (state == nullptr) {
        return;
    }
    if (!guest_profile_sample(state->edge_rng)) {
        return;
    }
    const uint64_t key = (static_cast<uint64_t>(from) << 32) | to;
    auto found = state->window.edges.find(key);
    if (found != state->window.edges.end()) {
        ++found->second;
        ++state->window.edge_samples;
    } else if (state->window.edges.size() < kGuestProfileMaxEdges) {
        state->window.edges.emplace(key, 1);
        ++state->window.edge_samples;
    } else {
        ++state->window.edge_drops;
    }
}

void guest_profile_record_action(GuestProfileState* state, HleAction action) {
    if (state == nullptr) {
        return;
    }
    switch (action) {
    case HleAction::return_to_lr: ++state->window.import_returns; break;
    case HleAction::reschedule:
        ++state->window.import_reschedules;
        break;
    case HleAction::guest_call:
        ++state->window.import_guest_calls;
        break;
    case HleAction::exit:
        ++state->window.import_exits;
        break;
    }
}

class GuestImportProbe {
public:
    GuestImportProbe(GuestProfileState* state, std::string_view module,
                     std::string_view symbol)
        : state_(state), module_(module), symbol_(symbol) {
        if (state_ == nullptr) {
            return;
        }
        ++state_->window.import_calls;
        sampled_ = guest_profile_sample(state_->import_rng);
        if (sampled_) {
            ++state_->window.import_samples;
            cpu_start_ns_ = guest_profile_thread_cpu_ns();
            wall_start_ns_ = guest_profile_wall_ns();
        }
    }

    ~GuestImportProbe() {
        if (!sampled_ || state_ == nullptr) {
            return;
        }
        const uint64_t cpu_end_ns = guest_profile_thread_cpu_ns();
        const uint64_t wall_end_ns = guest_profile_wall_ns();
        std::string key(module_);
        key.push_back('\x1f');
        key.append(symbol_);
        if (state_->window.imports.size() < kGuestProfileMaxImports ||
            state_->window.imports.contains(key)) {
            auto& sample = state_->window.imports[key];
            ++sample.calls;
            if (cpu_start_ns_ != 0 && cpu_end_ns >= cpu_start_ns_) {
                sample.cpu_ns += cpu_end_ns - cpu_start_ns_;
            }
            if (wall_start_ns_ != 0 && wall_end_ns >= wall_start_ns_) {
                sample.wall_ns += wall_end_ns - wall_start_ns_;
            }
        }
    }

private:
    GuestProfileState* state_{};
    std::string_view module_;
    std::string_view symbol_;
    uint64_t cpu_start_ns_{};
    uint64_t wall_start_ns_{};
    bool sampled_{};
};

void guest_profile_reset_window(GuestProfileState& state) {
    state.window.slices = 0;
    state.window.dispatches = 0;
    state.window.native_entries = 0;
    state.window.direct_entries = 0;
    state.window.shard_entries = 0;
    state.window.interpreter_steps = 0;
    state.window.interpreter_samples = 0;
    state.window.import_calls = 0;
    state.window.import_samples = 0;
    state.window.import_returns = 0;
    state.window.import_reschedules = 0;
    state.window.import_guest_calls = 0;
    state.window.import_exits = 0;
    state.window.guest_import_redirects = 0;
    state.window.edge_samples = 0;
    state.window.edge_drops = 0;
    state.window.module_drops = 0;
    state.window.exits.fill(0);
    state.window.modules.clear();
    state.window.edges.clear();
    state.window.imports.clear();
    state.window.window_wall_start_ns = guest_profile_wall_ns();
}

using nwiiu::analyzer::PpcInstruction;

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

namespace mp10_profile {

void register_code_range(std::string_view module, uint32_t begin,
                         uint32_t size) {
    if (!guest_profile_enabled() || module.empty() || size == 0) {
        return;
    }
    const uint64_t end = static_cast<uint64_t>(begin) + size;
    if (end > 0x1'0000'0000ull) {
        return;
    }
    const auto duplicate = std::find_if(
        guest_code_ranges.begin(), guest_code_ranges.end(),
        [&](const GuestCodeRange& range) {
            return range.begin == begin && range.end == end &&
                   range.module == module;
        });
    if (duplicate != guest_code_ranges.end()) {
        return;
    }
    guest_code_ranges.push_back({begin, end, std::string(module)});
    std::stable_sort(guest_code_ranges.begin(), guest_code_ranges.end(),
                     [](const GuestCodeRange& left,
                        const GuestCodeRange& right) {
                         return left.begin < right.begin;
                     });
}

void flush_window() {
    if (!guest_profile_enabled()) {
        return;
    }
    auto& state = guest_profile_state();
    const uint64_t wall_now = guest_profile_wall_ns();
    if (state.window.window_wall_start_ns == 0) {
        state.window.window_wall_start_ns = wall_now;
    }
    const uint64_t window_wall_ns =
        wall_now >= state.window.window_wall_start_ns
            ? wall_now - state.window.window_wall_start_ns
            : 0;
    uint64_t native_sample_cpu_ns = 0;
    uint64_t interpreter_sample_cpu_ns = 0;
    std::vector<std::pair<std::string_view, GuestModuleSample>> modules;
    modules.reserve(state.window.modules.size());
    for (const auto& [module, raw] : state.window.modules) {
        auto sample = raw;
        sample.native_cpu_ns = guest_profile_net_ns(sample.native_cpu_ns,
                                                     sample.native_samples);
        sample.interpreter_cpu_ns = guest_profile_net_ns(sample.interpreter_cpu_ns,
                                                          sample.interpreter_samples);
        native_sample_cpu_ns += sample.native_cpu_ns;
        interpreter_sample_cpu_ns += sample.interpreter_cpu_ns;
        modules.emplace_back(module, sample);
    }
    std::ranges::sort(modules, [](const auto& left, const auto& right) {
        return left.second.native_cpu_ns + left.second.interpreter_cpu_ns >
               right.second.native_cpu_ns + right.second.interpreter_cpu_ns;
    });

    std::vector<std::pair<uint64_t, uint64_t>> edges;
    edges.reserve(state.window.edges.size());
    for (const auto& [edge, samples] : state.window.edges) {
        edges.emplace_back(edge, samples);
    }
    std::ranges::sort(edges, [](const auto& left, const auto& right) {
        return left.second > right.second;
    });

    std::vector<std::pair<std::string_view, GuestImportSample>> imports;
    imports.reserve(state.window.imports.size());
    for (const auto& [import, sample] : state.window.imports) {
        imports.emplace_back(import, sample);
    }
    std::ranges::sort(imports, [](const auto& left, const auto& right) {
        return left.second.cpu_ns > right.second.cpu_ns;
    });

    const uint64_t window_id = ++state.window_id;
    std::fprintf(stderr,
                 "MP10-GUEST-PROFILE window=%llu window_wall_ns=%llu"
                 " native_sample_cpu_ns=%llu native_est_cpu_ns=%llu"
                 " interpreter_sample_cpu_ns=%llu interpreter_est_cpu_ns=%llu"
                 " slices=%llu dispatches=%llu"
                 " native=%llu direct=%llu shard=%llu interpreted=%llu"
                 " interpreter_samples=%llu imports=%llu import_samples=%llu"
                 " import_return=%llu import_reschedule=%llu import_guest_call=%llu"
                 " import_exit=%llu guest_import_redirects=%llu"
                 " edge_samples=%llu edge_drops=%llu module_drops=%llu\n",
                 static_cast<unsigned long long>(window_id),
                 static_cast<unsigned long long>(window_wall_ns),
                 static_cast<unsigned long long>(native_sample_cpu_ns),
                 static_cast<unsigned long long>(native_sample_cpu_ns *
                                                kGuestProfileSamplePeriod),
                 static_cast<unsigned long long>(interpreter_sample_cpu_ns),
                 static_cast<unsigned long long>(interpreter_sample_cpu_ns *
                                                kGuestProfileSamplePeriod),
                 static_cast<unsigned long long>(state.window.slices),
                 static_cast<unsigned long long>(state.window.dispatches),
                 static_cast<unsigned long long>(state.window.native_entries),
                 static_cast<unsigned long long>(state.window.direct_entries),
                 static_cast<unsigned long long>(state.window.shard_entries),
                 static_cast<unsigned long long>(state.window.interpreter_steps),
                 static_cast<unsigned long long>(state.window.interpreter_samples),
                 static_cast<unsigned long long>(state.window.import_calls),
                 static_cast<unsigned long long>(state.window.import_samples),
                 static_cast<unsigned long long>(state.window.import_returns),
                 static_cast<unsigned long long>(state.window.import_reschedules),
                 static_cast<unsigned long long>(state.window.import_guest_calls),
                 static_cast<unsigned long long>(state.window.import_exits),
                 static_cast<unsigned long long>(state.window.guest_import_redirects),
                 static_cast<unsigned long long>(state.window.edge_samples),
                 static_cast<unsigned long long>(state.window.edge_drops),
                 static_cast<unsigned long long>(state.window.module_drops));

    for (size_t index = 0;
         index < static_cast<size_t>(GuestExitReason::count); ++index) {
        const uint64_t count = state.window.exits[index];
        if (count != 0) {
            std::fprintf(stderr,
                         "MP10-GUEST-EXIT window=%llu reason=%s count=%llu\n",
                         static_cast<unsigned long long>(window_id),
                         kGuestExitNames[index],
                         static_cast<unsigned long long>(count));
        }
    }
    for (size_t index = 0;
         index < std::min(kGuestProfilePrintModules, modules.size()); ++index) {
        const auto& [module, sample] = modules[index];
        std::fprintf(stderr,
                     "MP10-GUEST-MODULE window=%llu module=%.*s"
                     " native_cpu_sample_ns=%llu native_est_cpu_ns=%llu"
                     " native_samples=%llu native_guest_instructions=%llu"
                     " interpreter_cpu_sample_ns=%llu interpreter_est_cpu_ns=%llu"
                     " interpreter_samples=%llu\n",
                     static_cast<unsigned long long>(window_id),
                     static_cast<int>(module.size()), module.data(),
                     static_cast<unsigned long long>(sample.native_cpu_ns),
                     static_cast<unsigned long long>(sample.native_cpu_ns *
                                                    kGuestProfileSamplePeriod),
                     static_cast<unsigned long long>(sample.native_samples),
                     static_cast<unsigned long long>(
                         sample.native_guest_instructions),
                     static_cast<unsigned long long>(sample.interpreter_cpu_ns),
                     static_cast<unsigned long long>(sample.interpreter_cpu_ns *
                                                    kGuestProfileSamplePeriod),
                     static_cast<unsigned long long>(
                         sample.interpreter_samples));
    }
    for (size_t index = 0;
         index < std::min(kGuestProfilePrintEdges, edges.size()); ++index) {
        const uint32_t from = static_cast<uint32_t>(edges[index].first >> 32);
        const uint32_t to = static_cast<uint32_t>(edges[index].first);
        const std::string_view module = guest_module_for_pc(from);
        std::fprintf(stderr,
                     "MP10-GUEST-EDGE window=%llu module=%.*s from=%08X to=%08X"
                     " samples=%llu estimated=%llu\n",
                     static_cast<unsigned long long>(window_id),
                     static_cast<int>(module.size()), module.data(), from, to,
                     static_cast<unsigned long long>(edges[index].second),
                     static_cast<unsigned long long>(edges[index].second *
                                                    kGuestProfileSamplePeriod));
    }
    for (size_t index =
             0; index < std::min(kGuestProfilePrintImports, imports.size());
         ++index) {
        const auto& [key, sample] = imports[index];
        const size_t separator = key.find('\x1f');
        const std::string_view module = key.substr(0, separator);
        const std::string_view symbol =
            separator == std::string_view::npos
                ? std::string_view{}
                : key.substr(separator + 1);
        std::fprintf(stderr,
                     "MP10-GUEST-IMPORT window=%llu module=%.*s symbol=%.*s"
                     " samples=%llu cpu_sample_ns=%llu wall_sample_ns=%llu"
                     " est_calls=%llu est_cpu_ns=%llu\n",
                     static_cast<unsigned long long>(window_id),
                     static_cast<int>(module.size()), module.data(),
                     static_cast<int>(symbol.size()), symbol.data(),
                     static_cast<unsigned long long>(sample.calls),
                     static_cast<unsigned long long>(sample.cpu_ns),
                     static_cast<unsigned long long>(sample.wall_ns),
                     static_cast<unsigned long long>(sample.calls *
                                                    kGuestProfileSamplePeriod),
                     static_cast<unsigned long long>(sample.cpu_ns *
                                                    kGuestProfileSamplePeriod));
    }

    guest_profile_reset_window(state);
}

} // namespace mp10_profile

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

Executor::Executor(ExecutionImage& image)
    : image_(image), native_pages_(0x10000) {}

void Executor::register_native(uint32_t address, uint64_t instruction_count,
                               NativeThunk thunk) {
    if (instruction_count == 0) {
        throw std::invalid_argument(
            "native thunk instruction count must be positive");
    }
    if (image_.imports.contains(address) ||
        patched_addresses_.contains(address)) {
        return;
    }
    if ((address & 3) != 0) {
        cold_native_thunks_.insert_or_assign(
            address, RegisteredNative{instruction_count, thunk});
        return;
    }
    auto& page = native_pages_[address >> 16];
    if (page == nullptr) {
        page = std::make_unique<NativePage>();
    }
    if (!cold_native_thunks_.empty()) cold_native_thunks_.erase(address);
    (*page)[(address & 0xFFFF) >> 2] = {instruction_count, thunk};
}

void Executor::register_direct(uint32_t address, uint32_t count,
                               NativeThunk block, NativeThunk shard) {
    if ((address & 3) || !block || !shard || !count) {
        throw std::invalid_argument("invalid direct native entry");
    }
    if (image_.imports.contains(address) || patched_addresses_.contains(address)) return;
    auto& page = native_pages_[address >> 16];
    if (!page) page = std::make_unique<NativePage>();
    cold_native_thunks_.insert_or_assign(address, RegisteredNative{count, shard});
    (*page)[(address & 0xFFFF) >> 2] = {count, block};
}

void Executor::register_patch(uint32_t address, NativeThunk thunk) {
    if ((address & 3) != 0) {
        throw std::invalid_argument("patch address must be word aligned");
    }
    if (!patched_addresses_.insert(address).second) {
        throw std::invalid_argument("patch address already registered");
    }
    auto& page = native_pages_[address >> 16];
    if (page == nullptr) {
        page = std::make_unique<NativePage>();
    }
    cold_native_thunks_.erase(address);
    (*page)[(address & 0xFFFF) >> 2] = {1, thunk};
}

void Executor::register_hle(uint32_t address, HleHandler handler) {
    if (!hle_handlers_.emplace(address, std::move(handler)).second) {
        throw std::invalid_argument("HLE address already registered");
    }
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
            if ((xo == 24 || xo == 26) && instruction.ra() == 0) {
                break;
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
        if (instruction.ra() == 0 || instruction.ps_i() != 0) {
            unsupported(pc, "reserved paired-single update load form");
        }
        break;
    case 56:
    case 60:
        if (instruction.ps_i() == 1 || instruction.ps_i() > 5) {
            unsupported(pc, "unsupported paired-single GQR index");
        }
        break;
    case 61:
        if (instruction.ra() == 0 || instruction.ps_i() != 0) {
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
        case 371:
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
        case 599:
        case 631:
        case 727:
        case 759:
        case 55:
        case 183:
        case 695:
        case 1014:
        case 20:
        case 54:
        case 86:
        case 119:
        case 247:
        case 375:
        case 439:
        case 534:
        case 662:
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
             xo == 234 || xo == 746) &&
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
        if (xo == 339 && instruction.spr() != 8 &&
            instruction.spr() != 9) {
            unsupported(pc, "unsupported SPR");
        }
        if (xo == 371 && !ppc::valid_time_base_register(instruction.spr())) {
            unsupported(pc, "unsupported time base register");
        }
        if (xo == 467 && instruction.spr() != 8 &&
            instruction.spr() != 9 &&
            (instruction.spr() < 898 || instruction.spr() > 901)) {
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
        if (xo == 0) {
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
        } else if (xo == 24) {
            ppc::ps_res(cpu, instruction.rt(), instruction.rb());
        } else if (xo == 26) {
            ppc::ps_rsqrte(cpu, instruction.rt(), instruction.rb());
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
        switch (xo) {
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

        case 599:
            ppc::lfdx(cpu, image_.memory, instruction.rt(), instruction.ra(),
                      instruction.rb());
            return;
        case 631:
            ppc::lfdux(cpu, image_.memory, instruction.rt(), instruction.ra(),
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
        case 1014:
            ppc::dcbz(cpu, image_.memory, instruction.ra(), instruction.rb());
            return;
        case 54:
            ppc::dcbst(cpu);
            return;
        case 86:
            ppc::dcbf(cpu);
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
        case 371:
            ppc::mftb(cpu, instruction.rt(), instruction.spr());
            return;
        case 339:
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
        case 727:
            ppc::stfdx(cpu, image_.memory, instruction.rs(), instruction.ra(),
                       instruction.rb());
            return;
        case 759:
            ppc::stfdux(cpu, image_.memory, instruction.rs(), instruction.ra(),
                        instruction.rb());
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
        } else if (xo == 0) {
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

ExecutionSlice Executor::run_slice(
    CPUContext& cpu, uint64_t absolute_instruction_endpoint) {
    return run_slice(cpu, absolute_instruction_endpoint, 0);
}

ExecutionSlice Executor::run_slice(
    CPUContext& cpu, uint64_t absolute_instruction_endpoint,
    uint32_t active_thread) {
    GuestProfileState* const guest_profile =
        guest_profile_enabled() ? &guest_profile_state() : nullptr;
    if (guest_profile != nullptr) {
        ++guest_profile->window.slices;
        if (guest_profile->window.window_wall_start_ns == 0) {
            guest_profile->window.window_wall_start_ns = guest_profile_wall_ns();
        }
    }
    static std::unordered_map<uint32_t, uint64_t> opening_profile;
    const bool profile_opening =
        NWII_CACHED_GETENV("NWIIU_OPEN_PROFILE") != nullptr;
    static const bool allow_chain = [] {
        const char* value = std::getenv("NWIIU_BLOCK_CHAIN");
        return value && std::string_view(value) == "1" &&
               !std::getenv("NWIIU_OPEN_TRACE") &&
               !std::getenv("NWIIU_WATCH_RANGE") &&
               !std::getenv("NWIIU_DISPATCH_RING");
    }();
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
        uint64_t dispatches{};
        uint64_t fallbacks{};
        ~CountFlush() {
            self.native_dispatch_count_.fetch_add(dispatches,
                                                  std::memory_order_relaxed);
            self.native_fallback_count_.fetch_add(fallbacks,
                                                  std::memory_order_relaxed);
        }
    } counts{*this};
    // Keep the thread-local watch ranges, trace maps and their lazy
    // initialization guards off the normal block-to-block dispatch path.
    static const bool diagnostics = std::getenv("NWIIU_DISPATCH_RING") ||
        std::getenv("NWIIU_WATCH_RANGE") || std::getenv("NWIIU_OPEN_TRACE") ||
        std::getenv("NWIIU_OPEN_PROFILE");
    const auto trace_dispatch = [&] {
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
    };
    // Only the cooperative scheduler supplies cache storage across slices.
    auto* const run_bindings = Mp10ImportBindings::take(*this);
    SliceImportCache slice_bindings;
    const auto lookup = [&](uint32_t pc) -> const ImportBinding* {
        return run_bindings != nullptr
            ? run_bindings->lookup(pc, image_.imports, hle_handlers_)
            : slice_bindings.lookup(pc, image_.imports, hle_handlers_);
    };
    const bool chain_enabled = allow_chain && !profile_opening;
    const bool observe_dispatch = diagnostics;
    static const bool fast_dispatch = [] {
        const char* value = std::getenv("NWIIU_FAST_DISPATCH");
        return value && std::string_view(value) == "1";
    }();
    static const bool import_trace =
        NWII_CACHED_GETENV("NWIIU_IMPORT_TRACE") != nullptr;
    const bool fast_run = fast_dispatch && !guest_profile &&
                          chain_enabled && !observe_dispatch;
    while (true) {
        if (!cpu.running) {
            if (guest_profile != nullptr) {
                guest_profile_record_exit(guest_profile,
                                          GuestExitReason::guest_exit);
            }
            return terminal(make_stop(StopCategory::guest_exit,
                                      "guest requested exit", cpu));
        }
        if (cpu.instruction_count >= absolute_instruction_endpoint) {
            if (guest_profile != nullptr) {
                guest_profile_record_exit(guest_profile,
                                          GuestExitReason::budget);
            }
            return {SliceCategory::quantum, std::nullopt};
        }
        if (observe_dispatch) [[unlikely]] trace_dispatch();
        RegisteredNative* native = nullptr;
        if ((cpu.pc & 3) == 0) {
            native = aligned_native(native_pages_, cpu.pc);
        } else if (const auto found = cold_native_thunks_.find(cpu.pc);
                   found != cold_native_thunks_.end()) {
            native = &found->second;
        }
        if (guest_profile != nullptr && native != nullptr &&
            native->instruction_count >
                absolute_instruction_endpoint - cpu.instruction_count) {
            guest_profile_record_exit(guest_profile,
                                      GuestExitReason::native_too_large);
        }
        if (native != nullptr &&
            native->instruction_count <=
                absolute_instruction_endpoint - cpu.instruction_count) {
            bool redispatch = false;
            try {
                // Keep instrumentation and the cold fallback map out of a
                // contiguous native run. Entry guards remain live after each
                // thunk, even when it publishes a patch or changes tracing.
                if (fast_run && !(cpu.pc & 3u)) {
                    while (!trace_enabled_ && patched_addresses_.empty() &&
                           native->thunk && native->instruction_count <= UINT32_MAX &&
                           !range_has_patch(cpu.pc, static_cast<uint32_t>(
                                                        native->instruction_count))) {
                        const uint32_t previous = cpu.pc;
                        // Keep the validated target only for this invocation.
                        const auto thunk = native->thunk;
                        ++counts.dispatches;
                        cpu.current_instruction.reset();
                        cpu.native_instruction_endpoint = absolute_instruction_endpoint;
                        cpu.native_executor = this;
                        cpu.native_chain = true;
                        thunk(cpu, image_.memory);
                        if (!cpu.running || (cpu.pc & 3u) ||
                            cpu.instruction_count >= absolute_instruction_endpoint) {
                            redispatch = true;
                            break;
                        }
                        native = next_aligned_native(native_pages_, previous, native, cpu.pc);
                        // A native-to-host edge often returns straight to a
                        // native block. Never cross a diagnostic, HLE gate
                        // or guest redirect. The ordinary path handles those.
                        if (!native && run_bindings && !trace_enabled_ && !hle_gate_ &&
                            !import_trace) {
                            const auto* call = run_bindings->lookup(
                                cpu.pc, image_.imports, hle_handlers_);
                            if (call && call->handler && !call->target->guest_target) {
                                cpu.current_instruction.reset();
                                const auto action = (*call->handler)(cpu, image_.memory);
                                if (!cpu.running || action == HleAction::exit) {
                                    cpu.running = false;
                                    redispatch = true;
                                    break;
                                }
                                if (action != HleAction::return_to_lr)
                                    return {SliceCategory::reschedule, std::nullopt};
                                // Read the live LR and reload the native slot.
                                // A host call can change both, install patches
                                // or enable tracing before returning.
                                cpu.pc = cpu.lr;
                                if ((cpu.pc & 3u) || cpu.instruction_count >=
                                                        absolute_instruction_endpoint) {
                                    redispatch = true;
                                    break;
                                }
                                native = aligned_native(native_pages_, cpu.pc);
                            }
                        }
                        if (!native || native->instruction_count >
                                           absolute_instruction_endpoint - cpu.instruction_count)
                            break;
                    }
                    if (redispatch) continue;
                }
                // Reuse the probe that ended a native run for the interpreter
                // or import below. A diagnostic, exit, unaligned PC or expired
                // budget still needs the full dispatch preamble.
                while (native && native->instruction_count <=
                                     absolute_instruction_endpoint - cpu.instruction_count) {
                    ++counts.dispatches;
                    const uint32_t native_pc = cpu.pc;
                    const uint64_t instructions_before = cpu.instruction_count;
                    const bool sample_native =
                        guest_profile != nullptr &&
                        guest_profile_sample(guest_profile->native_rng);
                    cpu.current_instruction.reset();
                    cpu.native_instruction_endpoint = absolute_instruction_endpoint;
                    cpu.native_executor = this;
                    cpu.native_chain = chain_enabled && !trace_enabled_ &&
                                       patched_addresses_.empty();
                    const auto entry = select_native_entry(
                        cpu.native_chain && !observe_dispatch, cpu.pc,
                        native->instruction_count, native->thunk, range_has_patch,
                        [&] {
                            auto it = cold_native_thunks_.find(cpu.pc);
                            return it == cold_native_thunks_.end()
                                ? native->thunk : it->second.thunk;
                        });
                    const uint64_t cpu_start_ns =
                        sample_native ? guest_profile_thread_cpu_ns() : 0;
                    entry(cpu, image_.memory);
                    if (guest_profile != nullptr) {
                        const auto cpu_end_ns =
                            sample_native ? guest_profile_thread_cpu_ns() : 0;
                        ++guest_profile->window.dispatches;
                        ++guest_profile->window.native_entries;
                        const auto fallback =
                            cold_native_thunks_.find(native_pc);
                        if (fallback != cold_native_thunks_.end()) {
                            if (entry == fallback->second.thunk) {
                                ++guest_profile->window.shard_entries;
                            } else {
                                ++guest_profile->window.direct_entries;
                            }
                        }
                        guest_profile_record_edge(guest_profile, native_pc,
                                                  cpu.pc);
                        if (sample_native) {
                            if (cpu_start_ns != 0 &&
                                cpu_end_ns >= cpu_start_ns) {
                                guest_profile_record_module_sample(
                                    guest_profile, native_pc,
                                    cpu.instruction_count - instructions_before,
                                    cpu_end_ns - cpu_start_ns, true);
                            }
                        }
                        if (!cpu.running) {
                            // Count once in the outer termination check.
                            redispatch = true;
                            break;
                        }
                        if (cpu.pc & 3) {
                            guest_profile_record_exit(
                                guest_profile, GuestExitReason::unaligned);
                            redispatch = true;
                            break;
                        }
                        if (cpu.instruction_count >=
                            absolute_instruction_endpoint) {
                            // Count once in the outer termination check.
                            redispatch = true;
                            break;
                        }
                        if (observe_dispatch) {
                            guest_profile_record_exit(
                                guest_profile,
                                GuestExitReason::diagnostic_guard);
                            redispatch = true;
                            break;
                        }
                    } else if (observe_dispatch || !cpu.running ||
                               (cpu.pc & 3) ||
                               cpu.instruction_count >=
                                   absolute_instruction_endpoint) {
                        redispatch = true;
                        break;
                    }
                    native = aligned_native(native_pages_, cpu.pc);
                    if (!native || native->instruction_count >
                                       absolute_instruction_endpoint -
                                           cpu.instruction_count) {
                        if (guest_profile != nullptr) {
                            guest_profile_record_exit(
                                guest_profile,
                                !native
                                    ? (image_.imports.contains(cpu.pc)
                                           ? GuestExitReason::import
                                           : GuestExitReason::interpreter)
                                    : GuestExitReason::native_too_large);
                        }
                        break;
                    }
                    if (guest_profile != nullptr) {
                        guest_profile_record_exit(
                            guest_profile, GuestExitReason::next_native);
                    }
                }
            } catch (const ChangedRplBlock&) {
                if (!native) throw;
                // Dynamic modules run under the cooperative scheduler.
                // Retry at the same PC with normal interpreter accounting.
                if (guest_profile != nullptr) {
                    guest_profile_record_exit(
                        guest_profile, GuestExitReason::changed_block);
                }
                native->instruction_count = 0;
                continue;
            } catch (const GuestFault& fault) {
                if (guest_profile != nullptr) {
                    guest_profile_record_exit(guest_profile,
                                              GuestExitReason::guest_fault);
                }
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
            if (redispatch) continue;
        }
        if (native != nullptr) {
            ++counts.fallbacks;
        }

        if (const auto* binding = lookup(cpu.pc)) {
            const auto& target_info = *binding->target;
            if (target_info.guest_target != 0) {
                const uint32_t target = target_info.guest_target;
                if (image_.imports.contains(target) || (target & 3u) != 0) {
                    return terminal(make_guest_fault_stop(
                        GuestFault("invalid guest import target", target, 4,
                                   cpu.pc, MemoryAccess::execute),
                        cpu));
                }
                if (guest_profile != nullptr) {
                    ++guest_profile->window.guest_import_redirects;
                    guest_profile_record_exit(
                        guest_profile, GuestExitReason::guest_import_redirect);
                    guest_profile_record_edge(
                        guest_profile, cpu.lr >= 4 ? cpu.lr - 4 : cpu.pc,
                        target);
                }
                cpu.current_instruction.reset();
                cpu.pc = target;
                continue;
            }
            const auto* handler = binding->handler;
            if (handler == nullptr) {
                if (guest_profile != nullptr) {
                    guest_profile_record_exit(guest_profile,
                                              GuestExitReason::missing_hle);
                }
                auto stop = make_stop(StopCategory::missing_hle,
                                      "unimplemented Cafe import", cpu);
                stop.module = target_info.module;
                stop.symbol = target_info.symbol;
                std::copy_n(cpu.gpr.begin() + 3, stop.argument_gprs.size(),
                            stop.argument_gprs.begin());
                return terminal(std::move(stop));
            }
            cpu.current_instruction.reset();
            struct GateScope {
                HleGate* gate;
                explicit GateScope(HleGate* g) : gate(g) {
                    if (gate != nullptr) {
                        gate->enter();
                    }
                }
                ~GateScope() {
                    if (gate != nullptr) {
                        gate->leave();
                    }
                }
            } gate_scope{hle_gate_};
            // NWIIU_IMPORT_TRACE=1 logs the first call of every import
            // (thread, lr) and a per-import call count table at exit.
            {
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
                        target_info.module + "::" + target_info.symbol;
                    if (counts.map[key]++ == 0) {
                        std::fprintf(stderr, "IMPFIRST %s thread=%u lr=%08X insn=%llu\n",
                                     key.c_str(), active_thread, cpu.lr,
                                     static_cast<unsigned long long>(cpu.instruction_count));
                    }
                }
            }
            const size_t trace_slot =
                trace_enter(cpu.pc, active_thread, target_info);
            HleAction action;
            try {
                if (guest_profile != nullptr) {
                    GuestImportProbe import_probe(
                        guest_profile, target_info.module, target_info.symbol);
                    action = (*handler)(cpu, image_.memory);
                } else {
                    action = (*handler)(cpu, image_.memory);
                }
            } catch (const GuestFault& fault) {
                if (guest_profile != nullptr) {
                    guest_profile_record_exit(guest_profile,
                                              GuestExitReason::guest_fault);
                }
                return terminal(with_faulting_word(
                    make_guest_fault_stop(fault, cpu)));
            }
            if (guest_profile != nullptr) {
                guest_profile_record_action(guest_profile, action);
            }
            if (!cpu.running || action == HleAction::exit) {
                cpu.running = false;
                return terminal(make_stop(StopCategory::guest_exit,
                                          "guest requested exit", cpu));
            }
            if (action == HleAction::reschedule ||
                action == HleAction::guest_call) {
                return {SliceCategory::reschedule, std::nullopt};
            }
            if (trace_slot < kHleTraceCapacity) {
                hle_trace_[trace_slot].returned = true;
            }
            cpu.pc = cpu.lr;
            continue;
        }
        const uint32_t interpreter_pc = cpu.pc;
        const uint64_t instructions_before = cpu.instruction_count;
        const bool sample_interpreter =
            guest_profile != nullptr &&
            guest_profile_sample(guest_profile->interpreter_rng);
        const uint64_t cpu_start_ns =
            sample_interpreter ? guest_profile_thread_cpu_ns() : 0;
        try {
            step(cpu);
        } catch (const GuestFault& fault) {
            if (guest_profile != nullptr) {
                guest_profile_record_exit(guest_profile,
                                          GuestExitReason::guest_fault);
            }
            return terminal(with_faulting_word(
                make_guest_fault_stop(fault, cpu)));
        }
        if (guest_profile != nullptr) {
            const auto cpu_end_ns =
                sample_interpreter ? guest_profile_thread_cpu_ns() : 0;
            ++guest_profile->window.dispatches;
            ++guest_profile->window.interpreter_steps;
            if (cpu.pc != interpreter_pc + 4) {
                guest_profile_record_edge(guest_profile, interpreter_pc,
                                          cpu.pc);
            }
            if (sample_interpreter) {
                if (cpu_start_ns != 0 && cpu_end_ns >= cpu_start_ns) {
                    guest_profile_record_module_sample(
                        guest_profile, interpreter_pc,
                        cpu.instruction_count - instructions_before,
                        cpu_end_ns - cpu_start_ns, false);
                }
            }
        }
    }
}
} // namespace nwii::runtime
