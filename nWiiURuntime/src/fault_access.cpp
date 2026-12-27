// nxfault (2026-12-23, fable-nxcg T7): runtime half of runtime/fault_access.h + fault_table.h.
//   - the fault-site table (normalise, sort, look up);
//   - activation (table once, host signal handler, memory.cpp fault-mode coherence);
//   - the slow paths the generated code's slow labels call;
//   - Mac/Linux: SIGSEGV/SIGBUS handler (the Horizon one is platform/switch/src/nx_fault_entry.S).
#include "runtime/fault_access.h"
#include "runtime/fault_table.h"
#define NWII_LEAF_NO_MARKER 1
#include "runtime/leaf_access.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>

#if !defined(__SWITCH__) && !defined(NWIIU_PLATFORM_SWITCH)
#include <csignal>
#include <signal.h>
#if defined(__APPLE__)
#include <sys/ucontext.h>
#else
#include <ucontext.h>
#endif
#define NWII_FAULT_HOST_SIGNALS 1
#endif

namespace nwii::runtime::fault {
extern "C" {
FaultState nwii_fault_state = {0, 0, 0, 0};  // C name: nx_fault_entry.cpp reads it
}
}

// Section bounds. ELF: GNU ld / lld define __start_/__stop_ for a C-identifier section that is kept (weak: absent
// section = null). Mach-O: ld64's section$start/end symbols.
#if defined(__APPLE__)
extern "C" char nwii_extab_begin[] __asm("section$start$__DATA$__nwii_extab");
extern "C" char nwii_extab_end[] __asm("section$end$__DATA$__nwii_extab");
#define NWII_EXTAB_BEGIN nwii_extab_begin
#define NWII_EXTAB_END nwii_extab_end
#define NWII_EXTAB_ABS 1
#elif defined(__ELF__)
extern "C" char __start_nwii_extab[] __attribute__((weak, visibility("hidden")));
extern "C" char __stop_nwii_extab[] __attribute__((weak, visibility("hidden")));
#define NWII_EXTAB_BEGIN __start_nwii_extab
#define NWII_EXTAB_END __stop_nwii_extab
#define NWII_EXTAB_ABS 0
#else
#define NWII_EXTAB_BEGIN static_cast<char*>(nullptr)
#define NWII_EXTAB_END static_cast<char*>(nullptr)
#define NWII_EXTAB_ABS 0
#endif

// nxleafblk: the nwii_leafx marker section (runtime/leaf_access.h): non-empty exactly when a leaf block is linked.
#if defined(__APPLE__)
extern "C" char nwii_leafx_begin[] __asm("section$start$__DATA$__nwii_leafx");
extern "C" char nwii_leafx_end[] __asm("section$end$__DATA$__nwii_leafx");
#define NWII_LEAFX_BEGIN nwii_leafx_begin
#define NWII_LEAFX_END nwii_leafx_end
#elif defined(__ELF__)
extern "C" char __start_nwii_leafx[] __attribute__((weak, visibility("hidden")));
extern "C" char __stop_nwii_leafx[] __attribute__((weak, visibility("hidden")));
#define NWII_LEAFX_BEGIN __start_nwii_leafx
#define NWII_LEAFX_END __stop_nwii_leafx
#else
#define NWII_LEAFX_BEGIN static_cast<char*>(nullptr)
#define NWII_LEAFX_END static_cast<char*>(nullptr)
#endif

