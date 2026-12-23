# nwiiu_nx_nro(name sources...): an executable linked against the runtime, libnx and deko3d, plus <name>.nro.
set(NWIIU_NX_VERSION "0.1-nxm1" CACHE STRING "Homebrew menu build identifier")
function(nwiiu_nx_nro name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE nwiiu_recomp ${DEKO3D_LIB})
    target_link_options(${name} PRIVATE -Wl,--gc-sections -Wl,-Map,${name}.map)
    nx_generate_nacp(${name}.nacp NAME "${name}" AUTHOR "NativeU" VERSION "${NWIIU_NX_VERSION}")
    # -DNWIIU_NX_ICON=<256x256 jpg from tools/title_icon.py make>: the game icon in hbmenu (local build output, never committed)
    if(NWIIU_NX_ICON)
        nx_create_nro(${name} NACP ${name}.nacp ICON ${NWIIU_NX_ICON})
    else()
        nx_create_nro(${name} NACP ${name}.nacp)
    endif()
    # Application-mode ExeFS (main + main.npdm in a PFS0): 39-bit address space and a 128 MiB system resource,
    # so svcMapPhysicalMemory backs the guest window. Ryujinx loads it as "NSP" without keys.
    nx_create_exefs(${name}_nsp TARGET ${name} CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/nxm1_app.json)
endfunction()
