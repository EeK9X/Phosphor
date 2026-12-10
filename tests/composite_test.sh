#!/usr/bin/env bash
# Real composite (0.26, Experimental build) under Wine.
#  Filter: the Direct3D 11 stand-in game (color bars and a white box) with the composite cable, while the app is open.
#  With the Experimental app open, "Real composite" changes the picture (the carrier's rainbows and dots at the bars'
#  edges); the Mega Drive timing differs from the others. With the Stable app open, the same setting changes nothing.
#  App: in the Experimental build at 300%, the Signal page shows "Real composite (experimental)" only for the
#  composite and RF cables, off by default, and picking a console writes exp.composite; it doesn't make the model
#  Custom. Screenshots go to the output folder (default build/test/composite).
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers. Build first: ./build.sh windows && ./build.sh experimental
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/composite}")
BIN=$(pwd)/build/win
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/game" "$OUT/exp/Data" "$OUT/stable/Data" /run/user/0 2>/dev/null
export WINEDEBUG=-all XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
cp "$BIN/dx11game.exe" "$BIN/phosphor_dx.dll" "$OUT/game/"
cp dist/Phosphor-$VERSION-experimental/* "$OUT/exp/"
cp dist/Phosphor-$VERSION/* "$OUT/stable/"
for a in exp stable; do printf '[app]\r\n[default]\r\ncrt_model=4\r\ncable=3\r\n' > "$OUT/$a/Data/phosphor.ini"; done
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }

# ---- filter
Xvfb :92 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
Xvfb :95 -screen 0 1920x1080x24 >/dev/null 2>&1 &
APID=$!
sleep 1
WINCONFIG="Z:$(echo "$OUT/game/phosphor.ini" | tr '/' '\\')"
app() {  # $1 exp or stable: opens that build of the app (it makes the control block the filter reads)
    DISPLAY=:95 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
    (cd "$OUT/$1" && DISPLAY=:95 wine Phosphor.exe >/dev/null 2>&1 &); sleep 8
}
shot() {  # $1 name, $2 extra settings lines
    printf '[app]\ntest.filter_without_app = 1\noled_care = 0\n[default]\nsource_lines = 240\nmask_type = 0\nscanline_strength = 0\nblur = 0\nglow = 0\ncable = 3\n%b\n' "$2" > "$OUT/game/phosphor.ini"
    (cd "$OUT/game" && DISPLAY=:92 PHOSPHOR_CONFIG="$WINCONFIG" timeout 60 wine dx11game.exe --frames 100000 --hold-at 5 \
        --load phosphor_dx.dll --load-at 2 --status-out "$1.txt" >/dev/null 2>&1 &)
    for _ in $(seq 1 45); do grep -q 'at frame 2: ok' "$OUT/game/$1.txt" 2>/dev/null && break; sleep 1; done
    sleep 6
    import -display :92 -window root "$OUT/$1.png" 2>/dev/null
    pkill -f dx11game.exe; sleep 2
}
# Root-mean-square difference (0..1) of two shots.
rmse() { compare -metric RMSE "$OUT/$1.png" "$OUT/$2.png" null: 2>&1 | sed -n 's/.*(\([0-9.e-]*\)).*/\1/p'; }
gt() { awk "BEGIN{exit !($1 > $2)}"; }

app exp
shot plain 'exp.composite = 0'
shot most 'exp.composite = 1'
shot megadrive 'exp.composite = 3'
app stable
shot stable 'exp.composite = 1'
DISPLAY=:95 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
kill $XPID $APID 2>/dev/null; wait $XPID $APID 2>/dev/null
echo "difference from plain: most $(rmse most plain), Mega Drive $(rmse megadrive plain), Stable app $(rmse stable plain)"
check "Experimental app: real composite changes the picture" "gt $(rmse most plain) 0.004"
check "Experimental app: the Mega Drive timing draws other patterns" "gt $(rmse megadrive most) 0.002"
check "Stable app: the same setting changes nothing" "gt 0.002 $(rmse stable plain)"

# ---- app (Experimental build, 300%)
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
Xvfb :93 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:93 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
drive() { DISPLAY=:93 timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; }
click() { drive - click "$1" "$2" >/dev/null; sleep "${3:-1.5}"; }
ini() { tr -d '\r' < "$OUT/exp/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[default]"{d=1;next} /^\[/{d=0} d&&$1==k{sub(/ *;.*/, "", $2); print $2}'; }
shot300() { DISPLAY=:93 import -window root "$OUT/$1.png" 2>/dev/null; }
(cd "$OUT/exp" && DISPLAY=:93 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10
click 450 66                                  # CRT filter tab
click 1360 408                                # Signal page
shot300 app-1-signal-composite
check "app: Real composite starts off" "[ \"\$(ini exp.composite)\" != 1 ] && [ \"\$(ini exp.composite)\" != 2 ] && [ \"\$(ini exp.composite)\" != 3 ]"
# The sixth row (168 + 5 x 50 = 418..468 DIP): its dropdown at 432..680 DIP.
click 1668 1329 0.5
shot300 app-2-composite-open
drive - pick 3 >/dev/null; sleep 1.5          # Mega Drive / Genesis
check "app: picking Mega Drive writes exp.composite = 3" "[ \"\$(ini exp.composite)\" = 3 ]"
check "app: the CRT model stays (not a look setting)" "[ \"\$(ini crt_model)\" = 4 ]"
shot300 app-3-megadrive
DISPLAY=:93 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
