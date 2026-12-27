#!/bin/bash
# yoshi_profile.sh COURSE TAG [K=V ...]  (yoshiperf 2026-12-21): the standard Yoshi profile run.
# Boots straight into a course with no menu navigation (save resumed at COURSE by yoshi_save.py --at, card
# presses scripted), waits for the level, holds RIGHT + jumps every 90 swaps for the rest of the run (route style
# rightrun, deterministic), then prints per-window fps / RT-STATS / GPU-STAGE (yoshi_profsum.py) and a `sample` of
# the process SAMPLE_AT seconds in (default 60 s).
# Env (required): APP=<Yoshi.app>  CFG=<yoshi-eu-v16.toml>  SAVE=<master savedata.dat>  LOCK=<lock file>
#   laptop: LOCK=$REPO/work/LAPTOP_LOCK (take it properly: owner=..., purpose, time, <= 6 min; this script refuses if held)
#   b1:     LOCK=$HOME/wiiu/LOCK
# Optional: ROUTE_ARGS="--map-swap N --gate .. --hops .. --steps-at N" (map walk into the course; W1-7 = --map-swap 1300 --gate UP:60 --hops UP,UP,UP --steps-at 1400 --hop-gap 300 --door-every 300, card "WORLD 1-7 Clawda" by swap ~2850), OUT=<dir> (default ./yprof/TAG)  SECS=90 (run length)  SAMPLE_AT=60  END_SWAP=11000  CACHE=<shader cache dir>
set -u
COURSE=$1; TAG=$2; shift 2
T=$(cd "$(dirname "$0")" && pwd); OUT=${OUT:-$PWD/yprof/$TAG}; SECS=${SECS:-90}; SAMPLE_AT=${SAMPLE_AT:-60}
: "${APP:?}" "${CFG:?}" "${SAVE:?}" "${LOCK:?}"
# a lock file is free when absent or its text starts with "free"
if [ -e "$LOCK" ] && ! head -c4 "$LOCK" | grep -q '^free'; then echo "LOCK held: $(cat $LOCK)"; exit 3; fi
[ -e "$OUT" ] && { echo "exists: $OUT"; exit 2; }
mkdir -p "$OUT/home/saves/slot-255"
python3 "$T/yoshi_save.py" edit "$SAVE" "$OUT/home/saves/slot-255/savedata.dat" --at "$COURSE" >/dev/null || exit 4
python3 "$T/yoshi_route.py" "$OUT/pad.txt" --style rightrun --end ${END_SWAP:-11000} ${ROUTE_ARGS:-} || exit 4
echo "owner=${OWNER:-yoshi_profile} purpose=\"AUTOMATED TEST\" $TAG $COURSE ${SECS}s since=$(date +%H:%M)" > "$LOCK"
trap 'echo "free (yoshi_profile $TAG done $(date +%H:%M))" > "$LOCK"; [ "${LOCK##*/}" = LOCK ] && rm -f "$LOCK"' EXIT
export NWIIU_USER_DIR=$OUT/home NWIIU_MUTE=1 NWIIU_RUMBLE=0 NWIIU_HAPTICS=0 NWIIU_TITLE_FPS=1 SDL_AUDIO_DRIVER=dummy
export NWIIU_PROFILE=${NWIIU_PROFILE:-yoshi-fast} NWIIU_TITLE_CONFIG=$CFG NWIIU_PAD_SCRIPT=$OUT/pad.txt
export NWIIU_WINDOW_PERCENT=${NWIIU_WINDOW_PERCENT:-30} NWIIU_EXIT_SWAP=${END_SWAP:-11000}
[ -n "${CACHE:-}" ] && export NWIIU_SHADER_CACHE_DIR=$CACHE
for kv in "$@"; do export "$kv"; done
"$APP/Contents/MacOS/${BIN:-Launch}" > "$OUT/stdout.txt" 2>&1 &
PID=$!; T0=$(date +%s); S=0
while kill -0 $PID 2>/dev/null; do
  E=$(( $(date +%s) - T0 ))
  if [ $S = 0 ] && [ $E -ge $SAMPLE_AT ]; then S=1; P=$(pgrep -f "$APP/Contents/MacOS/wiiu-native" | head -1); [ -n "$P" ] && /usr/bin/sample $P 8 -file "$OUT/sample.txt" >/dev/null 2>&1 & fi
  [ $E -ge $SECS ] && { pkill -f "$APP/Contents/MacOS/wiiu-native"; kill $PID 2>/dev/null; break; }
  sleep 2
done
wait 2>/dev/null
cp "$OUT/home/latest.log" "$OUT/latest.log" 2>/dev/null
python3 "$T/yoshi_profsum.py" "$OUT/latest.log" | tee "$OUT/summary.txt"
