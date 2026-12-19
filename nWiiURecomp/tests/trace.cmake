# Build the synthetic fixture with this generator, never from game data.
add_executable(trace_fixture tests/trace_fixture.cpp)
target_link_libraries(trace_fixture PRIVATE nwiiu_recomp)
set(trace_source "${CMAKE_CURRENT_BINARY_DIR}/integer_trace_fixture.cpp")
add_custom_command(OUTPUT "${trace_source}"
    COMMAND trace_fixture "${trace_source}" DEPENDS trace_fixture VERBATIM)
add_executable(trace_test tests/trace_test.cpp "${trace_source}")
target_link_libraries(trace_test PRIVATE nwiiu_recomp)
target_include_directories(trace_test PRIVATE ../nWiiUAnalyzer/tests)
target_compile_options(trace_test PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror;-UNDEBUG>)
add_test(NAME trace_test COMMAND trace_test)
