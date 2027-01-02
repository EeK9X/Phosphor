#!/usr/bin/env bash
# Runs the Direct3D 9 stand-in game (64-bit and 32-bit) and the 32-bit Direct3D 11 and OpenGL stand-ins under Wine on a
# virtual X display (Mesa's software drivers), loads Phosphor's module into them, and saves screenshots.
# Checks: the filter draws, the status block reports the right API, the game's own state survives every present,
# Reset/ResetEx work, Direct3D 9Ex and swap chain presents, multisampled, 16-bit and 10-bit back buffers, the device
# goes away when the game releases it, the Direct3D 9 shaders match signal.frag and crt.frag (sm3check.exe), and phosphor_load32.exe
# loads the 32-bit module into a running 32-bit game the way Phosphor.exe does.
# Needs: wine with 32-bit support (wine32), xvfb, imagemagick, mesa (64-bit and i386). Build first: ./build.sh windows
# Use a Wine prefix made with 32-bit support (WINEPREFIX=... wineboot -i).
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/dx9}")
BIN=$(pwd)/build/win
rm -rf "$OUT"
mkdir -p "$OUT/x86"
export WINEDEBUG=-all
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
cp "$BIN/dx9game.exe" "$BIN/sm3check.exe" "$BIN/phosphor_dx.dll" "$OUT/"
cp "$BIN/x86/dx9game.exe" "$BIN/x86/dx11game.exe" "$BIN/x86/glgame.exe" "$BIN/x86/phosphor_dx32.dll" \
    "$BIN/phosphor_load32.exe" "$OUT/x86/"

cat > "$OUT/phosphor.ini" <<INI
[default]
source_lines = 120
mask = 1
mask_strength = 0.5
# 0.13: these tests load the module with no app running; without this the filter waits for the app.
[app]
test.filter_without_app = 1
INI
WINCONFIG="Z:$(echo "$OUT/phosphor.ini" | tr '/' '\\')"
# Wine's Direct3D 9 needs its OpenGL renderer; Direct3D 10/11 runs on its Vulkan one.
renderer() { wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d "$1" /f >/dev/null 2>&1; }

Xvfb :98 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
renderer gl
(cd "$OUT" && DISPLAY=:98 wine dx9game.exe --frames 10 >/dev/null 2>&1)   # warm up Wine (the first start after a change is slow)
fail=0

shot() {  # $1 name, $2 dir, $3 exe, $4.. game arguments; screenshot after 8 s, then stop the game
    (cd "$OUT/$2" && DISPLAY=:98 PHOSPHOR_CONFIG="$WINCONFIG" timeout 60 wine "$3" --frames 100000 --hold-at 5 \
        --status-out "$1.txt" "${@:4}" >/dev/null 2>&1 &)
    sleep "${WAIT:-8}"
    import -display :98 -window root "$OUT/$1.png" 2>/dev/null
    pkill -f "$3"; sleep 1
}

run() {  # $1 name, $2 dir, $3 exe, $4.. game arguments; runs to the end and prints the game's report
    (cd "$OUT/$2" && DISPLAY=:98 PHOSPHOR_CONFIG="$WINCONFIG" timeout 90 wine "$3" --status-out "$1.txt" "${@:4}" \
        >/dev/null 2>&1)
    echo "$1: $(tr '\n' ' ' < "$OUT/$2/$1.txt")"
}

check() {  # $1 description, $2 condition (shell)
    if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi
}

ok() {  # $1 dir, $2 report name, $3 api code, $4 output (1 filtered, 2 passed through)
    local f="$OUT/$1/$2.txt"
    grep -q "output $4 api $3" "$f" && grep -q 'present failures 0' "$f" && grep -q 'state lost 0' "$f"
}
keeps() {  # $1 report: the overlay was called for every picture (at least once), and the filter drew to the end
    grep -q 'output 1 api' "$1" && grep -q 'present failures 0' "$1" &&
        [ "$(sed -n 's/^old overlay calls \([0-9]*\).*/\1/p' "$1")" -ge "$(sed -n 's/^frames \([0-9]*\).*/\1/p' "$1")" ]
}
released() { grep -q 'device refs after release 0' "$OUT/$1/$2.txt"; }

