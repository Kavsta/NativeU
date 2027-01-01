# Compile options of recompiled guest code (the generated shards), Mac and Switch.
# nxfpc: PowerPC fuses only fmadd/fmsub/fnmadd/fnmsub (std::fma in the semantics). A separate guest
# fmul + fadd must round twice. GCC's GNU C++ default (-ffp-contract=fast) fuses them across
# statements, clang's default (on) within one expression.
#
# buildsplit: the shard ABI. NWIIU_SHARD_ABI_HEADERS is every runtime header a generated shard can reach: what the
# generator emits (runtime/shard_abi.h, patch_guard.h and the per-flavour access headers) plus their includes.
# nwiiu_generated_compile_options puts a build-tree copy of exactly these headers first on the shard target's include
# path (<build>/shard_abi/runtime/*.h, cmake -E copy_if_different). The shard objects therefore depend on the copies:
#   - a header rewritten with the same bytes (branch flip on a shared source tree, tar/rsync mtimes, checkout) leaves the
#     copy and its mtime alone, so no shard is recompiled;
#   - an edit to any other runtime header (executor.h, machine.h, the renderer) cannot reach a shard at all.
# A real edit of a listed header still rebuilds every shard, as it must. shard_abi_test (nWiiURecomp) keeps the list
# equal to the include closure and compiles each listed header against the copies alone.
set(NWIIU_SHARD_ABI_HEADERS
    runtime/batch_accounting.h
    runtime/block_chain.h
    runtime/counted_copy.h
    runtime/cpu_context.h
    runtime/env_cache.h
    runtime/fault_access.h
    runtime/fpr_local.h
    runtime/hot_inline.h
    runtime/hot_layout.h
    runtime/leaf_access.h
    runtime/memory.h
    runtime/native_edges.h
    runtime/patch_guard.h
    runtime/pinned_args.h
    runtime/ppc_nopc.h
    runtime/ppc_pair_span.h
    runtime/ppc_pairs.h
    runtime/ppc_region.h
    runtime/ppc_semantics.h
    runtime/ppc_semantics_inl.h
    runtime/shard_abi.h)
set(NWIIU_SHARD_ABI_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../nWiiURuntime/include" CACHE INTERNAL
    "runtime include root the shard ABI copies are made from")
set(NWIIU_SHARD_ABI_HEADER_LIST "${NWIIU_SHARD_ABI_HEADERS}" CACHE INTERNAL "shard ABI header list")

# nwiiu_shard_abi_include(<out-var>): the directory with the copies (one per build tree) and the target
# nwiiu_shard_abi that keeps them current. -DNWIIU_SHARD_ABI_COPY=OFF = shards use the source headers directly.
option(NWIIU_SHARD_ABI_COPY "compile generated shards against build-tree copies of the shard ABI headers" ON)
function(nwiiu_shard_abi_include out_var)
    set(dir "${CMAKE_BINARY_DIR}/shard_abi")
    if(NOT TARGET nwiiu_shard_abi)
        set(copies)
        foreach(header ${NWIIU_SHARD_ABI_HEADER_LIST})
            set(from "${NWIIU_SHARD_ABI_SOURCE_DIR}/${header}")
            if(NOT EXISTS "${from}")
                message(FATAL_ERROR "buildsplit: NWIIU_SHARD_ABI_HEADERS names a missing header: ${header}")
            endif()
            add_custom_command(OUTPUT "${dir}/${header}"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${from}" "${dir}/${header}"
                DEPENDS "${from}"
                COMMENT "shard ABI ${header}"
                VERBATIM)
            list(APPEND copies "${dir}/${header}")
        endforeach()
        add_custom_target(nwiiu_shard_abi DEPENDS ${copies})
    endif()
    set(${out_var} "${dir}" PARENT_SCOPE)
endfunction()

function(nwiiu_generated_compile_options target)
    if(COMMAND nwiiu_pgo_strip_target)  # macyoshi-recompimpl: NWIIU_PGO_SCOPE=runtime (NwiiuPgo.cmake)
        nwiiu_pgo_strip_target(${target})
    endif()
    target_compile_options(${target} PRIVATE $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>)
    if(NWIIU_SHARD_ABI_COPY)
        nwiiu_shard_abi_include(abi_dir)
        # BEFORE: "runtime/<abi header>" resolves to the copy for every file of the target (the registry, which
        # includes runtime/executor.h from the source tree, gets the same copies through it: one definition each).
        target_include_directories(${target} BEFORE PRIVATE "${abi_dir}")
        add_dependencies(${target} nwiiu_shard_abi)
    endif()
endfunction()
