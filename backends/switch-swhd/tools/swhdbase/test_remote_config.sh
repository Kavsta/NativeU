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
[ $fail = 0 ] && echo "remote config: $n checks OK"; exit $fail