renderer gl
# Wine draws Direct3D 9 with OpenGL on a thread of its own; keep Phosphor's OpenGL pass out of it.
export PHOSPHOR_TEST_NO_GL=1
for arch in x64 x86; do
    d=.; L="--load phosphor_dx.dll"
    [ $arch = x86 ] && { d=x86; L="--load phosphor_dx32.dll"; }
    shot d3d9-$arch-plain $d dx9game.exe
    shot d3d9-$arch-filtered $d dx9game.exe $L --load-at 2
    for m in hold again; do shot d3d9-$arch-$m $d dx9game.exe --old-overlay $m $L --load-at 2; done
    WAIT=14 shot d3d9-$arch-closes $d dx9game.exe --old-overlay closes $L --load-at 2
    run d3d9-$arch-beside $d dx9game.exe --seconds 12 --old-overlay again $L --load-at 10
    run d3d9-$arch-late $d dx9game.exe --frames 240 $L --load-at 60
    run d3d9-$arch-reset $d dx9game.exe --frames 300 $L --load-at 20 --resize-at 150
    run d3d9-$arch-ex $d dx9game.exe --frames 120 --ex $L --load-at 10
    run d3d9-$arch-exreset $d dx9game.exe --frames 300 --ex $L --load-at 20 --resize-at 150
    run d3d9-$arch-swapchain $d dx9game.exe --frames 120 --swapchain $L --load-at 10
    run d3d9-$arch-msaa $d dx9game.exe --frames 120 --msaa 4 $L --load-at 10
    run d3d9-$arch-a8 $d dx9game.exe --frames 120 --format a8r8g8b8 $L --load-at 10
    run d3d9-$arch-565 $d dx9game.exe --frames 120 --format r5g6b5 $L --load-at 10
    run d3d9-$arch-early $d dx9game.exe --frames 120 $L --load-early
done
# A 64-bit game on DXVK has Phosphor's Vulkan layer: the Direct3D pass must stand aside (never filter twice)
echo 'extern "C" __declspec(dllexport) unsigned PhosphorLayerSwapchains() { return 1; }' > "$OUT/layer.cpp"
mkdir -p "$OUT/dxvk"
x86_64-w64-mingw32-g++-posix -shared -static "$OUT/layer.cpp" -o "$OUT/dxvk/phosphor_layer.dll" || exit 1   # says it draws
cp "$BIN/dx9game.exe" "$BIN/phosphor_dx.dll" "$OUT/dxvk/"
run d3d9-x64-layer dxvk dx9game.exe --frames 120 --preload phosphor_layer.dll --load phosphor_dx.dll --load-at 10
# The real layer in a game that only set Vulkan up (to ask about the graphics card, say) and draws with Direct3D: until
# 0.52.0 the Direct3D pass stood aside there for good
cp "$BIN/phosphor_layer.dll" "$OUT/"
run d3d9-x64-idle-layer . dx9game.exe --seconds 9 --preload phosphor_layer.dll --load phosphor_dx.dll --load-at 10
# phosphor_load32.exe: load the module into a running 32-bit game from outside, as Phosphor.exe does
# Wine can hang here before the module is in the game: it makes the new thread from a signal handler, and when the game is
# in malloc at that moment (Mesa compiling a shader), both wait for ever. Then, and only then, it gets a new game.
loads() { grep -c 'loaded\. Filter' "$OUT/phosphor.log"; }
before=$(loads)
for try in 1 2 3; do
    rm -f "$OUT/x86/d3d9-helper.txt"
    (cd "$OUT/x86" && DISPLAY=:98 PHOSPHOR_CONFIG="$WINCONFIG" timeout -k 5 60 wine dx9game.exe --seconds 12 \
        --status-out d3d9-helper.txt >/dev/null 2>&1 &)
    sleep 3
    GPID=$(sed -n 's/.*pid \([0-9]*\).*/\1/p' "$OUT/x86/d3d9-helper.txt" | head -1)
    (cd "$OUT/x86" && timeout -k 5 30 wine phosphor_load32.exe "$GPID" "Z:$(echo "$OUT/x86/phosphor_dx32.dll" | tr '/' '\\')" >/dev/null 2>&1)
    HELPER=$?
    [ $HELPER = 124 ] || break
    [ "$(loads)" -gt "$before" ] && break
    echo "phosphor_load32.exe: Wine hung before the module was in the game (try $try)"
    pkill -9 -f dx9game.exe; sleep 1
