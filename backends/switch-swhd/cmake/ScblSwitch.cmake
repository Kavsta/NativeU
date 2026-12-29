# scbl-nx: the Switch build (devkitA64, libnx): SwitchWakerHD's deko3d renderer and libnx host, and the NRO.
#   cmake -S . -B build/switch -G Ninja -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake
#   ninja -C build/switch            -> build/switch/scbl.nro
# The parts of SwitchWakerHD's host that belong to Wind Waker (its settings menu, Prepare graphics, mods, the
# update notice...) are not built; runtime/src/scbl/stubs_switch.cpp answers for them.

macro(scbl_switch_sources)
  # desktop-only sources of the common list
  list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "(wayland_startup|stubs_vulkan)\\.cpp$")
  list(APPEND RUNTIME_SOURCES ${R}/scbl/stubs_switch.cpp ${R}/scbl/crash_switch.cpp ${R}/scbl/pgo_scbl.cpp ${R}/platform/saltynx_switch.cpp)
  # the decompiler's OpenGL mode (deko3d translates its GLSL with uam, docs/deko3d-plan.md)
  target_compile_definitions(cemu_latte PUBLIC ENABLE_OPENGL=1)
  file(GLOB DEKO3D_SOURCES CONFIGURE_DEPENDS ${R}/gfx/deko/*.cpp)
  list(APPEND GX2_SOURCES ${R}/gfx/renderer.cpp ${R}/gfx/display_modes.cpp ${DEKO3D_SOURCES}
       ${R}/platform/input_switch.cpp ${R}/platform/audio_out_switch.cpp ${R}/audio_out.cpp
       ${R}/platform/core_switch.cpp ${R}/platform/posix_stubs_switch.cpp ${R}/platform/settings_ini.cpp
       ${R}/input_map.cpp ${R}/platform/thread_sampler_switch.cpp)
  add_subdirectory(runtime/third_party/uam EXCLUDE_FROM_ALL)
  add_subdirectory(runtime/third_party/deko3d EXCLUDE_FROM_ALL)
  # no frame-pointer setup in each of the ~200,000 recompiled functions (code size: the Switch's caches are small)
  if(NOT GAMECODE_LIB)  # (yoshi-exp) a prebuilt libgamecode.a was compiled with it already
    target_compile_options(gamecode PRIVATE -fomit-frame-pointer)
  endif()
  yexp_port_options()
endmacro()

# (swhd-base port, 2026-12-28) CPU-side options carried over from SwitchWakerHD's own Switch build (cmake/SwitchPort.cmake,
# which this scbl-nx based build does not include) and from our NativeU A57 work. All OFF by default: a build without
# them is byte-for-byte the old one. The game-code ones need the generated code compiled in this tree (no GAMECODE_LIB).
#   YEXP_SWITCH_HIDDEN   game code: switch_code_align.h (each file's code on a 64-byte line + hidden visibility: adrp+add
#                        instead of a GOT load at every ppc_dispatch site); runtime: -fvisibility=hidden + switch_visibility.h.
#   YEXP_BASE_REG        the guest memory base in x28 (-ffixed-x28, PPC_BASE_REG: ppc.h, core.cpp GuestBaseScope); SWHD
#                        measured main ~2 % faster in busy scenes and made it its default (v0.4.4).
#   YEXP_NO_OUTLINE_ATOMICS  -mno-outline-atomics (guard: devkitA64 GCC 16.1 already inlines LL/SC; Erista has no LSE).
#   YEXP_HOT_ORDER       link order of .text (GNU ld --section-ordering-file): "pgo" = the functions GCC put in .text.hot
#                        (a SCBL_PGO=USE build) first, or a file with one function name a line (local: names only);
#                        then the YEXP_CODE_BLOCKS hot-end marker. Empty = the default order.
#   YEXP_HOT_ALIGN       64: hot functions start on a 64-byte I-cache line: -falign-functions=64 (GCC applies it to functions
#                        optimised for speed only, so with a profile only the executed ones), and in a list order file an
#                        ALIGN(64) before each listed function. Empty/0 = compiler default (16).
option(YEXP_SWITCH_HIDDEN "Switch: SWHD's hidden visibility + per-file 64-byte alignment (game code and runtime)" OFF)
option(YEXP_BASE_REG "Switch: the guest memory base in x28 (SWHD WWHD_SWITCH_BASE_REG)" OFF)
option(YEXP_NO_OUTLINE_ATOMICS "Switch: -mno-outline-atomics (guard; devkitA64 16.1 default already inline)" OFF)
set(YEXP_HOT_ORDER "" CACHE STRING "Switch: .text order: empty, pgo, or a file of function names (hot first)")
set(YEXP_HOT_ALIGN "" CACHE STRING "Switch: alignment of hot functions in bytes (empty/0 = default)")
macro(yexp_port_options)
  if(YEXP_HOT_ALIGN AND NOT YEXP_HOT_ALIGN MATCHES "^(0|16|32|64|128)$")
    message(FATAL_ERROR "YEXP_HOT_ALIGN must be 0, 16, 32, 64 or 128, not '${YEXP_HOT_ALIGN}'")
  endif()
  if(GAMECODE_LIB AND (YEXP_SWITCH_HIDDEN OR YEXP_BASE_REG OR YEXP_NO_OUTLINE_ATOMICS OR YEXP_HOT_ALIGN))
    message(FATAL_ERROR "YEXP_SWITCH_HIDDEN / YEXP_BASE_REG / YEXP_NO_OUTLINE_ATOMICS / YEXP_HOT_ALIGN change the game code: "
                        "build it in this tree (no GAMECODE_LIB)")
  endif()
  if(YEXP_SWITCH_HIDDEN)
    target_compile_options(gamecode PRIVATE "SHELL:-include \"${CMAKE_SOURCE_DIR}/runtime/include/switch_code_align.h\"")
    message(STATUS "yexp port: hidden visibility + per-file 64-byte alignment")
  endif()
  if(YEXP_BASE_REG)
    target_compile_options(gamecode PRIVATE -ffixed-x28)
    target_compile_definitions(gamecode PRIVATE PPC_BASE_REG=1)
    message(STATUS "yexp port: guest base in x28")
  endif()
  if(YEXP_NO_OUTLINE_ATOMICS)
    target_compile_options(gamecode PRIVATE -mno-outline-atomics)
    message(STATUS "yexp port: -mno-outline-atomics")
  endif()
  if(YEXP_HOT_ALIGN AND NOT YEXP_HOT_ALIGN STREQUAL "0")
    target_compile_options(gamecode PRIVATE -falign-functions=${YEXP_HOT_ALIGN})
    message(STATUS "yexp port: functions optimised for speed aligned to ${YEXP_HOT_ALIGN}")
  endif()
endmacro()

# the executable's side of the same options (called from scbl_switch_executable)
macro(yexp_port_executable)
  if(YEXP_SWITCH_HIDDEN)
    target_compile_options(scbl PRIVATE -fvisibility=hidden
                           "SHELL:-include \"${CMAKE_SOURCE_DIR}/runtime/include/switch_visibility.h\"")
  endif()
  if(YEXP_BASE_REG)
    target_compile_options(scbl PRIVATE -ffixed-x28)
    target_compile_definitions(scbl PRIVATE PPC_BASE_REG=1)
  endif()
  if(YEXP_NO_OUTLINE_ATOMICS)
    target_compile_options(scbl PRIVATE -mno-outline-atomics)
  endif()
  if(YEXP_HOT_ALIGN AND NOT YEXP_HOT_ALIGN STREQUAL "0")
    target_compile_options(scbl PRIVATE -falign-functions=${YEXP_HOT_ALIGN})
  endif()
  if(YEXP_HOT_ORDER)
    # crt0 stays at offset 0 (the NRO header); the code-blocks marker right after the hot part (YEXP_CODE_BLOCKS=hot)
    set(_order "/* (swhd-base port) generated by cmake/ScblSwitch.cmake from YEXP_HOT_ORDER=${YEXP_HOT_ORDER} */\n.text : {\n  KEEP (*(.crt0))\n")
    if(YEXP_HOT_ORDER STREQUAL "pgo")
      string(APPEND _order "  *(.text.hot .text.hot.*)\n")
    else()
      get_filename_component(_hot_file "${YEXP_HOT_ORDER}" ABSOLUTE)
      if(NOT EXISTS "${_hot_file}")
        message(FATAL_ERROR "YEXP_HOT_ORDER=${YEXP_HOT_ORDER}: no such file (pgo, or a file of function names)")
      endif()
      file(STRINGS "${_hot_file}" _hot REGEX "^[A-Za-z_][A-Za-z0-9_.$]*$")
      list(LENGTH _hot _n)
      foreach(_f ${_hot})
        if(YEXP_HOT_ALIGN AND NOT YEXP_HOT_ALIGN STREQUAL "0")
          string(APPEND _order "  . = ALIGN(${YEXP_HOT_ALIGN});\n")
        endif()
        # the function's own section, also when a profile build named it .text.hot.<f> / .text.unlikely.<f>
        string(APPEND _order "  *(.text.${_f} .text.hot.${_f} .text.unlikely.${_f})\n")
      endforeach()
      message(STATUS "yexp port: ${_n} listed functions first in .text")
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_hot_file}")
    endif()
    string(APPEND _order "  KEEP (*(.text.yexp_cb_hot_end))\n}\n")
    file(WRITE ${CMAKE_BINARY_DIR}/yexp_hot_order.ld "${_order}")
    target_link_options(scbl PRIVATE -Wl,--section-ordering-file=${CMAKE_BINARY_DIR}/yexp_hot_order.ld)
    set_property(TARGET scbl APPEND PROPERTY LINK_DEPENDS ${CMAKE_BINARY_DIR}/yexp_hot_order.ld)
  endif()
endmacro()

macro(scbl_switch_executable)
  target_compile_definitions(scbl PRIVATE WWHD_HAS_DEKO3D=1)
  target_include_directories(scbl PRIVATE runtime/third_party/imgui)
  target_sources(scbl PRIVATE runtime/third_party/imgui/imgui.cpp runtime/third_party/imgui/imgui_draw.cpp
                 runtime/third_party/imgui/imgui_tables.cpp runtime/third_party/imgui/imgui_widgets.cpp)
  target_compile_definitions(scbl PRIVATE IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS)
  # the renderer's own shaders (text, present, imgui...), compiled by uam at build time and embedded
  file(GLOB DEKO3D_SHADERS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/runtime/src/gfx/deko/shaders/*.glsl)
  set(_dksh)
  foreach(_glsl ${DEKO3D_SHADERS})
    get_filename_component(_name ${_glsl} NAME_WE)
    if(_name MATCHES "_vsh$")
      set(_stage vert)
    else()
      set(_stage frag)
    endif()
    nx_add_shader_program(dksh_${_name} ${_glsl} ${_stage} OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/dksh/${_name}.dksh)
    list(APPEND _dksh dksh_${_name})
  endforeach()
  dkp_add_embedded_binary_library(deko_shaders ${_dksh})
  target_link_libraries(scbl PRIVATE deko_shaders deko3d_release uamlib)
  yexp_port_executable()  # (swhd-base port) the executable's side of the YEXP_* build options
  # abort() into the session log first (scbl/crash_switch.cpp)
  target_link_options(scbl PRIVATE -Wl,--wrap=abort)
  if(NOT YEXP_TITLE STREQUAL "blacklist")
    # (yoshi-exp) the one folder this program may write to (yexp/yexp_home.h), and the threads it must stop to leave
    set(YEXP_HOME "${YEXP_DEFAULT_HOME}" CACHE STRING "Switch: the home folder (save, shader caches, everything written)")
    target_compile_definitions(scbl PRIVATE YEXP_HOME="${YEXP_HOME}")
    target_link_options(scbl PRIVATE -Wl,--wrap=threadCreate -Wl,--wrap=threadClose -Wl,--wrap=tmemWaitForPermission)
  endif()
  foreach(_wrap ${YEXP_TITLE_LINK_WRAP})  # (yoshi-exp) game functions the title's sources replace (title.toml [switch])
    target_link_options(scbl PRIVATE -Wl,--wrap=${_wrap})
  endforeach()

  if(NOT YEXP_TITLE STREQUAL "blacklist")  # (yoshi-exp) a research build, not a port
    nx_generate_nacp(${CMAKE_CURRENT_BINARY_DIR}/scbl.nacp NAME "${YEXP_NACP_NAME}" AUTHOR "yoshi-exp"
                     VERSION "${PROJECT_VERSION}")
  else()
  nx_generate_nacp(${CMAKE_CURRENT_BINARY_DIR}/scbl.nacp NAME "Splinter Cell Blacklist" AUTHOR "scbl-nx"
                   VERSION "${PROJECT_VERSION}")
  endif()
  # (scbl-nx) SCBL_ICON: your own 256x256 JPEG for the Homebrew Menu (none is shipped: the game's art is not ours)
  set(SCBL_ICON "" CACHE FILEPATH "a 256x256 JPEG for the NRO's icon (optional)")
  if(SCBL_ICON AND EXISTS "${SCBL_ICON}")
    nx_create_nro(scbl NACP ${CMAKE_CURRENT_BINARY_DIR}/scbl.nacp ICON "${SCBL_ICON}")
  else()
    nx_create_nro(scbl NACP ${CMAKE_CURRENT_BINARY_DIR}/scbl.nacp)
  endif()
endmacro()

# (scbl-nx) profile-guided optimisation (docs/pgo.md describes SwitchWakerHD's; this is the simpler one of this port):
#   SCBL_PGO=GEN  the game code and the runtime are instrumented; L3+R3 (and every SCBL_PGO_AUTO seconds, 300)
#                 writes the counters to sdmc:/switch/scbl/pgo/*.gcda (runtime/src/scbl/pgo_scbl.cpp). Slow; training only.
#   SCBL_PGO=USE  compiled with the .gcda files in SCBL_PGO_DIR (copied from the SD card).
# The .gcda names are the objects' paths relative to the build folder (-fprofile-prefix-path): train and use in two
# folders of build/ (build/switch-pgo-gen, build/switch-pgo-use) from the same generated code.
set(SCBL_PGO "OFF" CACHE STRING "Switch: profile-guided optimisation: OFF, GEN or USE")
set(SCBL_PGO_DIR "${CMAKE_SOURCE_DIR}/build/pgo" CACHE PATH "SCBL_PGO=USE: the .gcda files from sdmc:/switch/scbl/pgo")
macro(scbl_switch_pgo)
  if(GAMECODE_LIB AND NOT SCBL_PGO STREQUAL "OFF")
    message(FATAL_ERROR "SCBL_PGO needs the game code compiled in this tree (no GAMECODE_LIB)")
  endif()
  if(SCBL_PGO STREQUAL "GEN")
    # not atomic (three cores, a few lost increments change no layout); no value profiling: its counters are
    # thread-local and libgcov reads tpidr_el0, which Horizon leaves 0 (SwitchWakerHD's docs/pgo.md)
    set(_pgo -fprofile-prefix-path=${CMAKE_BINARY_DIR} -fprofile-generate=/pgo -fprofile-update=single -fno-profile-values)
    target_compile_options(gamecode PRIVATE ${_pgo})
    target_compile_options(scbl PRIVATE ${_pgo})
    target_compile_definitions(scbl PRIVATE SCBL_PGO_GEN=1)
    target_link_options(scbl PRIVATE -fprofile-generate)
    message(STATUS "SCBL_PGO=GEN: instrumented training build")
  elseif(SCBL_PGO STREQUAL "USE")
    if(NOT IS_DIRECTORY "${SCBL_PGO_DIR}")
      message(FATAL_ERROR "SCBL_PGO=USE: ${SCBL_PGO_DIR} is not a folder (copy sdmc:/switch/scbl/pgo there)")
    endif()
    # GCC's -fprofile-use defaults unroll, peel and tail-duplicate (+29% hot code in SwitchWakerHD): off
    set(_pgo -fprofile-prefix-path=${CMAKE_BINARY_DIR} -fprofile-use=${SCBL_PGO_DIR} -fprofile-correction
             -fprofile-partial-training -Wno-missing-profile -Wno-coverage-mismatch -fno-tracer -fno-unroll-loops
             -fno-peel-loops)
    target_compile_options(gamecode PRIVATE ${_pgo})
    target_compile_options(scbl PRIVATE ${_pgo})
    message(STATUS "SCBL_PGO=USE: profile ${SCBL_PGO_DIR}")
  elseif(NOT SCBL_PGO STREQUAL "OFF")
    message(FATAL_ERROR "SCBL_PGO must be OFF, GEN or USE")
  endif()
endmacro()
