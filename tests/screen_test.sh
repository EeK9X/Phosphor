#!/usr/bin/env bash
# Screen-copy filter (0.22) under Wine. Wine can't copy the screen, so phosphor_screen.exe draws a test card instead
# (PHOSPHOR_SCREEN_TEST_SOURCE) and saves its filtered picture (PHOSPHOR_SCREEN_DUMP). Checks: it starts only while a
# listed app is in front and fills the screen; the picture gets the video look (scanlines at the [video] line count);
# a windowed or unlisted app is left alone. The real screen copy is tested on Windows (tests/windows/screen_test.ps1).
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

x86_64-w64-mingw32-g++-posix -O2 -municode tests/fullscreen_app.cpp -o "$OUT/msedge.exe" -static -luser32 -lgdi32 || exit 1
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
    (cd "$OUT" && PHOSPHOR_CONFIG="$WINOUT\\phosphor.ini" PHOSPHOR_SCREEN_TEST_SOURCE=1 PHOSPHOR_SCREEN_DUMP="$WINOUT\\$name.bmp" \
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

listed; run fullscreen
listed; run windowed --windowed
rm -f "$OUT/screen_apps.txt"; run unlisted
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null

check "a listed app in full screen: the screen copy starts" "grep -q 'Screen copy started' '$OUT/fullscreen.log'"
check "the filtered picture is saved" "[ -s '$OUT/fullscreen.bmp' ]"
[ -s "$OUT/fullscreen.bmp" ] && convert "$OUT/fullscreen.bmp" "$OUT/fullscreen.png"
echo "row-to-row change: $( [ -s "$OUT/fullscreen.bmp" ] && rowstep fullscreen)"
check "the picture has scanlines (the video look, 120 lines)" "[ -s '$OUT/fullscreen.bmp' ] && awk 'BEGIN { exit !($(rowstep fullscreen) > 4) }'"
check "a listed app in a window is left alone" "! grep -q 'Screen copy started' '$OUT/windowed.log' && [ ! -e '$OUT/windowed.bmp' ]"
check "an app that isn't listed is left alone" "! grep -q 'Screen copy started' '$OUT/unlisted.log' && [ ! -e '$OUT/unlisted.bmp' ]"
exit $fail
