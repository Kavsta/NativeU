#pragma once

// pinregs (2026-12-22): pinned chain arguments for recompiled blocks generated
// with `nwiiu-recompile --pinned-args` (cemuflow rank 4, nxplan C3 + C4).
//
// A plain chained block is `void recomp_X(CPUContext&, GuestMemory&)`: every
// guest register use is a load or store on the context, every memory access
// loads the arena pointer from the memory object, and every block edge loads
// the instruction count, the endpoint, the executor and the chain gate.
//
// A pinned block is `recomp_X_p(cpu, attr, base, budget, g0..g4)`:
//   attr    the per-page attribute table of the guest memory (fast test)
//   base    attr + 1 MiB: guest address 0 of the arena
//   budget  2 * (instructions left in the slice) | patch bit, a down-counter;
//           kNoChain when this entry must not chain (see entry_budget)
//   g0..g4  the guest GPRs NWII_PIN_G0..G4, by value
// Blocks tail-call each other with these as arguments, so along a chain the
// values stay in host registers: with clang's preserve_none convention they
// arrive in x20..x28 (callee-saved for every ordinary function, so they also
// survive the out-of-line slow paths) and a block needs no register saves.
// The context copy of a pinned GPR and of instruction_count is stale while a
// chain runs and is written back ("flush") at every chain exit and in the
// block's fault handler, before anything else can read it. Nothing inside a
// chain reads them: a chain is straight-line guest code, HLE imports, hooks and
// the scheduler are only entered by the executor after the chain returned, and
// the memory slow paths do not take the context.
//
// The block body is the SAME text as the plain flavour. It is compiled against
// two views with the names the generated code uses:
//   pin::CPUContext   gpr[] resolves the pinned numbers to locals (a constant
//                     index after inlining), every other field is a reference
//                     into the real context;
//   pin::GuestMemory  the checked fast path on the pinned table, misses go to
//                     the real accessors out of line.
// and against pin::ppc, the helpers of ppc_semantics_inl.h built over those
// views (the header is included a second time below). A helper that would
// hand the context to out-of-line code cannot be used from a pinned block:
// the view's conversion to the real context is declared but never defined, so
// such a use fails at link time instead of reading stale registers.
//
// Blocks the generator does not pin (paired-single spans, native regions,
// fused traces, lmw/stmw, ...) use the same signature in "fallback" form: they
// spill the arguments, run the plain body on the real context and reload the
// arguments for their tail calls. `recomp_X(cpu, memory)` stays as the entry
// every existing caller uses (shard dispatcher, executor, hooks); it is a
// three-instruction jump into pin::enter.
//
// Which GPRs are pinned is a build-wide choice (all shards and the runtime
// must agree): -DNWII_PIN_G0=.. to G4, a number >= 32 leaves the slot unused.
// The generated source does not depend on it.

#include "runtime/block_chain.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/patch_guard.h"
#include "runtime/ppc_semantics.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

// Default pin set: static use counts over the Yoshi export (see
// work/research/pinregs-2026-12-22.md). r1 = stack pointer, r3/r4 = first
// arguments and return value, r31/r30 = the first two callee-saved locals.
#ifndef NWII_PIN_G0
#define NWII_PIN_G0 1
#endif
#ifndef NWII_PIN_G1
#define NWII_PIN_G1 3
#endif
#ifndef NWII_PIN_G2
#define NWII_PIN_G2 4
#endif
#ifndef NWII_PIN_G3
#define NWII_PIN_G3 31
#endif
#ifndef NWII_PIN_G4
#define NWII_PIN_G4 30
#endif

#if defined(__has_attribute)
#if __has_attribute(preserve_none) && !defined(NWII_PIN_NO_PRESERVE_NONE)
#define NWII_PIN_CC __attribute__((preserve_none))
#define NWII_PIN_PRESERVE_NONE 1
#endif
#endif
#ifndef NWII_PIN_CC
// Standard convention: still correct (the values travel as ordinary
// arguments), but a block has to save what it keeps across a slow-path call.
#define NWII_PIN_CC
#define NWII_PIN_PRESERVE_NONE 0
#endif

