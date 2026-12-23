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
# Use matching headers and library. Older packages lack the format capability query.
if(NWIIU_NX_DEKO3D_ROOT)
    set(DEKO3D_LIB ${NWIIU_NX_DEKO3D_ROOT}/lib/libdeko3d.a)
    set(DEKO3D_INCLUDE ${NWIIU_NX_DEKO3D_ROOT}/include)
    message(STATUS "nxm2: deko3d from ${NWIIU_NX_DEKO3D_ROOT}")
else()
    find_library(DEKO3D_LIB NAMES deko3d PATHS ${DEVKITPRO}/libnx/lib REQUIRED)
    set(DEKO3D_INCLUDE ${DEVKITPRO}/libnx/include)
endif()
if(NWIIU_NX_SDL3_INCLUDE)
    file(READ "${DEKO3D_INCLUDE}/deko3d.h" nx_deko_header)
    if(NOT nx_deko_header MATCHES "dkImageFormatGetFlags" OR NOT nx_deko_header MATCHES "DkImageFormatFlags_IsInt")
        message(FATAL_ERROR "SDL_GPU needs a recent deko3d. Set NWIIU_NX_DEKO3D_ROOT to a built checkout (see docs/switch.md).")
    endif()
    if(NOT EXISTS "${DEKO3D_LIB}")
        message(FATAL_ERROR "Missing matching deko3d library at ${DEKO3D_LIB}")
    endif()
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
    ${R}/gx2_runtime.cpp ${R}/h264_runtime.cpp ${R}/latte_surface.cpp ${R}/latte_shader.cpp
    ${R}/cafe_coreinit.cpp ${R}/cafe_coreinit_extra.cpp ${R}/cafe_coreinit_mp.cpp
    ${R}/cafe_libs.cpp ${R}/dynamic_rpl.cpp ${R}/cafe_nfp.cpp ${R}/cafe_zlib.cpp ${R}/cafe_misc.cpp
    ${R}/cafe_filesystem.cpp ${R}/save_journal.cpp ${R}/cafe_olv.cpp ${R}/cafe_padscore.cpp ${R}/cafe_swkbd.cpp
    ${R}/cafe_act.cpp ${R}/machine.cpp ${R}/machine_host_threads.cpp ${R}/native_hooks.cpp
    ${R}/patch_guard.cpp ${R}/block_chain.cpp ${R}/flightrec.cpp
    ${R}/shader_cache.cpp ${R}/zcache.cpp ${R}/pipeline_list.cpp ${R}/lz.cpp ${R}/shader_optimizer.cpp
    ${R}/pm4_shader.cpp ${R}/nw4f_bfsha.cpp ${R}/gfd.cpp ${R}/sharc.cpp
    ${R}/title_config.cpp ${R}/first_launch.cpp ${R}/cemu_entries.cpp
    ${R}/metalfx_upscale.cpp ${R}/card_text.cpp ${R}/gpu_time_metal.cpp
    ${R}/msl_convert.cpp ${R}/pretranslate.cpp ${R}/shader_scan.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_platform.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_present.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_stubs.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_shaderc.cpp)
target_include_directories(nwiiu_runtime PUBLIC ${NU}/nWiiURuntime/include ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(nwiiu_runtime PRIVATE ${NU}/nWiiURuntime/third_party/lzma920)
target_include_directories(nwiiu_runtime BEFORE PRIVATE ${DEKO3D_INCLUDE})
# Same translator stamp as the Mac build (nWiiURuntime/CMakeLists.txt), so the USER's harvested shader cache
# (SPIR-V records keyed by it) hits on Switch.
file(SHA256 ${NU}/nWiiURuntime/src/latte_shader.cpp NX_LATTE_CPP_SHA)
file(SHA256 ${NU}/nWiiURuntime/include/runtime/latte_shader.h NX_LATTE_H_SHA)
string(SUBSTRING "${NX_LATTE_CPP_SHA}" 0 16 NX_LATTE_CPP_SHA)
string(SUBSTRING "${NX_LATTE_H_SHA}" 0 16 NX_LATTE_H_SHA)
set_source_files_properties(${R}/shader_cache.cpp PROPERTIES COMPILE_DEFINITIONS
    "NWIIU_TRANSLATOR_STAMP=\"${NX_LATTE_CPP_SHA}-${NX_LATTE_H_SHA}\"")
# nxm2b: logged at start-up (nx_main) so a stale b1 source sync (m2f1: an old latte_shader.cpp gave another stamp,
# every cache record was re-keyed and re-translated with no SPIR-V) is visible in the first lines of the log.
set(NX_TRANSLATOR_STAMP "${NX_LATTE_CPP_SHA}-${NX_LATTE_H_SHA}")
message(STATUS "nx translator stamp ${NX_TRANSLATOR_STAMP}")
# nxkit2: libnx heap size in MiB (default 1024 in nx_platform.cpp). The NRO kit is built with 2304: an NRO has no
# system resource, so no guest window; the guest memory falls back to the heap (heap_in_use ~600 MiB at start, ~900+ at
# swap 2700 with the 1024 MiB heap -> bad_alloc). Under hbmenu the loader's heap override ignores it (all memory).
set(NWIIU_NX_HEAP_MB "" CACHE STRING "libnx heap MiB (empty = source default 1024)")
if(NWIIU_NX_HEAP_MB)
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/nx_platform.cpp PROPERTIES COMPILE_DEFINITIONS
        "NWIIU_NX_HEAP_MB=${NWIIU_NX_HEAP_MB}")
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

if(NWIIU_NX_SDL3_INCLUDE)
    add_library(nwiiu_sdl_nx STATIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src/sdl_nx/nx_sdl_core.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/sdl_nx/nx_sdl_gpu.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/sdl_nx/nx_sdl_render.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_runtime_stubs.cpp)
    target_include_directories(nwiiu_sdl_nx PUBLIC ${NWIIU_NX_SDL3_INCLUDE})
    target_include_directories(nwiiu_sdl_nx BEFORE PRIVATE ${DEKO3D_INCLUDE})
    target_link_libraries(nwiiu_sdl_nx PUBLIC nwiiu_runtime)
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

# ---- NROs ----
include(${CMAKE_CURRENT_SOURCE_DIR}/nx_nro.cmake)
nwiiu_nx_nro(nxm1_selftest ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_selftest_main.cpp)
if(NWIIU_NX_GENERATED)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/gen")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${NWIIU_NX_GENERATED}/main.cpp")
    include("${CMAKE_CURRENT_SOURCE_DIR}/title_paths.cmake")
    nativeu_title_paths("${NWIIU_NX_GENERATED}/main.cpp" "${CMAKE_CURRENT_BINARY_DIR}/gen/title_paths.h")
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
    nwiiu_nx_nro(${nx_title} ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_main.cpp $<TARGET_OBJECTS:nx_recompiled>)
    target_include_directories(${nx_title} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/gen)
    target_link_libraries(${nx_title} PRIVATE nwiiu_sdl_nx)
    nwiiu_nx_nro(${nx_title}_interp ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_main.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/nx_no_blocks.cpp)
    target_include_directories(${nx_title}_interp PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/gen)
    target_link_libraries(${nx_title}_interp PRIVATE nwiiu_sdl_nx)
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/nx_main.cpp PROPERTIES COMPILE_DEFINITIONS
        "NWIIU_NX_TRANSLATOR_STAMP=\"${NX_TRANSLATOR_STAMP}\"")
endif()
