#!/usr/bin/env bash
# PC monitor model and the Resolution list (0.23) under Wine on a 4K screen at 300% (288 DPI).
# Checks: picking PC monitor (sixth of seven rows) moves a game on a TV line count to VGA 320 x 200 (400 lines of 320
# pixels) as pixel art; Undo brings the TV line count back; a TV model moves a game on a PC mode back to 240p; the Resolution list
# opens and its PC modes write their lines and width (EGA, 640 x 400, 640 x 200), and a TV count clears the width;
# leaving PC monitor gives Game type back, except right after a restart, when it stays;
# the Resolution row is not a look setting (the model stays PC monitor). Screenshots go to the output folder (default
# build/test/pc-monitor), including the open list.
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/pc-monitor}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" /run/user/0 2>/dev/null
export WINEDEBUG=-all XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
fail=0
check() {   # waits up to 10 s: a slow machine may still be writing the file it looks at
    for _ in $(seq 20); do eval "$2" && echo "PASS $1" && return; sleep 0.5; done
    echo "FAIL $1"; fail=1
}

cp dist/Phosphor-$VERSION/* "$OUT/app/"
printf '[app]\r\n[default]\r\ncrt_model=1\r\nsource_lines=240\r\n' > "$OUT/app/Data/phosphor.ini"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
Xvfb :93 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:93 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
drive() { DISPLAY=:93 timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; }
press() { drive - press "$@" >/dev/null; sleep 1.5; }   # a control by its name in src/app/widgets.h
ini() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[default]"{d=1;next} /^\[/{d=0} d&&$1==k{sub(/ *;.*/, "", $2); print $2}'; }
shot() { DISPLAY=:93 import -window root "$OUT/$1.png" 2>/dev/null; }
(cd "$OUT/app" && DISPLAY=:93 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10
press TAB_FILTER                                  # CRT filter tab
shot 1-models
# Rows are 24 DIP from y 148 (72 px at 300%); PC monitor is the sixth, Custom the seventh after a 10 DIP gap.
press MODEL+6                                 # PC monitor
shot 2-pc-picked
check "picking PC monitor selects it" "[ \"\$(ini crt_model)\" = 6 ]"
check "a game on 240p moves to VGA 320 x 200 (400 lines, 320 wide)" "[ \"\$(ini source_lines)\" = 400 ] && [ \"\$(ini source_width)\" = 320 ]"
check "and Game type becomes Pixel art (most DOS games)" "[ \"\$(ini decimate_x)\" = 1 ]"
check "the model's 9300 K white is set" "[ \"\$(ini color_temperature)\" = 9300 ]"
# Undo: the link at the right of the name line (y 343..369 DIP, x 200..248 DIP)
press UNDO
check "Undo brings Game type back to 3D" "[ \"\$(ini decimate_x)\" = 0 ]"
check "Undo brings back the model and 240p" "[ \"\$(ini crt_model)\" = 1 ] && [ \"\$(ini source_lines)\" = 240 ] && [ \"\$(ini source_width)\" = 0 ]"
press MODEL+6                                 # PC monitor again
press LINES
shot 3-resolution-open
drive - pick 9 >/dev/null; sleep 1.5           # EGA 640 x 350 (TV counts 0-4, consoles 5-7, VGA 8, EGA 9)
check "EGA 640 x 350 writes 350 lines, 640 wide" "[ \"\$(ini source_lines)\" = 350 ] && [ \"\$(ini source_width)\" = 640 ]"
press LINES
drive - pick 10 >/dev/null; sleep 1.5          # 640 x 400 (PC-98)
check "640 x 400 writes 400 lines, 640 wide" "[ \"\$(ini source_lines)\" = 400 ] && [ \"\$(ini source_width)\" = 640 ]"
press LINES
drive - pick 11 >/dev/null; sleep 1.5          # 640 x 200 (PC-88)
check "640 x 200 writes 200 lines, 640 wide" "[ \"\$(ini source_lines)\" = 200 ] && [ \"\$(ini source_width)\" = 640 ]"
shot 4-pc88
check "Resolution is not a look setting: the model stays PC monitor" "[ \"\$(ini crt_model)\" = 6 ]"
press MODEL+3                                 # Trinitron TV while on 640 x 200
check "a TV model moves a game on a PC mode back to 240p" "[ \"\$(ini crt_model)\" = 3 ] && [ \"\$(ini source_lines)\" = 240 ] && [ \"\$(ini source_width)\" = 0 ]"
# 0.30 left the game on Pixel art after the PC monitor (EeK's testing).
check "and gives Game type back: 3D, as before PC monitor" "[ \"\$(ini decimate_x)\" = 0 ]"
press MODEL+6                                 # PC monitor: back to VGA
press LINES
drive - pick 3 >/dev/null; sleep 1.5           # 480p
check "a TV count clears the width" "[ \"\$(ini source_lines)\" = 480 ] && [ \"\$(ini source_width)\" = 0 ]"
# Custom (0.52), the list's last item: a wrong number is refused, a good one saved for the game picked.
press LINES
drive - pick 12 >/dev/null
drive Phosphor expect "Custom resolution" 0 > "$OUT/custom.txt"
drive Phosphor field 0 900 >/dev/null
drive Phosphor button 442 >/dev/null; sleep 1
drive Phosphor expect "within the limits" 0 > "$OUT/custom-refused.txt"
shot 5-custom
# The window behind a dialog is dimmed (30% black over the page's 30, 33, 39), and bright again after it.
read -r ox oy < <(drive - origin | tr -dc '0-9 \n')
page() { DISPLAY=:93 import -window root -crop "1x1+$((ox + 12))+$((oy + 900))" -depth 8 txt:- 2>/dev/null | grep -o '#[0-9A-F]\{6\}' | head -1; }
check "the window behind a dialog is dimmed" "[ '$(page)' = '#15171B' ]"
check "Custom: 900 lines are refused and nothing is saved" "grep -q 'within the limits' '$OUT/custom-refused.txt' && [ \"\$(ini source_lines)\" = 480 ]"
drive Phosphor field 0 448 >/dev/null
drive Phosphor field 1 512 >/dev/null
drive Phosphor button 442 >/dev/null
for _ in $(seq 40); do [ "$(ini source_lines)" = 448 ] && break; sleep 0.25; done   # Wine takes 2 s to close a dialog with text boxes
check "Custom: 512 x 448 is saved" "[ \"\$(ini source_lines)\" = 448 ] && [ \"\$(ini source_width)\" = 512 ]"
sleep 1
check "and bright again when it closes" "[ '$(page)' = '#1E2127' ]"
press LINES
shot 6-custom-set
drive - pick last >/dev/null
drive Phosphor expect "Custom resolution" 442 >/dev/null; sleep 2
check "opening Custom again starts from the saved size" "[ \"\$(ini source_lines)\" = 448 ] && [ \"\$(ini source_width)\" = 512 ]"
# After a restart Phosphor doesn't know the Game type from before: Pixel art stays (0.31 review: it went to 3D).
DISPLAY=:93 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
printf '[app]\r\n[default]\r\ncrt_model=6\r\nsource_lines=400\r\nsource_width=320\r\ndecimate_x=1\r\nline_average=0\r\n' > "$OUT/app/Data/phosphor.ini"
(cd "$OUT/app" && DISPLAY=:93 wine Phosphor.exe >/dev/null 2>&1 &)
drive - size >/dev/null                       # waits for the window
press TAB_FILTER
press MODEL+3                                 # Trinitron TV
check "a TV model right after a restart: 240p, and Game type stays as it was" \
    "[ \"\$(ini crt_model)\" = 3 ] && [ \"\$(ini source_lines)\" = 240 ] && [ \"\$(ini decimate_x)\" = 1 ]"
DISPLAY=:93 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
