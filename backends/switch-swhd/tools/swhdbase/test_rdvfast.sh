#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (swhd-base rdvfast) MPL-2.0. Host unit tests, synthetic data:
#   runtime/tools/rendezvous_test.cpp      rendezvous.h: OSRendezvous semantics in plain / fast / fast+spin modes, the fast
#                                          protocol (spin hit/miss/skip gate, no re-lock, reset after a wake), no lost
#                                          wake, the A/B/C job batch protocol with a shared task queue (3 threads)
#   runtime/tools/yexp_mp_quiet_test.cpp   hle/yexp_mp_quiet.h: waiter count, notify after unlock, no lost wake
#   runtime/tools/sampler_targets_test.cpp platform/sampler_targets.h: exited threads out of the sampler's list
#   runtime/tools/mutex_spin_test.cpp      mutex_spin.h (base/p7, YEXP_MUTEX_SPIN_US): spin gate, hit/miss, claim race, exclusion
#   runtime/tools/mutex_fast_test.cpp      mutex_fast.h (yoshispikes2, YEXP_MUTEX_FAST): same as the old path, contention,
#                                          cross-thread unlock, init / state load wakes, barging, stress
#                                          (yoshi-heap-1231: all also with YEXP_MUTEX_LEAN's lean paths, lean vs plain, mixed)
#   runtime/tools/yield_watch_test.cpp     yield_watch.h (yoshi-heap-1231, YEXP_MUTEX_LEAN): watched buckets, the notify
#                                          rule, the park protocol (no lost wake after registration)
# each with ASan+UBSan, the two threaded ones also with TSan (scale 3: more rounds).
# Usage: tools/swhdbase/test_rdvfast.sh [extra compiler flags]   (CXX=g++ to use gcc)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=$(mktemp -d "${TMPDIR:-/tmp}/swhdbase_rdvfast.XXXXXX")
trap 'rm -rf "$out"' EXIT
CXX=${CXX:-clang++}
for t in rendezvous_test yexp_mp_quiet_test sampler_targets_test mutex_spin_test mutex_fast_test yield_watch_test; do
  $CXX -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$root/runtime/src" \
    "$root/runtime/tools/$t.cpp" -o "$out/$t-asan" "$@"
  "$out/$t-asan"
done
for t in rendezvous_test yexp_mp_quiet_test mutex_spin_test mutex_fast_test yield_watch_test; do
  $CXX -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=thread -I"$root/runtime/src" \
    "$root/runtime/tools/$t.cpp" -o "$out/$t-tsan" "$@"
  TSAN_OPTIONS=halt_on_error=1 "$out/$t-tsan" 3
done
echo "test_rdvfast: all ok"
