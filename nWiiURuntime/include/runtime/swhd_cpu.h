#pragma once
// macyoshi-swhdcpu (2026-12-31): the SWHD CPU tier. Guest threads run the swhd-base translation of the game
// (tools/recomp/recomp.py: one C function per guest function, registers in C locals; built into a dylib by
// tools/swhd_lib.sh, game-derived, local only) instead of the block shards, on host fibers driven by the unchanged cooperative
// scheduler. Runtime word NWIIU_SWHD_CPU=1 (default off; needs a linked module and the GuestMemory arena,
// NWIIU_GMEM_FAST). Word off: Executor::run_slice is unchanged (one predictable test per slice).
//
// Model (log: work/research/macyoshi-2026-12-30.md ## macyoshi-swhdcpu-1231):
//   - CPUContext stays the state of record between slices; the generated code runs on SWHD's Cpu (swhd/ppc.h).
//     They are converted at the boundaries: an import call (the generated code writes every live register back
//     to Cpu before it), a function entered from the dispatch loop, a yield.
//   - Each guest thread gets a fiber (own host stack). run_slice resumes it; it yields on an HLE reschedule, on
//     the slice deadline (preempt byte set by a ticker thread) and ends on thread exit / fault.
//   - The dispatch loop (run_until) at a guest pc: SWHD function -> C call; HLE import -> the executor's import
//     path; anything else -> the interpreter (counted). A context moved by a handler (synchronous callbacks,
//     module entries, resume) or by the scheduler (a callback in a preempted thread) is followed until it is back
//     at the point the fiber left.
#include "runtime/cpu_context.h"
#include "runtime/executor.h"

#include <atomic>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

extern "C" {
struct Cpu;  // swhd/ppc.h
// One generated module (gen/table.c + the import glue written by tools/swhd_glue.py + swhd/swhd_rt.c), registered by
// a constructor of the glue file when the dylib loads.
struct NwiiSwhdEntry {
    uint32_t addr;
    void (*fn)(Cpu*);
};
struct NwiiSwhdModule {
    const NwiiSwhdEntry* funcs;
    unsigned func_count;
    const char* variant;      // g_recomp_variant
    const char* rpx_sha256;   // g_guest_build_rpx_sha256
    unsigned import_count;
    const uint32_t* import_slots;  // the guest address of every function import the glue binds
    uint8_t** mem_base;            // the module's ppc_mem_base_var (swhd/swhd_rt.c): set to the guest arena
    // Data imports: pairs (NativeU's slot, swhd-base's page 0xC1000000 + 0x1000 * i). tools/swhd_lib.sh rewrites
    // the page constants in the generated code to the slots (swhd_glue.py --rewrite); kept for diagnostics.
    const uint32_t* data_imports;
    unsigned data_count;
    // Instruction-level sites (recomp.py "@ADDR", swhd_glue.py): on() warns for an installed code patch or task row
    // the module has no site for (not honoured). Both the exe and the glue must carry these fields.
    const uint32_t* sites;
    unsigned site_count;
};
void nwii_swhd_register(const NwiiSwhdModule* module);
// The generated imp_<lib>_<name>(Cpu*) of a direct import call: `slot` is the import's guest address.
void nwii_swhd_import(Cpu* c, uint32_t slot);
// The runtime side of swhd/ppc.h, called by swhd/swhd_rt.c (in the module).
typedef void (*NwiiSwhdFn)(Cpu*);
NwiiSwhdFn nwii_swhd_rt_lookup(uint32_t pc);
void nwii_swhd_rt_dynamic(Cpu* c);
void nwii_swhd_rt_yield(Cpu* c, int loop);
void nwii_swhd_rt_fault(Cpu* c, int kind, uint32_t addr, uint32_t insn);
// An instruction-level site of the module (recomp.py "@ADDR", listed by tools/swhd_glue.py --sites from the title's
// code-patch rows): runs before the instruction at `addr`; an installed code patch there is honoured (forced_cr).
void nwii_swhd_site(Cpu* c, uint32_t addr);
int nwii_swhd_rt_native_rows(void);
uint64_t nwii_swhd_rt_timebase(void);
double nwii_swhd_rt_fres(double x);
double nwii_swhd_rt_frsqrte(double x);
}

