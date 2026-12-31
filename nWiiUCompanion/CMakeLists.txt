# asa-unityperf: recompiled blocks for companion modules (runtime/companion_blocks.h).
add_library(nwiiu_companion STATIC src/generate.cpp)
target_include_directories(nwiiu_companion PUBLIC include)
target_link_libraries(nwiiu_companion PUBLIC nwiiu_recomp)
target_compile_options(nwiiu_companion PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)

add_executable(nwiiu-companion src/companion_main.cpp)
target_link_libraries(nwiiu-companion PRIVATE nwiiu_companion)
target_compile_options(nwiiu-companion PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)

add_executable(companion_plan_test tests/companion_plan_test.cpp)
target_link_libraries(companion_plan_test PRIVATE nwiiu_companion)
target_include_directories(companion_plan_test PRIVATE ../nWiiUAnalyzer/tests)
add_test(NAME companion_plan_test COMMAND companion_plan_test)

# The generated unit of a synthetic module, compiled and run against the interpreter.
add_executable(companion_fixture_gen tests/companion_fixture_gen.cpp)
target_link_libraries(companion_fixture_gen PRIVATE nwiiu_companion)
set(companion_fixture "${CMAKE_CURRENT_BINARY_DIR}/companion_fixture.cpp")
add_custom_command(OUTPUT "${companion_fixture}"
    COMMAND companion_fixture_gen "${companion_fixture}"
    DEPENDS companion_fixture_gen
    COMMENT "companion block fixture"
    VERBATIM)
add_executable(companion_blocks_test tests/companion_blocks_test.cpp "${companion_fixture}")
target_link_libraries(companion_blocks_test PRIVATE nwiiu_companion)
target_include_directories(companion_blocks_test PRIVATE ../nWiiUAnalyzer/tests tests)
set_source_files_properties("${companion_fixture}" PROPERTIES COMPILE_OPTIONS
    "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")
add_test(NAME companion_blocks_test COMMAND companion_blocks_test)
