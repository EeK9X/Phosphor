#!/usr/bin/env bash
# Tube and bezel (0.14) under Wine, in two parts.
#  Filter (with [app] test.filter_without_app, so it runs without the app): the Direct3D 11 stand-in game (1280 x 720, color bars on top, a white box below) with the default settings,
#  a bezel, a 4:3 picture with the side bars filled, and a cylindrical curve with misconvergence. Checks: with all of it
#  off the picture still fills the frame (nothing new is drawn); with "Fit bezel" a bezel shrinks the picture and draws
#  a dark frame with the picture's reflection on its bevel; the frame stays dark (OLED care); "Fill bars" lights the bars
#  a little. 0.31 (EeK: a big gray area wasted the screen): by default the picture keeps its full size, and the plastic
#  is black (pure black away from the picture), dark gray only when chosen.
#  App: on a 4K screen at 300%, the model card's "Tube and bezel" switch is off on first start, switching it on
#  writes the model's curve, misconvergence and bezel, and switching it off takes them away again.
# Screenshots go to the output folder (default build/test/bezel).
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/bezel}")
BIN=$(pwd)/build/win
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/game" "$OUT/app/Data" /run/user/0 2>/dev/null
export WINEDEBUG=-all XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
cp "$BIN/dx11game.exe" "$BIN/phosphor_dx.dll" "$OUT/game/"
fail=0
check() {   # waits up to 10 s: a slow machine may still be writing the file it looks at
    for _ in $(seq 20); do eval "$2" && echo "PASS $1" && return; sleep 0.5; done
    echo "FAIL $1"; fail=1
}

# ---- filter
Xvfb :97 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
WINCONFIG="Z:$(echo "$OUT/game/phosphor.ini" | tr '/' '\\')"
shot() {  # $1 name, $2 extra settings lines
    printf '[app]\ntest.filter_without_app = 1\n[default]\nsource_lines = 240\nmask_type = 1\nmask_strength = 0.4\n%b\n' "$2" > "$OUT/game/phosphor.ini"
    (cd "$OUT/game" && DISPLAY=:97 PHOSPHOR_CONFIG="$WINCONFIG" timeout 60 wine dx11game.exe --frames 100000 --hold-at 5 \
        --load phosphor_dx.dll --load-at 2 --status-out "$1.txt" >/dev/null 2>&1 &)
    # Wait for the game to load the filter (a cold Wine start on CI can take longer than a fixed wait), then let the
    # held frame settle.
    for _ in $(seq 1 45); do grep -q 'at frame 2: ok' "$OUT/game/$1.txt" 2>/dev/null && break; sleep 1; done
    sleep 6
    import -display :97 -window root "$OUT/$1.png" 2>/dev/null
    pkill -f dx11game.exe; sleep 2
}
# Mean brightness (0..1) of a w x h box at x, y.
mean() { convert "$OUT/$1.png" -crop "$4x$5+$2+$3" +repage -colorspace gray -format "%[fx:mean]" info: 2>/dev/null || echo 0; }
gt() { awk "BEGIN{exit !($1 > $2)}"; }

shot off ""
shot bezel 'bezel = 1\nbezel_fit = 1\nbezel_color = 1'
shot extended 'bezel = 1\npicture_shape = 1\nbezel_extended = 1\nbezel_color = 1'
shot tube 'screen_curve = 0.5\ncurve_type = 1\nconvergence = 1'
shot full 'bezel = 1'
shot black 'bezel = 1\nbezel_fit = 1'
shot corner 'screen_curve = 1.0\nbezel = 3'
shot blackbars 'bezel = 1\npicture_shape = 1\nbezel_extended = 1'
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null

# off: the white bar reaches the top-left corner and the gray bar the top-right one, as before 0.14.
check "all off: the picture still fills the frame" "gt $(mean off 4 4 20 20) 0.6 && gt $(mean off 1250 4 20 20) 0.1"
# bezel: the corners are bezel now (dark), the middle of the top edge shows the bezel above the picture.
check "bezel: the picture shrinks inside a frame" "gt 0.12 $(mean bezel 4 4 20 20)"
check "bezel: the frame stays dark (outer part under 8 %)" "gt 0.08 $(mean bezel 600 4 80 12)"
check "bezel: the bevel reflects the picture (brighter than the frame's outer part)" \
    "gt $(mean bezel 120 30 200 14) $(mean bezel 120 4 200 6)"