namespace nwii::runtime::fault {
namespace {
std::atomic<uint64_t> g_slow_reads{0}, g_slow_writes{0}, g_touched{0}, g_bails{0};

bool leaf_image() {
    char* begin = NWII_LEAFX_BEGIN;
    char* end = NWII_LEAFX_END;
    return begin != nullptr && end != nullptr && end > begin;
}
std::mutex g_activate_mutex;
bool g_table_built = false;
bool g_table_ok = false;

bool fits32(intptr_t v) { return v >= INT32_MIN && v <= INT32_MAX; }

size_t raw_entry_bytes() { return NWII_EXTAB_ABS ? 16 : 8; }

size_t section_entries() {
    char* begin = NWII_EXTAB_BEGIN;
    char* end = NWII_EXTAB_END;
    if (begin == nullptr || end == nullptr || end <= begin) return 0;
    return static_cast<size_t>(end - begin) / raw_entry_bytes();
}

// Builds nwii_fault_state from the linked section, once. Caller holds g_activate_mutex.
bool build_table() {
    if (g_table_built) return g_table_ok;
    g_table_built = true;
    const size_t n = section_entries();
    if (n == 0) return g_table_ok = false;
    char* begin = NWII_EXTAB_BEGIN;
    const auto anchor = reinterpret_cast<uintptr_t>(begin);
    const bool ok = NWII_EXTAB_ABS ? normalize_abs64(begin, n, anchor)
                                   : normalize_rel32(reinterpret_cast<FaultSite*>(begin), n, anchor);
    if (!ok) {
        std::fprintf(stderr, "nxfault: fault-site table unusable (%zu entries: target out of range or duplicate)\n", n);
        return g_table_ok = false;
    }
    nwii_fault_state.count = n;
    __atomic_store_n(&nwii_fault_state.anchor, anchor, __ATOMIC_RELEASE);
    return g_table_ok = true;
}

#if NWII_FAULT_HOST_SIGNALS && defined(__aarch64__)
struct sigaction g_old_segv{}, g_old_bus{};
std::atomic<bool> g_handler_installed{false};

uintptr_t& context_pc(void* context) {
    auto* uc = static_cast<ucontext_t*>(context);
#if defined(__APPLE__)
    return reinterpret_cast<uintptr_t&>(uc->uc_mcontext->__ss.__pc);
#else
    return reinterpret_cast<uintptr_t&>(uc->uc_mcontext.pc);
#endif
}

void host_handler(int sig, siginfo_t* info, void* context) {
    const uintptr_t anchor = __atomic_load_n(&nwii_fault_state.anchor, __ATOMIC_ACQUIRE);
    uintptr_t& pc = context_pc(context);
    if (anchor != 0) {
        const uintptr_t fix = lookup(reinterpret_cast<const FaultSite*>(anchor), nwii_fault_state.count, anchor, pc);
        if (fix != 0) {
            __atomic_fetch_add(&nwii_fault_state.hits, 1, __ATOMIC_RELAXED);
            pc = fix;
            return;
        }
    }
    __atomic_fetch_add(&nwii_fault_state.misses, 1, __ATOMIC_RELAXED);
    // Not ours: hand on to the previous disposition (re-raise with it in place).
    const struct sigaction& old = sig == SIGBUS ? g_old_bus : g_old_segv;
    if ((old.sa_flags & SA_SIGINFO) != 0 && old.sa_sigaction != nullptr) {
        old.sa_sigaction(sig, info, context);
        return;
    }
    if (old.sa_handler != SIG_DFL && old.sa_handler != SIG_IGN && old.sa_handler != nullptr) {
        old.sa_handler(sig);
        return;
    }
    sigaction(sig, &old, nullptr);  // returning re-executes the access: the default action then applies
}
#endif
}  // namespace

bool sort_sites(FaultSite* sites, size_t n) {
    std::sort(sites, sites + n, [](const FaultSite& a, const FaultSite& b) {
        return a.insn < b.insn || (a.insn == b.insn && a.fixup < b.fixup);
    });
    for (size_t i = 1; i < n; ++i) {
        if (sites[i].insn == sites[i - 1].insn && sites[i].fixup != sites[i - 1].fixup) return false;
    }
    return true;
}

bool normalize_rel32(FaultSite* sites, size_t n, uintptr_t anchor) {
    for (size_t i = 0; i < n; ++i) {
        const auto at_insn = reinterpret_cast<intptr_t>(&sites[i].insn);
        const auto at_fix = reinterpret_cast<intptr_t>(&sites[i].fixup);
        const intptr_t insn = at_insn + sites[i].insn - static_cast<intptr_t>(anchor);
        const intptr_t fix = at_fix + sites[i].fixup - static_cast<intptr_t>(anchor);
        if (!fits32(insn) || !fits32(fix)) return false;
        sites[i] = FaultSite{static_cast<int32_t>(insn), static_cast<int32_t>(fix)};
    }
    return sort_sites(sites, n);
}

bool normalize_abs64(void* raw, size_t n, uintptr_t anchor) {
    auto* in = static_cast<uint64_t*>(raw);
    auto* out = static_cast<FaultSite*>(raw);
    // Entry i (16 bytes at 16 i) -> FaultSite i (8 bytes at 8 i): the write never overtakes an unread input.
    for (size_t i = 0; i < n; ++i) {
        const intptr_t insn = static_cast<intptr_t>(in[2 * i]) - static_cast<intptr_t>(anchor);
        const intptr_t fix = static_cast<intptr_t>(in[2 * i + 1]) - static_cast<intptr_t>(anchor);
        if (!fits32(insn) || !fits32(fix)) return false;
        out[i] = FaultSite{static_cast<int32_t>(insn), static_cast<int32_t>(fix)};
    }
    return sort_sites(out, n);
}

uintptr_t lookup(const FaultSite* sites, size_t n, uintptr_t anchor, uintptr_t pc) {
    const intptr_t rel = static_cast<intptr_t>(pc) - static_cast<intptr_t>(anchor);
    if (sites == nullptr || n == 0 || !fits32(rel)) return 0;
    size_t lo = 0, hi = n;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const intptr_t at = sites[mid].insn;
        if (at == rel) return static_cast<uintptr_t>(static_cast<intptr_t>(anchor) + sites[mid].fixup);
        if (at < rel) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

size_t image_sites() { return section_entries(); }

bool install_host_handler() {
#if NWII_FAULT_HOST_SIGNALS && defined(__aarch64__)
    if (g_handler_installed.exchange(true)) return true;
    struct sigaction action{};
    action.sa_sigaction = host_handler;
    action.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigemptyset(&action.sa_mask);
    return sigaction(SIGSEGV, &action, &g_old_segv) == 0 && sigaction(SIGBUS, &action, &g_old_bus) == 0;
#else
    return false;  // Horizon: nx_fault_entry.S is linked in (always on); other hosts: no unchecked code
#endif
}

void activate(GuestMemory& memory) {
    const std::lock_guard lock(g_activate_mutex);
    if (active_memory().load(std::memory_order_relaxed) == &memory) return;
    if (!build_table()) {
        // Not a fault build (or no usable table): nothing to do, and never ask again for this memory.
        active_memory().store(&memory, std::memory_order_release);
        return;
    }
    if (!memory.visit_bytes(0, 0, 0, FaultActivate{})) {
        throw std::runtime_error(
            "nxfault: this image runs guest accesses unchecked and needs the guest arena "
            "(NWIIU_GMEM_FAST=1; Switch: NWIIU_NX_GUEST_WINDOW=1)");
    }
    install_host_handler();
    ::nwii::runtime::pin::g_leaf_entry = leaf_image();
    std::fprintf(stderr, "nxfault: fault codegen active: %llu sites, unchecked pinned-form accesses%s\n",
                 static_cast<unsigned long long>(nwii_fault_state.count),
                 ::nwii::runtime::pin::g_leaf_entry ? ", leaf blocks (armed entries)" : "");
    active_memory().store(&memory, std::memory_order_release);
}

FaultStats stats() {
    FaultStats s;
    s.sites = nwii_fault_state.count;
    s.hits = __atomic_load_n(&nwii_fault_state.hits, __ATOMIC_RELAXED);
    s.misses = __atomic_load_n(&nwii_fault_state.misses, __ATOMIC_RELAXED);
    s.slow_reads = g_slow_reads.load(std::memory_order_relaxed);
    s.slow_writes = g_slow_writes.load(std::memory_order_relaxed);
    s.touched = g_touched.load(std::memory_order_relaxed);
    s.bails = g_bails.load(std::memory_order_relaxed);
    s.leaf = ::nwii::runtime::pin::g_leaf_entry;
    return s;
}
}  // namespace nwii::runtime::fault

// ---- slow paths of the generated code ----
namespace nwii::runtime::pin::fault {
namespace {
using ::nwii::runtime::fault::FaultTouch;
NWII_FORCE_INLINE void before_read(uint32_t address, uint32_t width) {
    ::nwii::runtime::fault::g_slow_reads.fetch_add(1, std::memory_order_relaxed);
    if (memory_object().visit_bytes(address, width, 0, FaultTouch{}))
        ::nwii::runtime::fault::g_touched.fetch_add(1, std::memory_order_relaxed);
}
NWII_FORCE_INLINE void before_write() {
    // write*_slow backs and touches the page itself (page() of a mapped, writable page).
    ::nwii::runtime::fault::g_slow_writes.fetch_add(1, std::memory_order_relaxed);
}
}  // namespace

#define NWII_FAULT_COLD [[gnu::cold, gnu::noinline]]
NWII_FAULT_COLD uint8_t fault_read8(uint32_t address, uint32_t pc) {
    before_read(address, 1);
    return memory_object().read8(address, pc);
}
NWII_FAULT_COLD uint16_t fault_read16(uint32_t address, uint32_t pc) {
    before_read(address, 2);
    return memory_object().read16(address, pc);
}
NWII_FAULT_COLD uint32_t fault_read32(uint32_t address, uint32_t pc) {
    before_read(address, 4);
    return memory_object().read32(address, pc);
}
NWII_FAULT_COLD uint64_t fault_read64(uint32_t address, uint32_t pc) {
    before_read(address, 8);
    return memory_object().read64(address, pc);
}
NWII_FAULT_COLD void fault_write8(uint32_t address, uint8_t value, uint32_t pc) {
    before_write();
    memory_object().write8(address, value, pc);
}
NWII_FAULT_COLD void fault_write16(uint32_t address, uint16_t value, uint32_t pc) {
    before_write();
    memory_object().write16(address, value, pc);
}
NWII_FAULT_COLD void fault_write32(uint32_t address, uint32_t value, uint32_t pc) {
    before_write();
    memory_object().write32(address, value, pc);
}
NWII_FAULT_COLD void fault_write64(uint32_t address, uint64_t value, uint32_t pc) {
    before_write();
    memory_object().write64(address, value, pc);
}
}  // namespace nwii::runtime::pin::fault

// ---- nxleafblk --leaf-blocks: the bail of a leaf block's access (runtime/leaf_access.h) ----
// Reached by a BRANCH from the block's slow label (not a call: sp / x30 / x29 are whatever the block had), with the
// pinned GPRs already flushed and every other context write stored. Sets the context to the state before the
// instruction at pc, backs the page of a read as fault_read* does, and longjmps to the armed entry (leaf_call).
// Nothing here may throw: an exception could not unwind through the block's frame from this function.
#if defined(__clang__) || !defined(__GNUC__)
#include <setjmp.h>
#endif
extern "C" [[noreturn]] void nwii_leaf_bail(::nwii::runtime::CPUContext* real, uint64_t pc_access, int64_t budget,
                                            uint32_t address) {
    using namespace ::nwii::runtime;
    const uint32_t pc = static_cast<uint32_t>(pc_access);
    const uint32_t access = static_cast<uint32_t>(pc_access >> 32);
    // budget = the block's entry budget - 2 * (instructions before pc): flush_count of a mid-block point.
    if (budget >= pin::kNoChainLimit)
        real->instruction_count = real->native_instruction_endpoint - static_cast<uint64_t>(budget >> 1);
    else
        real->instruction_count += static_cast<uint64_t>((pin::kNoChain - budget) >> 1);
    real->pc = pc;
    real->native_bail = 1;
    real->bail_address = address;
    real->bail_access = static_cast<uint8_t>(access);
    fault::g_bails.fetch_add(1, std::memory_order_relaxed);
    if ((access & pin::leaf::kLeafStore) == 0 && (access & 0x7Fu) != 0) {
        try {
            pin::fault::before_read(address, access & 0x7Fu);
        } catch (...) {
            // The interpreter's checked access decides (GuestFault, zero read); nothing to back here.
        }
    }
    void* const buffer = real->leaf_jmp;
    if (buffer == nullptr) {
        std::fprintf(stderr, "nxleaf: bail at %08X with no armed entry\n", pc);
        std::abort();
    }
#if defined(__GNUC__) && !defined(__clang__)
    __builtin_longjmp(static_cast<void**>(buffer), 1);
#else
    _longjmp(*static_cast<jmp_buf*>(buffer), 1);
#endif
}
