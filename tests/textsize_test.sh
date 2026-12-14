#!/usr/bin/env bash
# Text size (0.11) and Reset window size (0.12) under Wine on a 4K screen at 300% (288 DPI): the title shows the version, Phosphor opens at its
# text size whatever size the window had last time, a size too tall for the screen scrolls, and the window opens at
# the text size again after a restart. Screenshots go to the output folder (default build/test/textsize).
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/textsize}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data"
export WINEDEBUG=-all
cp dist/Phosphor-$VERSION/* "$OUT/app/"
# A window size saved by an older version: no longer used.
printf '[app]\r\nzoom=0.700\r\n' > "$OUT/app/Data/phosphor.ini"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
Xvfb :95 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:95 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
drive() { DISPLAY=:95 timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; }
start() { (cd "$OUT/app" && DISPLAY=:95 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10; }
quit() { DISPLAY=:95 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 4; }
shot() { DISPLAY=:95 import -window root -crop "${2:-2400x2160+0+0}" "$OUT/$1.png" 2>/dev/null; }

start
drive - size > "$OUT/size-1.txt"
shot 1-games-100
check "title shows the version" "grep -q 'title Phosphor $VERSION' '$OUT/size-1.txt'"
check "opens at 100% (720 DIP wide = 2520 px), not the old saved size" "grep -q 'client 2520x' '$OUT/size-1.txt'"
check "the old saved size is removed" "! grep -q '^zoom=' '$OUT/app/Data/phosphor.ini'"
drive - click 744 66 >/dev/null; sleep 1        # Options tab
shot 2-options-100
# Reset window size (0.12): drag the window smaller, then the link beside Text size puts it back to the default size.
drive - resize 1900 1800 >/dev/null; sleep 2
cw=$(drive - size | sed -n 's/client \([0-9]*\)x.*/\1/p')
check "the window was made smaller ($cw px)" "[ '${cw:-0}' -lt 2520 ]"
shot 2b-options-dragged
drive - click $(( 300 * cw / 840 )) $(( 474 * cw / 840 )) >/dev/null; sleep 2   # Reset window size link
drive - size > "$OUT/size-reset.txt"
check "Reset window size: back to 2520 px wide" "grep -q 'client 2520x' '$OUT/size-reset.txt'"
# Text size is a slider with 7 stops (0.33): 70, 85, 100 (default), 125, 150, 175, 200%.
drive - click 146 1512 >/dev/null; sleep 2      # 70% (left end)
drive - size > "$OUT/size-70.txt"
shot 2c-options-70 1200x900+600+0
check "70% is saved" "grep -q '^text_size=70' '$OUT/app/Data/phosphor.ini'"
check "70%: 1764 px wide (720 DIP x 0.7 x 3.5)" "grep -q 'client 1764x' '$OUT/size-70.txt'"
drive - click 297 1058 >/dev/null; sleep 2      # back to 100% (the default stop, third from the left)
drive - size > "$OUT/size-100b.txt"
check "the default stop is 100% again" "grep -q 'client 2520x' '$OUT/size-100b.txt'"
check "100% is saved" "grep -q '^text_size=100' '$OUT/app/Data/phosphor.ini'"
drive - click 705 1512 >/dev/null; sleep 2      # Text size 150% (stop 5 of 7)
drive - size > "$OUT/size-2.txt"
shot 3-options-150-top 3840x2160+0+0
check "150% is saved" "grep -q '^text_size=150' '$OUT/app/Data/phosphor.ini'"
check "150%: 3780 px wide" "grep -q 'client 3780x' '$OUT/size-2.txt'"
drive - wheel 1600 1000 -20 >/dev/null; sleep 1
shot 4-options-150-scrolled 3840x2160+0+0
quit
start
drive - size > "$OUT/size-3.txt"
shot 5-reopened-150 3840x2160+0+0
check "reopens at 150%" "grep -q 'client 3780x' '$OUT/size-3.txt'"
quit
sed -i 's/^theme=.*$//' "$OUT/app/Data/phosphor.ini"
sed -i 's/^\[app\]\r\?$/[app]\r\ntheme=1\r/' "$OUT/app/Data/phosphor.ini"
start
drive - click 1116 99 >/dev/null; sleep 1       # Options tab at 150%
shot 6-options-150-light 3840x2160+0+0
drive - click 300 99 >/dev/null; sleep 1        # Games tab
shot 7-games-150-light 3840x2160+0+0
quit
kill $XPID 2>/dev/null
exit $fail