#define NWII_PIN_ALWAYS_INLINE inline __attribute__((always_inline))

// Parameter list of every pinned block, and the matching argument lists.
#define NWII_PIN_PARAMS                                                       \
    nwii::runtime::CPUContext& nwii_pin_cpu, uint8_t* nwii_pin_attr,         \
        uint8_t* nwii_pin_base, int64_t nwii_pin_budget, uint32_t nwii_pin_g0, \
        uint32_t nwii_pin_g1, uint32_t nwii_pin_g2, uint32_t nwii_pin_g3,     \
        uint32_t nwii_pin_g4
#define NWII_PIN_TYPES                                                        \
    nwii::runtime::CPUContext&, uint8_t*, uint8_t*, int64_t, uint32_t,       \
        uint32_t, uint32_t, uint32_t, uint32_t
// Tail-call arguments of a pinned-form block (`cpu` / `memory` are the views).
// (nxfpr: pass_real() = real; the FPR-local view writes its FPRs back first.)
#define NWII_PIN_PASS                                                         \
    cpu.pass_real(), memory.attr, memory.base, cpu.budget, cpu.gpr.pin[0],          \
        cpu.gpr.pin[1], cpu.gpr.pin[2], cpu.gpr.pin[3], cpu.gpr.pin[4]
// Tail-call arguments of a fallback-form block (`cpu` is the real context).
#define NWII_PIN_RELOAD                                                       \
    cpu, nwii_pin_attr, nwii_pin_base, nwii::runtime::pin::entry_budget(cpu), \
        nwii::runtime::pin::load_gpr(cpu, 0),                                 \
        nwii::runtime::pin::load_gpr(cpu, 1),                                 \
        nwii::runtime::pin::load_gpr(cpu, 2),                                 \
        nwii::runtime::pin::load_gpr(cpu, 3),                                 \
        nwii::runtime::pin::load_gpr(cpu, 4)

