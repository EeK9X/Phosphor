#!/usr/bin/env bash
# Dither blending (0.53) under Wine.
#  Filter: the stand-in games draw tests/dither_picture.h (256 dots by 240 or 224) in Direct3D 9, 10, 11, 12 and OpenGL. With the
#  exact resolution, dither blending makes the checkerboard, the columns and the narrow strip flat with the light they had,
#  also while the picture scrolls, and leaves the letters as they were. Off, or on in a picture without dithering, nothing
#  changes.
#  App: at 300%, the Signal page has the switch, off by default; it is saved, the CRT model stays, and the Resolution list
#  has the SNES's exact size. Screenshots go to the output folder (default build/test/dither).
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers, libgl1-mesa-dri. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/dither}")
BIN=$(pwd)/build/win
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/game" "$OUT/app/Data" /run/user/0 2>/dev/null
export WINEDEBUG=-all XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
cp "$BIN"/{dx9game,dx11game,dx12game,glgame}.exe "$BIN/phosphor_dx.dll" "$OUT/game/"
cp dist/Phosphor-$VERSION/* "$OUT/app/"
printf '[app]\r\n[default]\r\ncrt_model=1\r\n' > "$OUT/app/Data/phosphor.ini"
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }

# ---- filter
Xvfb :92 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
WINCONFIG="Z:$(echo "$OUT/game/phosphor.ini" | tr '/' '\\')"
LINES_NOW=240   # 240: three pixels a line; 224: three or four
shot() {  # $1 name, $2 dither_blend, $3 frame to stop at, $4 exe, $5.. game arguments
    printf '[app]\ntest.filter_without_app = 1\noled_care = 0\n[default]\nsource_lines = %s\nsource_width = 256\nmask_type = 0\nscanline_strength = 0\nblur = 0\nglow = 0\nringing = 0\nbrightness = 1\ncable = 0\ngame_type = 1\ndither_blend = %s\n' $LINES_NOW "$2" > "$OUT/game/phosphor.ini"
    (cd "$OUT/game" && DISPLAY=:92 PHOSPHOR_CONFIG="$WINCONFIG" timeout 60 wine "$4" --frames 100000 --hold-at "$3" \
        --load phosphor_dx.dll --load-at 2 --status-out "$1.txt" "${@:5}" >/dev/null 2>&1 &)
    for _ in $(seq 1 45); do grep -q 'at frame 2: ok' "$OUT/game/$1.txt" 2>/dev/null && break; sleep 1; done
    sleep 4
    import -display :92 -window root "$OUT/$1.png" 2>/dev/null
    pkill -f "$4"; sleep 1.5
}
# Mean and spread of the light in a part of the picture: $1 shot, $2 x, $3 y, $4 width, $5 height, all in dots.
part() {
    convert "$OUT/$1.png" -crop "$(($4 * 5))x$(($5 * 720 / LINES_NOW))+$(($2 * 5))+$(($3 * 720 / LINES_NOW))" +repage -colorspace RGB \
        -separate -evaluate-sequence mean -format '%[fx:mean] %[fx:standard_deviation]' info:
}
is() { awk "BEGIN{exit !($1)}"; }
same() { [ "$(compare -metric AE -crop "$3" "$OUT/$1.png" "$OUT/$2.png" null: 2>&1)" = 0 ]; }

try() {  # $1 name, $2 frame, $3 exe, $4.. arguments
    local name=$1 frame=$2 what x y w h light before after pattern
    shot "$name-off" 0 "$frame" "${@:3}" --dither $LINES_NOW
    shot "$name-on" 1 "$frame" "${@:3}" --dither $LINES_NOW
    # light: half of each color's, from the values in dither_picture.h
    while read -r what x y w h light; do
        read -r _ before <<< "$(part "$name-off" $((x + frame)) $y $w $h)"
        read -r after pattern <<< "$(part "$name-on" $((x + frame)) $y $w $h)"
        echo "$name, $what: pattern $before -> $pattern, light $after of $light"
        check "$name: the $what blends" "is '$before > 0.05 && $pattern < $before * 0.05'"
        check "$name: the $what has the light of its two colors" "is '$after > $light * 0.95 && $after < $light * 1.05'"
    done <<< "checkerboard 23 23 34 34 0.1225
columns 103 23 34 64 0.538
strip 161 24 1 32 0.1225"
    check "$name: the letters stay exactly as they were" "same $name-off $name-on 1000x36+$(((18 + frame) * 5))+$((118 * 720 / LINES_NOW))"
}
try d3d11 5 dx11game.exe
try d3d11-scrolled 12 dx11game.exe
try d3d10 5 dx11game.exe --api d3d10
try d3d12 5 dx12game.exe
shot opengl-first 1 1 glgame.exe; sleep 5   # Mesa takes some seconds for the first compile, then keeps it
try opengl 4 glgame.exe
LINES_NOW=224
try d3d11-uneven 5 dx11game.exe
shot bars-off 0 5 dx11game.exe; shot bars-on 1 5 dx11game.exe
check "a picture without dithering stays exactly as it was" "same bars-off bars-on 1280x720+0+0 && [ \"\$(part bars-on 0 10 250 90 | cut -c1-2)\" = 0. ]"
# Wine draws Direct3D 9 with OpenGL on a thread of its own; keep Phosphor's OpenGL pass out of it.
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d gl /f >/dev/null 2>&1
export PHOSPHOR_TEST_NO_GL=1
shot d3d9-first 1 5 dx9game.exe
try d3d9-uneven 5 dx9game.exe
LINES_NOW=240
try d3d9 5 dx9game.exe
PHOSPHOR_TEST_D3D9_SRGB=0 try d3d9-srgb-in-shader 12 dx9game.exe
unset PHOSPHOR_TEST_NO_GL
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null

# ---- app (300%)
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
Xvfb :93 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:93 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
drive() { DISPLAY=:93 timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; }
click() { drive - click "$1" "$2" >/dev/null; sleep "${3:-1.5}"; }
ini() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[default]"{d=1;next} /^\[/{d=0} d&&$1==k{sub(/ *;.*/, "", $2); print $2}'; }
shot300() { DISPLAY=:93 import -window root "$OUT/$1.png" 2>/dev/null; }
(cd "$OUT/app" && DISPLAY=:93 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10
click 450 66                                  # CRT filter tab
click 1668 579 0.7                            # Resolution
shot300 app-1-resolution
drive - pick 5 >/dev/null; sleep 1.5          # SNES 256 x 224 (the Stable build's sixth choice)
check "app: the SNES's exact resolution is saved" "[ \"\$(ini source_lines)x\$(ini source_width)\" = 224x256 ]"
click 1360 408                                # Signal page
check "app: Dither blending starts off" "[ \"\$(ini dither_blend)\" != 1 ]"
shot300 app-2-signal-off
click 1275 1180                               # the fifth row's switch
shot300 app-3-signal-on
check "app: Dither blending is saved" "[ \"\$(ini dither_blend)\" = 1 ]"
check "app: the CRT model stays (not a look setting)" "[ \"\$(ini crt_model)\" = 1 ]"
DISPLAY=:93 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
