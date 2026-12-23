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
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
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
# Text size is a slider with 5 stops (0.34): 70, 85, 100 (default, the middle), 125, 150%. Click every stop.
# At a window zoom z (percent), the stops are at x = (150 + 207.25 * index) * z / 100 and y = 1512 * z / 100.
zoom=100
stop() {   # index percent: click the stop, check what is saved and how wide the window became
    drive - click $(( (150 * 100 + 20725 * $1) * zoom / 10000 )) $(( 1512 * zoom / 100 )) >/dev/null; sleep 2
    drive - size > "$OUT/size-stop$1.txt"
    check "stop $(( $1 + 1 )) of 5 ($2%) is saved" "grep -q '^text_size=$2' '$OUT/app/Data/phosphor.ini'"
    check "$2%: $(( 2520 * $2 / 100 )) px wide" "grep -q 'client $(( 2520 * $2 / 100 ))x' '$OUT/size-stop$1.txt'"
    zoom=$2
    shot "slider-$2" 1400x760+0+$(( 1380 * $2 / 100 ))
}
stop 0 70
stop 1 85
stop 2 100
stop 3 125
stop 4 150
stop 2 100
# The track is a plain line: only the thumb is taller than it. Drop everything less than 20 px tall around the slider
# (the line is 14 px) and measure how wide the rest is: the 70 px thumb alone, not dots along the track. Done here
# because after 150% the window sits at the top of the screen, so the slider is where the crop expects it.
wide=$(convert "$OUT/slider-100.png" +repage -crop 1040x110+190+450 +repage -fuzz 5% -fill black -draw 'color 0,0 replace' \
    -fill white +opaque black -morphology Erode Rectangle:1x20 -format '%@' info: | sed 's/x.*//')
check "the slider is a plain line with the thumb, no dots at the stops (${wide:-0} px wide)" "[ ${wide:-0} -ge 40 ] && [ ${wide:-0} -le 80 ]"
stop 0 70
stop 4 150
drive - wheel 1600 1000 -20 >/dev/null; sleep 1
shot 4-options-150-scrolled 3840x2160+0+0
quit
# A size saved by an older version (175% or 200%) opens as 150%, the new largest.
for old in 175 200; do
    sed -i "s/^text_size=.*/text_size=$old/" "$OUT/app/Data/phosphor.ini"
    start
    drive - size > "$OUT/size-old$old.txt"
    check "a saved $old% opens as 150%: 3780 px wide" "grep -q 'client 3780x' '$OUT/size-old$old.txt'"
    quit
done
sed -i "s/^text_size=.*/text_size=150/" "$OUT/app/Data/phosphor.ini"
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
