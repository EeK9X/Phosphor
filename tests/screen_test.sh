#!/usr/bin/env bash
# Screen-copy filter (0.22) under Wine. Wine can't copy the screen, so phosphor_screen.exe draws a test card instead
# (PHOSPHOR_SCREEN_TEST_SOURCE) and saves its filtered picture (PHOSPHOR_SCREEN_DUMP). Checks: it starts only while a
# listed app is in front and fills the screen; the picture gets the video look (scanlines at the [video] line count);
# its size and place hold steady from frame to frame (0.31 shook left and right); a picture that turns black (as
# copy-protected video does in a screen copy) makes the filter step aside, and it comes back with the picture; a
# windowed or unlisted app is left alone. The real screen copy is tested on Windows with a real video in Edge and
# Firefox (tests/windows/browser_test.ps1) and with a stand-in app (tests/windows/screen_test.ps1).
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/screen}")
BIN=$(pwd)/build/win
rm -rf "$OUT"
mkdir -p "$OUT" /run/user/0 2>/dev/null
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
export WINEDEBUG=-all DISPLAY=:94
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }

x86_64-w64-mingw32-g++-posix -O2 -municode -mwindows tests/fullscreen_app.cpp -o "$OUT/msedge.exe" -static -luser32 -lgdi32 || exit 1
x86_64-w64-mingw32-g++-posix -O2 -std=c++17 -municode tests/fakeapp.cpp -o "$OUT/fakeapp.exe" -static -luser32 || exit 1
cp "$BIN/phosphor_screen.exe" "$OUT/"
WINOUT="Z:$(echo "$OUT" | tr '/' '\\')"
cat > "$OUT/phosphor.ini" <<INI
[video]
source_lines = 120
picture_shape = 0
enabled_at_start = 1
[app]
videos = 1
exp.screen_filter = 1
test.filter_without_app = 1
oled_care = 0
INI
listed() { printf '# apps\r\n133000000000000000\tC:\\Apps\\msedge.exe\tStand-in browser\r\n' > "$OUT/screen_apps.txt"; }
Xvfb :94 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
sleep 3

run() {  # $1 name, then the stand-in's options
    local name=$1; shift
    rm -f "$OUT/phosphor.log" "$OUT/$name.bmp"
    (cd "$OUT" && wine msedge.exe 25 "$@" >/dev/null 2>&1 &)
    sleep 4
    (cd "$OUT" && env $EXTRA PHOSPHOR_CONFIG="$WINOUT\\phosphor.ini" PHOSPHOR_SCREEN_TEST_SOURCE=1 \
        PHOSPHOR_SCREEN_DUMP="$WINOUT\\$name${DUMP_SUFFIX:-}.bmp" PHOSPHOR_SCREEN_STATS="$WINOUT\\$name.stats" \
        timeout 20 wine phosphor_screen.exe >/dev/null 2>&1)
    wine taskkill /f /im msedge.exe >/dev/null 2>&1
    cp "$OUT/phosphor.log" "$OUT/$name.log" 2>/dev/null || touch "$OUT/$name.log"
    sleep 1
}
# Average brightness change from one row to the next down the middle of the picture: scanlines make it large.
rowstep() {
    convert "$OUT/$1.bmp" -crop 200x200+540+260 +repage -colorspace gray -scale 1x200! -depth 8 txt:- |
        awk -F'[(,)]' 'NR > 1 { v = $5 + 0; if (NR > 2) { d = v - p; s += (d < 0 ? -d : d); n++ } p = v } END { print (n ? s / n : 0) }'
}

# Left edge of the picture on the middle row (first column brighter than 40): the test card is 4:3 in a 16:9 frame.
leftedge() {
    convert "$1" -crop 1280x1+0+360 +repage -colorspace gray -depth 8 txt:- |
        awk -F'[(,)]' 'NR > 1 && $5 + 0 > 40 { print $1 + 0; exit }'
}

