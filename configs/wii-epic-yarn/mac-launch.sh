#!/bin/bash
# Kirby's Epic Yarn (RK5E01) on the Mac: the app bundle's launcher (Contents/MacOS/Launch). Beside it go the console
# (wii-recomp) and title.dylib; in Contents/Resources go mac-play.env (this folder's), and optionally controls.ini (mac-controls.ini),
# shader-seed.bin (recomp/tools/shader_seed.py: game data, never in the repository) and disc/ (the extracted disc).
# KIRBY_DISC=<folder holding sys/> picks another disc. A word already set by the player wins over mac-play.env.
set -eu
umask 077
bin="$(cd "$(dirname "$0")" && pwd)"
res="$bin/../Resources"
data="${WII_RECOMP_USER_DIR:-$HOME/Library/Application Support/nWiiURecomp/Wii/RK5E01}"
disc="${KIRBY_DISC:-$res/disc}"
mkdir -p "$data/shader-cache"
cd "$data"
while IFS= read -r line; do
    case "$line" in ''|'#'*) continue ;; esac
    key="${line%%=*}"; value="${line#*=}"
    [ -n "${!key:-}" ] || export "$key=$value"
done < "$res/mac-play.env"
export WII_RECOMP_SAVES="${WII_RECOMP_SAVES:-$data/saves}" WII_RECOMP_SHADER_CACHE="${WII_RECOMP_SHADER_CACHE:-$data/shader-cache/play}"
export WII_RECOMP_TITLE_DATA="${WII_RECOMP_TITLE_DATA:-$data/title-data}" WII_RECOMP_CACHE="${WII_RECOMP_CACHE:-$data/native-cache}"
export WII_RECOMP_GAPS="$data/gaps.txt" WII_RECOMP_REMOTE_SLOTS="$data/remotes.txt"
export WII_RECOMP_CONTROLLERS="$data/controllers.ini" WII_RECOMP_CERTIFICATES="$data/certificates"
export WII_RECOMP_SHOP_SERVER=off WII_RECOMP_NATIVE="$bin/title.dylib"
export VK_ICD_FILENAMES="${VK_ICD_FILENAMES:-/opt/homebrew/etc/vulkan/icd.d/MoltenVK_icd.json}"
if [ -z "${WII_RECOMP_SHADER_SEED:-}" ] && [ -f "$res/shader-seed.bin" ]; then
    export WII_RECOMP_SHADER_SEED="$res/shader-seed.bin"
fi
if [[ -f "$res/controls.ini" && ! -e "$WII_RECOMP_CONTROLLERS" ]]; then
    cp -n "$res/controls.ini" "$WII_RECOMP_CONTROLLERS"
elif [[ -f "$res/controls.ini" && -f "$WII_RECOMP_CONTROLLERS" ]]; then
    # A [playerN] section of the app's file that the player's file sets nothing in (an older app copied player 1's
    # only) is added at its end; every line the player's file has stays as it is.
    add="$(awk '
        FILENAME != last { last = FILENAME; file = FILENAME == ARGV[1] ? 1 : 2; s = "" }
        /^[ \t]*\[/ { s = $0; sub(/^[ \t]*\[/, "", s); sub(/\].*$/, "", s); gsub(/[ \t\r]/, "", s); next }
        file == 1 { if (s ~ /^player[0-9]+$/ && $0 !~ /^[ \t\r]*([#;]|$)/) set[s] = 1; next }
        s ~ /^player[0-9]+$/ && !(s in set) { if (!(s in out)) { out[s] = 1; order[++n] = s } text[s] = text[s] $0 "\n" }
        END { for (i = 1; i <= n; i++) printf "\n[%s]\n%s", order[i], text[order[i]] }
    ' "$WII_RECOMP_CONTROLLERS" "$res/controls.ini")"
    if [ -n "$add" ]; then
        { cat "$WII_RECOMP_CONTROLLERS"; printf '%s\n' "$add"; } > "$WII_RECOMP_CONTROLLERS.new"
        mv "$WII_RECOMP_CONTROLLERS.new" "$WII_RECOMP_CONTROLLERS"
    fi
fi
exec "$bin/wii-recomp" "$disc/sys" > "$data/latest.log" 2>&1
