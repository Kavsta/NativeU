# scbl-nx: Splinter Cell Blacklist (Wii U) recompiled. The runtime is SwitchWakerHD's (centollOS, MPL-2.0) without
# its Wind Waker parts; cmake/wwhd-CMakeLists.txt.ref is its full build, kept for reference while they come over.
cmake_minimum_required(VERSION 3.20)
if(NOT CMAKE_TOOLCHAIN_FILE)  # (the Switch build brings devkitA64's: -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake)
  set(CMAKE_C_COMPILER clang CACHE STRING "")
  set(CMAKE_CXX_COMPILER clang++ CACHE STRING "")
endif()
project(scbl VERSION 0.8.1 LANGUAGES C CXX)  # (scbl-nx) the release: shown in the Homebrew Menu (scbl.nacp)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)
set(SCBL_SWITCH OFF)
if(NINTENDO_SWITCH)
  set(SCBL_SWITCH ON)  # cmake/ScblSwitch.cmake: deko3d, the libnx host, the NRO
endif()

# a diagnostic build (never a release): who writes a guest memory window (runtime/src/scbl/write_trace.cpp)
option(SCBL_WRITE_TRACE "log the writers of the SCBL_WW guest memory window" OFF)
if(SCBL_WRITE_TRACE)
  add_compile_definitions(WWHD_WRITE_WATCH=1)
endif()

# (yoshi-exp) no debug info unless asked (devkitA64's toolchain flags carry -g: 1.7 GB of game code objects)
option(YEXP_DEBUG_INFO "keep -g (debug info) in the build" OFF)
# (swhd-base) the developer tools: profiler, hitch sampler, route player, shader export, stream-out diagnosis, title
# probes, Color Splash frame recorder, the remote-test agent's return path. OFF (players): not compiled, no-op stubs
# (runtime/src/yexp/yexp_dev_stubs.cpp); ON: today's development build. tools/swhdbase/test_release_defaults.py.
option(YEXP_DEV_TOOLS "compile the developer tools (profilers, routes, remote-test agent)" OFF)
if(NOT YEXP_DEBUG_INFO)
  add_compile_options(-g0)
endif()

# (yoshi-exp) which game: a title profile titles/<title>/ (title.toml: names, folders, features; src/: what belongs to
# one game only), or blacklist. A title uses the yexp main and no Blacklist hooks. tools/recomp/titles.py turns the
# profile into title.cmake (the recompiler and tools/swhdbase/build.sh read the same file)
set(YEXP_TITLE yoshi CACHE STRING "a folder of titles/, or blacklist (tools/recomp/recomp.py --title)")
if(NOT YEXP_TITLE STREQUAL "blacklist")
  find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
  set(_title_cmake ${CMAKE_BINARY_DIR}/title.cmake)
  execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/recomp/titles.py cmake ${YEXP_TITLE} ${_title_cmake}
                  RESULT_VARIABLE _title_rc)
  if(NOT _title_rc EQUAL 0)
    message(FATAL_ERROR "YEXP_TITLE=${YEXP_TITLE}: titles/${YEXP_TITLE}/title.toml is missing or bad (above)")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/titles/${YEXP_TITLE}/title.toml
               ${CMAKE_SOURCE_DIR}/tools/recomp/titles.py)
  include(${_title_cmake})
  add_compile_definitions(${YEXP_TITLE_DEFINES} YEXP_RPX="${YEXP_RPX}" YEXP_DEFAULT_GAME_DIR="${YEXP_DEFAULT_GAME_DIR}")
endif()

