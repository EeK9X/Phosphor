#!/usr/bin/env bash
# The shortcut for more lines (0.56) and "Find" beside Resolution (0.54) in every graphics API that runs through phosphor_dx.dll, under Wine: the stand-in games
# draw 217 lines (tests/dither_picture.h), and fakeapp.exe asks how many, as Phosphor.exe does. linux_test.sh does the
# same in Vulkan; tests/windows/dither_test.ps1 does it in every API on Windows.
# Needs: wine, xvfb, mesa-vulkan-drivers, libgl1-mesa-dri. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/find}")
BIN=$(pwd)/build/win
rm -rf "$OUT"
mkdir -p "$OUT"
export WINEDEBUG=-all PHOSPHOR_TEST_NO_AUTO_CHECK=1 DISPLAY=:91
cp "$BIN"/{dither_check,dx9game,dx11game,dx12game,glgame}.exe "$BIN/phosphor_dx.dll" "$OUT/"
x86_64-w64-mingw32-g++-posix -O2 -std=c++17 -municode tests/fakeapp.cpp -o "$OUT/fakeapp.exe" -static -luser32 || exit 1
printf '[app]\ntest.filter_without_app = 1\noled_care = 0\n[default]\nsource_lines = 240\n' > "$OUT/phosphor.ini"
PHOSPHOR_CONFIG="Z:$(echo "$OUT/phosphor.ini" | tr '/' '\\')"
export PHOSPHOR_CONFIG
renderer() { wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d "$1" /f >/dev/null 2>&1; }
Xvfb :91 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
sleep 2
wineserver -p   # stays between the games, so none starts while it is closing
fail=0
find_lines() {  # $1 name, $2 expected answer, $3 exe, $4.. arguments
    (cd "$OUT" && timeout 90 wine "$3" --frames 1000000 --load phosphor_dx.dll --load-at 2 "${@:4}" >/dev/null 2>&1 &)
    local got; got=$(cd "$OUT" && timeout 80 wine fakeapp.exe 70 --find 6 "$3" 2>/dev/null | tr -d '\r' | grep found)
    wine taskkill /f /im "$3" >/dev/null 2>&1; sleep 1
    if [ "$got" = "found $2" ]; then echo "PASS $1: $got"; else echo "FAIL $1: \"$got\" instead of \"$2\""; fail=1; fi
}
# The game with the focus gets Ctrl+=, tells the app, takes the 241 lines it sends, and shows that number for two seconds.
shown() {   # the number in the game's picture (dither_check.exe reads a picture as it saves them: 54 bytes, then the pixels)
    import -window root "$OUT/$1.png" 2>/dev/null
    { head -c 54 /dev/zero; convert "$OUT/$1.png" -depth 8 bgra:-; } > "$OUT/$1.bmp"
    (cd "$OUT" && wine dither_check.exe number "$1.bmp" 2>/dev/null | tr -d '\r')
}
more_lines() {  # $1 name, $2 exe, $3.. arguments
    (cd "$OUT" && timeout 90 wine "$2" --frames 1000000 --load phosphor_dx.dll --load-at 2 "${@:3}" >/dev/null 2>&1 &)
    local got now later; got=$(cd "$OUT" && timeout 80 wine fakeapp.exe 70 --lines 6 "$2" 2>/dev/null | tr -d '\r' | grep lines)
    now=$(shown "lines-${1// /-}"); sleep 3; later=$(shown "lines-after-${1// /-}")
    wine taskkill /f /im "$2" >/dev/null 2>&1; sleep 1
    if [ "$got, $now, $later" = "lines=241 steps=1, 241, none" ]; then echo "PASS $1: one line more, with the number in the game"
    else echo "FAIL $1: one line more: \"$got\", shown \"$now\", two seconds later \"$later\""; fail=1; fi
}
right='lines=217 width=256 finer=0 bars=0'
renderer vulkan
find_lines "Direct3D 11" "$right" dx11game.exe --dither 217
PHOSPHOR_TEST_D3D10_FIRST=1 find_lines "Direct3D 10" "$right" dx11game.exe --dither 217 --api d3d10
find_lines "Direct3D 12" "$right" dx12game.exe --dither 217
find_lines "OpenGL" "$right" glgame.exe --dither 217
more_lines "Direct3D 11" dx11game.exe
PHOSPHOR_TEST_D3D10_FIRST=1 more_lines "Direct3D 10" dx11game.exe --api d3d10
more_lines "Direct3D 12" dx12game.exe
more_lines "OpenGL" glgame.exe
find_lines "Direct3D 12 with 10-bit color" "$right" dx12game.exe --dither 217 --format rgb10
find_lines "a picture as sharp as the screen has no such lines" "lines=0 width=0 finer=0 bars=0" dx11game.exe
renderer gl
PHOSPHOR_TEST_NO_GL=1 find_lines "Direct3D 9" "$right" dx9game.exe --dither 217
PHOSPHOR_TEST_NO_GL=1 more_lines "Direct3D 9" dx9game.exe
renderer vulkan
wineserver -k
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
grep -h 'Resolution:' "$OUT/phosphor.log" | sed 's/^.*\[/[/'
exit $fail
