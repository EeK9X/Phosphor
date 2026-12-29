#!/usr/bin/env bash
# Truer CRT under Wine, in two parts.
#  Filter (with [app] test.filter_without_app, so it runs without the app): the Direct3D 11 stand-in game (1280 x 720, color
#  bars on top, a white box below). Checks: "Vertical game" turns the scanlines to run top to bottom (no mask, so only
#  the lines show); the black level lifts the dark background; limited-range video makes the bars' white no brighter
#  and the dark background darker (16..235 stretched to full range).
#  App: on a 4K screen at 300%, the new rows (Screen: Vertical game, Signal: Video levels, Tube: Black level) start
#  off and write their settings when used. 0.23: Phosphors > Japanese TVs moves White point to 9300 K and back.
# Screenshots go to the output folder (default build/test/truer-crt).
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/truer-crt}")
BIN=$(pwd)/build/win
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/game" "$OUT/app/Data" /run/user/0 2>/dev/null
export WINEDEBUG=-all XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
cp "$BIN/dx11game.exe" "$BIN/phosphor_dx.dll" "$OUT/game/"
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }

# ---- filter
Xvfb :92 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
WINCONFIG="Z:$(echo "$OUT/game/phosphor.ini" | tr '/' '\\')"
shot() {  # $1 name, $2 extra settings lines
    printf '[app]\ntest.filter_without_app = 1\noled_care = 0\n[default]\nsource_lines = 240\nscanline_strength = 1\nblur = 0\nglow = 0\n%b\n' "$2" > "$OUT/game/phosphor.ini"
    (cd "$OUT/game" && DISPLAY=:92 PHOSPHOR_CONFIG="$WINCONFIG" timeout 60 wine dx11game.exe --frames 100000 --hold-at 5 \
        --load phosphor_dx.dll --load-at 2 --status-out "$1.txt" >/dev/null 2>&1 &)
    # Wait for the game to load the filter (a cold Wine start on CI can take longer than a fixed wait), then let the
    # held frame settle.
    for _ in $(seq 1 45); do grep -q 'at frame 2: ok' "$OUT/game/$1.txt" 2>/dev/null && break; sleep 1; done
    sleep 6
    import -display :92 -window root "$OUT/$1.png" 2>/dev/null
    pkill -f dx11game.exe; sleep 2
}
# Mean brightness and spread (0..1) of a w x h box at x, y.
mean() { convert "$OUT/$1.png" -crop "$4x$5+$2+$3" +repage -colorspace gray -format "%[fx:mean]" info: 2>/dev/null || echo 0; }
spread() { convert "$OUT/$1.png" -crop "$4x$5+$2+$3" +repage -colorspace gray -format "%[fx:standard_deviation]" info: 2>/dev/null || echo 0; }
gt() { awk "BEGIN{exit !($1 > $2)}"; }

shot lines 'mask_type = 0'
shot vertical 'mask_type = 0\nvertical_game = 1'
shot black 'mask_type = 0\nblack_level = 0.1'
shot limited 'mask_type = 0\nvideo_levels = 1'
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null

# In the white box (x 160..250, y 440..540): along a row, normal lines are flat and vertical lines alternate; along a
# column it is the other way round.
check "normal: scanlines run across (a column varies, a row does not)" \
    "gt $(spread lines 200 440 1 100) $(spread lines 160 490 90 1)"
check "vertical game: scanlines run top to bottom (a row varies, a column does not)" \
    "gt $(spread vertical 160 490 90 1) $(spread vertical 200 440 1 100)"
check "black level lifts the dark background" "gt $(mean black 600 600 200 60) $(mean lines 600 600 200 60)"
check "limited range: the dark background gets darker" "gt $(mean lines 600 600 200 60) $(mean limited 600 600 200 60)"
for n in lines vertical black limited; do check "$n: the filter loaded" "grep -q 'load phosphor_dx.dll at frame 2: ok' '$OUT/game/$n.txt'"; done

# ---- app
cp dist/Phosphor-$VERSION/* "$OUT/app/"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
Xvfb :91 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:91 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
drive() { DISPLAY=:91 timeout 30 wine "$OUT/uidrive.exe" "$@" >/dev/null 2>&1; sleep 1.5; }
ini() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[default]"{d=1;next} /^\[/{d=0} d&&$1==k{sub(/ *;.*/, "", $2); print $2}'; }
appshot() { DISPLAY=:91 import -window root -crop 2200x1700+840+212 "$OUT/$1.png" 2>/dev/null; }
(cd "$OUT/app" && DISPLAY=:91 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10
drive - click 450 66                       # CRT filter tab
check "app: the new settings start off" \
    "[ \"$(ini vertical_game)\" != 1 ] && [ \"$(ini video_levels)\" != 1 ] && awk 'BEGIN{exit !(\"$(ini black_level)\"+0 == 0)}'"
drive - click 1166 408                     # Screen page
drive - click 1275 1330                    # Vertical game: on (sixth row since 0.35)
appshot app-1-screen
check "app: Vertical game switches on" "[ \"$(ini vertical_game)\" = 1 ]"
drive - click 1360 408                     # Signal page
drive - click 1854 1180                    # Video levels: Limited
appshot app-2-signal
check "app: Video levels Limited is saved" "[ \"$(ini video_levels)\" = 1 ]"
drive - click 1748 408                     # Tube page
drive - click 1800 1030                    # Black level (fourth row: Curve shape is hidden on a flat screen), near the right end
appshot app-3-tube
check "app: Black level is saved (5..10 %)" "awk 'BEGIN{v=\"$(ini black_level)\"+0; exit !(v >= 0.05 && v <= 0.1)}'"
check "app: a CRT model is still selected (these rows are not look settings)" "[ \"$(ini crt_model)\" = 1 ]"
# 0.23: Phosphors > Japanese TVs (NTSC-J) is saved as 3 and moves White point to 9300 K; US TVs brings back 6500 K.
drive - click 1553 408                     # Color page
drive - click 1667 1029                    # Phosphors list
DISPLAY=:91 timeout 30 wine "$OUT/uidrive.exe" - pick 2 >/dev/null 2>&1; sleep 1.5   # Japanese TVs (third)
appshot app-4-color-ntscj
check "app: Japanese TVs are saved (phosphors = 3)" "[ \"$(ini phosphors)\" = 3 ]"
check "app: Japanese TVs move White point to 9300 K" "[ \"$(ini color_temperature)\" = 9300 ]"
drive - click 1667 1029
DISPLAY=:91 timeout 30 wine "$OUT/uidrive.exe" - pick 1 >/dev/null 2>&1; sleep 1.5   # US TVs
check "app: US TVs are saved (phosphors = 1) and White point goes back to where it was (6500 K)" \
    "[ \"$(ini phosphors)\" = 1 ] && [ \"$(ini color_temperature)\" = 6500 ]"
DISPLAY=:91 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