// The tier's return-sentinel pages (Executor::swhd_add_stops maps them at executor construction with the word on).
// They are host bookkeeping, not guest code: Machine::guest_layout leaves them out, so a state saved by a build or
// run without the tier (block path, another exe) still loads with NWIIU_SWHD_CPU=1 (r3-w51-C: LOAD-REFUSED).
namespace nwii::runtime::swhd {
constexpr uint32_t kStopPageDynamic = 0xFFFE0000u;  // + 4 * depth: return point of a dynamic HLE call
constexpr uint32_t kStopPagePreempt = 0xFFFF0000u;  // + 8 * depth (+4: a loop yield)
constexpr uint32_t kStopMaxDepth = 512;             // sentinels up to this depth are stop addresses
static_assert(kStopMaxDepth * 4 <= 0x1000 && 2 * kStopMaxDepth * 4 <= 0x1000, "each stop range is one page");
// A return address the dispatch loop can go on at (diagnostics: 'SWHD-CPU odd return'): guest code, this tier's
// two stop pages, or the slice sentinel.
inline bool plausible_return(uint32_t ret, uint32_t sentinel) {
    if (ret == sentinel || (ret & ~0x1FFFFu) == kStopPageDynamic) return true;
    return ret >= 0x01000000u && ret < 0x10000000u && (ret & 3u) == 0;
}

// A normal-path step from pc to after stayed inside the same code (within 4 KiB, either way): the dispatch loop
// keeps doubling the step (NWIIU_SWHD_STEP_MAX). A loop body's forward branches are local too, not only its
// back-edge; a step that leaves (a far call into interpreted code, a return to a distant caller) is not.
inline bool step_stays_local(uint32_t pc, uint32_t after) {
    return (after >= pc ? after - pc : pc - after) < 0x1000u;
}

inline bool stop_mapping(uint32_t address, uint32_t size) {
    return size == 0x1000u && (address == kStopPageDynamic || address == kStopPagePreempt);
}
}  // namespace nwii::runtime::swhd

// Code patches under the tier (runtime/code_patch.h rows, e.g. MAP60): the generated C has the ORIGINAL instruction
// built in, so a word written into guest memory changes nothing. A patch that turns a `bc` on one CR bit (no CTR
// test) into `b` to the same target (always taken) or into a nop (never taken) is honoured by a site hook before the
// instruction that sets that CR bit so the original branch does what the new word does (the bit is a volatile CR
// field at a branch; the patched code would not read it either way). Anything else: nullopt (not honoured).
namespace nwii::runtime::swhd {
struct ForcedCr {
    uint32_t bit;   // CR bit (4n + lt/gt/eq/so)
    uint8_t value;  // what the site writes
};
inline std::optional<ForcedCr> forced_cr(uint32_t address, uint32_t old_word, uint32_t new_word) {
    if ((old_word >> 26) != 16 || (old_word & 3u) != 0) return std::nullopt;  // bc, relative, no link
    const uint32_t bo = (old_word >> 21) & 31u, bi = (old_word >> 16) & 31u;
    if ((bo & 0x04u) == 0 || (bo & 0x10u) != 0) return std::nullopt;         // CTR tested, or no condition
    if (bi >= 8 && bi < 20) return std::nullopt;  // cr2-cr4 are nonvolatile: a forced bit could be read later
    const bool if_true = (bo & 0x08u) != 0;
    bool take;
    if (new_word == 0x60000000u) {
        take = false;
    } else if ((new_word >> 26) == 18 && (new_word & 3u) == 0) {              // b, relative, no link
        const int32_t bd = static_cast<int16_t>(old_word & 0xFFFCu);
        const int32_t li = static_cast<int32_t>((new_word & 0x03FFFFFCu) << 6) >> 6;
        if (address + static_cast<uint32_t>(bd) != address + static_cast<uint32_t>(li)) return std::nullopt;
        take = true;
    } else {
        return std::nullopt;
    }
    return ForcedCr{bi, static_cast<uint8_t>(take == if_true ? 1 : 0)};
}
}  // namespace nwii::runtime::swhd

