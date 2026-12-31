#pragma once
// asa-unityperf NWIIU_COMPANION_NATIVE: recompiled blocks for the hot code of companion modules.
//
// A title can run most of its game code from RPL modules mounted through NWIIU_CAFE_LIBS (a Unity
// title: the Mono AOT assemblies). The recompiler only sees the RPX, so that code ran on the
// interpreter. The modules are linked before the guest starts, in a fixed order and layout, so a
// build can predict the linked text: nwiiu-companion (nWiiUCompanion/) links the same modules the
// same way, takes a block list (module digest + text offsets + instruction counts, no code), and
// generates one translation unit of blocks at their linked addresses. That unit registers a catalog
// here; the machine installs it after the modules are mounted.
//
// Safety: a block is installed only when the guest memory at its address holds exactly the bytes
// it was generated from (another module version, load order or layout = different bytes = the
// interpreter keeps that code), the range is executable and no word of it writable, it holds no
// import, host patch or other native block, no loader-routed branch before its last instruction,
// and the routed target of that last instruction is the one it was generated with. Default off:
// NWIIU_COMPANION_NATIVE=1 installs. NWIIU_COMPANION_VERIFY=1 (diagnostic) re-compares the bytes
// on every block entry and aborts on a difference.

#include "runtime/executor.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace nwii::runtime {

struct CompanionBlock {
    uint32_t address;        // linked guest address of the first instruction
    uint32_t count;          // instructions
    const uint8_t* bytes;    // count * 4 big-endian code bytes the block was generated from
    NativeThunk thunk;       // the block (it accounts pc / instruction count itself)
    NativeThunk verify;      // the same block behind verify_companion_block
    // The loader routes relative branches of a module through a table and leaves the code word
    // alone, so the bytes do not show the target: the block's last instruction carried this one.
    bool routed{};
    uint32_t routed_target{};
};

inline constexpr uint32_t kCompanionMaxInstructions = 64;

// The generated translation unit sets this from a static initializer; empty without one.
std::span<const CompanionBlock>& companion_catalog();

// NWIIU_COMPANION_NATIVE=1 / NWIIU_COMPANION_VERIFY=1 or 2 (read once). VERIFY=2 is the lockstep
// check below (it implies the byte check).
bool companion_enabled();
bool companion_verify();
bool companion_lockstep();

struct CompanionInstall {
    size_t offered{};
    size_t installed{};
    size_t changed{};   // guest bytes differ from the block's (other module version / layout)
    size_t blocked{};   // malformed, unmapped, writable, import, patch, native or routed branch in
                        // range, or another routed target than the block's
};

// Registers every block that passes the checks above. `verify` picks the checked entry.
CompanionInstall install_companion_blocks(Executor& executor, ExecutionImage& image,
                                          std::span<const CompanionBlock> blocks, bool verify);

// NWIIU_COMPANION_VERIFY: aborts (message + std::abort) when the live bytes changed.
void verify_companion_block(const CPUContext& cpu, GuestMemory& memory, const uint8_t* bytes,
                            uint32_t count);

// The verifying entry of a generated block: the byte check, then the block, or with lockstep on
// (set_companion_lockstep) the lockstep check in its place.
void run_companion_checked(CPUContext& cpu, GuestMemory& memory, const uint8_t* bytes, uint32_t count,
                           NativeThunk thunk);

// Lockstep (NWIIU_COMPANION_VERIFY=2, diagnostic, single guest core only): every block entry runs
// the interpreter over the block's instructions (the authoritative result, which the guest
// keeps), undoes its stores, runs the recompiled block from the same entry state, and compares
// registers and every stored byte. A difference is logged (`COMPANION-LOCKSTEP mismatch ...`,
// the first 32) and counted. A block with a store form the check cannot bound is interpreted
// only (`unbounded`). Slow; never in a measurement.
// Limits: only the byte ranges the interpreter stored to are compared and put back, so a block
// that also wrote somewhere else is not seen (and that write stays); and it must run with one
// guest core, or another core's stores between the two executions read as differences.
struct CompanionLockstep {
    uint64_t blocks{};      // compared
    uint64_t mismatches{};
    uint64_t bails{};       // the block handed back to the interpreter mid-way: not compared
    uint64_t left{};        // the interpreter left the block early or faulted in it: not compared
    uint64_t unbounded{};   // interpreted only
    uint64_t distinct{};    // different blocks compared at least once (coverage of the catalog)
};
void set_companion_lockstep(Executor* executor);  // null = off
CompanionLockstep companion_lockstep_counts();
// The bytes a store instruction writes: false for an instruction that stores nothing; `bounded`
// false for a store whose range the check does not compute (string stores).
bool companion_store_range(uint32_t word, const CPUContext& cpu, uint32_t& address, uint32_t& bytes,
                           bool& bounded);

} // namespace nwii::runtime
