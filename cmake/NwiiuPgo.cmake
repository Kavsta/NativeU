# Opt-in profile-guided optimisation and ThinLTO for the recompiled program and
# the runtime. Everything is off by default; a default configure is unchanged.
#
#   -DNWIIU_PGO=gen   -DNWIIU_PGO_PROFILE=<dir>       instrumented build; each run
#                                                     writes <dir>/nwiiu-<pid>.profraw
#   -DNWIIU_PGO=use   -DNWIIU_PGO_PROFILE=<file.profdata>
#                                                     optimise with a merged profile
#   -DNWIIU_LTO=thin                                  ThinLTO (usable with or without PGO)
#
# Merge the raw files with the llvm-profdata of the SAME toolchain:
#   llvm-profdata merge -o merged.profdata <dir>/*.profraw
# Use gen-ir / use-ir for Clang IR instrumentation. Keep profiles from the
# two kinds of instrumentation separate.

# nwiiu_pgo_flags(<pgo> <profile> <lto> <compile_var> <link_var> <defs_var>)
# Pure function (no target side effects) so a script-mode test can check it.
function(nwiiu_pgo_flags pgo profile lto out_compile out_link out_defs)
    set(compile "")
    set(link "")
    set(defs "")
    if(NOT "${pgo}" MATCHES "^(|gen|use|gen-ir|use-ir)$")
        message(FATAL_ERROR "NWIIU_PGO must be empty, gen, use, gen-ir or use-ir (got '${pgo}')")
    endif()
    if(NOT "${lto}" STREQUAL "" AND NOT "${lto}" STREQUAL "thin")
        message(FATAL_ERROR "NWIIU_LTO must be empty or thin (got '${lto}')")
    endif()
    if("${pgo}" MATCHES "^gen(-ir)?$")
        if("${profile}" STREQUAL "")
            message(FATAL_ERROR "NWIIU_PGO=gen needs NWIIU_PGO_PROFILE=<output directory>")
        endif()
        if("${pgo}" STREQUAL "gen-ir")
            set(instrument "-fprofile-generate=${profile}")
        else()
            set(instrument "-fprofile-instr-generate=${profile}/nwiiu-%p.profraw")
        endif()
        list(APPEND compile "${instrument}")
        list(APPEND link "${instrument}")
        # The runtime ends a bounded run with _Exit, which skips the profile
        # writer; this define makes it call __llvm_profile_write_file first.
        list(APPEND defs "NWIIU_PGO_GEN=1")
    elseif("${pgo}" MATCHES "^use(-ir)?$")
        if("${profile}" STREQUAL "" OR NOT EXISTS "${profile}")
            message(FATAL_ERROR "NWIIU_PGO=use needs NWIIU_PGO_PROFILE=<existing .profdata> (got '${profile}')")
        endif()
        if("${pgo}" STREQUAL "use-ir")
            set(use_profile "-fprofile-use=${profile}")
        else()
            set(use_profile "-fprofile-instr-use=${profile}")
        endif()
        list(APPEND compile "${use_profile}"
             # Functions the training routes never reached, or edited since the
             # profile was recorded, fall back to the normal heuristics; the
             # runtime targets build with -Werror, so keep these quiet.
             "-Wno-profile-instr-unprofiled" "-Wno-profile-instr-out-of-date"
             "-Wno-profile-instr-missing")
    endif()
    if("${lto}" STREQUAL "thin")
        list(APPEND compile "-flto=thin")
        list(APPEND link "-flto=thin")
    endif()
    set(${out_compile} "${compile}" PARENT_SCOPE)
    set(${out_link} "${link}" PARENT_SCOPE)
    set(${out_defs} "${defs}" PARENT_SCOPE)
endfunction()

# macyoshi-recompimpl: NWIIU_PGO_SCOPE=runtime keeps the PGO / LTO compile flags and the
# NWIIU_PGO_GEN define off the generated shards (nwiiu_generated_compile_options calls
# nwiiu_pgo_strip_target): the ~6,000 shard objects stay byte-identical to a plain build, so
# switching gen -> use -> off rebuilds only the runtime + renderer, and the profile survives a
# regenerated export. Link flags stay global (the instrumented runtime needs the profile library).
# all (default) = the old behaviour: every target gets the flags.
# Limits (review 12-31): inline helpers the shards and the runtime share (ppc_semantics, memory.h) may link from
# the plain shard object, so those copies stay unprofiled in the runtime too; the mp10 compat profile builds its
# shards without nwiiu_generated_compile_options, so scope runtime does not reach them (warning below).

