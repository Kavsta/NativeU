#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (input-lib) host tests of runtime/src/platform/padkit (the shared input library: pop-up, pointer, touch dot, players,
# golden input replays). ASan + UBSan; --tsan: ThreadSanitizer; --mutate: the mutation check (minutes). No game data.
# The same files as NativeU's nWiiURuntime/include/runtime/padkit: --sync <that dir> checks the two copies are identical.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
exec bash "$here/../../runtime/src/platform/padkit/tests/run.sh" "$@"