#if !(defined(__APPLE__) && defined(__aarch64__))
// Other hosts (the Switch build, x86): no tier; the hooks compile to nothing.
namespace nwii::runtime::swhd {
inline bool maybe() { return false; }
inline bool active() { return false; }
inline bool on(Executor&, GuestMemory&) { return false; }
inline ExecutionSlice run_slice(Executor&, CPUContext&, uint64_t, uint32_t) { return {}; }
inline void thread_finished(uint32_t) {}
inline void reset_all() {}
inline void prepare_executor(Executor&) {}
inline void register_task_site(uint32_t, uint32_t, std::function<bool(const CPUContext&)> = {}) {}
inline bool is_module_entry(uint32_t) { return false; }
}  // namespace nwii::runtime::swhd
#else
namespace nwii::runtime::swhd {

// True once a generated module registered itself (the dylib written by tools/swhd_lib.sh, loaded by on()).
bool linked();
// -1 undecided, 0 off, 1 on (Executor::run_slice tests it on every slice: one relaxed load).
extern std::atomic<int> g_decided;
inline bool maybe() { return g_decided.load(std::memory_order_relaxed) != 0; }
// The tier runs guest threads (savestate refuses saves then).
bool active();
// The word: NWIIU_SWHD_CPU=1, the module loaded (NWIIU_SWHD_LIB=<dylib>, default swhd-game.dylib next to the exe),
// the executor's memory has an arena, no save states; parallel host workers (NWIIU_GUEST_CORES / HOST_THREADS)
// only with NWIIU_SWHD_PARALLEL=1. Decided once per process (first call, any worker); prints one SWHD-CPU line
// with the verdict and why. False on a nested call (a slice started from inside a running fiber's handler).
bool on(Executor& executor, GuestMemory& memory);
// The generated code reads and writes the arena directly and never marks a page touched, while the checked accessors
// (HLE) read an untouched page as zeros: on() switches the memory to fault-mode coherence (every mapped page touched,
// now and at each later map). False: no arena that takes unchecked accesses (the tier stays off).
bool prepare_memory(GuestMemory& memory);
// Executor::run_slice with the word on: run `thread`'s fiber until the endpoint (instructions -> ns), a
// reschedule, exit or fault. thread 0 (no scheduler thread) is refused: the caller uses the block path.
ExecutionSlice run_slice(Executor& executor, CPUContext& cpu, uint64_t endpoint, uint32_t thread);
// Machine::finish_thread: the thread's fiber (if any) never runs again; its stack is freed outside it.
void thread_finished(uint32_t thread);
// Save-state load / machine reset: drop every fiber (refused while one is running).
void reset_all();

// Counters for the SWHD-CPU line and tests (live fibers summed + the totals of freed ones).
struct Stats {
    uint64_t slices{}, yields_wait{}, yields_quantum{}, yields_loop{}, imports{}, import_slow{}, calls{},
        interp_steps{}, injected{}, nested_max{}, fibers{}, fibers_freed{};
    uint64_t step_ns{};  // host ns in the normal path (swhd_step, incl. HLE calls made from it): ~0 after a cold boot

};
Stats stats();

// ---- pieces with their own tests ----
// CPUContext <-> Cpu (all registers, CR nibbles <-> bytes, XER word <-> bytes, reservation).
void to_cpu(const CPUContext& from, Cpu* to);
void from_cpu(const Cpu* from, CPUContext& to);

// Tests: clear everything (the module too).
void test_reset();
// Tests: force the word (skips the env and arena checks; base = the memory's arena).
void test_force_on(bool on);
// Executor construction with NWIIU_SWHD_CPU=1 (single-threaded, before any worker runs): the return sentinels
// become stop addresses of the normal path (Executor::swhd_add_stops); on() does it too for tests.
void prepare_executor(Executor& executor);
// TaskWait / TaskSignal rows (runtime/task_wait.h) under the tier: the row's block start is a module site
// (swhd_glue.py --sites lists it); there the thread runs the row's HLE trampoline (park while idle, signal) until
// the trampoline hands back to the hook address, then the generated code goes on. `enter` (optional) says whether
// to go to the trampoline at all (a TaskWait row: only while its idle words read 0, as the block path's hook does;
// otherwise the generated code goes on at once). Machine construction registers the installed rows (before any
// guest thread runs).
void register_task_site(uint32_t hook, uint32_t trampoline, std::function<bool(const CPUContext&)> enter = {});
// A module function starts at pc (the normal path's multi-block steps end there: Executor::swhd_step).
bool is_module_entry(uint32_t pc);
// The installed code-patch words and task rows the module has no site for (on() prints them; tests).
std::vector<std::string> unsited_rows(const NwiiSwhdModule* module);

// A host fiber (exposed for its unit test).
class Fiber {
public:
    using Entry = void (*)(void* arg);
    Fiber(Entry entry, void* arg, size_t stack_bytes);
    ~Fiber();
    Fiber(const Fiber&) = delete;
    Fiber& operator=(const Fiber&) = delete;
    // From the owner: run the fiber until it yields or its entry returns.
    void resume();
    // From inside the fiber: back to the owner's resume().
    void yield();
    bool finished() const { return finished_; }
    bool running() const { return running_; }

private:
    static void trampoline(void* self);
    Entry entry_;
    void* arg_;
    void* stack_{};
    size_t stack_bytes_{};
    void* fiber_sp_{};
    void* owner_sp_{};
    bool finished_{};
    bool running_{};
};

}  // namespace nwii::runtime::swhd
#endif
