#!/usr/bin/env bash
# HDR output (0.25 and 0.27) under Wine, with the Direct3D 11 stand-in game on a flip-model swap
# chain and the Direct3D 12 one.
# Wine has no HDR displays, so PHOSPHOR_TEST_HDR_DISPLAY=1 stands in for Windows HDR being on (Windows never sets it).
# Checks: with "HDR output" on, the game's next resize makes the swap chain HDR and the game keeps drawing into its
# stand-in without errors (filter on, and filter off with the pass-through); with Windows HDR off or HDR
# output off, nothing changes; the app shows the switch on the Picture page (0.31) and saves it.
# Screenshots go to the output folder (default build/test/hdr-output).
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/hdr-output}")
BIN=$(pwd)/build/win
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/game" "$OUT/app/Data" /run/user/0 2>/dev/null
export WINEDEBUG=-all XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
cp "$BIN/dx11game.exe" "$BIN/dx12game.exe" "$BIN/phosphor_dx.dll" "$OUT/game/"
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
gt() { awk "BEGIN{exit !($1 > $2)}"; }
mean() { convert "$OUT/$1.png" -crop "$4x$5+$2+$3" +repage -colorspace gray -format "%[fx:mean]" info: 2>/dev/null || echo 0; }

Xvfb :93 -screen 0 1280x800x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
# $1 name, $2 HDR display (1 or 0), $3 extra settings lines, $4 game (dx11game
# with a flip-model swap chain, or dx12game). The game resizes at frame 240 (as Alt+Enter would; late enough that Phosphor has hooked in, also on a slow CI machine), holds its
# picture, and is stopped after the screenshot.
shot() {
    local dir="$OUT/game" hdr="" game=${4:-dx11game} flip=""
    [ "$game" = dx11game ] && flip="--flip"
    [ "$2" = 1 ] && hdr="PHOSPHOR_TEST_HDR_DISPLAY=1"
    rm -f "$dir/phosphor.log"
    printf '[app]\ntest.filter_without_app = 1\noled_care = 0\n[default]\nsource_lines = 240\nmask_type = 1\n%b\n' "$3" > "$dir/phosphor.ini"
    local cfg="Z:$(echo "$dir/phosphor.ini" | tr '/' '\\')"
    (cd "$dir" && env DISPLAY=:93 PHOSPHOR_CONFIG="$cfg" $hdr timeout 60 wine $game.exe $flip --frames 100000 \
        --hold-at 5 --resize-at 240 --load phosphor_dx.dll --load-at 2 --status-out "$1.txt" >/dev/null 2>&1 &)
    for _ in $(seq 1 45); do grep -q '^resize' "$dir/$1.txt" 2>/dev/null && break; sleep 1; done
    sleep 6
    import -display :93 -window root "$OUT/$1.png" 2>/dev/null
    pkill -f $game.exe; sleep 2
    cp "$dir/phosphor.log" "$OUT/$1.log" 2>/dev/null || touch "$OUT/$1.log"
    cp "$dir/$1.txt" "$OUT/$1.txt" 2>/dev/null || touch "$OUT/$1.txt"
}

shot hdr-filter 1 'hdr_output = 1'
shot hdr-passthrough 1 'hdr_output = 1\nenabled_at_start = 0'
shot sdr-display 0 'hdr_output = 1'
shot switch-off 1 'hdr_output = 0'
# A minimized game is never asked to resize (0.31 review: it was told to become 0 x 0).
printf '[app]\ntest.filter_without_app = 1\noled_care = 0\n[default]\nsource_lines = 240\nhdr_output = 1\n' > "$OUT/game/phosphor.ini"
rm -f "$OUT/game/phosphor.log"
(cd "$OUT/game" && DISPLAY=:93 PHOSPHOR_TEST_HDR_DISPLAY=1 PHOSPHOR_CONFIG="Z:$(echo "$OUT/game/phosphor.ini" | tr '/' '\\')" timeout 180 \
    wine dx11game.exe --flip --frames 300 --minimize-at 1 --load phosphor_dx.dll --load-at 5 --status-out minimized.txt >/dev/null 2>&1)
