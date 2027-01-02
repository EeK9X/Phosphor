#!/usr/bin/env bash
# 0.50: dragging a slider on the default settings writes only the changed value and draws only what changed. While the
# mouse button is still down, phosphor.ini has the new value (running games read it there) and the window looks the
# same as after drawing all of it again. Letting go saves, and so does Windows shutting down in the middle of a drag;
# the settings copy shows it, because it is written on a save only. On a 4K screen at 300%.
# Screenshots go to the output folder (default build/test/slider-drag).
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/slider-drag}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" "$OUT/copy" /run/user/0 2>/dev/null
export WINEDEBUG=-all XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
cp dist/Phosphor-$VERSION/* "$OUT/app/"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
fail=0
check() {   # waits up to 10 s: a slow machine may still be writing the file it looks at
    for _ in $(seq 20); do eval "$2" && echo "PASS $1" && return; sleep 0.5; done
    echo "FAIL $1"; fail=1
}
Xvfb :89 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:89 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
drive() { DISPLAY=:89 timeout 30 wine "$OUT/uidrive.exe" "$@" >/dev/null 2>&1; sleep 1.5; }
APP=$OUT/app/Data/phosphor.ini COPY="$OUT/copy/Phosphor Settings/phosphor.ini"
value() { tr -d '\r' < "$1" | sed -n 's/^scanline_strength *= *//p' | head -1; }
shot() { DISPLAY=:89 import -window root "$OUT/$1.png" 2>/dev/null; }
same() { [ "$(compare -metric AE "$OUT/$1.png" "$OUT/$2.png" null: 2>&1 | cut -d' ' -f1)" = 0 ]; }
printf 'mode=portable\r\nbackup=Z:%s\r\n' "$(tr / '\\' <<< "$OUT/copy")" > "$OUT/app/Data/install.ini"
printf '; my note\r\n[default]\r\n' > "$APP"
(cd "$OUT/app" && DISPLAY=:89 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10
drive - press TAB_FILTER                       # CRT filter tab
shot 1-start
drive - slide SCAN 20% 60%              # Scanlines, button still down
dragged=$(value "$APP") copied=$(value "$COPY")
shot 2-dragged
drive - repaint
shot 3-drawn-again
drive - release
check "the slider moved" "[ -n '$dragged' ] && ! same 1-start 2-dragged"
check "while dragging, the settings file has the value" "[ -n '$dragged' ]"
check "while dragging, the settings copy waits" "[ '$copied' != '$dragged' ]"
check "while dragging, the window shows everything a full drawing does" "same 2-dragged 3-drawn-again"
check "letting go saves it, in the copy too" "[ \"\$(value '$APP')\" = '$dragged' ] && [ \"\$(value '$COPY')\" = '$dragged' ]"
check "the rest of the file stays" "grep -q '^; my note' '$APP'"
drive - slide SCAN 60% 30%
stopped=$(value "$APP")
drive - endsession
check "Windows shutting down in the middle of a drag saves it" "[ '$stopped' != '$dragged' ] && [ \"\$(value '$COPY')\" = '$stopped' ]"
DISPLAY=:89 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
