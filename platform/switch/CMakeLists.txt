# nxm1: NativeU runtime for Nintendo Switch (Horizon, libnx + deko3d), built with devkitA64.
#   cmake -S platform/switch -B build-nx -G Ninja -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake \
#         [-DNWIIU_NX_GENERATED=<dir with registry.cpp + block_*.cpp>]
# The Mac build (top-level CMakeLists.txt) does not include this file. Without NWIIU_NX_GENERATED only the
# libraries and the platform self-test NRO are built (no game code); with it, the title NRO links the shards.
cmake_minimum_required(VERSION 3.20)
project(nwiiu_switch LANGUAGES C CXX)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "NintendoSwitch")
    message(FATAL_ERROR "platform/switch needs the devkitPro Switch toolchain (Switch.cmake)")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)   # newlib hides some POSIX bits under strict ISO mode
get_filename_component(NU "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

find_package(ZLIB REQUIRED)
# nxm2: deko3d built from source with the blend dst-alpha fix (third_party/deko3d-blend-dst-alpha.patch);
# -DNWIIU_NX_DEKO3D_ROOT=<deko3d checkout with lib/libdeko3d.a>. Without it the packaged 0.5.0 is used
# (FuncAlphaDst then repeats the colour dst factor).
if(NWIIU_NX_DEKO3D_ROOT)
    set(DEKO3D_LIB ${NWIIU_NX_DEKO3D_ROOT}/lib/libdeko3d.a)
    set(DEKO3D_INCLUDE ${NWIIU_NX_DEKO3D_ROOT}/include)
    message(STATUS "nxm2: deko3d from ${NWIIU_NX_DEKO3D_ROOT}")
else()
    find_library(DEKO3D_LIB NAMES deko3d PATHS ${DEVKITPRO}/libnx/lib REQUIRED)
    set(DEKO3D_INCLUDE ${DEVKITPRO}/libnx/include)
endif()
# Private to the runtime and the shim: the recompiled shards' flags stay unchanged (no 40-min rebuild).
# nxm2: the SDL3 headers (zlib licence, not vendored) for the renderer + shim: -DNWIIU_NX_SDL3_INCLUDE=<dir
# containing SDL3/>. No SDL library is linked; src/sdl_nx implements the subset on libnx/deko3d.

# NWIIU_NO_SHADERC is no longer read (nxm2: include/shaderc/shaderc.hpp stands in) but stays defined so the
# recompiled shards' command lines, and their objects, do not change.
add_compile_definitions(NWIIU_PLATFORM_SWITCH=1 NWIIU_NO_SHADERC=1)
# msl_convert.cpp's SPIR-V helpers without its SPIRV-Cross MSL path (only for the files that read it, so the
# shards' flags do not change)
set_source_files_properties(${NU}/nWiiURuntime/src/msl_convert.cpp PROPERTIES COMPILE_DEFINITIONS NWIIU_NO_SPIRV_CROSS=1)
add_compile_options(-ffunction-sections -fdata-sections -Wno-psabi)

# ---- analyzer (RPX loader, hashes) ----
add_library(nwiiu_analyzer STATIC
    ${NU}/nWiiUAnalyzer/src/analysis.cpp ${NU}/nWiiUAnalyzer/src/game_config.cpp
    ${NU}/nWiiUAnalyzer/src/hash.cpp ${NU}/nWiiUAnalyzer/src/manifest.cpp ${NU}/nWiiUAnalyzer/src/rpx.cpp)
target_include_directories(nwiiu_analyzer PUBLIC ${NU}/nWiiUAnalyzer/include)
target_link_libraries(nwiiu_analyzer PUBLIC ZLIB::ZLIB)

# ---- archive VFS without .wua (folder dumps on the SD card) ----
add_library(nwiiu_wua_vfs STATIC ${NU}/nWiiURuntime/src/wua_vfs.cpp)
target_include_directories(nwiiu_wua_vfs PRIVATE ${NU}/nWiiURuntime/include)

# ---- runtime (Mac-only pieces left out or stubbed behind the platform seam) ----
set(R ${NU}/nWiiURuntime/src)
set(lzma ${NU}/nWiiURuntime/third_party/lzma920/LzmaDec.c ${NU}/nWiiURuntime/third_party/lzma920/Lzma2Dec.c)
set_source_files_properties(${lzma} PROPERTIES LANGUAGE CXX)
add_library(nwiiu_runtime STATIC ${lzma}
    ${R}/cafe_lzma.cpp ${R}/memory.cpp ${R}/execution_image.cpp ${R}/ppc_semantics.cpp ${R}/executor.cpp
    ${R}/cafe_runtime.cpp ${R}/cafe_proc_ui.cpp
    ${R}/gx2_runtime.cpp ${R}/gx2r_resources.cpp ${R}/h264_runtime.cpp ${R}/latte_surface.cpp ${R}/latte_shader.cpp
    ${R}/cafe_coreinit.cpp ${R}/cafe_coreinit_extra.cpp ${R}/cafe_coreinit_mp.cpp
    ${R}/cafe_libs.cpp ${R}/dynamic_rpl.cpp ${R}/cafe_nfp.cpp ${R}/cafe_zlib.cpp ${R}/cafe_misc.cpp
    ${R}/cafe_filesystem.cpp ${R}/save_journal.cpp ${R}/cafe_olv.cpp ${R}/cafe_padscore.cpp ${R}/cafe_swkbd.cpp
    ${R}/cafe_act.cpp ${R}/machine.cpp ${R}/machine_host_threads.cpp ${R}/machine_exit_fast.cpp ${R}/native_hooks.cpp
    ${R}/patch_guard.cpp ${R}/block_chain.cpp ${R}/pinned_args.cpp ${R}/fault_access.cpp ${R}/flightrec.cpp
    ${R}/shader_cache.cpp ${R}/zcache.cpp ${R}/nxpak.cpp ${R}/content_pack.cpp ${R}/pipeline_list.cpp ${R}/lz.cpp ${R}/shader_optimizer.cpp
    ${R}/pm4_shader.cpp ${R}/nw4f_bfsha.cpp ${R}/gfac.cpp ${R}/gfd.cpp ${R}/sharc.cpp ${R}/unity_assets.cpp
    ${R}/title_config.cpp ${R}/first_launch.cpp ${R}/gs_prep.cpp ${R}/cemu_entries.cpp
    ${R}/metalfx_upscale.cpp ${R}/card_text.cpp ${R}/gpu_time_metal.cpp ${R}/mtl_draw_direct_metal.cpp
    ${R}/msl_convert.cpp ${R}/msl_shgen.cpp ${R}/pretranslate.cpp ${R}/shader_scan.cpp
    ${R}/feat_registry.cpp ${R}/savestate.cpp ${R}/cheats.cpp ${R}/leaf_hooks.cpp ${R}/rewrites.cpp ${R}/heap_index.cpp ${R}/spike_sample.cpp ${R}/code_patch.cpp ${R}/bpe_hook.cpp ${R}/task_wait.cpp ${R}/so_cpu.cpp ${R}/latte_so_gather.cpp ${R}/draw_cull.cpp
    ${R}/cafe_tls.cpp ${R}/cafe_vmem.cpp ${R}/companion_blocks.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_platform.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_profile_menu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_present.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_membench.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_prof.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_watchdog.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_selfbench.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_absrv.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_sd_model.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_stubs.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_shaderc.cpp)
target_include_directories(nwiiu_runtime PUBLIC ${NU}/nWiiURuntime/include ${CMAKE_CURRENT_SOURCE_DIR}/include)
# nxbest: SO_CPU kernels must match the GPU path bit for bit (no fused multiply-add contraction), as on the Mac.
set_source_files_properties(${R}/so_cpu.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off;-fno-fast-math")
set_source_files_properties(${R}/draw_cull.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off;-fno-fast-math")
# nxfpc: the interpreter's copies of the same semantics, no fused fmul+fadd either (cmake/NwiiuGenerated.cmake).
set_source_files_properties(${R}/ppc_semantics.cpp ${R}/executor.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
# nxrcpu: -DNWIIU_NX_HOT_O2=ON builds the render-thread TUs at -O2 instead of the tree's -Os (hw22 hub samples:
# BulkView::read32 and other one-line helpers are out-of-line calls at -Os). Code size stays dominated by the
# generated shards (still -Os). Default OFF.
option(NWIIU_NX_FASTMALLOC "nxfastmalloc: link the thread-caching allocator in front of newlib (run-time env NWIIU_NX_FASTMALLOC=1)" OFF)
option(NWIIU_NX_HOT_O2 "build the render-thread TUs (nx_main, nx_sdl_gpu, nx_sdl_render, so_cpu) at -O2" OFF)
if(NWIIU_NX_HOT_O2)
    set_source_files_properties(${R}/so_cpu.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off;-fno-fast-math;-O2")
    message(STATUS "nxrcpu: render-thread TUs at -O2")
endif()
target_include_directories(nwiiu_runtime PRIVATE ${NU}/nWiiURuntime/third_party/lzma920)
target_include_directories(nwiiu_runtime BEFORE PRIVATE ${DEKO3D_INCLUDE})
# Same translator stamp as the Mac build (nWiiURuntime/CMakeLists.txt), so the USER's harvested shader cache
# (SPIR-V records keyed by it) hits on Switch.
file(SHA256 ${NU}/nWiiURuntime/src/latte_shader.cpp NX_LATTE_CPP_SHA)
file(SHA256 ${NU}/nWiiURuntime/include/runtime/latte_shader.h NX_LATTE_H_SHA)
string(SUBSTRING "${NX_LATTE_CPP_SHA}" 0 16 NX_LATTE_CPP_SHA)
string(SUBSTRING "${NX_LATTE_H_SHA}" 0 16 NX_LATTE_H_SHA)
# nxbootmc: -DNWIIU_NX_TRANSLATOR_STAMP=<cpp16>-<h16> keeps a harvested cache's stamp when a latte_shader edit leaves
# every translation output unchanged (e.g. the lazy stream-out SPIR-V pick: new entry point only). A wrong override
# serves stale SPIR-V: only with a byte-equal translation proof.
set(NWIIU_NX_TRANSLATOR_STAMP "" CACHE STRING "override the translator stamp (empty = hash of latte_shader.*)")
if(NWIIU_NX_TRANSLATOR_STAMP)
    string(REGEX MATCH "^[0-9a-f]+-[0-9a-f]+$" NX_STAMP_OK "${NWIIU_NX_TRANSLATOR_STAMP}")
    if(NOT NX_STAMP_OK)
        message(FATAL_ERROR "NWIIU_NX_TRANSLATOR_STAMP must look like <hex>-<hex>")
    endif()
    string(REGEX REPLACE "-.*" "" NX_LATTE_CPP_SHA "${NWIIU_NX_TRANSLATOR_STAMP}")
    string(REGEX REPLACE ".*-" "" NX_LATTE_H_SHA "${NWIIU_NX_TRANSLATOR_STAMP}")
endif()
set_source_files_properties(${R}/shader_cache.cpp PROPERTIES COMPILE_DEFINITIONS
    "NWIIU_TRANSLATOR_STAMP=\"${NX_LATTE_CPP_SHA}-${NX_LATTE_H_SHA}\"")
# best6b: build tag shown at the start of the overlay's first line (e.g. "6b 3c443c4f"); empty = none.
set(NWIIU_NX_BUILD_TAG "" CACHE STRING "build tag for the on-screen overlay (name + short sha)")
set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/nx_watchdog.cpp PROPERTIES COMPILE_DEFINITIONS
    "NWIIU_NX_BUILD_TAG=\"${NWIIU_NX_BUILD_TAG}\"")
# nxbench: the report names the build (tag + codegen tag).
set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/nx_selfbench.cpp PROPERTIES COMPILE_DEFINITIONS
    "NWIIU_NX_BUILD_TAG=\"${NWIIU_NX_BUILD_TAG}\";NWIIU_NX_CODEGEN_TAG=\"${NWIIU_NX_CODEGEN_TAG}\"")
# nxm2b: logged at start-up (nx_main) so a stale b1 source sync (m2f1: an old latte_shader.cpp gave another stamp,
# every cache record was re-keyed and re-translated with no SPIR-V) is visible in the first lines of the log.
set(NX_TRANSLATOR_STAMP "${NX_LATTE_CPP_SHA}-${NX_LATTE_H_SHA}")
message(STATUS "nx translator stamp ${NX_TRANSLATOR_STAMP}")
# nxkit2: libnx heap size in MiB (default 1024 in nx_platform.cpp). The NRO kit is built with 2304: an NRO has no
# system resource, so no guest window; the guest memory falls back to the heap (heap_in_use ~600 MiB at start, ~900+ at
# swap 2700 with the 1024 MiB heap -> bad_alloc). Under hbmenu the loader's heap override ignores it (all memory).
# nxfaultheap: "all" (or 0) = libnx sizes the heap itself from the free process memory (svcGetInfo total - used - 2 MiB,
# libnx __libnx_initheap with __nx_heap_size 0), i.e. what hbloader's override gives on hardware. A fixed 2304 left
# ~420 MiB of Ryujinx's 3285 MiB pool unused while the code-memory window (allocated from the heap) ran out of heap.
set(NWIIU_NX_HEAP_MB "" CACHE STRING "libnx heap MiB (empty = source default 1024; all or 0 = all free memory)")
if(NOT "${NWIIU_NX_HEAP_MB}" STREQUAL "")
    set(NX_HEAP_MB_DEF "${NWIIU_NX_HEAP_MB}")
    if(NX_HEAP_MB_DEF STREQUAL "all")
        set(NX_HEAP_MB_DEF 0)
    endif()
    if(NOT NX_HEAP_MB_DEF MATCHES "^[0-9]+$")
        message(FATAL_ERROR "NWIIU_NX_HEAP_MB must be a number of MiB or all, not '${NWIIU_NX_HEAP_MB}'")
    endif()
    message(STATUS "nx libnx heap MiB ${NX_HEAP_MB_DEF} (0 = all free memory)")
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/nx_platform.cpp PROPERTIES COMPILE_DEFINITIONS
        "NWIIU_NX_HEAP_MB=${NX_HEAP_MB_DEF}")
endif()
# nxperf: nu/yoshi-best compresses shader cache entries with zstd (runtime/zcache.cpp). devkitPro's switch-zstd package
# could not be installed without root on b1, so: -DNWIIU_NX_ZSTD_ROOT=<dir with include/zstd.h zdict.h and lib/libzstd.a>
# (zstd 1.5.7 built with devkitA64; or the portlib when it is installed).
if(NWIIU_NX_ZSTD_ROOT)
    set(NX_ZSTD_INCLUDE ${NWIIU_NX_ZSTD_ROOT}/include)
    set(NX_ZSTD_LIB ${NWIIU_NX_ZSTD_ROOT}/lib/libzstd.a)
else()
    find_path(NX_ZSTD_INCLUDE zstd.h PATHS ${DEVKITPRO}/portlibs/switch/include REQUIRED)
    find_library(NX_ZSTD_LIB NAMES zstd PATHS ${DEVKITPRO}/portlibs/switch/lib REQUIRED)
endif()
target_include_directories(nwiiu_runtime PRIVATE ${NX_ZSTD_INCLUDE})
target_link_libraries(nwiiu_runtime PUBLIC nwiiu_analyzer nwiiu_wua_vfs ${DEKO3D_LIB} ${NX_ZSTD_LIB})
# pmnx: .wua titles read in place on the Switch too (zarchive over the same libzstd): exFAT cards and Ryujinx runs
# keep one archive instead of 8000+ loose files (FAT32 still needs the loose dump: files > 4 GiB). Same PUBLIC define
# as the Mac build (cmake/NwiiuWua.cmake): wua_vfs.h's Archive layout depends on it.
set(NX_ZA ${NU}/nWiiURuntime/third_party/zarchive)
add_library(nwiiu_zarchive STATIC ${NX_ZA}/src/zarchivereader.cpp ${NX_ZA}/src/sha_256.c)
target_include_directories(nwiiu_zarchive SYSTEM PUBLIC ${NX_ZA}/include ${NX_ZA}/src)
target_include_directories(nwiiu_zarchive SYSTEM PRIVATE ${NX_ZSTD_INCLUDE})
target_link_libraries(nwiiu_zarchive PUBLIC ${NX_ZSTD_LIB})
target_link_libraries(nwiiu_wua_vfs PUBLIC nwiiu_zarchive)
target_compile_definitions(nwiiu_wua_vfs PUBLIC NWIIU_HAVE_ZSTD=1)

if(NWIIU_NX_SDL3_INCLUDE)
    add_library(nwiiu_sdl_nx STATIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src/sdl_nx/nx_sdl_core.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/sdl_nx/nx_sdl_gpu.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/sdl_nx/nx_sdl_render.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_runtime_stubs.cpp)
    target_include_directories(nwiiu_sdl_nx PUBLIC ${NWIIU_NX_SDL3_INCLUDE})
    target_include_directories(nwiiu_sdl_nx BEFORE PRIVATE ${DEKO3D_INCLUDE})
    target_link_libraries(nwiiu_sdl_nx PUBLIC nwiiu_runtime)
    if(NWIIU_NX_HOT_O2)
        set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/sdl_nx/nx_sdl_gpu.cpp
            ${CMAKE_CURRENT_SOURCE_DIR}/src/sdl_nx/nx_sdl_render.cpp PROPERTIES COMPILE_OPTIONS "-O2")
    endif()
endif()

add_library(nwiiu_recomp STATIC ${NU}/nWiiURecomp/src/runner_cli.cpp)
target_include_directories(nwiiu_recomp PUBLIC ${NU}/nWiiURecomp/include)
target_link_libraries(nwiiu_recomp PUBLIC nwiiu_runtime)

# Optional target-built FFmpeg for titles which use Cafe H264DEC.
set(NWIIU_NX_FFMPEG_ROOT "" CACHE PATH "Switch portlibs with libavcodec and libavutil")
if(NWIIU_NX_FFMPEG_ROOT)
    set_property(SOURCE ${R}/h264_runtime.cpp APPEND PROPERTY COMPILE_DEFINITIONS NWIIU_H264_FFMPEG=1)
    set_property(SOURCE ${R}/h264_runtime.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${NWIIU_NX_FFMPEG_ROOT}/include")
    foreach(codec_lib avcodec swresample avutil dav1d)
        target_link_libraries(nwiiu_runtime PRIVATE "${NWIIU_NX_FFMPEG_ROOT}/lib/lib${codec_lib}.a")
    endforeach()
    target_link_libraries(nwiiu_runtime PRIVATE ZLIB::ZLIB)
endif()
# ---- per-title build (pmnx) ----
# NWIIU_NX_TITLE: slug of the SD folder sdmc:/switch/nxport-<slug>/ and of the NRO (<slug>_nx.nro); NWIIU_NX_RPX:
# default executable name in <root>/content/code (see include/nx/title_paths.h). Yoshi (the defaults) keeps its paths.
set(NWIIU_NX_TITLE "" CACHE STRING "title slug: SD folder switch/nxport-<slug>, NRO <slug>_nx")
set(NWIIU_NX_RPX "" CACHE STRING "default RPX name under content/code")
set(NWIIU_NX_APP_TITLE "" CACHE STRING "hbmenu title of the title NRO (empty = target name)")
set(NWIIU_NX_ICON "" CACHE FILEPATH "256x256 JPEG icon of the title NRO (empty = libnx default)")
if(NOT "${NWIIU_NX_TITLE}" STREQUAL "" AND NOT NWIIU_NX_TITLE MATCHES "^[a-z0-9][a-z0-9-]*$")
    message(FATAL_ERROR "NWIIU_NX_TITLE must be lower-case letters, digits and '-' (got '${NWIIU_NX_TITLE}')")
endif()
if(NWIIU_NX_RPX AND NOT NWIIU_NX_RPX MATCHES "^[a-zA-Z0-9_.-]+[.][rR][pP][xX]$")
    message(FATAL_ERROR "NWIIU_NX_RPX must be an executable file name")
endif()

# ---- NROs ----
include(${CMAKE_CURRENT_SOURCE_DIR}/nx_nro.cmake)
nwiiu_nx_nro(nxm1_selftest ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_selftest_main.cpp)
if(NWIIU_NX_GENERATED)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/gen")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${NWIIU_NX_GENERATED}/main.cpp")
    include("${CMAKE_CURRENT_SOURCE_DIR}/title_paths.cmake")
    nativeu_title_paths("${NWIIU_NX_GENERATED}/main.cpp" "${CMAKE_CURRENT_BINARY_DIR}/gen/title_paths.h")
    set(NX_TITLE_NRO "${nx_title}")
    set(NWIIU_NX_RPX "${nx_rpx}")
    set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_platform.cpp APPEND PROPERTY COMPILE_DEFINITIONS
        "NWIIU_NX_TITLE_SLUG=\"${nx_slug}\"")
    foreach(lib nwiiu_runtime nwiiu_sdl_nx)
        if(TARGET ${lib})
            target_include_directories(${lib} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/gen")
            target_compile_definitions(${lib} PRIVATE NWIIU_NX_TITLE_BUILD=1)
        endif()
    endforeach()
    file(GLOB nx_shards ${NWIIU_NX_GENERATED}/block_*.cpp)
    list(LENGTH nx_shards nx_shard_count)
    if(NWIIU_NX_SHARD_LIMIT)
        list(SUBLIST nx_shards 0 ${NWIIU_NX_SHARD_LIMIT} nx_shards)
    endif()
    message(STATUS "nxm1: ${nx_shard_count} shards in ${NWIIU_NX_GENERATED}")
    # The generated main.cpp carries the title profile (target + HLE hooks) between these two markers;
    # its SDL runner is not used on Switch.
    file(READ ${NWIIU_NX_GENERATED}/main.cpp nx_main_text)
    string(FIND "${nx_main_text}" "void register_recompiled_blocks" nx_from)
    string(FIND "${nx_main_text}" "int main(" nx_to)
    if(nx_from LESS 0 OR nx_to LESS nx_from)
        message(FATAL_ERROR "nxm1: no profile section in ${NWIIU_NX_GENERATED}/main.cpp")
    endif()
    math(EXPR nx_len "${nx_to} - ${nx_from}")
    string(SUBSTRING "${nx_main_text}" ${nx_from} ${nx_len} nx_profile)
    string(REPLACE "void register_recompiled_blocks(nwii::runtime::Executor& executor);" "" nx_profile "${nx_profile}")
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/gen/nx_profile.inc "${nx_profile}")
    add_library(nx_recompiled OBJECT ${NWIIU_NX_GENERATED}/registry.cpp ${nx_shards})
    target_link_libraries(nx_recompiled PRIVATE nwiiu_runtime)
    include(${NU}/cmake/NwiiuGenerated.cmake)
    nwiiu_generated_compile_options(nx_recompiled)
    option(NWIIU_NX_COMPACT_SHARDS "Use the Stage 66 PCH and -O1 settings for generated code" OFF)
    if(NWIIU_NX_COMPACT_SHARDS)
        target_precompile_headers(nx_recompiled PRIVATE
            <runtime/executor.h> <runtime/patch_guard.h> <runtime/ppc_semantics.h>
            <runtime/batch_accounting.h> <runtime/block_chain.h>)
        target_compile_options(nx_recompiled PRIVATE -O1)
    endif()
    if(NOT NWIIU_NX_SDL3_INCLUDE)
        message(FATAL_ERROR "nxm2: the title runner needs -DNWIIU_NX_SDL3_INCLUDE (SDL3 headers)")
    endif()
    nwiiu_nx_nro(${NX_TITLE_NRO} ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_main.cpp $<TARGET_OBJECTS:nx_recompiled>)
    target_include_directories(${NX_TITLE_NRO} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/gen)
    target_link_libraries(${NX_TITLE_NRO} PRIVATE nwiiu_sdl_nx)
    # nxfault: crt0's jump to libnx's exception entry goes through nx_fault_entry.cpp first (data aborts at fault
    # sites of a --fault-access export resume at their slow path; everything else reaches libnx unchanged). Linked
    # into every title NRO: without fault sites the table is empty and the wrapper only forwards.
    # linked as an object of the executable: ld does not pull an archive member for a __wrap_ symbol (12-23 b1 link)
    target_sources(${NX_TITLE_NRO} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_fault_entry.cpp)
    target_link_options(${NX_TITLE_NRO} PRIVATE -Wl,--wrap=__libnx_exception_entry)
    # nxcode: an export made with `--hot-order ... --hot-tiers` carries hot_sections.ld (the hot parts of the profile's
    # tier 0/1 blocks, hottest tier first). GNU ld --section-ordering-file places them at the start of .text; the
    # NRO header (crt0) has to stay at offset 0, so it is listed first. -DNWIIU_NX_HOT_SECTIONS=OFF links without.
    option(NWIIU_NX_HOT_SECTIONS "pack the export's hot_sections.ld tiers at the start of .text" ON)
    # nxlayout: -DNWIIU_NX_HW_LAYOUT=<hw_layout.txt> (tools/nx_hw_layout.py build, from console NWIIU_NX_PROF samples)
    # puts the HW-hot blocks / runtime / libc functions first (heat buckets), then the tiers, the runtime, and every
    # other non-shard input (newlib, libnx, libstdc++, renderer TUs: no long-branch veneers from the runtime), shards
    # last. Link only: the export and the shard objects do not change. Empty (default) = the link below, unchanged.
    set(NWIIU_NX_HW_LAYOUT "" CACHE FILEPATH "HW-sample .text layout (tools/nx_hw_layout.py build output); empty = off")
    if(NWIIU_NX_HW_LAYOUT)
        if(NOT EXISTS ${NWIIU_NX_HW_LAYOUT})
            message(FATAL_ERROR "nxlayout: NWIIU_NX_HW_LAYOUT=${NWIIU_NX_HW_LAYOUT} does not exist")
        endif()
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        set(nx_hw_args ${NU}/tools/nx_hw_layout.py order ${NWIIU_NX_HW_LAYOUT}
            -o ${CMAKE_CURRENT_BINARY_DIR}/gen/nx_section_order.ld)
        if(NWIIU_NX_HOT_SECTIONS AND EXISTS ${NWIIU_NX_GENERATED}/hot_sections.ld)
            list(APPEND nx_hw_args --hot-sections ${NWIIU_NX_GENERATED}/hot_sections.ld)
            set_property(TARGET yoshi_nx APPEND PROPERTY LINK_DEPENDS ${NWIIU_NX_GENERATED}/hot_sections.ld)
        endif()
        file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/gen)
        execute_process(COMMAND ${Python3_EXECUTABLE} -I -B ${nx_hw_args} RESULT_VARIABLE nx_hw_rc)
        if(NOT nx_hw_rc EQUAL 0)
            message(FATAL_ERROR "nxlayout: nx_hw_layout.py order failed (${nx_hw_rc})")
        endif()
        target_link_options(yoshi_nx PRIVATE
            "-Wl,--section-ordering-file,${CMAKE_CURRENT_BINARY_DIR}/gen/nx_section_order.ld"
            "-Wl,--stub-group-size=0x2000000")
        set_property(TARGET yoshi_nx APPEND PROPERTY LINK_DEPENDS ${NWIIU_NX_HW_LAYOUT})
        message(STATUS "nxlayout: HW layout from ${NWIIU_NX_HW_LAYOUT}")
    elseif(NWIIU_NX_HOT_SECTIONS AND EXISTS ${NWIIU_NX_GENERATED}/hot_sections.ld)
        file(READ ${NWIIU_NX_GENERATED}/hot_sections.ld nx_hot_sections)
        file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/gen/nx_section_order.ld
            ".text : {\n  KEEP (*(.crt0))\n  KEEP (*(.text.nwii_fault_entry))\n${nx_hot_sections}"
            # The runtime goes right after the tiers: a recompiled block calls it on every guest access (no
            # arena in an NRO), and from the front of a ~400 MB .text it would be out of CALL26 range at the end
            # (every call through a long-branch stub: A run 1, ~1.7 MB of stubs, slower than the base).
            "  *libnwiiu_runtime.a:*(.text.unlikely .text.unlikely.* .text.hot .text.hot.* .text .text.*)\n}\n")
        # The hot/cold split moves every partitioned block's cold part (.text.unlikely) and every tier body to the
        # front of a ~400 MB .text, so far more CALL26/JUMP26 branches need long-branch stubs. With the default stub
        # group (~127 MB) GNU ld 2.46 placed some stubs out of reach ("relocation truncated to fit"); 32 MB groups
        # link (17 min on the laptop vs 38 s for the base layout).
        target_link_options(${NX_TITLE_NRO} PRIVATE
            "-Wl,--section-ordering-file,${CMAKE_CURRENT_BINARY_DIR}/gen/nx_section_order.ld"
            "-Wl,--stub-group-size=0x2000000")
        set_property(TARGET ${NX_TITLE_NRO} APPEND PROPERTY LINK_DEPENDS ${NWIIU_NX_GENERATED}/hot_sections.ld)
        message(STATUS "nxcode: hot sections packed from ${NWIIU_NX_GENERATED}/hot_sections.ld")
    else()
        # nxfault: the exception-entry wrapper right after crt0 (see nx_fault_entry.cpp: no range veneer).
        file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/gen/nx_section_order.ld
            ".text : {\n  KEEP (*(.crt0))\n  KEEP (*(.text.nwii_fault_entry))\n}\n")
        target_link_options(${NX_TITLE_NRO} PRIVATE
            "-Wl,--section-ordering-file,${CMAKE_CURRENT_BINARY_DIR}/gen/nx_section_order.ld")
    endif()
    nwiiu_nx_nro(${NX_TITLE_NRO}_interp ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_main.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_no_blocks.cpp)
    target_include_directories(${NX_TITLE_NRO}_interp PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/gen)
    target_link_libraries(${NX_TITLE_NRO}_interp PRIVATE nwiiu_sdl_nx)
    # linked as an object of the executable: ld does not pull an archive member for a __wrap_ symbol (12-23 b1 link)
    target_sources(${NX_TITLE_NRO}_interp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_fault_entry.cpp)
    target_link_options(${NX_TITLE_NRO}_interp PRIVATE -Wl,--wrap=__libnx_exception_entry)
    # nxpin5: -DNWIIU_NX_CODEGEN_TAG=<tag> (the export's codegen flavour, e.g. tiers+pinned) goes on the boot features: line.
    set(NWIIU_NX_CODEGEN_TAG "" CACHE STRING "codegen flavour named on the boot features: line (empty = not printed)")
    set(nx_main_defs "NWIIU_NX_TRANSLATOR_STAMP=\"${NX_TRANSLATOR_STAMP}\"" "NWIIU_NX_RPX_NAME=\"${NWIIU_NX_RPX}\"")
    if(NWIIU_NX_CODEGEN_TAG)
        list(APPEND nx_main_defs "NWIIU_NX_CODEGEN_TAG=\"${NWIIU_NX_CODEGEN_TAG}\"")
    endif()
    set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_main.cpp PROPERTY COMPILE_DEFINITIONS ${nx_main_defs})
    if(NWIIU_NX_HOT_O2)  # nxrcpu: WiiURenderer (header-only) is compiled here
        set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_main.cpp PROPERTY COMPILE_OPTIONS "-O2")
    endif()
