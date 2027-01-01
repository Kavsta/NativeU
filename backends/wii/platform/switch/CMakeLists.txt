# SPDX-License-Identifier: MPL-2.0
# Switch: the Wii runtime (backends/wii/recomp) as a Nintendo Switch homebrew program (libnx),
# built with devkitA64:
#   cmake -S backends/wii/platform/switch -B build-nx -G Ninja -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake \
#         [-DNX_WII_GENERATED=<a title's recomp/build-<ID>/generated>] [-DNATIVEU_WII_NAME=nativeu_wii]
# Without NX_WII_GENERATED only the runtime library and a title-less NRO are built (it stops with "no title").
# With it, the title's translated C is compiled for the A57 and linked in: one NRO, no dynamic loading.
# Generated code and disc files are the owner's own and never go into the repository.
cmake_minimum_required(VERSION 3.20)
project(wii_recomp_switch LANGUAGES C)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "NintendoSwitch")
    message(FATAL_ERROR "backends/wii/platform/switch needs the devkitPro Switch toolchain (Switch.cmake)")
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
get_filename_component(R "${CMAKE_CURRENT_SOURCE_DIR}/../../recomp/runtime" ABSOLUTE)
get_filename_component(T "${CMAKE_CURRENT_SOURCE_DIR}/../../recomp/translate" ABSOLUTE)
# Accept NativeU command-line names without changing internal target flags or
# invalidating existing build trees. Consume the alias so a later legacy -D
# can override it on reconfigure. The canonical cache entry retains its type.
get_cmake_property(_options CACHE_VARIABLES)
foreach(_key IN LISTS _options)
    if(_key MATCHES "^NATIVEU_WII_([A-Z0-9_]+)$")
        set(_legacy "NX_WII_${CMAKE_MATCH_1}")
        if(DEFINED CACHE{${_legacy}})
            set_property(CACHE ${_legacy} PROPERTY VALUE "${${_key}}")
        else()
            set(${_legacy} "${${_key}}" CACHE STRING "NativeU Wii option")
        endif()
        unset(${_key} CACHE)
    endif()
endforeach()
set(NX_WII_NAME "nativeu_wii" CACHE STRING "NRO filename stem")
set(NX_WII_TITLE_PROFILE "" CACHE FILEPATH "configs/<title>/title.toml, for the game's name in the Homebrew Menu")
set(NX_WII_DISPLAY_NAME "" CACHE STRING "Homebrew Menu display name (empty: NativeU - <the profile's name, or the NRO's>)")
include(${CMAKE_CURRENT_LIST_DIR}/title_name.cmake)
wii_display_name(_display_name "${NX_WII_DISPLAY_NAME}" "${NX_WII_TITLE_PROFILE}" "${NX_WII_NAME}")

# The same interface stamp build_file.py gives the Mac build, so a title built against other headers is refused.
set(_digest "")
foreach(h cpu.h guest_memory.h title.h modules.h)
    file(READ ${R}/${h} _bytes HEX)
    string(APPEND _digest "${_bytes}")
endforeach()
string(SHA256 _sha "${_digest}")  # over the hex text; only consistency within this build matters
string(SUBSTRING "${_sha}" 0 16 _sha16)
set(TITLE_INTERFACE "-DTITLE_INTERFACE=0x${_sha16}ull")

# As build_file.py's FLAGS: the PowerPC's arithmetic, not C's undefined behaviour.
set(WII_FLAGS -w -fno-strict-aliasing -fwrapv -fsigned-char -ffp-contract=off -ffunction-sections -fdata-sections)