done
echo "phosphor_load32.exe $GPID: exit $HELPER"
for i in $(seq 1 30); do grep -q "^status" "$OUT/x86/d3d9-helper.txt" && break; sleep 1; done
echo "d3d9-helper: $(tr '\n' ' ' < "$OUT/x86/d3d9-helper.txt")"
unset PHOSPHOR_TEST_NO_GL

# 32-bit Direct3D 11 and OpenGL games
renderer vulkan
shot d3d11-x86-filtered x86 dx11game.exe --load phosphor_dx32.dll --load-at 2
run d3d11-x86-late x86 dx11game.exe --frames 240 --load phosphor_dx32.dll --load-at 60
run d3d11-x86-resize x86 dx11game.exe --frames 300 --load phosphor_dx32.dll --load-at 20 --resize-at 150
(cd "$OUT" && DISPLAY=:98 timeout 120 wine sm3check.exe > sm3check.txt 2>/dev/null); cat "$OUT/sm3check.txt"
shot gl-x86-filtered x86 glgame.exe --load phosphor_dx32.dll --load-at 2
for m in hold again; do shot gl-x86-$m x86 glgame.exe --old-overlay $m --load phosphor_dx32.dll --load-at 2; done
WAIT=14 shot gl-x86-closes x86 glgame.exe --old-overlay closes --load phosphor_dx32.dll --load-at 2
for m in hold again; do shot d3d11-x86-$m x86 dx11game.exe --old-overlay $m --load phosphor_dx32.dll --load-at 2; done
WAIT=14 shot d3d11-x86-closes x86 dx11game.exe --old-overlay closes --load phosphor_dx32.dll --load-at 2
run gl-x86-late x86 glgame.exe --frames 240 --load phosphor_dx32.dll --load-at 60
renderer gl

