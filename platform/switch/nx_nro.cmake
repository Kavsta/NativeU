# nwiiu_nx_nro(name sources...): an executable linked against the runtime, libnx and deko3d, plus <name>.nro.
set(NWIIU_NX_VERSION "0.1-nxm1" CACHE STRING "Homebrew menu build identifier")
function(nwiiu_nx_nro name)
    # nxgate: nx_malloc_wrap.cpp (NWIIU_NX_LOCK_CENSUS malloc-lock census) wraps newlib's __malloc_lock.
    add_executable(${name} ${ARGN} ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_malloc_wrap.cpp)
    target_link_libraries(${name} PRIVATE nwiiu_recomp ${DEKO3D_LIB})
    target_link_options(${name} PRIVATE -Wl,--gc-sections -Wl,-Map,${name}.map
        -Wl,--wrap=__malloc_lock -Wl,--wrap=__malloc_unlock)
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
