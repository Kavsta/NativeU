#pragma once
// buildsplit: the whole runtime surface a generated shard (block_NNNN.cpp) is compiled against.
//
// A shard holds the recompiled blocks, their dispatcher and one registration function. Blocks and the dispatcher use
// the guest-ABI headers (cpu_context, memory, ppc_semantics, block_chain, patch_guard and the per-flavour access
// headers the generator names). Registration only hands five words per block to the executor, so it goes through the
// two out-of-line functions below instead of the Executor class: runtime/executor.h and what it pulls in (HLE gates,
// hot imports, the execution image, analyzer headers) are not part of a shard's dependencies, and an edit there
// rebuilds the runtime, not ~6000 shards. cmake/NwiiuGenerated.cmake lists the shard-visible headers
// (NWIIU_SHARD_ABI_HEADERS); shard_abi_test fails when a shard header reaches outside that list.
//
// The two includes keep the order runtime/executor.h used to give a shard (ppc_semantics, then block_chain).
#include "runtime/ppc_semantics.h"
#include "runtime/block_chain.h"

#include <cstdint>

namespace nwii::runtime {
class Executor;

using NativeThunk = void (*)(CPUContext&, GuestMemory&);
// pinregs: a block body in the pinned convention of runtime/pinned_args.h,
// type-erased so this header does not need that one.
using PinnedBlock = void (*)();

// Executor::register_native / Executor::register_native_pinned, out of line (executor.cpp). Startup only.
void shard_register_native(Executor& executor, uint32_t address, uint64_t instruction_count,
                           NativeThunk thunk, NativeThunk block);
void shard_register_native_pinned(Executor& executor, uint32_t address, uint64_t instruction_count,
                                  NativeThunk thunk, NativeThunk block, PinnedBlock pinned);
// Executor::is_patched(address) for the hook test a generated dispatcher makes at a profile hook address.
bool shard_is_patched(const Executor& executor, uint32_t address);

// What a shard's registration function calls: the same overloads as Executor::register_native.
class ShardRegistrar {
public:
    explicit ShardRegistrar(Executor& executor) : executor_(executor) {}
    void register_native(uint32_t address, uint64_t instruction_count,
                         NativeThunk thunk, NativeThunk block = nullptr) const {
        shard_register_native(executor_, address, instruction_count, thunk, block);
    }
    template<class Pinned>
    void register_native(uint32_t address, uint64_t instruction_count,
                         NativeThunk thunk, NativeThunk block, Pinned* pinned) const {
        shard_register_native_pinned(executor_, address, instruction_count, thunk, block,
                                     reinterpret_cast<PinnedBlock>(pinned));
    }

private:
    Executor& executor_;
};
} // namespace nwii::runtime
