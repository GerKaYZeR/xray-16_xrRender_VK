#!/bin/bash
# Deploy the port's own gamedata to the device: files/gamedata/ of the app.
#
#   * res/gamedata       -- OpenXRay's gamedata (shaders gl/gl_r1, Call of
#                           Pripyat script and UI fixes, openxray.ltx, texts);
#   * android/gamedata   -- the mobile layer (mobile_adapt and the touch
#                           options/editor scripts, ui_mm_opt_touch*.xml,
#                           ui_st_touch.xml texts).
#
# The game's own archives (resources/, levels/, localization/...) are pushed
# separately and only once; this script is for what changes with the code.
#
# Usage: push-gamedata.sh [-s <adb serial>] [-p <package>] [-x <extra gamedata dir>]
#   default package: app.stalker.callofpripyat
#   -x: a gamedata tree kept outside git (touch button textures), copied
#       over the rest; may be given several times.
#
# Runs in WSL; adb is the Windows one (adb.exe) unless ADB is set.
set -euo pipefail

PKG=app.stalker.callofpripyat
SERIAL=
EXTRA=()
while getopts "s:p:x:" opt; do
    case $opt in
        s) SERIAL=$OPTARG ;;
        p) PKG=$OPTARG ;;
        x) EXTRA+=("$OPTARG") ;;
        *) echo "usage: $0 [-s serial] [-p package] [-x dir]" >&2; exit 2 ;;
    esac
done

ADB=${ADB:-adb.exe}
adb() { if [ -n "$SERIAL" ]; then "$ADB" -s "$SERIAL" "$@"; else "$ADB" "$@"; fi; }

HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
DEV=/storage/emulated/0/Android/data/$PKG/files/gamedata

# Stage everything locally first, then push one tree: much faster over Wi-Fi
# adb than a push per file, and the device copy matches the staging exactly.
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
G="$STAGE/gamedata"
mkdir -p "$G"

cp -a "$REPO/res/gamedata/." "$G/"

mkdir -p "$G/scripts" "$G/configs/ui"
cp -a "$REPO/android/gamedata/scripts/"*.script "$G/scripts/"
cp -a "$REPO/android/gamedata/configs/ui/"*.xml "$G/configs/ui/"

# Port texts are kept in UTF-8; the game reads the bytes as they are:
# Cyrillic -- cp1251, Latin languages (_west fonts) -- cp1252.
for d in "$REPO/android/gamedata/configs/text/"*/; do
    lang=$(basename "$d")
    case $lang in rus|ukr) cp=cp1251 ;; *) cp=cp1252 ;; esac
    mkdir -p "$G/configs/text/$lang"
    iconv -f utf-8 -t $cp "$d/ui_st_touch.xml" > "$G/configs/text/$lang/ui_st_touch.xml"
done

for x in "${EXTRA[@]}"; do
    cp -a "$x/." "$G/"
done

# Windows adb.exe needs a Windows path to the staging copy.
SRC="$G"
if command -v wslpath >/dev/null && [[ "$ADB" == *.exe ]]; then
    WIN_TMP="$(wslpath "$(cmd.exe /c echo %TEMP% 2>/dev/null | tr -d '\r')")/xr_gamedata_$$"
    rm -rf "$WIN_TMP"
    cp -a "$G" "$WIN_TMP"
    trap 'rm -rf "$STAGE" "$WIN_TMP"' EXIT
    SRC="$(wslpath -w "$WIN_TMP")"
fi

adb shell mkdir -p "$DEV"
adb push "$SRC/." "$DEV/" | tail -1
echo "gamedata -> $PKG: $(find "$G" -type f | wc -l) files"