# ---- the game's code, recompiled by tools/recomp/recomp.py (stays on your machine)
set(GEN_DIR ${CMAKE_SOURCE_DIR}/build/gen CACHE PATH "recompiler output")
# (yoshi-exp) GAMECODE_LIB: a libgamecode.a already compiled from GEN_DIR with the same toolchain and flags (shared
# by several build trees: ~/fast/swhd-yoshi/BUILD.md); the generated code is then not compiled again
set(GAMECODE_LIB "" CACHE FILEPATH "prebuilt libgamecode.a of GEN_DIR (optional)")
if(GAMECODE_LIB)
  if(NOT EXISTS "${GAMECODE_LIB}" OR NOT EXISTS "${GEN_DIR}/funcs.h")
    message(FATAL_ERROR "GAMECODE_LIB=${GAMECODE_LIB} or ${GEN_DIR}/funcs.h missing")
  endif()
  add_library(gamecode STATIC IMPORTED)
  set_target_properties(gamecode PROPERTIES IMPORTED_LOCATION "${GAMECODE_LIB}"
                        INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/runtime/include;${GEN_DIR}")
else()
file(GLOB GEN_SOURCES CONFIGURE_DEPENDS ${GEN_DIR}/code_*.c)
if(NOT GEN_SOURCES)
  message(FATAL_ERROR "no generated code in ${GEN_DIR}; run tools/recomp/recomp.py --title ${YEXP_TITLE} <game>/code/<rpx> build/gen first")
endif()
add_library(gamecode STATIC ${GEN_SOURCES} ${GEN_DIR}/table.c ${GEN_DIR}/imports.c)
target_include_directories(gamecode PUBLIC runtime/include ${GEN_DIR})
# exact FP semantics: no contraction into FMA, no fast-math; PowerPC integer arithmetic wraps
target_compile_options(gamecode PRIVATE -O3 -ffp-contract=off -fno-strict-aliasing -fwrapv -w)
endif()

# ---- vendored Cemu GPU pieces (MPL-2.0): the surface address library and the Latte shader decompiler
set(CEMU_DIR ${CMAKE_SOURCE_DIR}/runtime/third_party/cemu)
file(GLOB_RECURSE CEMU_SOURCES CONFIGURE_DEPENDS ${CEMU_DIR}/*.cpp)
list(FILTER CEMU_SOURCES EXCLUDE REGEX "LatteDecompilerEmitMSL[^/]*\\.cpp$")
add_library(cemu_latte STATIC ${CEMU_SOURCES})
target_include_directories(cemu_latte PUBLIC ${CMAKE_SOURCE_DIR}/runtime/src ${CEMU_DIR} ${CEMU_DIR}/Cafe
                                             ${CMAKE_SOURCE_DIR}/runtime/third_party/fmt/include)
target_compile_options(cemu_latte PRIVATE "SHELL:-include \"${CEMU_DIR}/cemu_shim.h\"" -w -O2)

# ---- the runtime
set(R runtime/src)
set(RUNTIME_SOURCES
  ${R}/scbl_main.cpp ${R}/core.cpp ${R}/threads.cpp ${R}/trace.cpp ${R}/espresso_fp.c
  ${R}/hle/coreinit_mem.cpp ${R}/hle/coreinit_misc.cpp ${R}/hle/os_time.cpp ${R}/hle/erreula.cpp
  ${R}/hle/fs.cpp ${R}/hle/fs_problems.cpp ${R}/hle/padscore.cpp ${R}/hle/swkbd.cpp ${R}/hle/system_stubs.cpp
  ${R}/hle/ax.cpp
  ${R}/game_clock.cpp ${R}/native_quiescence.cpp ${R}/crash_memory.cpp ${R}/fixed_seed.cpp ${R}/main_profile.cpp
  ${R}/write_watch.cpp ${R}/scbl/stubs.cpp ${R}/scbl/stubs_vulkan.cpp ${R}/platform/wayland_startup.cpp ${R}/scbl/write_trace.cpp ${R}/scbl/heap_check.cpp ${R}/scbl/audio_native.cpp ${R}/scbl/graphics_options.cpp ${R}/scbl/havok_native.cpp ${R}/scbl/havok_rays.cpp ${R}/scbl/cheats.cpp ${R}/scbl/gc.cpp ${R}/scbl/ab_test.cpp ${R}/scbl/pad_ui.cpp ${R}/scbl/locked_cache.cpp ${R}/scbl/anim_threads.cpp ${R}/scbl/visibility_hooks.cpp ${R}/scbl/settings_menu.cpp ${R}/scbl/sound_trace.cpp ${R}/hle/scbl_coreinit.cpp ${R}/hle/scbl_offline.cpp
  ${R}/render_prof.cpp ${R}/perf_metrics.cpp)
# (yoshi-exp) the Yoshi experiment's own sources: runtime/src/yexp/*.cpp and runtime/src/hle/yexp_*.cpp (agents add files there)
file(GLOB YEXP_SOURCES CONFIGURE_DEPENDS ${R}/yexp/*.cpp ${R}/hle/yexp_*.cpp ${CMAKE_SOURCE_DIR}/titles/${YEXP_TITLE}/src/*.cpp)
list(APPEND RUNTIME_SOURCES ${YEXP_SOURCES})
# (swhd-base titles) the H264DEC imports (hle/h264dec.cpp) only for a title with features.codecs
if(YEXP_TITLE_CODECS)
  list(APPEND RUNTIME_SOURCES ${R}/hle/h264dec.cpp)
endif()
if(NOT YEXP_TITLE STREQUAL "blacklist")
  # Blacklist's main and its hooks (tools/recomp/hooks.txt) are not Yoshi's: yexp/yexp_main.cpp, yexp/yexp_stubs_a.cpp
  list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "/(scbl_main|scbl/(heap_check|audio_native|graphics_options|havok_native|havok_rays|cheats|gc|pad_ui|locked_cache|anim_threads|visibility_hooks|settings_menu|sound_trace))\\.cpp$")
else()
  list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "/yexp/yexp_(main|stubs_a)[^/]*\\.cpp$")
endif()
# the renderer: vulkan (SDL3 window, Linux and Windows) or null (draws nothing: headless runs, CI)
set(SCBL_RENDERER vulkan CACHE STRING "vulkan or null (the Switch: deko3d)")
file(GLOB GX2_SOURCES CONFIGURE_DEPENDS ${R}/gx2/*.cpp)
if(SCBL_SWITCH)
  include(cmake/ScblSwitch.cmake)
  scbl_switch_sources()
elseif(SCBL_RENDERER STREQUAL "null")
  list(APPEND GX2_SOURCES ${R}/scbl/null_backend.cpp)
  add_compile_definitions(YEXP_NULL_RENDERER=1)
  if(APPLE)  # (yoshi-exp) the headless macOS build: no SDL; ucontext (coroutines) needs _XOPEN_SOURCE there
    list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "/platform/wayland_startup\\.cpp$")
    set_source_files_properties(${R}/threads.cpp PROPERTIES COMPILE_DEFINITIONS "_XOPEN_SOURCE=500;_DARWIN_C_SOURCE=1")
  endif()
else()
  find_package(Vulkan 1.3 REQUIRED)
  find_package(glslang CONFIG REQUIRED)
  find_package(SDL3 CONFIG REQUIRED)
  target_compile_definitions(cemu_latte PUBLIC ENABLE_VULKAN=1)  # the decompiler's GLSL emitter
  file(GLOB VULKAN_SOURCES CONFIGURE_DEPENDS ${R}/gfx/vulkan/*.cpp)
  list(APPEND GX2_SOURCES ${R}/gfx/renderer.cpp ${R}/gfx/display_modes.cpp ${VULKAN_SOURCES}
       ${R}/platform/input_sdl.cpp ${R}/platform/mouse_sdl.cpp ${R}/platform/display_rate.cpp
       ${R}/input_map.cpp ${R}/dynres.cpp ${R}/screenshot.cpp ${R}/render_objects.cpp ${R}/tv_pointer.cpp
       ${R}/report_header.cpp ${R}/motion/dsu.cpp ${R}/motion/fusion.cpp ${R}/motion/motion.cpp ${R}/rumble.cpp
       ${R}/cloud_scene.cpp ${R}/background_shaders.cpp ${R}/audio_out.cpp)
endif()
set_source_files_properties(${GX2_SOURCES} PROPERTIES COMPILE_OPTIONS "-include;${CEMU_DIR}/cemu_shim.h")
# (swhd-base) CPU stream-out: the glue reads Cemu's fetch shader types; the interpreter rounds once per operation
set_source_files_properties(${R}/yexp/yexp_so_glue.cpp PROPERTIES COMPILE_OPTIONS "-include;${CEMU_DIR}/cemu_shim.h")
# (-O3: the Release build is -O2, where GCC does not vectorise the fast engine's lane loops)
set_source_files_properties(${R}/yexp/yexp_so_cpu.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off;-O3")
# (swhd-base) compiled-ahead stream-out kernels (YEXP_SO_AOT): tools/swhdbase/gen_so_aot.sh writes them from the game's
# programs into YEXP_SO_AOT_SRC (default local/so_aot/so_aot_kernels.cpp, gitignored: game-derived, never committed).
# When that file exists it replaces the empty table (yexp_so_aot_stub.cpp); same flags as the engine.
set(YEXP_SO_AOT_SRC "${CMAKE_CURRENT_SOURCE_DIR}/local/so_aot/so_aot_kernels.cpp" CACHE FILEPATH "generated stream-out kernels")
if(EXISTS "${YEXP_SO_AOT_SRC}")
  list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "/yexp/yexp_so_aot_stub\\.cpp$")
  list(APPEND RUNTIME_SOURCES "${YEXP_SO_AOT_SRC}")
  set_source_files_properties("${YEXP_SO_AOT_SRC}" PROPERTIES COMPILE_OPTIONS "-ffp-contract=off;-O3"
                              INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/yexp")
  message(STATUS "yexp SO: compiled-ahead kernels from ${YEXP_SO_AOT_SRC}")
endif()
# (rounds as the game's code does: a fused multiply-add would take other branches, tools/scbl/check_havok_rays.py)
set_source_files_properties(${R}/scbl/havok_rays.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
if(YEXP_RELEASE)
  message(FATAL_ERROR "YEXP_RELEASE is not an option: player builds are YEXP_DEV_TOOLS=OFF (the default)")
endif()
unset(YEXP_RELEASE CACHE)  # (shared2) a build folder configured with base/generic's old OFF option keeps working
if(YEXP_DEV_TOOLS)
  add_compile_definitions(YEXP_DEV_TOOLS=1)
  list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "/yexp/yexp_dev_stubs\\.cpp$")
  message(STATUS "yexp: developer tools ON")
else()
  # the player build. YEXP_RELEASE (base/generic's name for it: no dev rows in the built-in tables) is the same switch:
  # defined here, never a separate option
  add_compile_definitions(YEXP_DEV_TOOLS=0 YEXP_RELEASE=1)
  if(SCBL_SWITCH)
    set(_yexp_dev_units "/yexp/yexp_(prof|export)_switch\\.cpp$|/titles/[^/]+/src/yexp_[jt]probe_switch\\.cpp$|/yexp/yexp_route\\.cpp$|/yexp/yexp_so_diag\\.cpp$|/titles/[^/]+/src/lab_frames\\.cpp$|/platform/thread_sampler_switch\\.cpp$")
    list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "${_yexp_dev_units}")
    list(FILTER GX2_SOURCES EXCLUDE REGEX "${_yexp_dev_units}")
  endif()
endif()
add_executable(scbl ${RUNTIME_SOURCES} ${GX2_SOURCES})
target_include_directories(scbl PRIVATE runtime/include ${R} ${R}/gx2 runtime/third_party/fmt/include)
target_compile_options(scbl PRIVATE -fno-strict-aliasing -w)
target_link_libraries(scbl PRIVATE gamecode cemu_latte ZLIB::ZLIB Threads::Threads)
# (pmcs-exp) zstd for the .wua reader (hle/yexp_wua.cpp): YEXP_ZSTD_DIR = a folder with include/zstd.h and lib/libzstd.a
# built for this target (b1: Switch ~/fast/nx/perf/zstd-nx, host /opt/homebrew). Without it .wua archives are refused.
set(YEXP_ZSTD_DIR "" CACHE PATH "zstd (include/, lib/libzstd.a) for the .wua reader (optional)")
if(YEXP_ZSTD_DIR)
  set_source_files_properties(${R}/hle/yexp_wua.cpp PROPERTIES COMPILE_DEFINITIONS YEXP_HAVE_ZSTD=1
                              INCLUDE_DIRECTORIES "${YEXP_ZSTD_DIR}/include")
  target_link_libraries(scbl PRIVATE "${YEXP_ZSTD_DIR}/lib/libzstd.a")
endif()
if(NOT SCBL_SWITCH)
  target_link_libraries(scbl PRIVATE ${CMAKE_DL_LIBS})
  # a profile for the Switch build trained on Linux, of the game code in the Switch's form: play, then
  # kill -USR1 <pid> writes it to <build>/pgo; tools/scbl/pgo_collect.py readies it for -DSCBL_PGO=USE.
  # GCC only (-DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++), the same major version as devkitA64's.
  if("${SCBL_PGO}" STREQUAL "GEN")
    target_compile_definitions(gamecode PRIVATE PPC_SWITCH_FORM=1)
    target_compile_definitions(scbl PRIVATE PPC_SWITCH_FORM=1)
    target_compile_options(gamecode PRIVATE -fprofile-prefix-path=${CMAKE_BINARY_DIR}
      -fprofile-generate=${CMAKE_BINARY_DIR}/pgo -fprofile-update=single -fno-profile-values)
    target_sources(scbl PRIVATE ${R}/scbl/pgo_linux.cpp)
    target_link_options(scbl PRIVATE -fprofile-generate)
  endif()
endif()
if(SCBL_SWITCH)
  scbl_switch_executable()
  scbl_switch_pgo()
elseif(NOT SCBL_RENDERER STREQUAL "null")
  # VK_NO_PROTOTYPES: the renderer loads every Vulkan function at run time (gfx/vulkan/loader.h); SDL loads the loader
  target_compile_definitions(scbl PRIVATE WWHD_HAS_VULKAN=1 VK_NO_PROTOTYPES WWHD_SDL_HOST=1)
  target_include_directories(scbl SYSTEM PRIVATE $<TARGET_PROPERTY:Vulkan::Vulkan,INTERFACE_INCLUDE_DIRECTORIES>
                             runtime/third_party/imgui)
  target_link_libraries(scbl PRIVATE glslang::glslang glslang::SPIRV glslang::glslang-default-resource-limits SDL3::SDL3)
  # Dear ImGui's core (the Vulkan renderer's overlay draws with it)
  target_sources(scbl PRIVATE runtime/third_party/imgui/imgui.cpp runtime/third_party/imgui/imgui_draw.cpp
                 runtime/third_party/imgui/imgui_tables.cpp runtime/third_party/imgui/imgui_widgets.cpp)
  # the Vulkan pipeline cache is keyed by the runtime's sources (recipes of an older runtime are not reused)
  include(cmake/PipelineRuntimeIdentity.cmake)
  wwhd_pipeline_runtime_identity("${CMAKE_SOURCE_DIR}" SCBL_PIPELINE_RUNTIME_ID)
  set_property(SOURCE ${R}/gfx/vulkan/backend.cpp APPEND PROPERTY
    COMPILE_DEFINITIONS "WWHD_PIPELINE_RUNTIME_ID=\"${SCBL_PIPELINE_RUNTIME_ID}\"")
endif()

# A title with features.codecs (H.264 movies). Only the decoder (hle/h264dec.cpp) sees FFmpeg headers.
if(SCBL_SWITCH AND YEXP_TITLE_CODECS)
  set(PMCS_CODECS "${CMAKE_CURRENT_SOURCE_DIR}/../codec" CACHE PATH "Local Switch FFmpeg")
  set_property(SOURCE ${R}/hle/h264dec.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${PMCS_CODECS}/include")
  # (swhd-base) avcodec + avutil are required (H.264 software decoder); swresample and dav1d are linked when the
  # codec prefix has them (devkitPro switch-ffmpeg does, the minimal H.264-only build on b1 does not)
  foreach(lib avcodec avutil)
    if(NOT EXISTS "${PMCS_CODECS}/lib/lib${lib}.a")
      message(FATAL_ERROR "PMCS_CODECS=${PMCS_CODECS}: lib/lib${lib}.a missing (Switch FFmpeg with the H.264 decoder)")
    endif()
  endforeach()
  foreach(lib avcodec swresample avutil dav1d)
    if(EXISTS "${PMCS_CODECS}/lib/lib${lib}.a")
      target_link_libraries(scbl PRIVATE "${PMCS_CODECS}/lib/lib${lib}.a")
      message(STATUS "${YEXP_TITLE} movie: linking lib${lib}.a from ${PMCS_CODECS}")
    endif()
  endforeach()
  target_link_libraries(scbl PRIVATE ZLIB::ZLIB)
endif()