# nwiiu_pgo_strip(<scope> <list> <pgo_flags> <out_var>): <list> without the items of <pgo_flags>
# when scope is runtime; unchanged for all. Pure function (script-mode test).
function(nwiiu_pgo_strip scope items flags out_var)
    if(NOT "${scope}" MATCHES "^(|all|runtime)$")
        message(FATAL_ERROR "NWIIU_PGO_SCOPE must be all or runtime (got '${scope}')")
    endif()
    set(result "${items}")
    if("${scope}" STREQUAL "runtime" AND result AND flags)
        list(REMOVE_ITEM result ${flags})
    endif()
    set(${out_var} "${result}" PARENT_SCOPE)
endfunction()

# Called for a generated-shard target (NwiiuGenerated.cmake): drops the directory-level PGO
# compile options (incl. the -D form of the define) this macro added, when NWIIU_PGO_SCOPE=runtime.
function(nwiiu_pgo_strip_target target)
    if(NOT "${NWIIU_PGO_SCOPE}" STREQUAL "runtime")
        return()
    endif()
    # Directory compile options are copied into a target when it is created, so they can be removed
    # here. (Directory compile definitions are not copied; with scope runtime the macro passes the
    # NWIIU_PGO_GEN define as a -D compile option for that reason.)
    get_property(flags GLOBAL PROPERTY NWIIU_PGO_COMPILE_FLAGS)
    get_target_property(opts ${target} COMPILE_OPTIONS)
    if(opts)
        nwiiu_pgo_strip("runtime" "${opts}" "${flags}" opts)
        set_property(TARGET ${target} PROPERTY COMPILE_OPTIONS "${opts}")
    endif()
endfunction()

# Applied once from the top-level CMakeLists, before any add_subdirectory, so the
# runtime, the tools and the generated program all see the same flags
# (the generated shards only with NWIIU_PGO_SCOPE=all, the default).
macro(nwiiu_pgo_apply)
    set(NWIIU_PGO "" CACHE STRING "Opt-in PGO modes gen/use or gen-ir/use-ir. Requires NWIIU_PGO_PROFILE")
    set(NWIIU_PGO_PROFILE "" CACHE STRING "gen: profraw output directory; use: merged .profdata file")
    set(NWIIU_LTO "" CACHE STRING "Opt-in link-time optimisation: thin; default off")
    set(NWIIU_PGO_SCOPE "all" CACHE STRING "all = every target; runtime = not the generated shards")
    nwiiu_pgo_strip("${NWIIU_PGO_SCOPE}" "" "" _nwiiu_pgo_scope_check)
    nwiiu_pgo_flags("${NWIIU_PGO}" "${NWIIU_PGO_PROFILE}" "${NWIIU_LTO}"
                    _nwiiu_pgo_compile _nwiiu_pgo_link _nwiiu_pgo_defs)
    if("${NWIIU_PGO_SCOPE}" STREQUAL "runtime")
        foreach(_d IN LISTS _nwiiu_pgo_defs)
            list(APPEND _nwiiu_pgo_compile "-D${_d}")
        endforeach()
        set(_nwiiu_pgo_defs "")
    endif()
    set_property(GLOBAL PROPERTY NWIIU_PGO_COMPILE_FLAGS "${_nwiiu_pgo_compile}")
    if("${NWIIU_PGO_SCOPE}" STREQUAL "runtime" AND NWIIU_MP10_COMPAT)
        message(WARNING "NWIIU_PGO_SCOPE=runtime: the mp10 shards do not use nwiiu_generated_compile_options and keep the PGO flags")
    endif()
    if(_nwiiu_pgo_compile OR _nwiiu_pgo_link)
        message(STATUS "nwiiu: PGO='${NWIIU_PGO}' LTO='${NWIIU_LTO}' profile='${NWIIU_PGO_PROFILE}' scope='${NWIIU_PGO_SCOPE}'")
        add_compile_options(${_nwiiu_pgo_compile})
        add_link_options(${_nwiiu_pgo_link})
        foreach(_d IN LISTS _nwiiu_pgo_defs)
            add_compile_definitions(${_d})
        endforeach()
    endif()
endmacro()
