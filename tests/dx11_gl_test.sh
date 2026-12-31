#!/usr/bin/env bash
# Runs the Direct3D 11, Direct3D 10 and OpenGL stand-in games under Wine on a virtual X display (Mesa's software
# drivers), loads phosphor_dx.dll into them the way Phosphor.exe does, and saves screenshots.
# Checks: the filter draws, the status block reports the right API, the game's own pipeline/context state survives
# every present, resizing works, multisampled and sRGB back buffers are filtered, HDR formats pass through.
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers, libgl1-mesa-dri. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/dx11gl}")
BIN=$(pwd)/build/win
mkdir -p "$OUT"
export WINEDEBUG=-all
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
cp "$BIN/dx11game.exe" "$BIN/glgame.exe" "$BIN/phosphor_dx.dll" "$OUT/"

cat > "$OUT/phosphor.ini" <<INI
[default]
source_lines = 120
mask = 1
mask_strength = 0.5
# 0.13: these tests load the module with no app running; without this the filter waits for the app.
[app]
test.filter_without_app = 1
INI
# Z: is Wine's view of the Linux root
WINCONFIG="Z:$(echo "$OUT/phosphor.ini" | tr '/' '\\')"
rm -f "$OUT/phosphor.log"

Xvfb :96 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
fail=0

shot() {  # $1 name, $2 exe, $3.. game arguments; screenshot after 8 s, then stop the game
    (cd "$OUT" && DISPLAY=:96 PHOSPHOR_CONFIG="$WINCONFIG" timeout 60 wine "$2" --frames 100000 --hold-at 5 \
        --status-out "$1.txt" "${@:3}" >/dev/null 2>&1 &)
    sleep "${WAIT:-8}"
    import -display :96 -window root "$OUT/$1.png" 2>/dev/null
    pkill -f "$2"; sleep 1
}

run() {  # $1 name, $2 exe, $3.. game arguments; runs to the end and prints the game's report
    (cd "$OUT" && DISPLAY=:96 PHOSPHOR_CONFIG="$WINCONFIG" timeout 90 wine "$2" --status-out "$1.txt" "${@:3}" \
        >/dev/null 2>&1)
    echo "$1: $(tr '\n' ' ' < "$OUT/$1.txt")"
}

check() {  # $1 description, $2 condition (shell)
    if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi
}

keeps() {  # $1 report: the overlay was called for every picture (at least once), and the filter drew to the end
    grep -q 'output 1 api' "$1" && grep -q 'present failures 0' "$1" &&
        [ "$(sed -n 's/^old overlay calls \([0-9]*\).*/\1/p' "$1")" -ge "$(sed -n 's/^frames \([0-9]*\).*/\1/p' "$1")" ]
}

ok() {  # $1 report name, $2 api code, $3 output (1 filtered, 2 passed through)
    grep -q "output $3 api $2" "$OUT/$1.txt" && grep -q 'present failures 0' "$OUT/$1.txt" &&
        grep -q 'state lost 0' "$OUT/$1.txt"
}

L="--load phosphor_dx.dll"
# Direct3D 11
shot d3d11-plain dx11game.exe
shot d3d11-filtered dx11game.exe $L --load-at 2
for m in hold again; do shot d3d11-$m dx11game.exe --old-overlay $m $L --load-at 2; done
WAIT=14 shot d3d11-closes dx11game.exe --old-overlay closes $L --load-at 2
run d3d11-beside dx11game.exe --seconds 12 --old-overlay again $L --load-at 10
run d3d11-late dx11game.exe --frames 240 $L --load-at 60
run d3d11-resize dx11game.exe --frames 300 $L --load-at 20 --resize-at 150
run d3d11-flip dx11game.exe --frames 120 --flip $L --load-at 10
run d3d11-bgra dx11game.exe --frames 120 --format bgra $L --load-at 10
run d3d11-srgb dx11game.exe --frames 120 --format srgb $L --load-at 10
run d3d11-msaa dx11game.exe --frames 120 --msaa 4 $L --load-at 10
run d3d11-early dx11game.exe --frames 120 $L --load-early
run d3d11-rgb10 dx11game.exe --frames 120 --format rgb10 $L --load-early
run d3d11-fp16 dx11game.exe --frames 120 --format fp16 $L --load-at 10
# Direct3D 10 (Wine's Direct3D 10 device also answers as Direct3D 11; the test switch picks the Direct3D 10 pass)
export PHOSPHOR_TEST_D3D10_FIRST=1
shot d3d10-filtered dx11game.exe --api d3d10 $L --load-at 2
run d3d10-resize dx11game.exe --api d3d10 --frames 300 $L --load-at 20 --resize-at 150
run d3d10-msaa dx11game.exe --api d3d10 --frames 120 --msaa 4 $L --load-at 10
for m in hold again; do shot d3d10-$m dx11game.exe --api d3d10 --old-overlay $m $L --load-at 2; done
WAIT=14 shot d3d10-closes dx11game.exe --api d3d10 --old-overlay closes $L --load-at 2
run d3d10-beside dx11game.exe --api d3d10 --seconds 12 --old-overlay again $L --load-at 10
unset PHOSPHOR_TEST_D3D10_FIRST
# OpenGL
shot gl-plain glgame.exe
shot gl-filtered glgame.exe $L --load-at 2
for m in hold again; do shot gl-$m glgame.exe --old-overlay $m $L --load-at 2; done
WAIT=14 shot gl-closes glgame.exe --old-overlay closes $L --load-at 2
run gl-beside glgame.exe --seconds 12 --old-overlay again $L --load-at 10
run gl-late glgame.exe --frames 240 $L --load-at 60
run gl-resize glgame.exe --frames 300 $L --load-at 20 --resize-at 150
run gl-core glgame.exe --frames 120 --core $L --load-at 10
run gl-layer glgame.exe --frames 120 --wgl $L --load-at 10
run gl-early glgame.exe --frames 120 $L --load-early

