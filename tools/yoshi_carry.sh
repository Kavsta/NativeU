#!/bin/bash
# yoshi_carry.sh [CACHE_DIR...]: carry the shaders a Yoshi run saw into the shipped list (wp7, like carry_ps4.sh).
#
# The persistent shader cache of the run scripts (b1 ~/fast/yoshi/persist/cache, laptop work/wiiu/yoshi/shcache)
# already keeps every translation + journal between runs; this folds the cache dirs' journals into
# <tree>/configs/yoshi-eu-v16/yoshi-eu-v16.{nwpl,nwsg} (union, deduplicated, tier sidecar kept and re-pruned) so
# the next app build ships them. Keys + pipeline state only (no shader data).
#   YOSHI_TREE=<dir holding configs/yoshi-eu-v16.toml + configs/yoshi-eu-v16/>   (default: this repo)
#   PM_MERGE=<nwiiu_pipeline_merge>   (default: next to this repo's build)
# Default cache dir: $YOSHI_CACHE or ~/fast/yoshi/persist/cache. Prints before/after counts.
set -eu
HERE=$(cd "$(dirname "$0")/.." && pwd)
TREE=${YOSHI_TREE:-$HERE}
CFG=$TREE/configs/yoshi-eu-v16.toml
LIST=$TREE/configs/yoshi-eu-v16/yoshi-eu-v16.nwpl
M=${PM_MERGE:-$HERE/build/nWiiURuntime/nwiiu_pipeline_merge}
[ -f "$CFG" ] && [ -x "$M" ] || { echo "need $CFG and merge tool $M (PM_MERGE)"; exit 4; }
[ $# -ge 1 ] || set -- "${YOSHI_CACHE:-$HOME/fast/yoshi/persist/cache}"
count() { [ -s "$LIST" ] && "$M" info "$LIST" | sed -n 's/.*count=\([0-9]*\).*/\1/p' || echo 0; }
BEFORE=$(count)
export NWIIU_TITLE_CONFIG=$CFG
PM_MERGE=$M PM_PROFILE=${PM_PROFILE:-yoshi} "$HERE/tools/pm_harvest_pipelines.sh" "$LIST" "$@" >/dev/null
echo "yoshi-carry: list $BEFORE -> $(count) records ($LIST)"
