#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# Test: build_b1.sh / build_full_b1.sh find the workspace root (NPS5_ROOT, else the first parent with tools-host/sshb1.sh).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
mkdir -p "$t/ws/tools-host" "$t/ws/work/opensrc/repos/wt/tree/tools/swhdbase" "$t/other"
printf '#!/bin/sh\n' > "$t/ws/tools-host/sshb1.sh"; chmod +x "$t/ws/tools-host/sshb1.sh"
fail=0
for s in build_b1.sh build_full_b1.sh; do
  # the resolver block = the lines from the REPO= line up to the check line
  blk=$(awk '/^REPO=\$\(cd/{p=1} p{print} /set NPS5_ROOT/{exit}' "$here/$s")
  [ -n "$blk" ] || { echo "FAIL $s: resolver block not found"; fail=1; continue; }
  f="$t/ws/work/opensrc/repos/wt/tree/tools/swhdbase/$s"; { echo '#!/bin/bash'; echo "$blk"; echo 'echo "$ROOT"'; } > "$f"
  got=$(NPS5_ROOT= bash "$f"); [ "$got" = "$t/ws" ] || { echo "FAIL $s walk-up: $got"; fail=1; }
  got=$(NPS5_ROOT="$t/ws" bash "$f"); [ "$got" = "$t/ws" ] || { echo "FAIL $s env: $got"; fail=1; }
  cp "$f" "$t/other/$s"; mkdir -p "$t/other/tools/swhdbase"; mv "$t/other/$s" "$t/other/tools/swhdbase/$s"
  if NPS5_ROOT= bash "$t/other/tools/swhdbase/$s" >/dev/null 2>&1; then echo "FAIL $s: no root must exit non-zero"; fail=1; fi
  grep -q '/Users/' "$here/$s" && { echo "FAIL $s: absolute user path"; fail=1; }
done
[ $fail = 0 ] && echo "root resolve: 6 checks x 2 scripts OK"; exit $fail
