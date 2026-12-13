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

# Applied once from the top-level CMakeLists, before any add_subdirectory, so the
# runtime, the tools and the generated program all see the same flags.
macro(nwiiu_pgo_apply)
    set(NWIIU_PGO "" CACHE STRING "Opt-in PGO modes gen/use or gen-ir/use-ir. Requires NWIIU_PGO_PROFILE")
    set(NWIIU_PGO_PROFILE "" CACHE STRING "gen: profraw output directory; use: merged .profdata file")
    set(NWIIU_LTO "" CACHE STRING "Opt-in link-time optimisation: thin; default off")
    nwiiu_pgo_flags("${NWIIU_PGO}" "${NWIIU_PGO_PROFILE}" "${NWIIU_LTO}"
                    _nwiiu_pgo_compile _nwiiu_pgo_link _nwiiu_pgo_defs)
    if(_nwiiu_pgo_compile OR _nwiiu_pgo_link)
        message(STATUS "nwiiu: PGO='${NWIIU_PGO}' LTO='${NWIIU_LTO}' profile='${NWIIU_PGO_PROFILE}'")
        add_compile_options(${_nwiiu_pgo_compile})
        add_link_options(${_nwiiu_pgo_link})
        foreach(_d IN LISTS _nwiiu_pgo_defs)
            add_compile_definitions(${_d})
        endforeach()
    endif()
endmacro()
