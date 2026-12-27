# Negative control for a sanitizer build: the test binary has a deliberate bug the sanitizer must report.
# CTest's WILL_FAIL does not invert a signal and passes on any non-zero exit, so this script instead passes only
# when the binary exits with the sanitizer's exit code (66) AND prints the expected report.
#   cmake -DBIN=<exe> [-DARG=<mode>] -DSANITIZER=tsan|asan -P NwiiuSanitizerControl.cmake
set(options "halt_on_error=1:abort_on_error=0:exitcode=66")
if(SANITIZER STREQUAL "tsan")
    set(ENV{TSAN_OPTIONS} "${options}")
    set(report "WARNING: ThreadSanitizer: data race")
elseif(SANITIZER STREQUAL "asan")
    set(ENV{ASAN_OPTIONS} "${options}")
    set(report "ERROR: AddressSanitizer: use-after-poison")
else()
    message(FATAL_ERROR "SANITIZER must be tsan or asan, not '${SANITIZER}'")
endif()
execute_process(COMMAND "${BIN}" ${ARG} RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
message("${output}")
string(FIND "${output}" "${report}" found)
if(found EQUAL -1)
    message(FATAL_ERROR "control not caught: no '${report}' (exit ${result})")
endif()
if(NOT result STREQUAL "66")
    message(FATAL_ERROR "control: '${report}' printed but exit is '${result}', expected 66")
endif()
message("control caught: ${report}")
