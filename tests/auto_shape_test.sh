#!/usr/bin/env bash
# The Auto picture shape (0.16): the stand-in games draw their picture with black bars above and below (an eighth of
# the height each), and the filter must find the picture area through its black-bar probes in Direct3D 11, OpenGL,
# Direct3D 9, 10 and 12, without breaking the game's state. Without bars the picture must keep the whole frame.
# Stretch to 4:3 (0.43): the same bar finder, then the picture is drawn 4:3 (measured on the screen).
# Runs under Wine on a virtual X display (Mesa's software drivers). Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/auto}")
BIN=$(pwd)/build/win
rm -rf "$OUT"
mkdir -p "$OUT"
export WINEDEBUG=-all
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
export DISPLAY=:95   # every Wine process, wine reg add too, must start on the virtual display
cp "$BIN/dx11game.exe" "$BIN/dx12game.exe" "$BIN/glgame.exe" "$BIN/dx9game.exe" "$BIN/phosphor_dx.dll" "$OUT/"

cat > "$OUT/phosphor.ini" <<INI
[default]
source_lines = 120
picture_shape = 3
# The module is loaded with no app running; without this the filter waits for the app.
[app]
test.filter_without_app = 1
oled_care = 0
INI
WINCONFIG="Z:$(echo "$OUT/phosphor.ini" | tr '/' '\\')"
renderer() { wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d "$1" /f >/dev/null 2>&1; }

Xvfb :95 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
sleep 3
fail=0

run() {  # $1 name, $2 exe, $3.. game arguments; runs to the end and prints the game's report
    (cd "$OUT" && DISPLAY=:95 PHOSPHOR_CONFIG="$WINCONFIG" timeout 120 wine "$2" --status-out "$1.txt" "${@:3}" \
        >/dev/null 2>&1)
    echo "$1: $(tr '\n' ' ' < "$OUT/$1.txt")"
}

check() {  # $1 description, $2 condition (shell)
    if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi
}

ok() {  # $1 report name, $2 api code: filtered, no failed presents, the game's state kept
    grep -q "output 1 api $2" "$OUT/$1.txt" && grep -q 'present failures 0' "$OUT/$1.txt" &&
        grep -q 'state lost 0' "$OUT/$1.txt"
}

found() {  # $1 exe: the log reports the picture inside the bars (1280 x 540 of 1280 x 720)
    grep -q "\[$1\] Picture area: 1280x540 inside 1280x720" "$OUT/phosphor.log"
}

L="--load phosphor_dx.dll --load-at 5"
renderer vulkan
run d3d11-bars dx11game.exe --frames 200 --letterbox $L
cp "$OUT/dx11game.exe" "$OUT/dx10game.exe"   # a name of its own in the log
PHOSPHOR_TEST_D3D10_FIRST=1 run d3d10-bars dx10game.exe --api d3d10 --frames 200 --letterbox $L
run d3d12-bars dx12game.exe --frames 200 --letterbox $L
run gl-bars glgame.exe --frames 200 --letterbox $L
renderer gl
# Wine draws Direct3D 9 with OpenGL: PHOSPHOR_TEST_NO_GL keeps the module on its Direct3D 9 pass.
export PHOSPHOR_TEST_NO_GL=1
run d3d9-bars dx9game.exe --frames 200 --letterbox $L
unset PHOSPHOR_TEST_NO_GL
renderer vulkan

check "Direct3D 11: picture area found inside the bars" "found dx11game.exe"
check "Direct3D 11: filtered, state kept" "ok d3d11-bars 3 1"
check "Direct3D 10: picture area found inside the bars" "found dx10game.exe"
check "Direct3D 10: filtered, state kept" "ok d3d10-bars 4 1"
check "Direct3D 12: picture area found inside the bars" "found dx12game.exe"
check "Direct3D 12: filtered" "grep -q 'output 1 api 2' '$OUT/d3d12-bars.txt' && grep -q 'present failures 0' '$OUT/d3d12-bars.txt'"
check "OpenGL: picture area found inside the bars" "found glgame.exe"
check "OpenGL: filtered, state kept" "ok gl-bars 5 1"
check "Direct3D 9: picture area found inside the bars" "found dx9game.exe"
check "Direct3D 9: filtered, state kept" "ok d3d9-bars 6 1"

# Without bars nothing is cropped: no picture area is ever reported.
rm -f "$OUT/phosphor.log"
run d3d11-full dx11game.exe --frames 200 $L
check "Direct3D 11: no bars, whole frame kept" "ok d3d11-full 3 1 && ! grep -q 'Picture area' '$OUT/phosphor.log'"

# Stretch to 4:3: a 1120 x 720 picture between side bars (80 to 1200) must show 960 wide (160 to 1120), as high as before.
rm -f "$OUT/phosphor.log"
sed -i 's/^picture_shape = 3/picture_shape = 4/' "$OUT/phosphor.ini"
(cd "$OUT" && PHOSPHOR_CONFIG="$WINCONFIG" timeout 90 wine dx11game.exe --frames 1000000 --pillarbox $L >/dev/null 2>&1 &)
light() { convert "$OUT/stretch.png" -crop "$1" +repage -colorspace gray -format '%[fx:mean]' info:; }   # $1 WxH+X+Y
for _ in $(seq 120); do
    import -display :95 -window root "$OUT/stretch.png" 2>/dev/null
    grep -q 'Picture area: 1120x720 inside 1280x720' "$OUT/phosphor.log" 2>/dev/null &&
        awk "BEGIN{exit !($(light 60x100+90+100) < 0.01)}" && break
    sleep 0.5
done
wineserver -k 2>/dev/null
echo "stretch: outside $(light 60x100+90+100), inside $(light 60x100+170+100), top $(light 60x6+170+2)"
check "Stretch to 4:3: the picture is 960 pixels wide" \
    "awk 'BEGIN{exit !($(light 60x100+90+100) < 0.01 && $(light 60x100+170+100) > 0.05)}'"
check "Stretch to 4:3: the picture keeps its height" "awk 'BEGIN{exit !($(light 60x6+170+2) > 0.05)}'"

kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
echo "--- phosphor.log"; grep -v "loaded\." "$OUT/phosphor.log" 2>/dev/null | sort | uniq -c | sort -rn | head -20
exit $fail
