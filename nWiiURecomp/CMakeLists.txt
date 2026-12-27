add_library(nwiiu_recomp STATIC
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
set_target_properties(nwiiu_recomp PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(nwiiu_recomp PUBLIC include)
# OpenSSL is reachable transitively via nwiiu_analyzer, but shader_identity.cpp
# calls EVP directly, so name it as a direct dependency.
target_link_libraries(nwiiu_recomp PUBLIC nwiiu_runtime OpenSSL::Crypto)
target_compile_options(nwiiu_recomp PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)

add_executable(nwiiu-run src/main.cpp)
target_link_libraries(nwiiu-run PRIVATE nwiiu_recomp)
target_compile_options(nwiiu-run PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)

add_executable(nwiiu-recompile src/recompile_main.cpp)
target_link_libraries(nwiiu-recompile PRIVATE nwiiu_recomp)
target_compile_options(nwiiu-recompile PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)

add_executable(native_test tests/native_test.cpp tests/generated/native_fixture.cpp)
target_link_libraries(native_test PRIVATE nwiiu_recomp)
target_include_directories(native_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(native_test PRIVATE
    NWIIU_NATIVE_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/native_fixture.cpp")
target_compile_options(native_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME native_test COMMAND native_test)

add_executable(chain_test tests/chain_test.cpp
    tests/generated/chain_project_fixture.cpp)
target_link_libraries(chain_test PRIVATE nwiiu_recomp)
target_include_directories(chain_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(chain_test PRIVATE
    NWIIU_CHAIN_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/chain_project_fixture.cpp")
target_compile_options(chain_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME chain_test COMMAND chain_test)

# cschain F3: the same parity suite over the program generated with
# --chain-blocks --batch-accounting, plus a fault at every instruction index.
add_executable(chain_batch_test tests/chain_test.cpp
    tests/generated/chain_project_batch_fixture.cpp
    tests/generated/batch_fault_fixture.cpp)
target_link_libraries(chain_batch_test PRIVATE nwiiu_recomp)
target_include_directories(chain_batch_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(chain_batch_test PRIVATE
    NWIIU_CHAIN_BATCH=1
    NWIIU_CHAIN_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/chain_project_batch_fixture.cpp"
    NWIIU_BATCH_FAULT_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/batch_fault_fixture.cpp")
target_compile_options(chain_batch_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME chain_batch_test COMMAND chain_batch_test)

# pm19: the same suite over --chain-blocks --batch-accounting --lean-guard.
add_executable(chain_lean_test tests/chain_test.cpp
    tests/generated/chain_project_lean_fixture.cpp
    tests/generated/batch_fault_fixture.cpp)
target_link_libraries(chain_lean_test PRIVATE nwiiu_recomp)
target_include_directories(chain_lean_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(chain_lean_test PRIVATE
    NWIIU_CHAIN_BATCH=1
    NWIIU_CHAIN_LEAN=1
    NWIIU_CHAIN_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/chain_project_lean_fixture.cpp"
    NWIIU_BATCH_FAULT_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/batch_fault_fixture.cpp")
target_compile_options(chain_lean_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME chain_lean_test COMMAND chain_lean_test)

# nxguest: the same suite over --fast-guard --indirect-chain (one-compare
# tails, bclr/bcctr blocks tail-call through the executor table) with
# NWIIU_INDIRECT_CHAIN on and off.
add_executable(chain_fast_test tests/chain_test.cpp
    tests/generated/chain_project_fast_fixture.cpp
    tests/generated/batch_fault_fast_fixture.cpp)
target_link_libraries(chain_fast_test PRIVATE nwiiu_recomp)
target_include_directories(chain_fast_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(chain_fast_test PRIVATE
    NWIIU_CHAIN_BATCH=1
    NWIIU_CHAIN_LEAN=1
    NWIIU_CHAIN_FAST=1
    NWIIU_CHAIN_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/chain_project_fast_fixture.cpp"
    NWIIU_BATCH_FAULT_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/batch_fault_fast_fixture.cpp")
target_compile_options(chain_fast_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME chain_fast_test COMMAND chain_fast_test)
# hotcold NWII_HOT_LAYOUT: the lean chained parity suite (fault at every
# instruction index included) and the per-instruction suite, compiled with the
# one-test accessors and the cold miss calls. Results must not change.
add_executable(chain_lean_hot_layout_test tests/chain_test.cpp
    tests/generated/chain_project_lean_fixture.cpp
    tests/generated/batch_fault_fixture.cpp)
target_link_libraries(chain_lean_hot_layout_test PRIVATE nwiiu_recomp)
target_include_directories(chain_lean_hot_layout_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(chain_lean_hot_layout_test PRIVATE
    NWIIU_CHAIN_BATCH=1
    NWIIU_CHAIN_LEAN=1
    NWII_HOT_LAYOUT=1
    NWIIU_CHAIN_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/chain_project_lean_fixture.cpp"
    NWIIU_BATCH_FAULT_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/batch_fault_fixture.cpp")
target_compile_options(chain_lean_hot_layout_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME chain_lean_hot_layout_test COMMAND chain_lean_hot_layout_test)
add_executable(native_hot_layout_test tests/native_test.cpp tests/generated/native_fixture.cpp)
target_link_libraries(native_hot_layout_test PRIVATE nwiiu_recomp)
target_include_directories(native_hot_layout_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(native_hot_layout_test PRIVATE
    NWII_HOT_LAYOUT=1
    NWIIU_NATIVE_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/native_fixture.cpp")
target_compile_options(native_hot_layout_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME native_hot_layout_test COMMAND native_hot_layout_test)
# pinregs: the same suite over --chain-blocks --batch-accounting --lean-guard
# --pinned-args (runtime/pinned_args.h).
add_executable(chain_pinned_test tests/chain_test.cpp
    tests/generated/chain_project_pinned_fixture.cpp
    tests/generated/pinned_fault_fixture.cpp)
target_link_libraries(chain_pinned_test PRIVATE nwiiu_recomp)
target_include_directories(chain_pinned_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(chain_pinned_test PRIVATE
    NWIIU_CHAIN_BATCH=1
    NWIIU_CHAIN_LEAN=1
    NWIIU_CHAIN_PINNED=1
    NWIIU_CHAIN_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/chain_project_pinned_fixture.cpp"
    NWIIU_BATCH_FAULT_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/pinned_fault_fixture.cpp")
target_compile_options(chain_pinned_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME chain_pinned_test COMMAND chain_pinned_test)
# nxcode: the pinned flavour over the Switch line's generator flags (--fast-guard --indirect-chain --lean-pc, no
# --bail-miss): fallback blocks use the fast guard, pinned blocks tail-call pinned bodies through the indirect table.
add_executable(chain_fast_pinned_test tests/chain_test.cpp
    tests/generated/chain_project_fast_pinned_fixture.cpp
    tests/generated/pinned_fast_fault_fixture.cpp)
target_link_libraries(chain_fast_pinned_test PRIVATE nwiiu_recomp)
target_include_directories(chain_fast_pinned_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(chain_fast_pinned_test PRIVATE
    NWIIU_CHAIN_BATCH=1
    NWIIU_CHAIN_LEAN=1
    NWIIU_CHAIN_FAST=1
    NWIIU_CHAIN_PINNED=1
    NWIIU_CHAIN_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/chain_project_fast_pinned_fixture.cpp"
    NWIIU_BATCH_FAULT_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/pinned_fast_fault_fixture.cpp")
target_compile_options(chain_fast_pinned_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME chain_fast_pinned_test COMMAND chain_fast_pinned_test)
# nxpc2 --lean-pc2 (pc only at exits): the fast suite and the fast pinned suite
# over programs generated with --lean-pc2 on top (runtime/ppc_nopc.h).
foreach(pc2 chain_fast_pc2 chain_fast_pinned_pc2)
    if(pc2 STREQUAL "chain_fast_pc2")
        set(pc2_fault batch_fault_fast_pc2_fixture)
        set(pc2_pin 0)
    else()
        set(pc2_fault pinned_fast_pc2_fault_fixture)
        set(pc2_pin 1)
    endif()
    add_executable(${pc2}_test tests/chain_test.cpp
        tests/generated/${pc2}_fixture.cpp
        tests/generated/${pc2_fault}.cpp)
    target_link_libraries(${pc2}_test PRIVATE nwiiu_recomp)
    target_include_directories(${pc2}_test PRIVATE ../nWiiUAnalyzer/tests)
    target_compile_definitions(${pc2}_test PRIVATE
        NWIIU_CHAIN_BATCH=1
        NWIIU_CHAIN_LEAN=1
        NWIIU_CHAIN_FAST=1
        NWIIU_CHAIN_PINNED=${pc2_pin}
        NWIIU_CHAIN_PC2=1
        NWIIU_CHAIN_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/${pc2}_fixture.cpp"
        NWIIU_BATCH_FAULT_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/${pc2_fault}.cpp")
    target_compile_options(${pc2}_test PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_test(NAME ${pc2}_test COMMAND ${pc2}_test)
endforeach()
# nxleafblk --lean-chain: the fast pinned pc2 suite with the lean pinned tails (pin::chain_lean / indirect_lean).
add_executable(chain_fast_pinned_pc2_lean_test tests/chain_test.cpp
    tests/generated/chain_fast_pinned_pc2_lean_fixture.cpp
    tests/generated/pinned_fast_pc2_lean_fault_fixture.cpp)
target_link_libraries(chain_fast_pinned_pc2_lean_test PRIVATE nwiiu_recomp)
target_include_directories(chain_fast_pinned_pc2_lean_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(chain_fast_pinned_pc2_lean_test PRIVATE
    NWIIU_CHAIN_BATCH=1
    NWIIU_CHAIN_LEAN=1
    NWIIU_CHAIN_FAST=1
    NWIIU_CHAIN_PINNED=1
    NWIIU_CHAIN_PC2=1
    NWIIU_CHAIN_LEANCHAIN=1
    NWIIU_CHAIN_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/chain_fast_pinned_pc2_lean_fixture.cpp"
    NWIIU_BATCH_FAULT_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/pinned_fast_pc2_lean_fault_fixture.cpp")
target_compile_options(chain_fast_pinned_pc2_lean_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME chain_fast_pinned_pc2_lean_test COMMAND chain_fast_pinned_pc2_lean_test)
# nximport --direct-imports: the lean-chain suite with the import edges tail-calling pin::import_entry, plus
# modes with the lean import path, direct imports and the TLS cache, import scenarios (reschedule, throw,
# running cleared, missing handler) with save-state bytes at every boundary, and a save state at the import.
add_executable(chain_fast_pinned_pc2_lean_dimport_test tests/chain_test.cpp
    tests/generated/chain_fast_pinned_pc2_lean_dimport_fixture.cpp
    tests/generated/pinned_fast_pc2_lean_dimport_fault_fixture.cpp)
target_link_libraries(chain_fast_pinned_pc2_lean_dimport_test PRIVATE nwiiu_recomp)
target_include_directories(chain_fast_pinned_pc2_lean_dimport_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(chain_fast_pinned_pc2_lean_dimport_test PRIVATE
    NWIIU_CHAIN_BATCH=1
    NWIIU_CHAIN_LEAN=1
    NWIIU_CHAIN_FAST=1
    NWIIU_CHAIN_PINNED=1
    NWIIU_CHAIN_PC2=1
    NWIIU_CHAIN_LEANCHAIN=1
    NWIIU_CHAIN_DIMPORT=1
    NWIIU_CHAIN_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/chain_fast_pinned_pc2_lean_dimport_fixture.cpp"
    NWIIU_CHAIN_BASE_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/chain_fast_pinned_pc2_lean_fixture.cpp"
    NWIIU_BATCH_FAULT_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/pinned_fast_pc2_lean_dimport_fault_fixture.cpp")
target_compile_options(chain_fast_pinned_pc2_lean_dimport_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME chain_fast_pinned_pc2_lean_dimport_test COMMAND chain_fast_pinned_pc2_lean_dimport_test)
# nxpc2: every converted helper form, plain batched vs --lean-pc2 vs the
# interpreter (no fault, fault at the form, fault after it), plain and pinned.
add_executable(lean_pc2_test tests/lean_pc2_test.cpp tests/generated/lean_pc2_fixture.cpp)
target_link_libraries(lean_pc2_test PRIVATE nwiiu_recomp)
target_include_directories(lean_pc2_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(lean_pc2_test PRIVATE
    NWIIU_PC2_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/lean_pc2_fixture.cpp")
target_compile_options(lean_pc2_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME lean_pc2_test COMMAND lean_pc2_test)

# nxfault: --fault-access (unchecked pinned-form accesses, data abort -> slow label) vs the checked pinned
# form vs the interpreter, on a Horizon-like arena (uncommitted granules fault on this host too).
add_executable(fault_access_test tests/fault_access_test.cpp tests/generated/fault_access_fixture.cpp)
target_link_libraries(fault_access_test PRIVATE nwiiu_recomp)
target_include_directories(fault_access_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(fault_access_test PRIVATE
    NWIIU_FAULT_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/fault_access_fixture.cpp")
target_compile_options(fault_access_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME fault_access_test COMMAND fault_access_test)
# best7p: the same cases with --lean-pc2 + --psq-gqr0 on top of --fault-access (pinned line combo).
add_executable(fault_access_combo_test tests/fault_access_test.cpp tests/generated/fault_access_combo_fixture.cpp)
target_link_libraries(fault_access_combo_test PRIVATE nwiiu_recomp)
target_include_directories(fault_access_combo_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(fault_access_combo_test PRIVATE NWIIU_FAULT_COMBO=1
    NWIIU_FAULT_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/fault_access_combo_fixture.cpp")
target_compile_options(fault_access_combo_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME fault_access_combo_test COMMAND fault_access_combo_test)
# nxmainrt --multiword-pairs: the fault-access suite (pinned / fault / leaf vs the interpreter) with pinned lmw / stmw
# two registers per access, plus pairs crossing into an unmapped page.
add_executable(fault_access_mwpairs_test tests/fault_access_test.cpp tests/generated/fault_access_mwpairs_fixture.cpp)
target_link_libraries(fault_access_mwpairs_test PRIVATE nwiiu_recomp)
target_include_directories(fault_access_mwpairs_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(fault_access_mwpairs_test PRIVATE NWIIU_FAULT_MWPAIRS=1
    NWIIU_FAULT_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/fault_access_mwpairs_fixture.cpp")
target_compile_options(fault_access_mwpairs_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME fault_access_mwpairs_test COMMAND fault_access_mwpairs_test)

# nxleafblk --so-static / --reloc-static: two fixture TUs (without / with NWII_SO_STATIC) vs the interpreter.
add_executable(so_static_test tests/so_static_test.cpp
    tests/generated/so_static_off_fixture.cpp tests/generated/so_static_on_fixture.cpp)
target_link_libraries(so_static_test PRIVATE nwiiu_recomp)
target_include_directories(so_static_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(so_static_test PRIVATE
    NWIIU_SO_OFF_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/so_static_off_fixture.cpp"
    NWIIU_SO_ON_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/so_static_on_fixture.cpp")
target_compile_options(so_static_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME so_static_test COMMAND so_static_test)

# nxfpr --fpr-local: FP-heavy blocks, leaf form and leaf + block-local FPRs, vs the interpreter (bails with
# dirty FPRs, edge values, paired singles).
add_executable(fpr_local_test tests/fpr_local_test.cpp tests/generated/fpr_local_fixture.cpp)
target_link_libraries(fpr_local_test PRIVATE nwiiu_recomp)
target_include_directories(fpr_local_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(fpr_local_test PRIVATE
    NWIIU_FPR_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/fpr_local_fixture.cpp")
target_compile_options(fpr_local_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME fpr_local_test COMMAND fpr_local_test)

# nxbswap --bswap-elide: three fixture TUs (without / with the word / with the word + the negative-control mutant).
add_executable(bswap_elide_test tests/bswap_elide_test.cpp tests/generated/bswap_elide_off_fixture.cpp
    tests/generated/bswap_elide_on_fixture.cpp tests/generated/bswap_elide_mut_fixture.cpp)
target_link_libraries(bswap_elide_test PRIVATE nwiiu_recomp)
target_include_directories(bswap_elide_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(bswap_elide_test PRIVATE
    NWIIU_BS_OFF_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/bswap_elide_off_fixture.cpp"
    NWIIU_BS_ON_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/bswap_elide_on_fixture.cpp"
    NWIIU_BS_MUT_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/bswap_elide_mut_fixture.cpp")
target_compile_options(bswap_elide_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME bswap_elide_test COMMAND bswap_elide_test)

add_executable(runner_cli_test tests/runner_cli_test.cpp)
target_link_libraries(runner_cli_test PRIVATE nwiiu_recomp)
target_include_directories(runner_cli_test PRIVATE ../nWiiUAnalyzer/tests ../nWiiURuntime/tests)
target_compile_options(runner_cli_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME runner_cli_test COMMAND runner_cli_test)

# nxfpc: built with the generated shards' options at -O2 (where an unguarded build would fuse).
add_executable(fp_contract_test tests/fp_contract_test.cpp)
target_link_libraries(fp_contract_test PRIVATE nwiiu_recomp)
if(NOT MSVC)
    target_compile_options(fp_contract_test PRIVATE -O2)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        target_compile_options(fp_contract_test PRIVATE -mfma)
    endif()
endif()
nwiiu_generated_compile_options(fp_contract_test)

# buildsplit: generated shards compile against the shard ABI copies ALONE (no source-tree include path at all): a
# header outside NWIIU_SHARD_ABI_HEADERS reached from shard code fails this build. One fixture per generator flavour.
if(NWIIU_SHARD_ABI_COPY)
    nwiiu_shard_abi_include(nwiiu_shard_abi_dir)
    add_library(shard_abi_only_check OBJECT
        tests/generated/chain_project_fixture.cpp
        tests/generated/chain_project_lean_fixture.cpp
        tests/generated/chain_project_fast_pinned_fixture.cpp
        tests/generated/chain_fast_pinned_pc2_lean_dimport_fixture.cpp
        tests/generated/fault_access_combo_fixture.cpp
        tests/generated/fpr_local_fixture.cpp
        tests/generated/bswap_elide_on_fixture.cpp
        tests/generated/so_static_on_fixture.cpp)
    set_target_properties(shard_abi_only_check PROPERTIES INCLUDE_DIRECTORIES "${nwiiu_shard_abi_dir}")
    target_compile_options(shard_abi_only_check PRIVATE $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>)
    add_dependencies(shard_abi_only_check nwiiu_shard_abi)
endif()
add_test(NAME fp_contract_test COMMAND fp_contract_test)

add_executable(project_generator_test tests/project_generator_test.cpp)
target_link_libraries(project_generator_test PRIVATE nwiiu_recomp)
target_include_directories(project_generator_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_options(project_generator_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME project_generator_test COMMAND project_generator_test)

add_executable(recompile_cli_test tests/recompile_cli_test.cpp)
target_link_libraries(recompile_cli_test PRIVATE nwiiu_recomp)
target_include_directories(recompile_cli_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_definitions(recompile_cli_test PRIVATE
    NWIIU_CMAKE_COMMAND="${CMAKE_COMMAND}"
    NWIIU_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(recompile_cli_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME recompile_cli_test COMMAND recompile_cli_test)
set_tests_properties(recompile_cli_test PROPERTIES
    ENVIRONMENT "PKG_CONFIG_PATH=${SHADERC_LIBDIR}/pkgconfig")

# Shader AOT tests. Helper defined once; every later shader test is one line.
# Mirrors add_nwiiu_test in nWiiUAnalyzer/CMakeLists.txt:20-26.
function(add_shader_test name source)
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE nwiiu_recomp)
    target_include_directories(${name} PRIVATE ../nWiiUAnalyzer/tests)
    target_compile_options(${name} PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_test(NAME ${name} COMMAND ${name})
endfunction()

add_shader_test(shader_yaz0_test tests/shader_yaz0_test.cpp)
add_shader_test(shader_sarc_test tests/shader_sarc_test.cpp)
add_shader_test(shader_gfd_test tests/shader_gfd_test.cpp)
add_shader_test(shader_sharcfb_test tests/shader_sharcfb_test.cpp)
add_shader_test(shader_walk_test tests/shader_walk_test.cpp)
add_shader_test(shader_identity_test tests/shader_identity_test.cpp)
add_shader_test(shader_corpus_test tests/shader_corpus_test.cpp)
add_shader_test(shader_corpus_gate_test tests/shader_corpus_gate_test.cpp)

add_executable(ppc_pairs_test "${PROJECT_SOURCE_DIR}/nWiiURecomp/tests/ppc_pairs_test.cpp")
target_link_libraries(ppc_pairs_test PRIVATE nwiiu_recomp)
target_include_directories(ppc_pairs_test PRIVATE "${PROJECT_SOURCE_DIR}/nWiiUAnalyzer/tests")
add_test(NAME ppc_pairs_test COMMAND ppc_pairs_test)
# Synthetic kernels only. Compile the current emitter's scalar and region
# output side by side, without a golden file or a game dependency.
add_executable(integer_regions_fixture tests/integer_regions_fixture.cpp)
target_link_libraries(integer_regions_fixture PRIVATE nwiiu_recomp)
set(integer_regions_source "${CMAKE_CURRENT_BINARY_DIR}/integer_regions_generated.cpp")
add_custom_command(OUTPUT "${integer_regions_source}"
    COMMAND integer_regions_fixture "${integer_regions_source}"
    DEPENDS integer_regions_fixture
    VERBATIM)
add_executable(integer_regions_test tests/integer_regions_test.cpp "${integer_regions_source}")
target_link_libraries(integer_regions_test PRIVATE nwiiu_recomp)
target_include_directories(integer_regions_test PRIVATE ../nWiiUAnalyzer/tests)
add_test(NAME integer_regions_test COMMAND integer_regions_test)
add_test(NAME integer_regions_disabled_test COMMAND integer_regions_test disabled)
set_tests_properties(integer_regions_disabled_test PROPERTIES ENVIRONMENT "NWIIU_INTEGER_REGIONS=0")
add_test(NAME integer_regions_threaded_test COMMAND integer_regions_test disabled)
set_tests_properties(integer_regions_threaded_test PROPERTIES ENVIRONMENT "NWIIU_HOST_THREADS=1")
# nxpsq0 --psq-gqr0: the blocks are generated at build time by the current emitter in every flavour
# (option on and off) and run against the interpreter (synthetic program, no golden file).
add_executable(psq_gqr0_fixture tests/psq_gqr0_fixture.cpp)
target_link_libraries(psq_gqr0_fixture PRIVATE nwiiu_recomp)
set(psq_gqr0_source "${CMAKE_CURRENT_BINARY_DIR}/psq_gqr0_generated.cpp")
add_custom_command(OUTPUT "${psq_gqr0_source}"
    COMMAND psq_gqr0_fixture "${psq_gqr0_source}"
    DEPENDS psq_gqr0_fixture
    VERBATIM)
add_executable(psq_gqr0_test tests/psq_gqr0_test.cpp "${psq_gqr0_source}")
target_link_libraries(psq_gqr0_test PRIVATE nwiiu_recomp)
target_include_directories(psq_gqr0_test PRIVATE ../nWiiUAnalyzer/tests)
add_test(NAME psq_gqr0_test COMMAND psq_gqr0_test)
include(tests/trace.cmake)
