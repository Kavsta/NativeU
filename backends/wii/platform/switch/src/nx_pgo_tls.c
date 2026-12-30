// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// Only in an instrumented build (-DNX_WII_PGO_GEN=ON). It is built into the program itself, without the counting options.
// devkitA64's libgcov.a is built for GCC's default thread pointer (-mtp=el0: TPIDR_EL0), but libnx keeps the pointer
// elsewhere (-mtp=soft, __aarch64_read_tp) and Horizon leaves TPIDR_EL0 at 0. So libgcov's indirect-call profiler read
// address 0 + the TLS offset of __gcov_indirect_call (0x440 in Kirby) at the first indirect call, and the program stopped
// 0.6 s after the start. The instrumented code writes that variable with the platform's thread pointer. These definitions
// use the same thread pointer, and they replace libgcov's _gcov_indirect_call_profiler_v4.o. The program's own objects
// come before -lgcov in the link, so the linker never pulls that member.
#include <stdint.h>

struct nx_pgo_indirect_call {
  void *callee;       // Set by the caller just before an indirect call.
  int64_t *counters;  // That call site's top-N counters.
};
__thread struct nx_pgo_indirect_call __gcov_indirect_call;

void __gcov_topn_values_profiler(int64_t *counters, int64_t value);
void __gcov_topn_values_profiler_atomic(int64_t *counters, int64_t value);

// Called on entry to every instrumented function: `value` is its profile id, `callee` its address.
void __gcov_indirect_call_profiler_v4(int64_t value, void *callee) {
  if (callee == __gcov_indirect_call.callee) __gcov_topn_values_profiler(__gcov_indirect_call.counters, value);
  __gcov_indirect_call.callee = 0;
}

void __gcov_indirect_call_profiler_v4_atomic(int64_t value, void *callee) {
  if (callee == __gcov_indirect_call.callee) __gcov_topn_values_profiler_atomic(__gcov_indirect_call.counters, value);
  __gcov_indirect_call.callee = 0;
}