endif()

# nxo2: optimised hand-written code (cmake/NwiiuNxRuntimeOpt.cmake); nx_recompiled (the shards) is not listed.
set(NWIIU_NX_RUNTIME_OPT "" CACHE STRING "runtime, renderer and shim optimisation: empty (-Os, default), O2, O2lto or O2pgo")
set(NWIIU_NX_PGO_DIR "" CACHE PATH "O2pgo: .gcda tree (empty dir = instrumented gen build, .gcda inside = use build)")
include(${NU}/cmake/NwiiuNxRuntimeOpt.cmake)
nwiiu_nx_runtime_opt("${NWIIU_NX_RUNTIME_OPT}" nwiiu_analyzer nwiiu_wua_vfs nwiiu_runtime nwiiu_sdl_nx nwiiu_recomp
    nxm1_selftest yoshi_nx yoshi_nx_interp)
# The LTO output objects no longer match libnwiiu_runtime.a:* in the section order file written above: keep the runtime
# at the front of .text (CALL26 range) by naming the ltrans units too.
nwiiu_nx_runtime_opt_lto("${NWIIU_NX_RUNTIME_OPT}" "${NWIIU_NX_PGO_MODE}" nx_lto)
if(nx_lto AND EXISTS ${CMAKE_CURRENT_BINARY_DIR}/gen/nx_section_order.ld)
    file(READ ${CMAKE_CURRENT_BINARY_DIR}/gen/nx_section_order.ld nx_order)
    string(REPLACE "  *libnwiiu_runtime.a:*(" "  *.ltrans*.o(.text.unlikely .text.unlikely.* .text.hot .text.hot.* .text .text.*)\n  *libnwiiu_runtime.a:*(" nx_order "${nx_order}")
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/gen/nx_section_order.ld "${nx_order}")
endif()
# LTO only sees C++ references. Symbols used from assembly or by libnx / newlib (the exception entry and its stack, the
# fault table, libnx weak overrides, --wrap targets) are dropped or left undefined: those files stay plain objects.
set(nx_early_srcs ${R}/fault_access.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_platform.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_fault_entry.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_count_wrap.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_malloc_wrap.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_fastmalloc.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_feat_wrap.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_tp_wrap.cpp)
if(nx_lto)
    set_property(SOURCE ${nx_early_srcs} APPEND PROPERTY COMPILE_OPTIONS -fno-lto)
endif()
# nxpgo gen: the same files run before libnx has set up thread-local storage (malloc / mutex wraps, the exception
# entry). The instrumented function entry reads the TLS indirect-call slot of libgcov: keep them uninstrumented.
if(NWIIU_NX_PGO_MODE STREQUAL "gen")
    set_property(SOURCE ${nx_early_srcs} APPEND PROPERTY COMPILE_OPTIONS -fno-profile-arcs -fno-profile-values)
endif()