# 0.31.1 (EeK's 0.31.0 test): the reflection was blocky, copies of the picture's edges a few pixels apart. Along the
# bevel under the white and yellow bars, blue must fall evenly from one to the other: the steepest pixel takes 4.6 % of the
# whole change now, 7.5 % with the old four copies.
steepest() {
    convert "$OUT/$1.png" -crop 160x20+160+10 +repage -channel B -separate -scale 160x1! -depth 16 txt:- | awk -F'[(,)]' '
        NR > 1 { v[++n] = $5 + 0; if (n == 1 || $5 + 0 > hi) hi = $5 + 0; if (n == 1 || $5 + 0 < lo) lo = $5 + 0 }
        END { for (i = 2; i < n; i++) { f = (v[i] - lo) / (hi - lo); d = (v[i-1] - v[i+1]) / 2 / (hi - lo)
                  if (f > 0.15 && f < 0.85 && d > m) m = d }
              printf "%.4f", (hi - lo > 2000) ? m : 9 }'
}
check "bezel: the reflection is smooth, not blocky (steepest step $(steepest bezel))" "gt 0.06 $(steepest bezel)"
check "bezel: the picture is still drawn in the middle" "gt $(mean bezel 300 150 100 100) 0.5"
# extended: 4:3 in the middle; far left is filled plastic (not pure black), but dark.
check "fill side bars: the bars hold dark plastic, not black" "gt $(mean extended 10 300 60 100) 0.01 && gt 0.1 $(mean extended 10 300 60 100)"
# tube: flat top (cylinder) keeps the top edge's middle lit, and the corners are cut by the curve.
check "cylinder curve: corners curve away" "gt 0.3 $(mean tube 0 0 6 6)"
check "cylinder curve: the middle of the top edge is still picture" "gt $(mean tube 620 2 40 4) 0.2"
# 0.31 defaults: full-size picture (the top edge's middle is picture, as with no bezel), black plastic.
check "bezel default: the picture keeps its full size" "gt $(mean full 300 4 100 12) 0.5 && gt $(mean full 1250 300 20 20) 0.1"
check "bezel default: the frame's outer part is pure black" "gt 0.004 $(mean black 600 2 80 6)"
check "bezel: dark gray is lighter than black" "gt $(mean bezel 600 2 80 6) $(mean black 600 2 80 6)"
check "black bezel: the side bars stay black far from the picture" "gt 0.004 $(mean blackbars 4 300 30 100)"
# 0.31.1 (EeK, OLED): past the thin reflection at the glass's edge, the screen's corners are pure black (max 0).
maxv() { convert "$OUT/$1.png" -crop "$4x$5+$2+$3" +repage -format "%[fx:maxima]" info: 2>/dev/null || echo 1; }
check "black bezel, curved tube: the screen's corners are pure black" "[ \"$(maxv corner 1274 0 6 4)\" = 0 ] && [ \"$(maxv corner 0 0 6 4)\" = 0 ]"
for n in off bezel extended tube full black corner blackbars; do check "$n: the filter loaded" "grep -q 'load phosphor_dx.dll at frame 2: ok' '$OUT/game/$n.txt'"; done
check "filter: every run filtered its swap chain, nothing failed" \
    "[ \$(grep -c 'swap chain 1280x720 ready' '$OUT/game/phosphor.log') -ge 7 ] && ! grep -qi 'fail\\|could not' '$OUT/game/phosphor.log'"

# ---- app
cp dist/Phosphor-$VERSION/* "$OUT/app/"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
Xvfb :95 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:95 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
drive() { DISPLAY=:95 timeout 30 wine "$OUT/uidrive.exe" "$@" >/dev/null 2>&1; sleep 1.5; }
ini() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[default]"{d=1;next} /^\[/{d=0} d&&$1==k{print $2}'; }
appshot() { DISPLAY=:95 import -window root -crop 2200x1600+830+200 "$OUT/$1.png" 2>/dev/null; }
(cd "$OUT/app" && DISPLAY=:95 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10
drive - press TAB_FILTER                       # CRT filter tab
appshot app-1-model
check "app: Tube and bezel is off on first start" "[ \"\$(ini model_shape)\" != 1 ] && [ \"\$(ini bezel)\" != 1 ] && [ \"\$(ini bezel)\" != 2 ]"
drive - press MODEL_SHAPE                     # Tube and bezel: on (Sony PVM is the factory model)
appshot app-2-switch-on
check "app: switching it on sets the PVM's bezel and flat-top curve" \
    "[ \"\$(ini model_shape)\" = 1 ] && [ \"\$(ini bezel)\" = 2 ] && [ \"\$(ini curve_type)\" = 1 ] && [ \"\$(ini screen_curve)\" = 0.20 ]"
drive - press PAGE 4                     # Tube page
appshot app-3-tube
drive - press PAGE 5                     # Bezel page
appshot app-4-bezel
drive - press MODEL_SHAPE                     # switch off again
check "app: switching it off takes the bezel and curve away" \
    "[ \"\$(ini model_shape)\" = 0 ] && [ \"\$(ini bezel)\" = 0 ] && [ \"\$(ini screen_curve)\" = 0.00 ]"
appshot app-5-switch-off
DISPLAY=:95 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
