#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# Test: build_remote.sh / build_full_remote.sh take the build host from SWHD_HOST / SWHD_SSH / SWHD_RDIR only
# (no host names or user paths in the scripts).
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
# a fake ssh: logs its arguments, answers "0" (GB free) to df and fails the lock probe
cat > "$t/fakessh" <<EOF
#!/bin/bash
echo "\$*" >> "$t/calls"
case "\$*" in *"df -g"*) echo 0;; *) exit 1;; esac
EOF
chmod +x "$t/fakessh"
fail=0; n=0
check() { n=$((n+1)); if ! eval "$2"; then echo "FAIL $1"; fail=1; fi; }
for s in build_remote.sh build_full_remote.sh; do
  a="base n1"; [ $s = build_remote.sh ] && a="switch base"
  out=$(SWHD_HOST= bash "$here/$s" $a 2>&1); rc=$?
  check "$s: no host must exit non-zero" '[ $rc -ne 0 ]'
  check "$s: no host names SWHD_HOST" 'grep -q SWHD_HOST <<< "$out"'
  check "$s: no user paths" '! grep -qE "/Users/|/home/[a-z]|fast/" "$here/$s"'
done
: > "$t/calls"
SWHD_HOST=buildhost SWHD_SSH="$t/fakessh" SWHD_RDIR=wd bash "$here/build_remote.sh" switch base >/dev/null 2>&1; rc=$?
check "build_remote.sh: refuses a full host (exit 7)" '[ $rc -eq 7 ]'
check "build_remote.sh: asks the configured host" 'grep -q "^buildhost df -g" "$t/calls"'
: > "$t/calls"
SWHD_HOST=buildhost SWHD_SSH="$t/fakessh" SWHD_RDIR=wd bash "$here/build_full_remote.sh" base n1 >/dev/null 2>&1
check "build_full_remote.sh: lock probe under SWHD_RDIR" 'grep -q "^buildhost grep -q .who=base/. wd/.buildlock/owner" "$t/calls"'
# (NativeU port of p6-p8 package features) --pack-only / YEXP_PKG_BUILD / so_aot seeding through SWHD_RDIR
out=$(YEXP_PKG_BUILD='../x' SWHD_HOST=buildhost SWHD_SSH="$t/fakessh" bash "$here/build_remote.sh" switch base --pack-only 2>&1); rc=$?
check "build_remote.sh: refuses a bad YEXP_PKG_BUILD (exit 2)" '[ $rc -eq 2 ]'
for s in seed_so_aot_remote.sh pack_remote.sh; do
  check "$s: no user paths" '! grep -qE "/Users/|/home/[a-z]|fast/|/opt/homebrew" "$here/$s"'
done
check "build_remote.sh: seeds through seed_so_aot_remote.sh" 'grep -q "seed_so_aot_remote.sh" "$here/build_remote.sh"'
check "build_remote.sh: never syncs local/" 'grep -q -- "--exclude /local/" "$here/build_remote.sh"'
mkdir -p "$t/wd/s1/src/runtime/src/yexp" "$t/wd/shared/so_aot"
echo '{2u /* layout of this list + generator version' > "$t/wd/s1/src/runtime/src/yexp/yexp_so_cpu.cpp"
out=$(SWHD_RDIR="$t/wd" bash "$here/seed_so_aot_remote.sh" s1 2>&1); rc=$?
check "seed: no shared kernels = warning, exit 0" '[ $rc -eq 0 ] && grep -q "EMPTY kernel table" <<< "$out"'
echo 'k' > "$t/wd/shared/so_aot/so_aot_kernels.cpp"
out=$(SWHD_RDIR="$t/wd" bash "$here/seed_so_aot_remote.sh" s1 2>&1); rc=$?
check "seed: copies the shared kernels into the slot" '[ $rc -eq 0 ] && cmp -s "$t/wd/shared/so_aot/so_aot_kernels.cpp" "$t/wd/s1/src/local/so_aot/so_aot_kernels.cpp"'
echo '{3u /* layout of this list + generator version' > "$t/wd/s1/src/runtime/src/yexp/yexp_so_cpu.cpp"
out=$(SWHD_RDIR="$t/wd" bash "$here/seed_so_aot_remote.sh" s1 2>&1); rc=$?
check "seed: generator 3 without gen3/ kernels refuses" '[ $rc -ne 0 ]'
[ $fail = 0 ] && echo "remote config: $n checks OK"; exit $fail
