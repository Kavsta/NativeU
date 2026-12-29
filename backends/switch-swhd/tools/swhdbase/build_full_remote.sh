#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base port, licence TBD by USER) Sync this tree to the build host's <slot>/src and build it there with the game
# code compiled in the tree (tools/swhdbase/remote_full_build.sh; ~140 s of game code at -j6 plus the runtime).
#   tools/swhdbase/build_full_remote.sh <slot> <name> [-DYEXP_BASE_REG=ON ...]
# Configuration: SWHD_HOST (required), SWHD_SSH (default ssh), SWHD_RDIR (default swhd-yoshi): see build_remote.sh.
# Runs in the background on the host (nohup); poll <slot>/<name>.rc (one ssh a minute at most).
set -euo pipefail
SLOT=${1:?slot}; NAME=${2:?name}; shift 2
[[ "$SLOT" =~ ^[a-z0-9_-]+$ && "$NAME" =~ ^[a-z0-9_-]+$ ]] || { echo "bad slot/name"; exit 2; }
REPO=$(cd "$(dirname "$0")/../.." && pwd)
HOST=${SWHD_HOST:?set SWHD_HOST (ssh destination of the build host)}
SSH=${SWHD_SSH:-ssh}; RDIR=${SWHD_RDIR:-swhd-yoshi}
rsh() { $SSH "$HOST" "$@"; }
# never sync under a running build of this slot (the build reads src/)
if rsh "grep -q 'who=$SLOT/' $RDIR/.buildlock/owner 2>/dev/null"; then
  echo "REFUSED: a build of slot $SLOT is running (host .buildlock)"; exit 9; fi
rsync -a --delete --exclude .git --exclude 'build*/' -e "$SSH" "$REPO/" "$HOST:$RDIR/$SLOT/src/"
echo "synced $(git -C "$REPO" rev-parse --short HEAD)$(git -C "$REPO" diff --quiet || echo +dirty) -> $HOST $SLOT/src"
ARGS=$(printf ' %q' "$@")
rsh "cd $RDIR/$SLOT && rm -f $NAME.rc && (nohup sh -c 'SWHD_RDIR=$RDIR bash src/tools/swhdbase/remote_full_build.sh $SLOT $NAME$ARGS > $NAME.out 2>&1; echo \$? > $NAME.rc' >/dev/null 2>&1 &) && echo started $SLOT/$NAME"