cp "$OUT/game/phosphor.log" "$OUT/minimized.log" 2>/dev/null || touch "$OUT/minimized.log"
# 0.27: Direct3D 12
shot d12-filter 1 'hdr_output = 1' dx12game
shot d12-passthrough 1 'hdr_output = 1\nenabled_at_start = 0' dx12game
shot d12-sdr-display 0 'hdr_output = 1' dx12game
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null

for n in hdr-filter hdr-passthrough sdr-display switch-off d12-filter d12-passthrough d12-sdr-display; do
    check "$n: the module loaded and the game resized without errors" \
        "grep -q 'at frame 2: ok' '$OUT/$n.txt' && grep -q 'resize.*hr=0x00000000' '$OUT/$n.txt' && ! grep -q '^FAIL' '$OUT/$n.txt'"
done
check "HDR display + switch on: the swap chain turns HDR at the resize" "grep -q 'HDR output on' '$OUT/hdr-filter.log'"
check "HDR output, filter on: the picture is shown (not black)" "gt $(mean hdr-filter 100 100 800 500) 0.05"
check "HDR output, filter off: the swap chain turns HDR and the pass-through shows the picture" \
    "grep -q 'HDR output on' '$OUT/hdr-passthrough.log' && gt $(mean hdr-passthrough 100 100 800 500) 0.05"
check "a game that ignores the resize is asked (HDR waiting)" "grep -q 'asked the game to resize' '$OUT/hdr-filter.log'"
check "a minimized game is never asked to resize" \
    "grep -q 'minimized: 1' '$OUT/game/minimized.txt' && grep -q '^status: .* api 3' '$OUT/game/minimized.txt' && ! grep -q 'asked the game to resize' '$OUT/minimized.log'"
check "Windows HDR off: stays SDR and says so" \
    "grep -q 'Windows HDR is off' '$OUT/sdr-display.log' && ! grep -q 'HDR output on' '$OUT/sdr-display.log'"
check "Direct3D 12, HDR display + switch on: the swap chain turns HDR, filtered picture shown" \
    "grep -q 'HDR output on' '$OUT/d12-filter.log' && grep -q 'HDR output)' '$OUT/d12-filter.log' && gt $(mean d12-filter 100 100 800 500) 0.05"
check "Direct3D 12, filter off: the pass-through shows the picture" \
    "grep -q 'HDR output on' '$OUT/d12-passthrough.log' && gt $(mean d12-passthrough 100 100 800 500) 0.05"
check "Direct3D 12, Windows HDR off: stays SDR and says so" \
    "grep -q 'Windows HDR is off' '$OUT/d12-sdr-display.log' && ! grep -q 'HDR output on' '$OUT/d12-sdr-display.log'"
check "switch off: nothing changes" "! grep -q 'HDR output' '$OUT/switch-off.log'"

# ---- app: the switch on the Picture page
cp dist/Phosphor-$VERSION/* "$OUT/app/"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
Xvfb :94 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:94 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
drive() { DISPLAY=:94 timeout 30 wine "$OUT/uidrive.exe" "$@" >/dev/null 2>&1; sleep 1.5; }
ini() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" 2>/dev/null | awk -F' *= *' -v k="$1" '$0=="[default]"{d=1;next} /^\[/{d=0} d&&$1==k{sub(/ *;.*/, "", $2); print $2}'; }
appshot() { DISPLAY=:94 import -window root -crop 2200x1700+840+212 "$OUT/$1.png" 2>/dev/null; }
(cd "$OUT/app" && DISPLAY=:94 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10
drive - click 450 66                       # CRT filter tab
drive - click 972 408                      # Picture page (0.31: HDR moved there from the Tube page)
appshot app-1-picture-off
check "app: HDR output starts off" "[ \"$(ini hdr_output)\" != 1 ]"
drive - click 1360 1330                    # HDR, the Picture page's sixth row: on
appshot app-2-picture-on
check "app: HDR output switches on and is saved" "[ \"$(ini hdr_output)\" = 1 ]"
drive - click 972 408                      # Picture page again (closes the tooltip over the row)
drive - click 1360 1330                    # and off again
check "app: HDR output switches off" "[ \"$(ini hdr_output)\" != 1 ]"
DISPLAY=:94 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
