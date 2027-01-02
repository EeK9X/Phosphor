#!/usr/bin/env bash
# Resolution: Auto (0.57, Experimental) under Wine. Stand-in games go from 217 to 240 lines while they run
# (tests/dither_picture.h), in every graphics API: Auto, set to 200 lines, goes to 217 and then to 240, and nowhere else. The
# Stable build stays at 200. In the app: Auto is first in the list, what it finds is shown but never saved, and Ctrl+=
# goes on from the lines it found. tests/windows/dither_test.ps1 runs the games on Windows.
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers, libgl1-mesa-dri. Build first: ./build.sh windows && ./build.sh experimental
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/auto-lines}")
BIN=$(pwd)/build/win
DIST=dist/Phosphor-$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)-experimental
APP="$OUT/app"
rm -rf "$OUT"
mkdir -p "$OUT"/{64,32,stable,game} "$APP"/{Data,Profiles} /run/user/0 2>/dev/null
export WINEDEBUG=-all XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0} PHOSPHOR_TEST_NO_AUTO_CHECK=1 DISPLAY=:88
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
cp "$BIN"/{dx9game,dx11game,dx12game,glgame,vkgame}.exe "$BIN"/exp/phosphor_{dx,layer}.dll "$OUT/64/"
cp "$BIN"/x86/{dx9game,dx11game,vkgame}.exe "$OUT/32/"
cp "$BIN/exp/x86/phosphor_dx32.dll" "$OUT/32/phosphor_dx.dll"
cp "$BIN/exp/x86/phosphor_layer32.dll" "$OUT/32/phosphor_layer.dll"
cp "$BIN/dx11game.exe" "$BIN/phosphor_dx.dll" "$OUT/stable/"
renderer() { wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d "$1" /f >/dev/null 2>&1; }

Xvfb :88 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
wineserver -p   # stays between the games, so none starts while it is closing
went() { [ -f "$1/phosphor.log" ] && sed -n "s/.*Resolution: Auto, \([0-9]*\) lines.*/\1/p" "$1/phosphor.log" | paste -sd" "; }
follow() {  # $1 name, $2 folder, $3 the lines expected in turn, $4 exe, $5.. arguments
    local dir="$OUT/$2" run
    rm -f "$dir/phosphor.log"
    printf '[app]\ntest.filter_without_app = 1\noled_care = 0\n[default]\nsource_lines = 200\nauto_lines = 1\n' > "$dir/phosphor.ini"
    (cd "$dir" && PHOSPHOR_CONFIG="Z:$(echo "$dir/phosphor.ini" | tr '/' '\\')" timeout 60 \
        wine "$4" --frames 1000000 --dither 217240 --status-out out.txt "${@:5}" >/dev/null 2>&1) &
    run=$!
    for _ in $(seq 100); do [[ "$(went "$dir")" = *240 ]] && break; [ "$2" = stable ] && grep -q ' ready' "$dir/phosphor.log" 2>/dev/null && sleep 10 && break; sleep 0.5; done
    sleep 1
    wine taskkill /f /im "$4" >/dev/null 2>&1; wait $run
    check "$1: from 200 to \"$(went "$dir")\" lines" "grep -q ' ready' '$dir/phosphor.log' && [ '$(went "$dir")' = '$3' ]"
}
dx=(--load phosphor_dx.dll --load-at 2)
renderer vulkan
follow "Direct3D 11" 64 "217 240" dx11game.exe "${dx[@]}"
follow "Direct3D 11, 32-bit" 32 "217 240" dx11game.exe "${dx[@]}"
PHOSPHOR_TEST_D3D10_FIRST=1 follow "Direct3D 10" 64 "217 240" dx11game.exe "${dx[@]}" --api d3d10
follow "Direct3D 12" 64 "217 240" dx12game.exe "${dx[@]}"
follow "OpenGL" 64 "217 240" glgame.exe "${dx[@]}"
follow "Vulkan" 64 "217 240" vkgame.exe --layer phosphor_layer.dll
follow "Vulkan, 32-bit" 32 "217 240" vkgame.exe --layer phosphor_layer.dll
follow "the Stable build" stable "" dx11game.exe "${dx[@]}"
renderer gl
PHOSPHOR_TEST_NO_GL=1 follow "Direct3D 9" 64 "217 240" dx9game.exe "${dx[@]}"
PHOSPHOR_TEST_NO_GL=1 follow "Direct3D 9, 32-bit" 32 "217 240" dx9game.exe "${dx[@]}"
renderer vulkan
wineserver -k; wineserver -w
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null

# ---- the app over a running game, 300 % on a 4K screen
Xvfb :88 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
cp "$DIST"/* "$APP/"
cp "$BIN/dx11game.exe" "$OUT/game/"
drive() { timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; }
click() { drive - click $(($1 * 3)) $(($2 * 3)) >/dev/null; sleep "${3:-1}"; }   # in the layout's units
shot() { import -window root "$OUT/$1.png" 2>/dev/null; }
soon() { for _ in $(seq 40); do eval "$1" && return; sleep 0.5; done; return 1; }
saved() { sed -n "s/^$1=\([0-9]*\).*/\1/p" "$APP/Profiles/dx11game.exe.ini"; }
printf 'mode=portable\r\nbackup=\r\n' > "$APP/Data/install.ini"
printf '[app]\r\noled_care=0\r\n[default]\r\nsource_lines=240\r\n' > "$APP/Data/phosphor.ini"
printf '[profile]\r\nsource_lines=240\r\n' > "$APP/Profiles/dx11game.exe.ini"
printf '1\tZ:%s\tTest game\r\n' "$(tr / '\\' <<< "$OUT/game/dx11game.exe")" > "$APP/Data/games.txt"
(cd "$APP" && wine Phosphor.exe >/dev/null 2>&1 &)
drive - size
(cd "$OUT/game" && wine dx11game.exe --frames 1000000 --dither 217 --load "Z:$(tr / '\\' <<< "$APP/phosphor_dx.dll")" --load-at 2 >/dev/null 2>&1 &)
soon "grep -qs 'swap chain .* ready' '$APP/Data/phosphor.log'" || shot no-game
sleep 3
drive - ctrl 116 >/dev/null; sleep 2            # Ctrl+F5: this game's settings, on the CRT filter tab
click 556 193 0.5; shot 1-list
drive - pick 0 >/dev/null
check "Auto is the list's first choice, and picking it is saved" "soon '[ \"\$(saved auto_lines)\" = 1 ]'"
check "the running game follows at once" "soon '[ \"\$(went \"$APP/Data\")\" = 217 ]'"
sleep 2; shot 2-auto
check "the lines it found are not saved" "[ \"\$(saved source_lines)\" = 240 ]"
drive - focus dx11game >/dev/null; sleep 3
drive - ctrl 187 200 >/dev/null                 # Ctrl+=
check "Ctrl+= goes on from the lines it found, and ends Auto" "soon '[ \"\$(saved source_lines) \$(saved auto_lines)\" = \"218 0\" ]'"
sleep 1; shot 3-own
wine taskkill /f /im Phosphor.exe /im dx11game.exe >/dev/null 2>&1; sleep 1
wineserver -k
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
