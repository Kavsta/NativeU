# nxo2: -DNWIIU_NX_RUNTIME_OPT=O2|O2lto builds the hand-written Switch code (runtime, renderer, shim, platform) at
# -O2 instead of the tree's -Os. The generated guest shards (nx_recompiled) are never listed by the caller, so their
# command lines and objects do not change. Empty (default) adds nothing. O2lto also adds GCC LTO (fat objects) to the
# listed targets only; the shards link as ordinary objects.
#
# nxpgo: O2pgo = GCC profile feedback on the same targets. NWIIU_NX_PGO_DIR (a cache variable read here) decides:
#   no .gcda under it  -> gen:  -O2 -fprofile-generate=/nxport/gcda -fprofile-prefix-path=<build dir>, no LTO.
#                               The NRO writes sdmc:/nxport/gcda/<object path, '/' -> '#'>.gcda at NXDONE
#                               (nx_main.cpp: __gcov_dump, weak, so other builds do not change).
#   .gcda files in it -> use:   -O2 -flto=auto -fprofile-use=<dir> -fprofile-prefix-path=<build dir>
#                               -fprofile-partial-training (copy the card's nxport/gcda files flat into <dir>). Names are
#                               relative object paths, so gen and use need the same build tree layout.
# nwiiu_nx_pgo_mode(<dir> <out_var>) -> gen | use (pure: the script test checks it).
function(nwiiu_nx_pgo_mode dir out)
    if(dir STREQUAL "")
        message(FATAL_ERROR "NWIIU_NX_RUNTIME_OPT=O2pgo needs NWIIU_NX_PGO_DIR=<dir> (empty or missing dir = gen, "
                            "dir with .gcda files = use)")
    endif()
    set(mode gen)
    if(IS_DIRECTORY "${dir}")
        file(GLOB_RECURSE gcda "${dir}/*.gcda")
        if(gcda)
            set(mode use)
        endif()
    elseif(EXISTS "${dir}")
        message(FATAL_ERROR "NWIIU_NX_PGO_DIR=${dir} is a file, not a directory")
    endif()
    set(${out} ${mode} PARENT_SCOPE)
endfunction()

# nwiiu_nx_runtime_opt(<value> <target>...)  - targets that do not exist are skipped.
function(nwiiu_nx_runtime_opt value)
    if(value STREQUAL "")
        return()
    endif()
    if(NOT value MATCHES "^(O2|O2lto|O2pgo)$")
        message(FATAL_ERROR "NWIIU_NX_RUNTIME_OPT must be empty, O2, O2lto or O2pgo, not '${value}'")
    endif()
    set(pgo "")
    if(value STREQUAL "O2pgo")
        nwiiu_nx_pgo_mode("${NWIIU_NX_PGO_DIR}" pgo)
        if(pgo STREQUAL "use")
            file(GLOB gcda "${NWIIU_NX_PGO_DIR}/*.gcda")
            list(LENGTH gcda n)
            message(STATUS "nxpgo: ${n} .gcda files in ${NWIIU_NX_PGO_DIR} (names relative to ${CMAKE_BINARY_DIR})")
        endif()
    endif()
    set(NWIIU_NX_PGO_MODE "${pgo}" PARENT_SCOPE)
    foreach(t ${ARGN})
        if(NOT TARGET ${t})
            continue()
        endif()
        # target options follow CMAKE_CXX_FLAGS_RELEASE on the command line, so this -O2 wins over -Os
        target_compile_options(${t} PRIVATE -O2)
        get_target_property(type ${t} TYPE)
        if(pgo STREQUAL "gen")
            # -fno-profile-values: the indirect-call profiler at every instrumented function entry reads libgcov's
            # TLS slot; b31G aborted in __gcov_indirect_call_profiler_v4_atomic (address = TLS offset, tp 0) on a
            # thread / constructor that runs before the thread pointer is set. Edge counters need no TLS.
            # one flat directory on the card: -fprofile-generate=<dir> names each file <dir>/<object path relative to
            # the build dir, '/' -> '#'>.gcda. b31G2: libgcov could not create the nested directories of the
            # unmangled layout on Horizon ("profiling:...:Skip", 0 files); nx_main creates this one directory.
            target_compile_options(${t} PRIVATE -fprofile-generate=/nxport/gcda "-fprofile-prefix-path=${CMAKE_BINARY_DIR}"
                -fno-profile-values -fprofile-update=atomic)
            if(type STREQUAL "EXECUTABLE")
                # nx_main's weak __gcov_dump reference does not pull libgcov's member: ask for it
                target_link_options(${t} PRIVATE -fprofile-generate -Wl,-u,__gcov_dump)
            endif()
        elseif(pgo STREQUAL "use")
            # training covers one route: other code keeps the static heuristics (partial-training); objects the run
            # never reached have no .gcda (missing-profile) and edited code is not an error (coverage-mismatch)
            set(use "-fprofile-use=${NWIIU_NX_PGO_DIR}" "-fprofile-prefix-path=${CMAKE_BINARY_DIR}"
                -fprofile-partial-training -fprofile-correction -Wno-missing-profile -Wno-error=coverage-mismatch)
            # -fprofile-correction: guest threads park / resume through non-local exits (pinned_args import_entry,
            # b31G4: "profile data is not flow-consistent", edge counts +-49 M); GCC smooths such counts instead of
            # failing the compile
            target_compile_options(${t} PRIVATE -flto=auto -ffat-lto-objects ${use})
            if(type STREQUAL "EXECUTABLE")
                target_link_options(${t} PRIVATE -flto=auto ${use})
            endif()
        endif()
        if(value STREQUAL "O2lto")
            target_compile_options(${t} PRIVATE -flto=auto -ffat-lto-objects)
            if(type STREQUAL "EXECUTABLE")
                target_link_options(${t} PRIVATE -flto=auto)
            endif()
        endif()
    endforeach()
    message(STATUS "nxo2: runtime, renderer and shim at ${value} ${pgo} (generated shards unchanged)")
endfunction()

# nwiiu_nx_runtime_opt_lto(<value> <pgo mode> <out_var>) -> TRUE when the listed targets are built with LTO
# (O2lto, or O2pgo in use mode): the caller then keeps asm-referenced files out of LTO and names the ltrans units in
# the section order.
function(nwiiu_nx_runtime_opt_lto value mode out)
    if(value STREQUAL "O2lto" OR (value STREQUAL "O2pgo" AND mode STREQUAL "use"))
        set(${out} TRUE PARENT_SCOPE)
    else()
        set(${out} FALSE PARENT_SCOPE)
    endif()
endfunction()
