cmake_minimum_required(VERSION 3.20)
project(nWiiURecomp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Opt-in PGO / ThinLTO (NWIIU_PGO, NWIIU_PGO_PROFILE, NWIIU_LTO); all off by default.
include(cmake/NwiiuPgo.cmake)
nwiiu_pgo_apply()

# ThreadSanitizer for the whole tree. Must come before every add_subdirectory / add_executable.
option(NWIIU_TSAN "Build the tree with -fsanitize=thread and add the TSan-only controls" OFF)
if(NWIIU_TSAN)
    add_compile_options(-g -fsanitize=thread)
    add_link_options(-fsanitize=thread)
endif()

find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto)
find_package(ZLIB REQUIRED)

enable_testing()
include(cmake/NwiiuGenerated.cmake)
include(cmake/NwiiuWua.cmake)
add_test(NAME nwiiu_pgo_flags_test
         COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/nwiiu_pgo_test.cmake")
# buildsplit: the shard ABI header list equals the include closure of generated shards (no executor.h)
add_test(NAME nwiiu_shard_abi_list_test
         COMMAND "${CMAKE_COMMAND}" "-DSRC=${CMAKE_CURRENT_SOURCE_DIR}"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/nwiiu_shard_abi_test.cmake")
add_test(NAME nwiiu_nx_runtime_opt_test
         COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/nx-runtime-opt-test"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/nwiiu_nx_runtime_opt_test.cmake")
option(NWIIU_MP10_COMPAT "Use the Mario Party 10 compatibility profile" OFF)
if(NWIIU_MP10_COMPAT)
    add_subdirectory(profiles/mp10)
else()
    add_subdirectory(nWiiUAnalyzer)
    add_subdirectory(nWiiURuntime)
    add_subdirectory(nWiiURecomp)
    add_subdirectory(nWiiUCompanion)
endif()

# Run-log analysers in tools/ (run_pace.py, run_summary.py), checked on a synthetic log.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    if(UNIX AND Python3_VERSION VERSION_GREATER_EQUAL "3.11")
        add_test(NAME frame_timeline_test
                 COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_frame_timeline.py")
        add_test(NAME spike_sample_report_test
                 COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_spike_sample_report.py")
        add_test(NAME native_edge_profile_test
                 COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_native_edges.py")
        add_test(NAME native_window_title_test
                 COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_window_title.py")
        add_test(NAME native_build_test
                 COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_native_build.py")
        add_test(NAME wiiu_shader_recipe_test
                 COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_wiiu_shader_recipe.py")
        add_test(NAME regional_launcher_test
                 COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_regional_launcher.py")
        add_test(NAME wiiu_region_test
                 COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_wiiu_region.py")
        add_test(NAME wiiu_folder_update_test
                 COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_wiiu_folder_update.py")
        add_test(NAME wiiu_pack_wua_test
                 COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_wiiu_pack_wua.py")
        add_test(NAME switch_swhd_sync_test
                 COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_switch_swhd_sync.py")
        add_test(NAME release_configs_test
                 COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_release_configs.py")
        add_test(NAME wii_disc_tools_test
                 COMMAND "${Python3_EXECUTABLE}" -B -m unittest test_recomp_extract_disc test_recomp_decode
                 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/backends/wii/test")
    endif()
    # nxsrccheck: a host runtime source missing from platform/switch/CMakeLists.txt fails here, not at the NRO link.
    add_test(NAME nx_sources_check
             COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/nx_sources_check.py")
    add_test(NAME run_log_tools_test
             COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/run_log_tools_test.py")
    add_test(NAME wiiu_hot_order_test
             COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/wiiu_hot_order_test.py")
    # nxlayout: HW-sample .text layout of the Switch NRO (link part runs only where devkitA64 is found)
    add_test(NAME nx_hw_layout_test
             COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/nx_hw_layout_test.py")
    add_test(NAME pm_shadergate_test
             COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/pm_shadergate_test.py")
    add_test(NAME run_health_test
             COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/run_health_test.py")
    add_test(NAME taskwait_find_test
             COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/taskwait_find_test.py")
    add_test(NAME pm_harvest_pipelines_test
             COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/pm_harvest_pipelines_test.py")
    add_test(NAME wiiu_build_test
             COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/wiiu_build_test.py")
    add_test(NAME cemu_cache_test
             COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/cemu_cache_test.py")
    # Title tool tests come with their title's data (a checkout without it simply has no such test).
    # tools/nxdbg: Wi-Fi debug client and A/B tool against a fake console (synthetic data)
    add_test(NAME nxdbg_tools_test
             COMMAND "${Python3_EXECUTABLE}" -I -B -m unittest discover -s "${CMAKE_CURRENT_SOURCE_DIR}/tools/nxdbg" -p "test_*.py")
    foreach(title_test yoshi_save_test yoshi_route_test)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/${title_test}.py")
            add_test(NAME ${title_test}
                     COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/${title_test}.py")
        endif()
    endforeach()
    # wiiusplit: tools/smoke_all.sh + tools/smoke_check.py end to end with a fake runner (synthetic frames/logs).
    add_test(NAME smoke_all_test
             COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/smoke_all_test.py")
    add_test(NAME shader_template_convert_test
             COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/shader_template_convert_test.py")
    # zconv / zlists4: Cemu cache converter and the confirmed-subset tool (synthetic data).
    add_test(NAME shader_cemu_convert_test
             COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/shader_cemu_convert_test.py")
    add_test(NAME shader_list_confirm_test
             COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/shader_list_confirm_test.py")
    add_test(NAME pm_save_warp_test
             COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/pm_save_warp_test.py")
endif()

# Studio clones raylib, ImGui and four more projects at configure time, so a
# build of the CLIs would otherwise need the network — and recompile_cli_test,
# which configures this tree from scratch, would pay for it on every run.
# It is also the only component that does not build today: its sources came
# from NWiiRecomp and still include that project's headers.
option(NWIIU_BUILD_STUDIO "Build the nWiiUStudio GUI (needs network at configure time)" OFF)
if(NWIIU_BUILD_STUDIO)
    add_subdirectory(nWiiUStudio)
endif()

if(DEFINED NWIIU_GENERATED_PROGRAM
   AND NOT NWIIU_GENERATED_PROGRAM STREQUAL "")
    if(NOT IS_ABSOLUTE "${NWIIU_GENERATED_PROGRAM}")
        message(FATAL_ERROR
            "NWIIU_GENERATED_PROGRAM must be an absolute path")
    endif()
    set(NWIIU_GENERATED_PROGRAM_CMAKE
        "${NWIIU_GENERATED_PROGRAM}/program.cmake")
    if(NOT EXISTS "${NWIIU_GENERATED_PROGRAM_CMAKE}")
        message(FATAL_ERROR
            "NWIIU_GENERATED_PROGRAM does not contain program.cmake: "
            "${NWIIU_GENERATED_PROGRAM}")
    endif()
    include("${NWIIU_GENERATED_PROGRAM_CMAKE}")
    if(NWIIU_MP10_COMPAT AND TARGET mario-party-10-native)
        mp10_add_rpl_blocks(mario-party-10-native)
    endif()
    if(NWIIU_MP10_COMPAT AND TARGET mario-party-10-recompiled)
        target_compile_options(mario-party-10-recompiled PRIVATE -O2)
        target_precompile_headers(mario-party-10-recompiled PRIVATE
            <runtime/executor.h> <runtime/patch_guard.h> <runtime/cpu_context.h>
            <runtime/memory.h> <runtime/ppc_semantics.h>)
    endif()
    # The generated targets are named after the profile's target_prefix, so the
    # name to check for comes from the caller. It defaults to wwhd, which is
    # what tools/build-wwhd-port.sh and the Cemu patch expect.
    if(NOT DEFINED NWIIU_GENERATED_PREFIX OR NWIIU_GENERATED_PREFIX STREQUAL "")
        set(NWIIU_GENERATED_PREFIX wwhd)
    endif()
    if(NOT TARGET ${NWIIU_GENERATED_PREFIX}-native)
        message(FATAL_ERROR
            "generated program.cmake must define target "
            "${NWIIU_GENERATED_PREFIX}-native")
    endif()
    # asa-unityperf: recompiled blocks of companion modules (`nwiiu-companion generate`, runtime/companion_blocks.h):
    # NWIIU_COMPANION_SOURCE, or the file <generated program>.companion.cpp beside the export. A local build
    # product; without it nothing changes. Installed at run time only with NWIIU_COMPANION_NATIVE=1.
    if(NOT NWIIU_COMPANION_SOURCE AND EXISTS "${NWIIU_GENERATED_PROGRAM}.companion.cpp")
        set(NWIIU_COMPANION_SOURCE "${NWIIU_GENERATED_PROGRAM}.companion.cpp")
    endif()
    if(NWIIU_COMPANION_SOURCE)
        if(NOT EXISTS "${NWIIU_COMPANION_SOURCE}")
            message(FATAL_ERROR "NWIIU_COMPANION_SOURCE does not exist: ${NWIIU_COMPANION_SOURCE}")
        endif()
        target_sources(${NWIIU_GENERATED_PREFIX}-native PRIVATE "${NWIIU_COMPANION_SOURCE}")
        set_source_files_properties("${NWIIU_COMPANION_SOURCE}" PROPERTIES COMPILE_OPTIONS
            "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")
        message(STATUS "companion blocks: ${NWIIU_COMPANION_SOURCE}")
    endif()
    if(NWIIU_EDGE_TOKEN)
        string(LENGTH "${NWIIU_EDGE_TOKEN}" token_length)
        if(NOT token_length EQUAL 64 OR NOT NWIIU_EDGE_TOKEN MATCHES "^[0-9a-f]+$")
            message(FATAL_ERROR "Invalid guest edge identity")
        endif()
        # Keep the object flags stable across collection and selective recompilation.
        target_compile_definitions(${NWIIU_GENERATED_PREFIX}-recompiled PRIVATE
            NWIIU_EDGE_TOKEN="${NWIIU_EDGE_TOKEN}")
        if(NWIIU_EDGE_COLLECT)
            target_compile_definitions(${NWIIU_GENERATED_PREFIX}-native PRIVATE
                NWIIU_EDGE_TOKEN="${NWIIU_EDGE_TOKEN}")
        endif()
    endif()
endif()
