#!/usr/bin/env bash
# 0.35: Soft stripes (Screen page, grille only). On a 4K screen at 300%, with the default settings: the switch shows
# on the Screen page under "Mask highlights", turning it on saves mask_soft = 1 and makes the CRT model Manual,
# it is hidden while the mask is Dot (Vertical game moves up to its place), and "Reset Screen" turns it off again.
# Screenshots go to the output folder (default build/test/soft-stripes).
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/soft-stripes}")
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
Xvfb :92 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:92 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
drive() { DISPLAY=:92 timeout 30 wine "$OUT/uidrive.exe" "$@" >/dev/null 2>&1; sleep 1.5; }
ini() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[default]"{d=1;next} /^\[/{d=0} d&&$1==k{sub(/ *;.*/, "", $2); print $2}'; }
state() { DISPLAY=:92 wine "$OUT/uidrive.exe" - state "$1" 2>/dev/null | tr -d '\r'; }
appshot() { DISPLAY=:92 import -window root -crop 2200x1700+840+212 "$OUT/$1.png" 2>/dev/null; }
(cd "$OUT/app" && DISPLAY=:92 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10
drive - press TAB_FILTER                       # CRT filter tab
drive - press PAGE 1                     # Screen page
appshot soft-1-screen-page
check "Soft stripes is off by default" "[ \"\$(ini mask_soft)\" != 1 ]"
drive - press MASK_SOFT
appshot soft-2-on
check "Turning Soft stripes on saves mask_soft = 1" "[ \"\$(ini mask_soft)\" = 1 ]"
check "and makes the CRT model Manual" "[ \"\$(ini crt_model)\" = 0 ]"
drive - press PAGE 1                     # Screen page again (closes any tooltip)
drive - press MASK 3                     # Mask: Dot
drive - press MASK_SOFT              # hidden now
appshot soft-3-dot-hidden
check "With the Dot mask the switch is hidden and keeps its value" "[ \"\$(ini mask_soft)\" = 1 ] && [ \"\$(state MASK_SOFT)\" = 'not shown' ]"
drive - press PAGE_RESET                    # Reset Screen
check "Reset Screen turns Soft stripes off again" "[ \"\$(ini mask_soft)\" = 0 ]"
DISPLAY=:92 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
