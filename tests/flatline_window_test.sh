#!/usr/bin/env bash
# Flatline shows some games' pictures in a window of its own on top of the game (motion clarity, "Make this game HDR").
# Checks that the filter is drawn once in what the player then sees, whichever of the two was in the game first, in
# Direct3D 12, 11, 10, 9 and OpenGL, 64-bit and 32-bit, and that it still goes on and off. A stand-in for Flatline
# (flatline_standin.cpp) does the same under Wine.
# Flatline 2.26's steady motion takes the picture without the filter, and its window is filtered instead: in Direct3D 11, 12
# and Vulkan games. Older ones know nothing of that: they show what they did before.
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers, libgl1-mesa-dri. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/flatline-window}")
BIN=$(pwd)/build/win
rm -rf "$OUT"
mkdir -p "$OUT/x86"
export WINEDEBUG=-all DISPLAY=:91   # also for the registry changes: what Wine starts for those stays for the game
renderer() { wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d "$1" /f >/dev/null 2>&1; }
cp "$BIN"/{dx12game,dx11game,dx9game,glgame,vkgame}.exe "$BIN"/phosphor_{dx,layer}.dll "$BIN/test/FlatlinePacer.dll" "$OUT/"
cp "$BIN"/x86/{dx11game,dx9game,glgame,vkgame}.exe "$BIN"/x86/phosphor_{dx,layer}32.dll "$BIN/x86/test/FlatlinePacer32.dll" "$OUT/x86/"
cat > "$OUT/phosphor.ini" <<INI
[default]
source_lines = 120
mask = 1
mask_strength = 0.5
[app]
test.filter_without_app = 1
INI
WINCONFIG="Z:$(echo "$OUT/phosphor.ini" | tr '/' '\\')"
Xvfb :91 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
trap 'kill $XPID' EXIT
sleep 1
fail=0

shot() {  # $1 name, $2 folder, $3 exe, $4 DLL to load, $5 order, $6.. game arguments
    rm -f "$OUT/$2/flatline.txt"
    (cd "$OUT/$2" && PHOSPHOR_CONFIG="$WINCONFIG" FLATLINE_TEST_ORDER="$5" timeout 60 wine "$3" --frames 100000 \
        --hold-at 5 --status-out "$1.txt" ${4:+--load "$4" --load-at 2} "${@:6}" >/dev/null 2>&1 &)
    for _ in $(seq 60); do   # until the game shows something; the first start after a change is slow
        import -display :91 -window root "$OUT/$1.png" 2>/dev/null
        [ "$(identify -format "%[fx:mean>0.05]" "$OUT/$1.png")" = 1 ] && break
        sleep 0.5
    done
    sleep "${WAIT:-8}"
    import -display :91 -window root "$OUT/$1.png" 2>/dev/null
    if [ -n "${KEY:-}" ]; then   # a shortcut, and what the player sees after it
        xdotool key --delay 200 "$KEY"; sleep 3
        import -display :91 -window root "$OUT/$1-key.png" 2>/dev/null
    fi
    pkill -f "$3"; sleep 1
    cp "$OUT/$2/flatline.txt" "$OUT/$1.flatline" 2>/dev/null
    [ -z "$5" ] || grep -q 'shown 1' "$OUT/$2/flatline.txt" 2>/dev/null || { echo "FAIL $1: the stand-in's window never came up"; fail=1; }
}
same() {  # the two screenshots show the same picture, but for the small differences between the graphics APIs' passes
    [ "$(compare -metric AE -fuzz 10% "$OUT/$1.png" "$OUT/$2.png" null: 2>&1)" -lt 1000 ]
}
check() {  # $1 description, $2 condition (shell)
    if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi
}

