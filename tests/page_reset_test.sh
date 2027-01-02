#!/usr/bin/env bash
# Every settings page has its own "Reset <page>" button (0.31), and Undo changes goes back to what was saved (0.58). On a
# 4K screen at 300%, with the default settings: Game type set to Pixel art and Mask to Dot, then saved. "Reset Picture" puts
# only Game type back, and Undo changes brings back every page reset since.
# Screenshots go to the output folder (default build/test/page-reset).
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/page-reset}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" /run/user/0 2>/dev/null
export WINEDEBUG=-all XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
cp dist/Phosphor-$VERSION/* "$OUT/app/"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
fail=0
check() {   # waits up to 10 s: a slow machine may still be writing the file it looks at
    for _ in $(seq 20); do eval "$2" && echo "PASS $1" && return; sleep 0.5; done
    echo "FAIL $1"; fail=1
}
Xvfb :93 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:93 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
drive() { DISPLAY=:93 timeout 30 wine "$OUT/uidrive.exe" "$@" >/dev/null 2>&1; sleep 1.5; }
ini() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[default]"{d=1;next} /^\[/{d=0} d&&$1==k{sub(/ *;.*/, "", $2); print $2}'; }
state() { DISPLAY=:93 wine "$OUT/uidrive.exe" - state "$1" 2>/dev/null | tr -d '\r'; }
appshot() { DISPLAY=:93 import -window root -crop 2200x1700+840+212 "$OUT/$1.png" 2>/dev/null; }
# A value 0.30 and older left behind ("Filter after Phosphor quits", removed in 0.31): cleaned up at start.
printf '[app]\r\nfilter_when_closed=1\r\n[default]\r\n' > "$OUT/app/Data/phosphor.ini"
(cd "$OUT/app" && DISPLAY=:93 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10
drive - press TAB_FILTER                       # CRT filter tab
check "the old filter_when_closed value is removed at start" "! grep -q filter_when_closed '$OUT/app/Data/phosphor.ini'"
drive - press PAGE 0                      # Picture page
drive - press CONTENT 1                     # Game type: Pixel art
check "Game type set to Pixel art" "[ \"\$(ini decimate_x)\" = 1 ]"
drive - press PAGE 1                     # Screen page
drive - press MASK 3                     # Mask: Dot (fourth segment)
check "Mask set to Dot" "[ \"\$(ini mask_type)\" = 3 ]"
check "both are changes to save or undo" "[ \"\$(state SAVE)\" = 'off -1' ] && [ \"\$(state UNDO)\" = 'off -1' ]"
drive - press SAVE
check "after Save there is nothing to save or undo" "[ \"\$(state SAVE)\" = 'disabled off -1' ] && [ \"\$(state UNDO)\" = 'disabled off -1' ]"
drive - press PAGE 0                       # Picture page
appshot reset-1-picture
drive - press PAGE_RESET                   # Reset Picture
appshot reset-2-after
check "Reset Picture puts Game type back to 3D" "[ \"\$(ini decimate_x)\" = 0 ]"
check "Reset Picture leaves the Screen page alone" "[ \"\$(ini mask_type)\" = 3 ]"
drive - press UNDO
check "Undo changes brings the Picture page back (Pixel art)" "[ \"\$(ini decimate_x)\" = 1 ]"
drive - press PAGE_RESET                   # Reset Picture
drive - press PAGE 1                       # Screen page
drive - press PAGE_RESET                   # Reset Screen
check "two pages reset" "[ \"\$(ini decimate_x)\" = 0 ] && [ \"\$(ini mask_type)\" != 3 ]"
drive - press MODEL+4                      # Home TV
drive - press UNDO
check "one Undo changes brings back both pages and the CRT model" "[ \"\$(ini decimate_x)\" = 1 ] && [ \"\$(ini mask_type)\" = 3 ] && [ \"\$(ini crt_model)\" = 0 ]"
DISPLAY=:93 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