spread() { convert "$OUT/$1.png" -crop 1x48+1200+120 +repage -colorspace gray -format "%[fx:maxima-minima]" info:; }
upright() { convert "$OUT/$1.png" -crop 1280x40+0+20 +repage -colorspace gray -format "%[fx:mean]" info:; }
for arch in x64 x86; do
    check "Direct3D 9 $arch: plain picture has flat bars" "awk 'BEGIN{exit !($(spread d3d9-$arch-plain) < 0.05)}'"
    # This checks only that the filter drew lines; sm3check below compares the shaders' math with signal.frag and
    # crt.frag.
    check "Direct3D 9 $arch: filtered picture has lines" "awk 'BEGIN{exit !($(spread d3d9-$arch-filtered) > 0.04)}'"
    d=.; [ $arch = x86 ] && d=x86
    for m in hold again closes; do
        check "Direct3D 9 $arch: the filter stays next to an overlay that keeps writing over Present ($m)" "awk 'BEGIN{exit !($(spread d3d9-$arch-$m) > 0.04)}'"
    done
    check "Direct3D 9 $arch: and the overlay keeps working" "keeps '$OUT/$d/d3d9-$arch-beside.txt'"
    check "Direct3D 9 $arch: filtered picture is upright" "awk 'BEGIN{exit !($(upright d3d9-$arch-filtered) > 0.3)}'"
    d=.; [ $arch = x86 ] && d=x86
    check "Direct3D 9 $arch: filtered, state kept (late load)" "ok $d d3d9-$arch-late 6 1"
    check "Direct3D 9 $arch: device released" "released $d d3d9-$arch-late"
    check "Direct3D 9 $arch: Reset works" "ok $d d3d9-$arch-reset 6 1 && grep -q 'resize: hr=0x00000000' '$OUT/$d/d3d9-$arch-reset.txt'"
    check "Direct3D 9 $arch: device released after Reset" "released $d d3d9-$arch-reset"
    check "Direct3D 9 $arch: 9Ex PresentEx" "ok $d d3d9-$arch-ex 6 1 && released $d d3d9-$arch-ex"
    check "Direct3D 9 $arch: 9Ex ResetEx" "ok $d d3d9-$arch-exreset 6 1 && grep -q 'resize: hr=0x00000000' '$OUT/$d/d3d9-$arch-exreset.txt'"
    check "Direct3D 9 $arch: swap chain Present" "ok $d d3d9-$arch-swapchain 6 1"
    check "Direct3D 9 $arch: multisampled back buffer" "ok $d d3d9-$arch-msaa 6 1"
    check "Direct3D 9 $arch: A8R8G8B8" "ok $d d3d9-$arch-a8 6 1"
    check "Direct3D 9 $arch: 16-bit R5G6B5 (sRGB in the shader)" "ok $d d3d9-$arch-565 6 1"
    check "Direct3D 9 $arch: device made after loading" "ok $d d3d9-$arch-early 6 1"
done
check "Direct3D 9: filters a game that set Vulkan up but draws with Direct3D" "ok . d3d9-x64-idle-layer 6 1"
check "Direct3D 9: stands aside when the Vulkan layer is in the game (DXVK)" \
    "grep -q 'preload phosphor_layer.dll: ok' '$OUT/dxvk/d3d9-x64-layer.txt' && grep -q 'status: none' '$OUT/dxvk/d3d9-x64-layer.txt' && grep -q 'passes stand aside' '$OUT/phosphor.log'"
check "Direct3D 9 shaders draw the same picture as signal.frag and crt.frag (sm3check)" "grep -q '^checked all' '$OUT/sm3check.txt' && ! grep -q '^FAIL' '$OUT/sm3check.txt'"
check "phosphor_load32.exe loads the module into a running 32-bit game" \
    "[ $HELPER = 0 ] && grep -q 'output 1 api 6' '$OUT/x86/d3d9-helper.txt'"
for m in hold again closes; do
    check "Direct3D 11 x86: the filter stays next to an overlay that keeps writing over Present ($m)" "awk 'BEGIN{exit !($(spread d3d11-x86-$m) > 0.15)}'"
done
check "Direct3D 11 x86: filtered picture has scanlines" "awk 'BEGIN{exit !($(spread d3d11-x86-filtered) > 0.15)}'"
check "Direct3D 11 x86: filtered, state kept (late load)" "ok x86 d3d11-x86-late 3 1"
check "Direct3D 11 x86: ResizeBuffers works" "ok x86 d3d11-x86-resize 3 1 && grep -q 'resize: hr=0x00000000' '$OUT/x86/d3d11-x86-resize.txt'"
for m in hold again closes; do
    check "OpenGL x86: the filter stays next to an overlay that keeps writing over Present ($m)" "awk 'BEGIN{exit !($(spread gl-x86-$m) > 0.15)}'"
done
check "OpenGL x86: filtered picture has scanlines" "awk 'BEGIN{exit !($(spread gl-x86-filtered) > 0.15)}'"
check "OpenGL x86: filtered, context state kept (late load)" "ok x86 gl-x86-late 5 1"

kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
echo "--- phosphor.log"
cat "$OUT/phosphor.log" "$OUT/x86/phosphor.log" 2>/dev/null | grep -v "loaded\." | sort | uniq -c | sort -rn | head -20
exit $fail