api() {  # $1 name, $2 folder, $3 exe, $4 Phosphor's DLL, $5.. game arguments
    local flatline=FlatlinePacer.dll; [ "$2" = x86 ] && flatline=FlatlinePacer32.dll
    shot "$1-plain" "$2" "$3" "" "" "${@:5}"
    shot "$1-one" "$2" "$3" "$4" "" "${@:5}"
    shot "$1-first" "$2" "$3" "$flatline" first "${@:5}"
    WAIT=$((${WAIT:-8} + 4)) shot "$1-last" "$2" "$3" "$flatline" last "${@:5}"
    check "$1: the filter draws" "! same $1-plain $1-one"
    check "$1: once with Flatline in the game first" "once $1 $1-first"
    check "$1: once with Flatline in the game after Phosphor" "once $1 $1-last"
}
steady() {  # as api, with a Flatline that takes the picture without the filter
    local flatline=FlatlinePacer.dll; [ "$2" = x86 ] && flatline=FlatlinePacer32.dll
    FLATLINE_TEST_STEADY=1 WAIT=12 shot "$1-steady" "$2" "$3" "$flatline" first "${@:4}"
    check "$1: Flatline gets the picture without the filter" "grep unfiltered '$OUT/$1-steady.flatline' | tail -1 | grep -q 1"
    check "$1: and its window is filtered once" "once $1 $1-steady"
}
vulkan() {  # $1 name, $2 folder, $3 "" or 32
    local game=(--layer "phosphor_layer$3.dll") flatline=(--flatline "FlatlinePacer$3.dll")
    shot "$1-plain" "$2" vkgame.exe "" ""
    shot "$1-one" "$2" vkgame.exe "" "" "${game[@]}"
    KEY=ctrl+F10 FLATLINE_TEST_STEADY=1 WAIT=12 shot "$1-steady" "$2" vkgame.exe "" last "${game[@]}" "${flatline[@]}"
    shot "$1-old" "$2" vkgame.exe "" last "${game[@]}" "${flatline[@]}"
    check "$1: the filter draws" "! same $1-plain $1-one"
    check "$1: Flatline's window is filtered once" "same $1-one $1-steady"
    check "$1: Ctrl+F10 turns that off" "same $1-plain $1-steady-key"
    check "$1: an older Flatline's window stays as it was" "same $1-plain $1-old"
}
once() { same "$1-one" "$2" || same d3d11-ref "$2"; }   # in the game, or in Flatline's window by the Direct3D 11 pass

renderer vulkan
shot d3d11-ref . dx11game.exe phosphor_dx.dll ""

for a in ${APIS:-d3d12 d3d11 d3d10 d3d9 gl d3d11-x86 d3d9-x86 gl-x86 vulkan vulkan-x86}; do
    # Wine draws Direct3D 9 with OpenGL on a thread of its own; Phosphor's OpenGL pass stays out of it.
    unset PHOSPHOR_TEST_NO_GL
    case $a in d3d9*) renderer gl; export PHOSPHOR_TEST_NO_GL=1 ;; *) renderer vulkan ;; esac
    case $a in
        d3d12) api d3d12 . dx12game.exe phosphor_dx.dll; steady d3d12 . dx12game.exe ;;
        d3d11) api d3d11 . dx11game.exe phosphor_dx.dll; steady d3d11 . dx11game.exe ;;
        d3d10) PHOSPHOR_TEST_D3D10_FIRST=1 api d3d10 . dx11game.exe phosphor_dx.dll --api d3d10 ;;
        d3d9) WAIT=12 api d3d9 . dx9game.exe phosphor_dx.dll ;;
        gl) api gl . glgame.exe phosphor_dx.dll ;;
        d3d11-x86) api d3d11-x86 x86 dx11game.exe phosphor_dx32.dll; steady d3d11-x86 x86 dx11game.exe ;;
        d3d9-x86) WAIT=12 api d3d9-x86 x86 dx9game.exe phosphor_dx32.dll ;;
        vulkan) vulkan vulkan . "" ;;
        vulkan-x86) vulkan vulkan-x86 x86 32 ;;
        gl-x86) api gl-x86 x86 glgame.exe phosphor_dx32.dll ;;
    esac
done
exit $fail