EXTRA= DUMP_SUFFIX= ; listed; run fullscreen
EXTRA=PHOSPHOR_SCREEN_DUMP_EVERY=10 DUMP_SUFFIX=-%d; listed; run series   # every 10th: CI draws slowly
EXTRA=PHOSPHOR_SCREEN_TEST_BLANK=1 DUMP_SUFFIX= ; listed; run blank
EXTRA= DUMP_SUFFIX= ; listed; run shortcut --ctrl-f10 9
EXTRA=PHOSPHOR_SCREEN_TEST_STILL=1 DUMP_SUFFIX= ; listed; run still --ctrl-f11 9
(cd "$OUT" && wine fakeapp.exe 40 > "$OUT/told.txt" 2>/dev/null &)   # what the app reads when it is told of a shortcut
EXTRA=PHOSPHOR_SCREEN_TEST_STILL=1 DUMP_SUFFIX= ; listed; run told --ctrl-f10 9
wine taskkill /f /im fakeapp.exe >/dev/null 2>&1
EXTRA= DUMP_SUFFIX= ; listed; run windowed --windowed
rm -f "$OUT/screen_apps.txt"; run unlisted
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null

check "a listed app in full screen: the screen copy starts" "grep -q 'Screen copy started' '$OUT/fullscreen.log'"
check "the filtered picture is saved" "[ -s '$OUT/fullscreen.bmp' ]"
[ -s "$OUT/fullscreen.bmp" ] && convert "$OUT/fullscreen.bmp" "$OUT/fullscreen.png"
echo "row-to-row change: $( [ -s "$OUT/fullscreen.bmp" ] && rowstep fullscreen)"
check "the picture has scanlines (the video look, 120 lines)" "[ -s '$OUT/fullscreen.bmp' ] && awk 'BEGIN { exit !($(rowstep fullscreen) > 4) }'"
edges=$(for f in "$OUT"/series-*.bmp; do leftedge "$f"; done | sort -u | tr '\n' ' ')
echo "series: $(ls "$OUT"/series-*.bmp 2>/dev/null | wc -l) pictures, left edges: $edges"
check "the filter saves pictures over time" "[ \$(ls '$OUT'/series-*.bmp 2>/dev/null | wc -l) -ge 6 ]"
check "the picture's size and place hold steady (one left edge in every picture)" "[ \$(echo $edges | wc -w) -eq 1 ]"
check "the filter keeps drawing new frames" "grep -Eq 'drawn=([3-9][0-9]|[0-9]{3,})' '$OUT/series.stats'"
echo "blank log:"; grep -E 'steps aside|is back|overlay' "$OUT/blank.log"
check "a black picture: the filter steps aside" "grep -q 'the filter steps aside' '$OUT/blank.log'"
check "a black picture: the overlay hides" "grep -q 'overlay hidden' '$OUT/blank.log'"
check "the picture comes back: the filter is on it again" "grep -q 'the filter is on it again' '$OUT/blank.log' && [ \$(grep -c 'overlay shown' '$OUT/blank.log') -ge 2 ]"
echo "still: $(cat "$OUT/still.stats" 2>/dev/null); $(grep -E 'Screen copy (started|:.*first 10 s)' "$OUT/still.log" | tr '\n' ' ')"
check "a picture that doesn't change: the filter skips it (the change check)" "grep -q 'unchanged pictures skipped' '$OUT/still.log' && grep -Eq 'drawn=[1-3] ' '$OUT/still.stats'"
check "a new look over a still picture (Ctrl+F11): drawn again with it" "grep -q 'Mask: .*(shortcut)' '$OUT/still.log' && grep -Eq 'drawn=[2-3] ' '$OUT/still.stats'"
echo "shortcut log:"; grep -E 'shortcut|overlay' "$OUT/shortcut.log"
check "Ctrl+F10 in the filtered app turns the filter off" "grep -q 'Filter off (shortcut' '$OUT/shortcut.log'"
check "Ctrl+F10 again turns it back on" "grep -q 'Filter on (shortcut' '$OUT/shortcut.log'"
echo "told: $(tr -d '\r' < "$OUT/told.txt" | tr '\n' ' ')"
check "Ctrl+F10 over a still picture: the app reads the new state (0.49: it read the old one)" "grep -m1 '^shortcut' '$OUT/told.txt' | grep -q 'filter=0'"
check "a listed app in a window is left alone" "! grep -q 'Screen copy started' '$OUT/windowed.log' && [ ! -e '$OUT/windowed.bmp' ]"
check "an app that isn't listed is left alone" "! grep -q 'Screen copy started' '$OUT/unlisted.log' && [ ! -e '$OUT/unlisted.bmp' ]"
exit $fail