# Rows 0..359 hold the color bars; x=1200 is the gray bar. With 120 source lines on 720 output lines each line is
# 6 pixels high: the filter draws dark gaps between lines, so the bars' brightness must vary down a column.
spread() { convert "$OUT/$1.png" -crop 1x48+1200+120 +repage -colorspace gray -format "%[fx:maxima-minima]" info:; }
# The picture must stay the right way up: the top half is bars, the bottom half dark with a white box.
upright() { convert "$OUT/$1.png" -crop 1280x40+0+20 +repage -colorspace gray -format "%[fx:mean]" info:; }
for s in d3d11 gl; do
    check "$s plain picture has flat bars" "awk 'BEGIN{exit !($(spread $s-plain) < 0.05)}'"
done
for s in d3d11 d3d10 gl; do
    check "$s filtered picture has scanlines" "awk 'BEGIN{exit !($(spread $s-filtered) > 0.15)}'"
    # Until 0.54.2 the filter was gone after one picture in such a game, and the shortcuts did nothing.
    for m in hold again closes; do
        check "$s: the filter stays next to an overlay that keeps writing over Present ($m)" "awk 'BEGIN{exit !($(spread $s-$m) > 0.15)}'"
    done
    check "$s: and the overlay keeps working" "keeps '$OUT/$s-beside.txt'"
    check "$s filtered picture is upright" "awk 'BEGIN{exit !($(upright $s-filtered) > 0.3)}'"
done
check "Direct3D 11: filtered, state kept (late load)" "ok d3d11-late 3 1"
check "Direct3D 11: ResizeBuffers works" "ok d3d11-resize 3 1 && grep -q 'resize: hr=0x00000000' '$OUT/d3d11-resize.txt'"
check "Direct3D 11: flip-model swap chain" "ok d3d11-flip 3 1"
check "Direct3D 11: BGRA" "ok d3d11-bgra 3 1"
check "Direct3D 11: sRGB format" "ok d3d11-srgb 3 1"
check "Direct3D 11: multisampled back buffer" "ok d3d11-msaa 3 1"
check "Direct3D 11: swap chain made after loading" "ok d3d11-early 3 1"
check "Direct3D 11: 10-bit SDR" "ok d3d11-rgb10 3 1"
check "Direct3D 11: FP16 (HDR) passes through" "ok d3d11-fp16 3 2"
check "Direct3D 10: ResizeBuffers works" "ok d3d10-resize 4 1 && grep -q 'resize: hr=0x00000000' '$OUT/d3d10-resize.txt'"
check "Direct3D 10: multisampled back buffer" "ok d3d10-msaa 4 1"
check "OpenGL: filtered, context state kept (late load)" "ok gl-late 5 1"
check "OpenGL: window resize" "ok gl-resize 5 1"
check "OpenGL: core profile game" "ok gl-core 5 1"
check "OpenGL: wglSwapLayerBuffers" "ok gl-layer 5 1"
check "OpenGL: loaded before the context exists" "ok gl-early 5 1"

kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
echo "--- phosphor.log"; grep -v "loaded\." "$OUT/phosphor.log" 2>/dev/null | sort | uniq -c | sort -rn | head -20
exit $fail