# ---- code-generation options for speed (kirbycputune; all off by default: an off build is the old one) ----
# NX_WII_HIDDEN: hidden visibility for every declaration (include/nx_hidden.h): no GOT loads, no interposition.
option(NX_WII_HIDDEN "hidden visibility in the runtime and the title (no GOT loads of extern symbols)" OFF)
# NX_WII_BASE_REG: SWHD's code reads the guest window's address from x28 (recomp/runtime/swhd/swhd_basereg.h);
# every file -ffixed-x28. For code from SWHD's translator (swhd_wii.py); emit.py's code is unchanged.
option(NX_WII_BASE_REG "SWHD code: the guest window's address in x28 (-ffixed-x28 everywhere)" OFF)
# NX_WII_SWHD_MEM_INLINE: SWHD's guest-memory accessors always inline (swhd_ppc.h), the hardware path a call.
option(NX_WII_SWHD_MEM_INLINE "SWHD code: guest memory accessors always inline" OFF)
# NX_WII_SWHD_FIND_CACHE: an indirect call / jump whose site cache misses looks in a table by address first.
# NX_WII_SWHD_WB_SAVED: registers SWHD's code holds in locals are stored before each call (not read again after):
# guest memory and the register file as emit.py's code leaves them (swhd_ppc.h PPC_WB_SAVED).
option(NX_WII_SWHD_WB_SAVED "SWHD code: write registers held in locals back before calls" OFF)
option(NX_WII_SWHD_FIND_CACHE "SWHD code: a lookup table in front of the function search on site-cache misses" OFF)
# NX_WII_SWHD_ICACHE=N (2..8, kirbyicache): an indirect call / jump site remembers its last N targets, not one
# (recomp/runtime/swhd/swhd_ppc.h WII_SWHD_ICACHE). NX_WII_SWHD_FIND_PAIRS: the lookup table holds address and function
# in one word a slot (one load a hit; used in place of NX_WII_SWHD_FIND_CACHE). Both off by default.
set(NX_WII_SWHD_ICACHE "" CACHE STRING "SWHD code: targets remembered per indirect call / jump site (2..8; empty = one)")
option(NX_WII_SWHD_FIND_PAIRS "SWHD code: the site-miss lookup table holds address + function together" OFF)
# NX_WII_HOT_ORDER=<file>: ld --section-ordering-file (hot functions together, first in .text: tools/wii_hot_order.py
# writes it from a sampler profile); NX_WII_HOT_ALIGN=64 aligns the title's functions (-falign-functions).
set(NX_WII_HOT_ORDER "" CACHE FILEPATH "a section ordering file for the link (tools/wii_hot_order.py)")
set(NX_WII_HOT_ALIGN "" CACHE STRING "function alignment for the title's code, e.g. 64")
set(NX_WII_SPEED_FLAGS)
# NX_WII_CPU_LAYOUT_YOSHI (kirbyyoshicpu): cpu.h's Cpu with SWHD's hot fields first (Yoshi's order), for the whole
# program (runtime and title alike).
option(NX_WII_CPU_LAYOUT_YOSHI "Cpu fields in Yoshi's order (crb, preempt, pc before spr[])" OFF)
if(NX_WII_CPU_LAYOUT_YOSHI)
    add_compile_definitions(WII_CPU_LAYOUT_YOSHI)
endif()
if(NX_WII_HIDDEN)
    list(APPEND NX_WII_SPEED_FLAGS -fvisibility=hidden "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/include/nx_hidden.h")
endif()
if(NX_WII_BASE_REG)
    list(APPEND NX_WII_SPEED_FLAGS -ffixed-x28)
endif()
message(STATUS "switch: speed options hidden=${NX_WII_HIDDEN} base_reg=${NX_WII_BASE_REG} mem_inline=${NX_WII_SWHD_MEM_INLINE} "
               "find_cache=${NX_WII_SWHD_FIND_CACHE} icache=${NX_WII_SWHD_ICACHE} find_pairs=${NX_WII_SWHD_FIND_PAIRS} wb_saved=${NX_WII_SWHD_WB_SAVED} hot_order=${NX_WII_HOT_ORDER} hot_align=${NX_WII_HOT_ALIGN} "
               "cpu_layout_yoshi=${NX_WII_CPU_LAYOUT_YOSHI}")

