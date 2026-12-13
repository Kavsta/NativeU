# The MP10 bring-up branch uses a different executor and native block ABI.
# Compile a consistent set of headers for both the generator and its runner.
find_package(PkgConfig REQUIRED)
pkg_check_modules(SHADERC REQUIRED IMPORTED_TARGET shaderc)
find_package(Threads REQUIRED)
function(mp10_files output component)
    set(files)
    foreach(file IN LISTS ARGN)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${component}/${file}")
            list(APPEND files "${CMAKE_CURRENT_SOURCE_DIR}/${component}/${file}")
        else()
            list(APPEND files "${PROJECT_SOURCE_DIR}/${component}/${file}")
        endif()
    endforeach()
    set(${output} ${files} PARENT_SCOPE)
endfunction()

mp10_files(files nWiiUAnalyzer
    src/analysis.cpp
    src/game_config.cpp
    src/hash.cpp
    src/manifest.cpp
    src/rpx.cpp)
add_library(nwiiu_analyzer STATIC ${files})
set_target_properties(nwiiu_analyzer PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(nwiiu_analyzer PUBLIC nWiiUAnalyzer/include "${PROJECT_SOURCE_DIR}/nWiiUAnalyzer/include")
target_link_libraries(nwiiu_analyzer PUBLIC OpenSSL::Crypto ZLIB::ZLIB)

mp10_files(files nWiiURuntime
    src/cafe_lzma.cpp
    src/memory.cpp
    src/execution_image.cpp
    src/ppc_semantics.cpp
    src/executor.cpp
    src/cafe_runtime.cpp
    src/cafe_zlib125.cpp
    src/cafe_proc_ui.cpp
    src/gx2_runtime.cpp
    src/gx2r_resources.cpp
    src/h264_runtime.cpp
    src/latte_surface.cpp
    src/latte_shader.cpp
    src/cafe_coreinit.cpp
    src/cafe_mp_tasks.cpp
    src/cafe_dynamic_loader.cpp
    src/dynamic_rpl.cpp
    src/rpl_blocks.cpp
    src/cafe_filesystem.cpp
    src/save_journal.cpp
    src/cafe_olv.cpp
    src/cafe_padscore.cpp
    src/cafe_act.cpp
    src/cafe_nfp.cpp
    src/machine.cpp
    src/machine_host_threads.cpp
    src/native_hooks.cpp
    src/patch_guard.cpp)
add_library(nwiiu_runtime STATIC ${files})
set_target_properties(nwiiu_runtime PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(nwiiu_runtime PUBLIC nWiiURuntime/include "${PROJECT_SOURCE_DIR}/nWiiURuntime/include")
set(lzma "${PROJECT_SOURCE_DIR}/nWiiURuntime/third_party/lzma920")
set_source_files_properties("${lzma}/LzmaDec.c" "${lzma}/Lzma2Dec.c" PROPERTIES LANGUAGE CXX)
target_sources(nwiiu_runtime PRIVATE "${lzma}/LzmaDec.c" "${lzma}/Lzma2Dec.c")
target_include_directories(nwiiu_runtime PRIVATE "${lzma}")
target_link_libraries(nwiiu_runtime PUBLIC nwiiu_wua_vfs nwiiu_analyzer PkgConfig::SHADERC ZLIB::ZLIB Threads::Threads)
if(APPLE)
    option(NWIIU_ENABLE_METAL "Build the optional SPIRV-Cross Metal backend" OFF)
    if(NWIIU_ENABLE_METAL)
        # SPIRV-Cross (Apache-2.0): SPIR-V -> MSL for the Metal GPU backend.
        find_path(SPIRV_CROSS_INCLUDE_DIR spirv_cross_c.h
                  PATH_SUFFIXES spirv_cross REQUIRED)
        set(SPIRV_CROSS_LIBS "")
        foreach(lib spirv-cross-c spirv-cross-msl spirv-cross-glsl spirv-cross-hlsl spirv-cross-cpp
                    spirv-cross-reflect spirv-cross-core)
            find_library(SPVX_${lib} ${lib} REQUIRED)
            list(APPEND SPIRV_CROSS_LIBS ${SPVX_${lib}})
        endforeach()
        mp10_files(msl nWiiURuntime src/msl_convert.cpp)
        target_sources(nwiiu_runtime PRIVATE ${msl})
        target_include_directories(nwiiu_runtime PRIVATE ${SPIRV_CROSS_INCLUDE_DIR})
        target_link_libraries(nwiiu_runtime PUBLIC ${SPIRV_CROSS_LIBS})
        target_compile_definitions(nwiiu_runtime PUBLIC NWIIU_ENABLE_METAL=1)
    endif()
    mp10_files(mac_sources nWiiURuntime src/mac_audio_menu.cpp src/mac_play_activity.cpp)
    target_sources(nwiiu_runtime PRIVATE ${mac_sources})
    set_source_files_properties(${mac_sources} PROPERTIES
        COMPILE_OPTIONS "-x;objective-c++;-fobjc-arc")
    target_link_libraries(nwiiu_runtime PUBLIC "-framework AppKit" "-framework VideoToolbox" "-framework CoreMedia" "-framework CoreVideo" "-framework CoreFoundation")
endif()

foreach(test IN ITEMS cafe_act cafe_camera cafe_core_launch cafe_turn_budget cafe_mp_tasks cafe_save_transaction cafe_padscore dynamic_rpl rpl_blocks cafe_nfp cafe_zlib125 cafe_coreinit machine executor gx2_query gx2_defaults memory_fast scan_copy gx2_scan_convert latte_sample mp10_draw_cache mp10_scan mp10_texture mp10_pacing mp10_cutout)
    mp10_files(source nWiiURuntime tests/${test}_test.cpp)
    add_executable(${test}_test ${source})
    target_link_libraries(${test}_test PRIVATE nwiiu_runtime)
    target_include_directories(${test}_test PRIVATE "${PROJECT_SOURCE_DIR}/nWiiUAnalyzer/tests")
    add_test(NAME ${test}_test COMMAND ${test}_test)
endforeach()

if(APPLE AND NWIIU_ENABLE_METAL)
    add_executable(mp10_msl_test nWiiURuntime/tests/mp10_msl_test.cpp)
    target_link_libraries(mp10_msl_test PRIVATE nwiiu_runtime)
    target_include_directories(mp10_msl_test PRIVATE "${PROJECT_SOURCE_DIR}/nWiiUAnalyzer/tests")
    add_test(NAME mp10_msl_test COMMAND mp10_msl_test)
endif()

add_test(NAME executor_fast_dispatch_test COMMAND executor_test)
set_tests_properties(executor_fast_dispatch_test PROPERTIES
    ENVIRONMENT "NWIIU_BLOCK_CHAIN=1;NWIIU_FAST_DISPATCH=1")
add_test(NAME gx2_host_failure_test COMMAND gx2_query_test --host-failure)
set_tests_properties(gx2_host_failure_test cafe_core_launch_test PROPERTIES TIMEOUT 10
    ENVIRONMENT "NWIIU_HOST_THREADS=3")

mp10_files(files nWiiURecomp
    src/native_generator.cpp
    src/project_generator.cpp
    src/recompile_cli.cpp
    src/runner_cli.cpp
    src/shader_corpus.cpp
    src/shader_gfd.cpp
    src/shader_identity.cpp
    src/shader_sarc.cpp
    src/shader_sharcfb.cpp
    src/shader_walk.cpp
    src/shader_yaz0.cpp)
add_library(nwiiu_recomp STATIC ${files})
set_target_properties(nwiiu_recomp PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(nwiiu_recomp PUBLIC nWiiURecomp/include "${PROJECT_SOURCE_DIR}/nWiiURecomp/include")
target_link_libraries(nwiiu_recomp PUBLIC nwiiu_runtime OpenSSL::Crypto)
mp10_files(cli nWiiURecomp src/recompile_main.cpp)
add_executable(nwiiu-recompile ${cli})
target_link_libraries(nwiiu-recompile PRIVATE nwiiu_recomp)
set_target_properties(nwiiu-recompile PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/nWiiURecomp")

foreach(mode IN ITEMS 1 verify)
    add_test(NAME machine_index_${mode} COMMAND machine_test)
    set_tests_properties(machine_index_${mode} PROPERTIES ENVIRONMENT "NWIIU_SCHED_INDEX=${mode}")
endforeach()

add_test(NAME scan_copy_fast COMMAND scan_copy_test)
set_tests_properties(scan_copy_fast PROPERTIES ENVIRONMENT "NWIIU_SCAN_LAYOUT=1;NWIIU_GMEM_FAST=1")

add_test(NAME machine_cooperative_flip COMMAND machine_test)
set_tests_properties(machine_cooperative_flip PROPERTIES ENVIRONMENT "NWIIU_PACE_VSYNC_SLEEP=1;NWIIU_GUEST_CLOCK=0;NWIIU_HOST_THREADS=0")
add_test(NAME machine_display_flip COMMAND machine_test)
set_tests_properties(machine_display_flip PROPERTIES ENVIRONMENT "NWIIU_PACE_VSYNC_SLEEP=1;NWIIU_GUEST_CLOCK=1;NWIIU_HOST_THREADS=0")

if(APPLE AND NWIIU_ENABLE_METAL)
    find_package(SDL3 3.2 REQUIRED CONFIG)
    add_executable(mp10_geometry_render_test nWiiURuntime/tests/geometry_render_test.cpp)
    target_include_directories(mp10_geometry_render_test PRIVATE "${PROJECT_SOURCE_DIR}/nWiiUAnalyzer/tests")
    target_link_libraries(mp10_geometry_render_test PRIVATE nwiiu_runtime SDL3::SDL3)
    add_test(NAME mp10_geometry_render_test COMMAND mp10_geometry_render_test)
    set_tests_properties(mp10_geometry_render_test PROPERTIES SKIP_RETURN_CODE 77
        ENVIRONMENT "NWIIU_GPU_BACKEND=metal;SDL_AUDIO_DRIVER=dummy")
    foreach(mode IN ITEMS serial on)
        add_test(NAME mp10_prepared_${mode}_test COMMAND mp10_geometry_render_test)
        set_tests_properties(mp10_prepared_${mode}_test PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 90
            ENVIRONMENT "NWIIU_GPU_BACKEND=metal;SDL_AUDIO_DRIVER=dummy;NWIIU_PREPARED_SUBMIT=${mode}")
    endforeach()
endif()

# Runtime-only builds and other titles do not depend on any local game data.
set(NWIIU_MP10_CODE_DIR "" CACHE PATH "Directory containing the local title's RPLs")
add_executable(mp10-rpl-codegen EXCLUDE_FROM_ALL nWiiURecomp/src/rpl_codegen.cpp)
target_link_libraries(mp10-rpl-codegen PRIVATE nwiiu_recomp)

function(mp10_add_rpl_blocks target)
    set(module "${NWIIU_MP10_CODE_DIR}/bd001.rpl")
    if(NOT NWIIU_MP10_CODE_DIR OR NOT EXISTS "${module}")
        return()
    endif()
    set(profile "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/bd001.hot")
    set(link_inputs)
    set(link_profile)
    foreach(name IN ITEMS tenst.rpx boot.rpl menu.rpl)
        if(EXISTS "${NWIIU_MP10_CODE_DIR}/${name}")
            list(APPEND link_inputs "${NWIIU_MP10_CODE_DIR}/${name}")
        endif()
    endforeach()
    list(LENGTH link_inputs link_count)
    if(link_count EQUAL 3)
        set(link_profile "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/bd001.linked.hot")
    endif()
    set(output "${CMAKE_CURRENT_BINARY_DIR}/mp10_bd001.cpp")
    add_custom_command(OUTPUT "${output}"
        COMMAND mp10-rpl-codegen "${module}" "${profile}" "${output}" ${link_profile}
        DEPENDS mp10-rpl-codegen "${module}" "${profile}" ${link_profile} ${link_inputs}
        VERBATIM)
    add_library(mp10-rpl-objects OBJECT "${output}")
    target_link_libraries(mp10-rpl-objects PRIVATE nwiiu_runtime)
    target_sources(${target} PRIVATE $<TARGET_OBJECTS:mp10-rpl-objects>)
    target_sources(rpl_blocks_test PRIVATE $<TARGET_OBJECTS:mp10-rpl-objects>)
endfunction()

if(NWIIU_HAVE_WUA)
    add_executable(mp10_wua_filesystem_test nWiiURuntime/tests/mp10_wua_filesystem_test.cpp)
    target_include_directories(mp10_wua_filesystem_test PRIVATE
        "${PROJECT_SOURCE_DIR}/nWiiURuntime/tests" "${PROJECT_SOURCE_DIR}/nWiiUAnalyzer/tests")
    target_link_libraries(mp10_wua_filesystem_test PRIVATE nwiiu_runtime)
    add_test(NAME mp10_wua_filesystem_test COMMAND mp10_wua_filesystem_test)
endif()

add_executable(ppc_pairs_test "${PROJECT_SOURCE_DIR}/nWiiURecomp/tests/ppc_pairs_test.cpp")
target_link_libraries(ppc_pairs_test PRIVATE nwiiu_recomp)
target_include_directories(ppc_pairs_test PRIVATE "${PROJECT_SOURCE_DIR}/nWiiUAnalyzer/tests")
add_test(NAME ppc_pairs_test COMMAND ppc_pairs_test)

# Keep patch list replacement and edge semantics aligned across both runtimes.
add_executable(patch_guard_test "${PROJECT_SOURCE_DIR}/nWiiURuntime/tests/patch_guard_test.cpp")
target_link_libraries(patch_guard_test PRIVATE nwiiu_runtime)
target_include_directories(patch_guard_test PRIVATE "${PROJECT_SOURCE_DIR}/nWiiUAnalyzer/tests")
add_test(NAME patch_guard_test COMMAND patch_guard_test)
