set(NWIIU_NX_VERSION "0.1-nxm1" CACHE STRING "Homebrew menu build identifier")
# nwiiu_nx_nro(name sources...): an executable linked against the runtime, libnx and deko3d, plus <name>.nro.
function(nwiiu_nx_nro name)
    # nxgate: nx_malloc_wrap.cpp (NWIIU_NX_LOCK_CENSUS malloc-lock census) wraps newlib's __malloc_lock.
    # nxcnt: nx_count_wrap.cpp counts kernel and malloc calls (nxcnt: lines) through linker wraps.
    add_executable(${name} ${ARGN} ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_malloc_wrap.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_count_wrap.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_alloc_census.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_feat_wrap.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_tp_wrap.cpp)
    target_link_libraries(${name} PRIVATE nwiiu_recomp ${DEKO3D_LIB})
    # yoshiwaits: the wait wrappers read their caller's frame record (NWIIU_NX_WAIT_SITES pc1 hint)
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/nx_count_wrap.cpp PROPERTIES COMPILE_OPTIONS
        "-fno-omit-frame-pointer")
    target_link_options(${name} PRIVATE -Wl,--gc-sections -Wl,-Map,${name}.map
        -Wl,--wrap=__malloc_lock -Wl,--wrap=__malloc_unlock
        -Wl,--wrap=svcSleepThread,--wrap=svcSignalProcessWideKey,--wrap=condvarWaitTimeout,--wrap=mutexLock,--wrap=mutexUnlock
        -Wl,--wrap=threadCreate,--wrap=svcExitThread,--wrap=svcWaitSynchronization
        -Wl,--wrap=malloc,--wrap=free,--wrap=calloc,--wrap=realloc,--wrap=memalign
        -Wl,--wrap=getenv,--wrap=setenv  # featlog: nx_feat_wrap.cpp (feature registry)
        -Wl,--wrap=__aarch64_read_tp)  # nxswhd49: nx_tp_wrap.cpp (NWIIU_NX_TP_CENSUS)
    # nxfastmalloc (-DNWIIU_NX_FASTMALLOC=ON, default OFF): thread-caching small-block allocator in front of newlib
    # (nx/fast_malloc.h); run-time switch env NWIIU_NX_FASTMALLOC=1. Objects of the executable (not an archive) so
    # ld resolves the __wrap_ symbols.
    if(NWIIU_NX_FASTMALLOC)
        target_sources(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_fastmalloc.cpp)
        target_compile_definitions(${name} PRIVATE NWIIU_NX_FASTMALLOC=1)
        target_link_options(${name} PRIVATE -Wl,--wrap=_malloc_r -Wl,--wrap=_free_r -Wl,--wrap=_realloc_r
            -Wl,--wrap=_calloc_r -Wl,--wrap=_memalign_r -Wl,--wrap=_malloc_usable_size_r)
    endif()
    # pmnx: hbmenu title + icon per title build (NWIIU_NX_APP_TITLE / NWIIU_NX_ICON, a 256x256 JPEG made from the
    # USER's own meta/iconTex.tga; never in the repo). NACP name: NWIIU_NX_APP_TITLE, else "NativeU - <Game>"
    # (NWIIU_NX_GAME_NAME), else "NativeU - <target>". Default icon: the libnx one.
    if(NWIIU_NX_GAME_NAME)
        set(app_title "NativeU - ${NWIIU_NX_GAME_NAME}")
    else()
        set(app_title "NativeU - ${name}")
    endif()
    if(NWIIU_NX_APP_TITLE AND NOT name MATCHES "_interp$|selftest")
        set(app_title "${NWIIU_NX_APP_TITLE}")
    endif()
    nx_generate_nacp(${name}.nacp NAME "${app_title}" AUTHOR "NativeU" VERSION "${NWIIU_NX_VERSION}")
    if(NWIIU_NX_ICON AND NOT name MATCHES "_interp$|selftest")
        nx_create_nro(${name} NACP ${name}.nacp ICON ${NWIIU_NX_ICON})
    else()
        nx_create_nro(${name} NACP ${name}.nacp)
    endif()
    # Application-mode ExeFS (main + main.npdm in a PFS0): 39-bit address space and a 128 MiB system resource,
    # so svcMapPhysicalMemory backs the guest window. Ryujinx loads it as "NSP" without keys.
    nx_create_exefs(${name}_nsp TARGET ${name} CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/nxm1_app.json)
endfunction()
