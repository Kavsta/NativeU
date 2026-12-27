#pragma once

// Cheats (yoshicheat 2026-12-22): opt-in, off by default, title-neutral.
//
//   NWIIU_CHEATS=name1,name2   enables the named cheats of the title profile
//                              ("all" = every cheat the profile declares).
//                              Unset / empty / "0" = no cheat, no patch, no cost.
//
// Two kinds, both declared in the title profile (configs/<title>.toml):
//
// 1. Code cheats: a `CheatReg` row in [hle_hooks]. In a static recompiler a
//    guest instruction cannot be rewritten, so the cheat runs at the start of a
//    recompiled block, edits one guest register, then hands the block back to
//    the guest code (patch bypass). Cemu's "li r0, X" / "nop the store" patches
//    map onto this: make the value a store is about to write harmless.
//
//      [hle_hooks]
//      "02929750" = "CheatReg(cheat=invuln,reg=r0,op=max,src=[r29+5C4],expect=901D05C4)"
//
//    reg     register edited (r0..r31)
//    op      set | max | min (signed 32-bit compare) | add
//    src     #imm (hex) | rN | [rN+hex] / [rN-hex] (32-bit guest load)
//    expect  optional: the guest instruction word at the hook address. When it
//            differs (another game version) the cheat is not installed and a
//            CHEAT line says so. An instruction-pattern check, not game code.
//    The address must start a recompiled block (a branch target); the
//    generator emits the patch test there from the same row.
//
// 2. Data cheats: a [cheats] table, applied at every GX2 swap, read from
//    NWIIU_CHEATS_FILE (a sidecar such as configs/<title>/cheats.toml), else
//    from NWIIU_TITLE_CONFIG. Until the analyzer accepts a [cheats] table in the
//    title profile (it rejects unknown tables), keep data cheats in the sidecar.
//
//      [cheats]
//      lives = "freeze u8 [1030A000]+12 = 63; once u32 10400000 = 1"
//
//    freeze  writes the value at every swap; once writes it at the first swap
//    where the address resolves. Address = hex, or a pointer chain
//    [base]+off+off (each [..] is a 32-bit load; a null or unmapped pointer
//    skips the op this swap). Size u8 | u16 | u32.

#include "runtime/cpu_context.h"
#include "runtime/memory.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime::cheats {

// NWIIU_CHEATS list logic (pure; tested). `env` may be null.
bool enabled_in(const char* env, std::string_view name);
// Reads NWIIU_CHEATS (uncached: called at registration, not per frame).
bool enabled(std::string_view name);
bool any_enabled();

// ---- code cheats ----------------------------------------------------------
struct RegEdit {
    enum class Op { set, max, min, add };
    enum class Src { imm, reg, mem };
    std::string cheat;
    uint32_t reg = 0;
    Op op = Op::set;
    Src src = Src::imm;
    uint32_t src_reg = 0;
    int32_t offset = 0;   // mem: [src_reg + offset]
    uint32_t imm = 0;     // imm
    bool has_expect = false;
    uint32_t expect = 0;
};
// "CheatReg(cheat=..,reg=..,op=..,src=..[,expect=..])"; throws
// std::runtime_error with the spec in the message when malformed.
RegEdit parse_reg_edit(std::string_view spec);
// Applies the edit to cpu.gpr[reg]. Returns false (cpu unchanged) when a
// memory source is unreadable.
bool apply_reg_edit(const RegEdit& edit, CPUContext& cpu, const GuestMemory& memory);

// ---- data cheats ----------------------------------------------------------
struct MemOp {
    bool freeze = true;            // false = once
    uint8_t size = 4;              // 1, 2, 4
    uint32_t base = 0;             // first address
    bool deref_base = false;       // [base]
    std::vector<int32_t> offsets;  // each added, then loaded except the last
    uint32_t value = 0;
    bool done = false;             // once: written
};
// "op; op; ..." of one [cheats] entry; throws std::runtime_error when malformed.
std::vector<MemOp> parse_mem_ops(std::string_view text);
// Resolves the address of `op` (pointer chain). False when a pointer is null
// or unreadable.
bool resolve(const MemOp& op, const GuestMemory& memory, uint32_t& address);
// Applies every op (freeze always, once until written). Returns ops written.
size_t apply_mem_ops(std::vector<MemOp>& ops, GuestMemory& memory);

// The enabled entries of a profile's [cheats] table (pure; tested):
// `enabled_env` as NWIIU_CHEATS.
struct DataCheat {
    std::string name;
    std::vector<MemOp> ops;
};
std::vector<DataCheat> parse_cheats_table(std::string_view toml_text,
                                          const char* enabled_env);

// Swap hook: on the first call reads NWIIU_CHEATS + the cheats file and
// logs one CHEATS line; then applies the data cheats. Free when no cheat is on.
void on_swap(GuestMemory& memory);

}  // namespace nwii::runtime::cheats