# ---- the runtime ----
file(GLOB RUNTIME_SOURCES ${R}/*.c)
set(LEFT_OUT audio_output_linux.c audio_output_mac.c audio_output_win.c remote_link_mac.c remote_link_linux.c
    remote_link_hidraw.c remote_link_win.c gx_vulkan.c gx_vulkan_device.c gx_vulkan_pipeline.c gx_vulkan_window.c
    gx_metal_shader.c gx_gl.c win_compat.c guest_memory.c pads.c net_ip.c net_ssl.c net_routes.c)
foreach(name ${LEFT_OUT})
    list(REMOVE_ITEM RUNTIME_SOURCES ${R}/${name})
endforeach()
set_source_files_properties(${R}/main.c PROPERTIES COMPILE_DEFINITIONS main=wii_console_main)

# The data the console carries inside (embed.py, as the Mac build does).
find_package(Python3 REQUIRED COMPONENTS Interpreter)
file(GLOB DATA_FILES ${R}/data/*.bin)
set(DATA_SOURCES)
foreach(data ${DATA_FILES})
    get_filename_component(stem ${data} NAME_WE)
    set(out ${CMAKE_CURRENT_BINARY_DIR}/data_${stem}.c)
    add_custom_command(OUTPUT ${out} COMMAND ${Python3_EXECUTABLE} ${T}/embed.py ${data} ${out} data_${stem} DEPENDS ${data})
    list(APPEND DATA_SOURCES ${out})
endforeach()

set(S ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_library(wii_runtime_nx STATIC ${RUNTIME_SOURCES} ${DATA_SOURCES}
    ${S}/nx_wii_main.c ${S}/nx_guest_memory.c ${S}/nx_glfw.c ${S}/nx_title_link.c ${S}/nx_remote_link.c
    ${S}/nx_pads.c ${S}/audio_output_nx.c ${S}/gx_nx.c ${S}/gx_deko.c ${S}/gx_deko_logic.c ${S}/nx_posix.c ${S}/nx_portable.c ${S}/nx_census.c ${S}/nx_gx_thread.c
    ${S}/nx_clocks.c ${S}/nx_sampler.c ${S}/nx_remote_logic.c ${S}/nx_remote_nx.c
    ${S}/nx_goto_logic.c ${S}/nx_goto_nx.c)
target_include_directories(wii_runtime_nx BEFORE PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
# -DNX_WII_OPT="-O3;-mcpu=cortex-a57" for the runtime and the title alike.
set(NX_WII_OPT "-O2" CACHE STRING "optimisation flags for the runtime and the title")
target_compile_options(wii_runtime_nx PRIVATE ${NX_WII_SPEED_FLAGS} ${WII_FLAGS} ${NX_WII_OPT})
# Saves are written to a temporary file then renamed over the old one: see include/nx_rename.h.
target_compile_options(wii_runtime_nx PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/include/nx_rename.h)
target_compile_definitions(wii_runtime_nx PRIVATE GX_WITH_DEKO GX_WITH_NX)
# Stores to the graphics pipe may append inline (cpu.h), at run time only with WII_RECOMP_PIPE_FAST=1
# (NX_WII_GX_THREAD=1 or NX_WII_PIPE_FAST=1). Runtime and title alike.
option(NX_WII_PIPE_INLINE "compile the inline pipe append into the title and runtime" ON)
if(NX_WII_PIPE_INLINE)
    target_compile_definitions(wii_runtime_nx PRIVATE WII_RECOMP_PIPE_INLINE)
endif()
set(NX_WII_ROOT "sdmc:/wii_recomp" CACHE STRING "the SD folder that holds env.txt, disc/, saves, shaders.dkp, log.txt")
set_property(SOURCE ${S}/nx_wii_main.c APPEND PROPERTY COMPILE_DEFINITIONS "NX_WII_NRO_FILE=\"${NX_WII_NAME}.nro\"")
target_compile_definitions(wii_runtime_nx PRIVATE "NX_WII_ROOT=\"${NX_WII_ROOT}\"")
set(NX_WII_RUN_NAME "wii" CACHE STRING "nxremote run folder prefix and log name (sdmc:/nxport/runs/<name>-<unix>/<name>.log)")
target_compile_definitions(wii_runtime_nx PRIVATE "NX_WII_RUN_NAME=\"${NX_WII_RUN_NAME}\"")
# Dev-only words (src/nx_dev.h): OFF for release / player builds; ON for our own test and gate builds.
option(NX_WII_DEV "read the dev-only words (src/nx_dev.h)" OFF)
target_compile_definitions(wii_runtime_nx PRIVATE NX_WII_DEV=$<BOOL:${NX_WII_DEV}>)
message(STATUS "switch: dev-only words ${NX_WII_DEV}")
# The deko3d files are new: they build with warnings on (the runtime's own files keep -w).
set_source_files_properties(${S}/gx_deko.c ${S}/gx_deko_logic.c PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wno-unused-parameter")
# deko3d from libnx's portlibs; NX_WII_DEKO_DEBUG=ON links its checking build (messages go to log.txt).
option(NX_WII_DEKO_DEBUG "link deko3d's debug library" OFF)
if(NX_WII_DEKO_DEBUG)
    target_link_libraries(wii_runtime_nx PUBLIC deko3dd)
else()
    target_link_libraries(wii_runtime_nx PUBLIC deko3d)
endif()
# Disc packs with compressed chunks (recomp/tools/pack_disc.py --zstd / --lz4): the vendored decoders
# (third_party/README.md; BSD, unchanged), built into the runtime. The devkitPro portlibs are not needed.
set(TP ${CMAKE_CURRENT_SOURCE_DIR}/../../third_party)
target_sources(wii_runtime_nx PRIVATE ${TP}/zstd/zstddeclib.c ${TP}/lz4/lz4.c)
target_include_directories(wii_runtime_nx PRIVATE ${TP}/zstd ${TP}/lz4)
target_compile_definitions(wii_runtime_nx PRIVATE WII_DISC_PACK_ZSTD WII_DISC_PACK_LZ4)
message(STATUS "switch: disc packs with zstd 1.5.7 and LZ4 1.10.0 chunks (vendored)")
string(REPLACE "-D" "" _ti "${TITLE_INTERFACE}")
target_compile_definitions(wii_runtime_nx PRIVATE ${_ti})

# ---- the title ----
set(TITLE_SOURCES)
if(NX_WII_GENERATED)
    # The generated files include "../../runtime/title.h", found beside the file first. So they are copied
    # to gen/title/generated, where ../../runtime is this checkout's runtime (gen/runtime).
    set(GEN ${CMAKE_CURRENT_BINARY_DIR}/gen)
    file(MAKE_DIRECTORY ${GEN}/title)
    file(CREATE_LINK ${R} ${GEN}/runtime SYMBOLIC)
    file(COPY ${NX_WII_GENERATED}/ DESTINATION ${GEN}/title/generated FILES_MATCHING PATTERN "*.c" PATTERN "*.h")
    file(GLOB TITLE_SOURCES ${GEN}/title/generated/*.c)
    list(LENGTH TITLE_SOURCES _n)
    message(STATUS "switch: ${_n} translated files from ${NX_WII_GENERATED}")
    add_library(wii_title_nx OBJECT ${TITLE_SOURCES})
    target_include_directories(wii_title_nx BEFORE PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_compile_options(wii_title_nx PRIVATE ${NX_WII_SPEED_FLAGS} ${WII_FLAGS} ${NX_WII_OPT})
    if(NX_WII_BASE_REG)
        target_compile_options(wii_title_nx PRIVATE "SHELL:-include ${R}/swhd/swhd_basereg.h")
    endif()
    if(NX_WII_SWHD_MEM_INLINE)
        target_compile_definitions(wii_title_nx PRIVATE WII_SWHD_MEM_INLINE)
    endif()
    if(NX_WII_SWHD_FIND_CACHE)
        target_compile_definitions(wii_title_nx PRIVATE WII_SWHD_FIND_CACHE)
    endif()
    if(NX_WII_SWHD_WB_SAVED)
        target_compile_definitions(wii_title_nx PRIVATE WII_SWHD_WB_SAVED)
    endif()
    if(NX_WII_SWHD_ICACHE)
        target_compile_definitions(wii_title_nx PRIVATE WII_SWHD_ICACHE=${NX_WII_SWHD_ICACHE})
    endif()
    if(NX_WII_SWHD_FIND_PAIRS)
        target_compile_definitions(wii_title_nx PRIVATE WII_SWHD_FIND_PAIRS)
    endif()
    if(NX_WII_HOT_ALIGN)
        target_compile_options(wii_title_nx PRIVATE -falign-functions=${NX_WII_HOT_ALIGN})
    endif()
    target_compile_definitions(wii_title_nx PRIVATE ${_ti})
    if(NX_WII_PIPE_INLINE)
        target_compile_definitions(wii_title_nx PRIVATE WII_RECOMP_PIPE_INLINE)
    endif()
    # Title-only switches, e.g. -DNX_WII_TITLE_DEFS=WII_RECOMP_CONST_BASE (guest_memory.h).
    set(NX_WII_TITLE_DEFS "" CACHE STRING "extra compile definitions for the translated title only")
    if(NX_WII_TITLE_DEFS)
        target_compile_definitions(wii_title_nx PRIVATE ${NX_WII_TITLE_DEFS})
    endif()
endif()

# ---- the program ----
if(TITLE_SOURCES)
    add_executable(${NX_WII_NAME} $<TARGET_OBJECTS:wii_title_nx>)
else()
    add_executable(${NX_WII_NAME} ${S}/nx_no_title.c)
endif()
target_link_libraries(${NX_WII_NAME} PRIVATE -Wl,--whole-archive wii_runtime_nx -Wl,--no-whole-archive)
target_link_options(${NX_WII_NAME} PRIVATE -Wl,--gc-sections -Wl,-Map,${NX_WII_NAME}.map)
# Unattended runs (src/nx_remote.h): every exit() / return from main and abort() go through the remote exit.
target_link_options(${NX_WII_NAME} PRIVATE -Wl,--wrap=__libnx_exit -Wl,--wrap=abort -Wl,--wrap=diagAbortWithResult)
if(NX_WII_HOT_ORDER)
    target_link_options(${NX_WII_NAME} PRIVATE -Wl,--section-ordering-file,${NX_WII_HOT_ORDER})
    set_property(TARGET ${NX_WII_NAME} APPEND PROPERTY LINK_DEPENDS ${NX_WII_HOT_ORDER})
endif()
# A title's controller preset (controllers.h), built in: -DNX_WII_CONTROLLERS_PRESET=<configs/<title>/controllers.ini>.
set(NX_WII_CONTROLLERS_PRESET "" CACHE FILEPATH "the title's controller preset, read before controllers.ini")
if(NX_WII_CONTROLLERS_PRESET)
    file(READ ${NX_WII_CONTROLLERS_PRESET} _preset HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _preset "${_preset}")
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/controllers_preset.c
         "static const char text[] = {${_preset}0};\nconst char *controllers_preset = text;\n")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${NX_WII_CONTROLLERS_PRESET})
    target_sources(${NX_WII_NAME} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/controllers_preset.c)
    message(STATUS "switch: controller preset ${NX_WII_CONTROLLERS_PRESET}")
endif()
# A title's default settings, built in: -DNX_WII_ENV_PRESET=<configs/<title>/env.txt>. KEY=VALUE lines read after
# the card's env.txt, so a line there wins (WORD=0 turns a preset word off). Player-safe words only: dev words
# (src/nx_dev.h) are not read in a release build wherever they come from.
set(NX_WII_ENV_PRESET "" CACHE FILEPATH "the title's default settings, read after env.txt")
if(NX_WII_ENV_PRESET)
    file(READ ${NX_WII_ENV_PRESET} _env HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _env "${_env}")
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/env_preset.c
         "static const char text[] = {${_env}0};\nconst char *nx_wii_env_preset = text;\n")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${NX_WII_ENV_PRESET})
    target_sources(${NX_WII_NAME} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/env_preset.c)
    message(STATUS "switch: settings preset ${NX_WII_ENV_PRESET}")
endif()
nx_generate_nacp(${NX_WII_NAME}.nacp NAME "${_display_name}" AUTHOR "NativeU" VERSION "0.1-switch1")
nx_create_nro(${NX_WII_NAME} NACP ${NX_WII_NAME}.nacp)

# ---- the shader pack (deko3d), a standard part of the build when the title's recipes are given ----
# -DNX_WII_RECIPES=<title-data/.../shaders.bin> (from any computer's runs) and/or -DNX_WII_SHADER_TEXTS=<folder of
# <key>.<v|f>.glsl, the console's own glsl/ dumps>: every text -> uam -> shaders.dkp beside the NRO, for
# sdmc:/wii_recomp/shaders.dkp. The texts come from the runtime's own writers built for the build machine
# (tools/wii_recipe_texts.c), at the console's picture scale (NX_WII_SCALE, 2).
set(NX_WII_RECIPES "" CACHE FILEPATH "a title's shaders.bin, for the shader pack")
set(NX_WII_SHADER_TEXTS "" CACHE PATH "a folder of dumped shader texts, for the shader pack")
set(NX_WII_SCALE "2" CACHE STRING "the console's picture scale (WII_RECOMP_SCALE)")
set(NX_WII_HOST_CC "cc" CACHE STRING "the build machine's C compiler, for wii_recipe_texts")
if(NX_WII_RECIPES OR NX_WII_SHADER_TEXTS)
    set(TOOLS ${CMAKE_CURRENT_SOURCE_DIR}/tools)
    set(_texts ${CMAKE_CURRENT_BINARY_DIR}/shader-texts)
    set(_folders ${_texts})
    set(_dumped)
    if(NX_WII_SHADER_TEXTS)
        list(APPEND _folders ${NX_WII_SHADER_TEXTS})
        file(GLOB _dumped CONFIGURE_DEPENDS ${NX_WII_SHADER_TEXTS}/*.glsl)  # New dumps rebuild the pack.
    endif()
    set(_steps COMMAND ${CMAKE_COMMAND} -E rm -rf ${_texts} COMMAND ${CMAKE_COMMAND} -E make_directory ${_texts})
    # Always run, recipes or not: it also writes the ubershader's texts ("-": none).
    set(_recipes -)
    if(NX_WII_RECIPES)
        set(_recipes ${NX_WII_RECIPES})
    endif()
    list(APPEND _steps
        COMMAND ${NX_WII_HOST_CC} -w -O1 -I${R} ${TOOLS}/wii_recipe_texts.c ${S}/nx_portable.c ${R}/gx_tev.c ${R}/gx_transform.c
                ${R}/gx_light.c ${R}/gx_tint.c ${R}/gx_uber.c -o ${CMAKE_CURRENT_BINARY_DIR}/wii_recipe_texts
        COMMAND ${CMAKE_CURRENT_BINARY_DIR}/wii_recipe_texts ${_recipes} ${_texts} ${NX_WII_SCALE})
    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/shaders.dkp ${_steps}
        COMMAND ${Python3_EXECUTABLE} ${TOOLS}/wii_dksh_pack.py ${CMAKE_CURRENT_BINARY_DIR}/shaders.dkp ${_folders}
                --uam ${DEVKITPRO}/tools/bin/uam
        DEPENDS ${TOOLS}/wii_recipe_texts.c ${TOOLS}/wii_dksh_pack.py ${R}/gx_tev.c ${R}/gx_transform.c ${R}/gx_light.c ${R}/gx_tint.c ${R}/gx_tint.h ${R}/gx_uber.c ${R}/gx_uber.h ${NX_WII_RECIPES} ${_dumped}
        COMMENT "shader pack: texts -> uam -> shaders.dkp" VERBATIM)
    add_custom_target(wii_shader_pack ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/shaders.dkp)
endif()

# ---- worker threads (recomp/runtime/worker.h): async disc reads, texture decode ----
target_sources(wii_runtime_nx PRIVATE ${S}/nx_worker.c)

# ---- the game code's cold blocks in a section of their own (codegen round 2; off by default) ----
# devkitA64's GCC leaves them in their function: hardware accesses, NaNs, quantized paired singles, and the second bodies
# of WII_SWHD_GQR_STATIC.
option(NX_WII_SPLIT_COLD "the game code's cold blocks apart from the hot ones" OFF)
if(NX_WII_SPLIT_COLD AND TARGET wii_title_nx)
    message(STATUS "switch: cold blocks apart")
    target_compile_options(wii_title_nx PRIVATE -freorder-blocks-and-partition)
    target_compile_definitions(wii_title_nx PRIVATE WII_SWHD_SPLIT_COLD)
endif()

# ---- profile-guided optimisation (codegen round 2; both off by default) ----
# NX_WII_PGO_GEN: an instrumented program; a run writes its counts to <root>/pgo (src/nx_pgo.c, NX_WII_PGO_DUMP_S).
# NX_WII_PGO_USE=<folder of those .gcda files>: the program built from them. After cmake and before ninja,
# tools/wii_pgo_profile.py <build folder> <folder> puts them where GCC looks (<build folder>/pgo). The generated code and
# the options must be the ones the counts come from. What the run never reached is optimised as without a profile
# (-fprofile-partial-training), not for size.
option(NX_WII_PGO_GEN "instrumented build: a run writes execution counts to <root>/pgo" OFF)
set(NX_WII_PGO_USE "" CACHE PATH "a folder of .gcda files from an instrumented build's run")
if(NX_WII_PGO_GEN AND NX_WII_PGO_USE)
    message(FATAL_ERROR "NX_WII_PGO_GEN and NX_WII_PGO_USE: one at a time")
endif()
set(_pgo_targets wii_runtime_nx)
if(TARGET wii_title_nx)
    list(APPEND _pgo_targets wii_title_nx)
endif()
# Counts of other game code would be dropped file by file without a word, and the program only look built from them: the
# run writes what it was made of beside them (stamp.txt), compared here.
if(NX_WII_PGO_GEN OR NX_WII_PGO_USE)
    file(GLOB _pgo_files ${R}/swhd/*.h)
    list(APPEND _pgo_files ${TITLE_SOURCES})
    set(_pgo_all "")
    foreach(_f ${_pgo_files})
        file(SHA256 ${_f} _h)
        string(APPEND _pgo_all ${_h})
    endforeach()
    string(SHA256 _pgo_stamp "${_pgo_all}")
endif()
if(NX_WII_PGO_USE)
    set(_pgo_theirs "none")
    if(EXISTS ${NX_WII_PGO_USE}/stamp.txt)
        file(STRINGS ${NX_WII_PGO_USE}/stamp.txt _pgo_theirs LIMIT_COUNT 1)
    endif()
    if(NOT _pgo_theirs STREQUAL _pgo_stamp)
        message(FATAL_ERROR "NX_WII_PGO_USE: the counts in ${NX_WII_PGO_USE} are of other game code (stamp ${_pgo_theirs}, this is ${_pgo_stamp})")
    endif()
endif()
if(NX_WII_PGO_GEN)
    message(STATUS "switch: profile: instrumented build, stamp ${_pgo_stamp}")
    set_source_files_properties(${S}/nx_pgo.c PROPERTIES COMPILE_DEFINITIONS "NX_WII_PGO_STAMP=\"${_pgo_stamp}\"")
    target_sources(wii_runtime_nx PRIVATE ${S}/nx_pgo.c)
    # libgcov's indirect-call profiler with libnx's thread pointer (src/nx_pgo_tls.c). It goes in the program itself, so
    # it is not instrumented and it comes before -lgcov in the link.
    target_sources(${NX_WII_NAME} PRIVATE ${S}/nx_pgo_tls.c)
    foreach(_t ${_pgo_targets})
        target_compile_options(${_t} PRIVATE -fprofile-generate -fprofile-update=single)
        target_compile_definitions(${_t} PRIVATE NX_WII_PGO_GEN)
    endforeach()
    target_link_options(${NX_WII_NAME} PRIVATE -fprofile-generate)
elseif(NX_WII_PGO_USE)
    message(STATUS "switch: profile: built from ${NX_WII_PGO_USE}")
    foreach(_t ${_pgo_targets})
        target_compile_options(${_t} PRIVATE -fprofile-use=${CMAKE_BINARY_DIR}/pgo -fprofile-correction
            -fprofile-partial-training -Wno-missing-profile -Wno-coverage-mismatch)
        target_compile_definitions(${_t} PRIVATE NX_WII_PGO_USE)
    endforeach()
endif()
