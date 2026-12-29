#!/bin/bash
# The whole unity check of a target: git + manifest (unity_check.py), then every strand test in the target's own tree.
# Host only. Usage:
#   run_unity.sh <branch | commit | worktree folder> [--mutants] [--no-cmake] [--out DIR]
#   run_unity.sh <ref> --target-repo <NativeU> --prefix backends/switch-swhd/ [--prefix ...]
# UNITY.txt and TESTS.txt go to --out (default: the current folder). Exit 1 when either part fails.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../.." && pwd)
[ $# -ge 1 ] || { sed -n 2,6p "$0"; exit 2; }
target=$1; shift
out=$PWD; trepo=; prefixes=(); targs=(); cargs=()
while [ $# -gt 0 ]; do
  case $1 in
    --out) out=$2; shift 2 ;;
    --target-repo) trepo=$2; cargs+=("$1" "$2"); shift 2 ;;
    --prefix) prefixes+=("$2"); cargs+=("$1" "$2"); shift 2 ;;
    --mutants|--no-cmake) targs+=("$1"); shift ;;
    --allow-skip) targs+=("$1" "$2"); shift 2 ;;
    *) cargs+=("$1"); shift ;;
  esac
done
mkdir -p "$out"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/unity.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
rc=0
python3 -B "$here/unity_check.py" "$target" ${cargs[@]+"${cargs[@]}"} -o "$out/UNITY.txt" || rc=1
if [ ${#prefixes[@]} -gt 0 ]; then
  # the composite: the upstream base with each prefix folder of the target laid over it
  tree=$tmp/tree; mkdir "$tree"
  git -C "$repo" archive 08baf3c | tar -x -C "$tree"
  for p in "${prefixes[@]}"; do
    if [ -d "$target" ]; then cp -R "$target/${p%/}/." "$tree/"
    else git -C "${trepo:-$repo}" archive "$target:${p%/}" | tar -x -C "$tree"; fi
  done
elif [ -d "$target" ]; then
  tree=$target
else  # a plain export: no worktree is registered and no branch is checked out
  tree=$tmp/tree; mkdir "$tree"
  git -C "${trepo:-$repo}" archive "$target" | tar -x -C "$tree"
fi
python3 -B "$here/unity_tests.py" "$tree" ${targs[@]+"${targs[@]}"} 2>&1 | tee "$out/TESTS.txt" || rc=1
echo "unity: $([ $rc = 0 ] && echo PASS || echo FAIL) (reports in $out)"
exit $rc