// nxcode --hot-tiers: the pinned symbol `name` of a tier 0/1 body emitted as
// `body` (see hot_layout.h NWII_TIER_ALIAS).
#if defined(__ELF__) && defined(__GNUC__) && !defined(__clang__)
#define NWII_TIER_ALIAS_PIN(name, body) \
    extern "C" NWII_PIN_CC void name(NWII_PIN_TYPES) __attribute__((alias(#body), copy(body)));
#elif defined(__ELF__)
#define NWII_TIER_ALIAS_PIN(name, body) \
    extern "C" NWII_PIN_CC void name(NWII_PIN_TYPES) __attribute__((alias(#body)));
#else
#define NWII_TIER_ALIAS_PIN(name, body)                                                     \
    extern "C" NWII_PIN_CC void name(NWII_PIN_PARAMS) {                                      \
        NWII_MUSTTAIL return body(nwii_pin_cpu, nwii_pin_attr, nwii_pin_base, nwii_pin_budget, \
                                  nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4); \
    }
#endif

namespace nwii::runtime::pin {
inline constexpr size_t kPins = 5;
inline constexpr uint32_t kPinned[kPins] = {NWII_PIN_G0, NWII_PIN_G1,
                                            NWII_PIN_G2, NWII_PIN_G3,
                                            NWII_PIN_G4};
// Budget of an entry that must not chain (no executor, gate off, exhausted or
// unbounded slice). Far below anything a chain can count down to, and still
// far below zero after any number of block decrements.
inline constexpr int64_t kNoChain = INT64_MIN / 2;
inline constexpr int64_t kNoChainLimit = INT64_MIN / 4;
inline constexpr uint64_t kMaxSlice = uint64_t{1} << 40;

NWII_PIN_CC void block_prototype(NWII_PIN_TYPES);  // never defined
using BlockPointer = decltype(&block_prototype);

// The memory object behind the pinned table: slow paths and fallback blocks
// reach it here instead of carrying one more argument. Set by enter().
extern std::atomic<GuestMemory*> g_memory;
inline GuestMemory& memory_object() {
    return *g_memory.load(std::memory_order_relaxed);
}

NWII_PIN_ALWAYS_INLINE uint32_t load_gpr(const runtime::CPUContext& cpu,
                                         size_t slot) {
    return kPinned[slot] < 32 ? cpu.gpr[kPinned[slot]] : 0;
}

// Budget for the block about to be entered, from the context: exactly the
// state chain_ok_lean tests on every edge, folded into one number.
//   bit 0      the patch bracket is not empty: an edge also tests it
//   bits 1..   instructions left in the slice
// The gate, the executor and the bracket cannot change inside a chain (only
// HLE code and hooks change them, and those run between chains).
NWII_PIN_ALWAYS_INLINE int64_t entry_budget(const runtime::CPUContext& cpu) {
#if NWII_CAN_CHAIN
    const uint64_t count = cpu.instruction_count;
    const uint64_t end = cpu.native_instruction_endpoint;
    if (!g_chain_gate.enabled || cpu.native_executor == nullptr ||
        count >= end || end - count > kMaxSlice)
        return kNoChain;
    return static_cast<int64_t>((end - count) << 1) |
           (g_chain_gate.lo <= g_chain_gate.hi ? 1 : 0);
#else
    (void)cpu;
    return kNoChain;
#endif
}

// nxcode: --indirect-chain for pinned blocks. The executor's chain directory
// (block_chain.h indirect_target) holds the pinned bodies when the build is
// pinned and NWIIU_PINNED_ENTRY=1; g_table_pinned says so (set by the
// executor whenever it publishes cpu.chain_pages). Same decision as the plain
// lookup on the pinned budget: a published table (gate, executor, no patch:
// chain_endpoint != 0), a slot with a block that fits the budget; and no
// tail at all while the patch bracket is set (budget bit 0), as with the
// fast guard. `real` = the real context (its pc is current).
extern bool g_table_pinned;
NWII_PIN_ALWAYS_INLINE BlockPointer indirect_target(const runtime::CPUContext& real,
                                                    int64_t budget) {
#if NWII_CAN_CHAIN
    const auto* const* directory =
        static_cast<const ChainSlot* const*>(real.chain_pages);
    const uint32_t pc = real.pc;
    if (directory == nullptr || !__atomic_load_n(&g_table_pinned, __ATOMIC_RELAXED) || (pc & 3) != 0 || (budget & 1))
        return nullptr;
    const ChainSlot* page = directory[pc >> 16];
    if (page == nullptr) return nullptr;
    const ChainSlot& slot = page[(pc & 0xFFFFu) >> 2];
    if (slot.block == nullptr ||
        budget < static_cast<int64_t>(slot.instruction_count) * 2)
        return nullptr;
    return reinterpret_cast<BlockPointer>(slot.block);
#else
    (void)real;
    (void)budget;
    return nullptr;
#endif
}

// nxleafblk --lean-chain: the indirect exit with fewer tests. The executor
// publishes cpu.chain_pinned (= chain_pages exactly when the table holds
// pinned bodies), so there is no g_table_pinned test; every directory entry
// points at a page (absent pages at one shared empty page, executor.cpp), so
// there is no null-page test; and the patch bracket does not stop the tail:
// inside it (budget bit 0 and the target range overlapping [lo, hi]) the
// block returns and the executor makes the exact patch test, as everywhere.
// Same decision as indirect_target otherwise.
NWII_PIN_ALWAYS_INLINE BlockPointer indirect_lean(const runtime::CPUContext& real, int64_t budget) {
#if NWII_CAN_CHAIN
    const auto* const* directory = static_cast<const ChainSlot* const*>(real.chain_pinned);
    const uint32_t pc = real.pc;
    if (directory == nullptr || (pc & 3) != 0) return nullptr;
    const ChainSlot& slot = directory[pc >> 16][(pc & 0xFFFFu) >> 2];
    const int64_t need = static_cast<int64_t>(slot.instruction_count) * 2;
    if (slot.block == nullptr || budget < need) return nullptr;
    if ((budget & 1) != 0 && !(static_cast<uint64_t>(pc) + slot.instruction_count * 4 <= g_chain_gate.lo ||
                               pc > g_chain_gate.hi)) [[unlikely]]
        return nullptr;
    return reinterpret_cast<BlockPointer>(slot.block);
#else
    (void)real;
    (void)budget;
    return nullptr;
#endif
}

// nxleafblk --lean-chain: chain_ok without the out-of-line patch search. A
// target range inside the patch bracket is not chained at all (the block
// returns, the executor dispatches it with its exact patch test), so the edge
// has no call and a block needs no frame for it.
NWII_PIN_ALWAYS_INLINE bool chain_lean(int64_t budget, uint32_t target, uint32_t instructions) {
    if (budget < static_cast<int64_t>(instructions) * 2) return false;
    if (!(budget & 1)) [[likely]] return true;
    return static_cast<uint64_t>(target) + static_cast<uint64_t>(instructions) * 4 <= g_chain_gate.lo ||
           target > g_chain_gate.hi;
}

// chain_ok_lean on the pinned budget (already reduced by the finished block).
NWII_PIN_ALWAYS_INLINE bool chain_ok(int64_t budget, uint32_t target,
                                     uint32_t instructions) {
    if (budget < static_cast<int64_t>(instructions) * 2) return false;
    if (!(budget & 1)) [[likely]] return true;
    return static_cast<uint64_t>(target) +
                   static_cast<uint64_t>(instructions) * 4 <=
               g_chain_gate.lo ||
           target > g_chain_gate.hi ||
           !range_has_patch_slow(target, instructions);
}

// instruction_count as the plain flavour holds it at the START of the current
// block. A no-chain entry never left the context stale.
NWII_PIN_ALWAYS_INLINE void flush_count(runtime::CPUContext& real,
                                        int64_t budget) {
    if (budget >= kNoChainLimit) [[likely]]
        real.instruction_count = real.native_instruction_endpoint -
                                 static_cast<uint64_t>(budget >> 1);
}

NWII_PIN_ALWAYS_INLINE void store_gpr(runtime::CPUContext& real, size_t slot,
                                      uint32_t value) {
    if (kPinned[slot] < 32) real.gpr[kPinned[slot]] = value;
}

// Fallback-form block entry: everything back into the context.
NWII_PIN_ALWAYS_INLINE void spill(runtime::CPUContext& real, int64_t budget,
                                  uint32_t g0, uint32_t g1, uint32_t g2,
                                  uint32_t g3, uint32_t g4) {
    flush_count(real, budget);
    store_gpr(real, 0, g0);
    store_gpr(real, 1, g1);
    store_gpr(real, 2, g2);
    store_gpr(real, 3, g3);
    store_gpr(real, 4, g4);
}

// Out of line, cold: a miss of the inline page test. The real accessors make
// every decision again (flat mapping, external host, tracing, faults).
uint8_t slow_read8(uint32_t address, uint32_t pc);
uint16_t slow_read16(uint32_t address, uint32_t pc);
uint32_t slow_read32(uint32_t address, uint32_t pc);
uint64_t slow_read64(uint32_t address, uint32_t pc);
void slow_write8(uint32_t address, uint8_t value, uint32_t pc);
void slow_write16(uint32_t address, uint16_t value, uint32_t pc);
void slow_write32(uint32_t address, uint32_t value, uint32_t pc);
void slow_write64(uint32_t address, uint64_t value, uint32_t pc);

// Standard-convention entry into a pinned block: loads the arguments from the
// context and the memory object. The block (or the last block of its chain)
// has flushed everything when this returns or throws.
void enter(BlockPointer block, runtime::CPUContext& cpu, GuestMemory& memory);

// nxleafblk --leaf-blocks: true once an image with leaf blocks was activated
// (fault::activate sees the nwii_leafx section). Every entry into a pinned
// body (enter, the executor's call_pinned) then goes through leaf_call, which
// arms cpu.leaf_jmp for nwii_leaf_bail (runtime/leaf_access.h) and returns
// normally after a bail (pc / count at the bailed instruction, native_bail).
extern bool g_leaf_entry;
void leaf_call(BlockPointer block, runtime::CPUContext& cpu, uint8_t* attr);

// nximport --direct-imports (runtime/direct_import.h): the tail of a pinned
// block whose exit is an import, entered with cpu.pc = the import and a budget
// of at least one instruction (budget >= 2). Flushes like flush_exit; while
// cpu.import_direct is armed it runs the import in place
// (Executor::direct_import) and goes on at lr through indirect_lean, else (or
// when the import ends the chain) it returns to the executor.
NWII_PIN_CC void import_entry(NWII_PIN_TYPES);

// View of the guest memory over the pinned table. Same tests as the fast
// branch of GuestMemory::readN / writeN.
class GuestMemoryView {
public:
    uint8_t* attr;
    uint8_t* base;

    NWII_PIN_ALWAYS_INLINE GuestMemoryView(uint8_t* attr_, uint8_t* base_)
        : attr(attr_), base(base_) {}

    NWII_PIN_ALWAYS_INLINE uint8_t read8(uint32_t address, uint32_t pc) const {
        if (attr[address >> 12] & kFastRead) [[likely]]
            return base[address];
        return slow_read8(address, pc);
    }
    NWII_PIN_ALWAYS_INLINE uint16_t read16(uint32_t address,
                                           uint32_t pc) const {
        if (fast(address, kFastRead, 2)) [[likely]] {
            uint16_t raw;
            std::memcpy(&raw, base + address, sizeof raw);
            return NWII_BSWAP16(raw);
        }
        return slow_read16(address, pc);
    }
    NWII_PIN_ALWAYS_INLINE uint32_t read32(uint32_t address,
                                           uint32_t pc) const {
        if (fast(address, kFastRead, 4)) [[likely]] {
            uint32_t raw;
            std::memcpy(&raw, base + address, sizeof raw);
            return NWII_BSWAP32(raw);
        }
        return slow_read32(address, pc);
    }
    NWII_PIN_ALWAYS_INLINE uint64_t read64(uint32_t address,
                                           uint32_t pc) const {
        if (fast(address, kFastRead, 8)) [[likely]] {
            uint64_t raw;
            std::memcpy(&raw, base + address, sizeof raw);
            return NWII_BSWAP64(raw);
        }
        return slow_read64(address, pc);
    }
    NWII_PIN_ALWAYS_INLINE void write8(uint32_t address, uint8_t value,
                                       uint32_t pc) {
        if (attr[address >> 12] & kFastWrite) [[likely]] {
            base[address] = value;
            return;
        }
        slow_write8(address, value, pc);
    }
    NWII_PIN_ALWAYS_INLINE void write16(uint32_t address, uint16_t value,
                                        uint32_t pc) {
        if (fast(address, kFastWrite, 2)) [[likely]] {
            const uint16_t raw = NWII_BSWAP16(value);
            std::memcpy(base + address, &raw, sizeof raw);
            return;
        }
        slow_write16(address, value, pc);
    }
    NWII_PIN_ALWAYS_INLINE void write32(uint32_t address, uint32_t value,
                                        uint32_t pc) {
        if (fast(address, kFastWrite, 4)) [[likely]] {
            const uint32_t raw = NWII_BSWAP32(value);
            std::memcpy(base + address, &raw, sizeof raw);
            return;
        }
        slow_write32(address, value, pc);
    }
    NWII_PIN_ALWAYS_INLINE void write64(uint32_t address, uint64_t value,
                                        uint32_t pc) {
        if (fast(address, kFastWrite, 8)) [[likely]] {
            const uint64_t raw = NWII_BSWAP64(value);
            std::memcpy(base + address, &raw, sizeof raw);
            return;
        }
        slow_write64(address, value, pc);
    }
    // nxmainrt --multiword-pairs (pin::store2 / load2 below): the words at address and address + 4 in one 8-byte
    // access when both lie in one fast page; otherwise the two 4-byte accesses in order (same slow paths, faults,
    // fault pc and address as two write32 / read32).
    NWII_PIN_ALWAYS_INLINE void write32x2(uint32_t address, uint32_t hi, uint32_t lo, uint32_t pc) {
        if (fast(address, kFastWrite, 8)) [[likely]] {
            const uint64_t raw = NWII_BSWAP64((uint64_t{hi} << 32) | lo);
            std::memcpy(base + address, &raw, sizeof raw);
            return;
        }
        write32(address, hi, pc);
        write32(address + 4u, lo, pc);
    }
    NWII_PIN_ALWAYS_INLINE uint64_t read32x2(uint32_t address, uint32_t pc) const {
        if (fast(address, kFastRead, 8)) [[likely]] {
            uint64_t raw;
            std::memcpy(&raw, base + address, sizeof raw);
            return NWII_BSWAP64(raw);
        }
        const uint64_t hi = read32(address, pc);
        return (hi << 32) | read32(address + 4u, pc);
    }
    // nxpsq0 (--psq-gqr0): the access-wide fast test of psq_l_gqr0 / psq_st_gqr0 (the in-page form of
    // GuestMemory::fast_span_ok: the view has no span bits). True = read64/write64 above take their fast arm.
    template <class T>
    NWII_PIN_ALWAYS_INLINE bool fast_span_ok(uint32_t address, bool write) const {
        return fast(address, write ? kFastWrite : kFastRead, sizeof(T));
    }
    // Rare helpers (dcbz, lwarx/stwcx., string moves): the real object.
    void validate(uint32_t address, uint32_t width, uint32_t pc,
                  MemoryAccess access) const {
        memory_object().validate(address, width, pc, access);
    }
    void validate_range(uint32_t address, uint32_t size, uint32_t pc,
                        MemoryAccess access) const {
        memory_object().validate_range(address, size, pc, access);
    }
    bool compare_exchange32(uint32_t address, uint32_t expected,
                            uint32_t desired, uint32_t pc) {
        return memory_object().compare_exchange32(address, expected, desired,
                                                  pc);
    }

private:
    // Values of GuestMemory's private constants (static_assert in
    // pinned_args.cpp through GuestMemory::pinned_layout_matches).
    static constexpr uint32_t kPageSize = 0x1000;
    static constexpr uint8_t kFastRead = 1;
    static constexpr uint8_t kFastWrite = 2;

    NWII_PIN_ALWAYS_INLINE bool fast(uint32_t address, uint8_t bit,
                                     uint32_t width) const {
        return (attr[address >> 12] & bit) &&
               (address & (kPageSize - 1)) <= kPageSize - width;
    }
};

// gpr[] of the pinned view. The generated code and the helpers index it with
// constants, so after inlining each use is either a local or one context
// slot. A run-time index (lmw / stmw) would work but would force the pinned
// locals into memory; the generator emits such blocks in fallback form.
struct GprView {
    uint32_t* real;
    uint32_t pin[kPins];

    NWII_PIN_ALWAYS_INLINE uint32_t& operator[](size_t index) {
        switch (index) {
        case NWII_PIN_G0: return pin[0];
        case NWII_PIN_G1: return pin[1];
        case NWII_PIN_G2: return pin[2];
        case NWII_PIN_G3: return pin[3];
        case NWII_PIN_G4: return pin[4];
        default: return real[index];
        }
    }
    NWII_PIN_ALWAYS_INLINE const uint32_t& operator[](size_t index) const {
        switch (index) {
        case NWII_PIN_G0: return pin[0];
        case NWII_PIN_G1: return pin[1];
        case NWII_PIN_G2: return pin[2];
        case NWII_PIN_G3: return pin[3];
        case NWII_PIN_G4: return pin[4];
        default: return real[index];
        }
    }
    constexpr size_t size() const { return 32; }
};

// View of the context for a pinned-form block body.
struct CPUContextView {
    runtime::CPUContext& real;
    GprView gpr;
    decltype(runtime::CPUContext::fpr)& fpr;
    decltype(runtime::CPUContext::cr)& cr;
    uint32_t& xer;
    uint32_t& lr;
    uint32_t& ctr;
    uint32_t& pc;
    uint32_t& fpscr;
    uint32_t& reservation_address;
    uint32_t& reservation_value;
    bool& reservation_valid;
    decltype(runtime::CPUContext::gqr)& gqr;
    int64_t budget;

    NWII_PIN_ALWAYS_INLINE CPUContextView(runtime::CPUContext& r, int64_t b,
                                          uint32_t g0, uint32_t g1,
                                          uint32_t g2, uint32_t g3,
                                          uint32_t g4)
        : real(r), gpr{r.gpr.data(), {g0, g1, g2, g3, g4}}, fpr(r.fpr),
          cr(r.cr), xer(r.xer), lr(r.lr), ctr(r.ctr), pc(r.pc),
          fpscr(r.fpscr), reservation_address(r.reservation_address),
          reservation_value(r.reservation_value),
          reservation_valid(r.reservation_valid), gqr(r.gqr), budget(b) {}

    // Declared, never defined: handing a pinned view to code that expects the
    // real context (whose pinned registers are stale) is a link error.
    operator runtime::CPUContext&();
    operator const runtime::CPUContext&() const;

    NWII_PIN_ALWAYS_INLINE void flush_gprs() const {
        for (size_t slot = 0; slot < kPins; ++slot)
            store_gpr(real, slot, gpr.pin[slot]);
    }
    // Tail-call argument (NWII_PIN_PASS): nothing else lives in locals here.
    NWII_PIN_ALWAYS_INLINE runtime::CPUContext& pass_real() const { return real; }
    // In the block's fault handler: the body has not reduced the budget yet.
    NWII_PIN_ALWAYS_INLINE void flush_fault() const {
        flush_gprs();
        flush_count(real, budget);
    }
    // After the body: account the block.
    NWII_PIN_ALWAYS_INLINE void account(uint32_t instructions) {
        budget -= static_cast<int64_t>(instructions) * 2;
    }
    // Chain exit of a block of `instructions` (already accounted).
    NWII_PIN_ALWAYS_INLINE void flush_exit(uint32_t instructions) const {
        flush_gprs();
        if (budget >= kNoChainLimit) [[likely]]
            real.instruction_count = real.native_instruction_endpoint -
                                     static_cast<uint64_t>(budget >> 1);
        else
            real.instruction_count += instructions;
    }
};

// The helpers of ppc_semantics_inl.h over the views. Inside this namespace
// CPUContext / GuestMemory name the views, so the definitions compile
// unchanged; everything they do not define themselves (constants, tables,
// GuestFault, ...) is found in nwii::runtime / nwii::runtime::ppc. They are
// forced inline: one that stayed out of line would take the view by address
// and the pinned registers of its caller would live in memory.
namespace ppc {
using CPUContext = ::nwii::runtime::pin::CPUContextView;
using GuestMemory = ::nwii::runtime::pin::GuestMemoryView;
using namespace ::nwii::runtime;
#define NWII_PPC_INL_REINCLUDE 1
#pragma push_macro("inline")
#define inline inline __attribute__((always_inline))
#include "runtime/ppc_semantics_inl.h"
#pragma pop_macro("inline")
#undef NWII_PPC_INL_REINCLUDE
} // namespace ppc

// nxmainrt --multiword-pairs (nwiiu-recompile, pinned_codegen.h multiword): pinned lmw / stmw move two registers
// per access. A view with write32x2 / read32x2 (GuestMemoryView above, the unchecked fault and leaf views) does one
// 8-byte access on its fast path; any other memory type gets the two 4-byte accesses of the per-register form, so
// the result never differs from it: the high word is the register at the lower address (big-endian guest).
template <class M>
NWII_PIN_ALWAYS_INLINE void store2(M& memory, uint32_t address, uint32_t hi, uint32_t lo, uint32_t pc) {
    if constexpr (requires { memory.write32x2(address, hi, lo, pc); }) {
        memory.write32x2(address, hi, lo, pc);
    } else {
        memory.write32(address, hi, pc);
        memory.write32(address + 4u, lo, pc);
    }
}
template <class M>
NWII_PIN_ALWAYS_INLINE uint64_t load2(M& memory, uint32_t address, uint32_t pc) {
    if constexpr (requires { memory.read32x2(address, pc); }) {
        return memory.read32x2(address, pc);
    } else {
        const uint64_t hi = memory.read32(address, pc);
        return (hi << 32) | memory.read32(address + 4u, pc);
    }
}
} // namespace nwii::runtime::pin
