#!/usr/bin/env bash
# Runs the Direct3D 10 to 12 stand-in games under Wine with phosphor_rust_dx.dll and with the C++ version's module, and
# compares the pictures; then what ../../../tests doesn't cover: two windows, all of the game's state, threads made after
# loading, unloading, HDR on an old kind of swap chain, and the 32-bit module.
# Start it with ../../test.sh dx_compare_test. Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers, ../../build.sh games,
# ../../build.sh tests, and ../../../build.sh windows and experimental for the comparison.
set -uo pipefail
cd "$(dirname "$0")/../../.."
NEW=$(realpath "${PHOSPHOR_NEW:-build/rust}")   # the folder with the module to test
OUT=$(realpath -m "${1:-build/test/rust-dx}")
export WINEDEBUG=-all DISPLAY=:90
rm -rf "$OUT"
mkdir -p "$OUT/old" "$OUT/new"
cp build/win/exp/phosphor_dx.dll "$OUT/old/"
cp "$NEW/phosphor_rust_dx.dll" "$NEW/x86/phosphor_rust_dx32.dll" "$OUT/new/"
# Names of their own, so that stopping them stops nobody else's.
cp build/win/dx11game.exe "$OUT/compare11.exe"
cp build/win/dx12game.exe "$OUT/compare12.exe"
for arch in x86_64 i686; do
    $arch-w64-mingw32-g++-posix -O2 -msse2 -mfpmath=sse -std=c++17 -Wall rust/dx/tests/twogame.cpp -o "$OUT/twogame-$arch.exe" -static -s \
        -ld3d11 -ldxgi -ldxguid -ld3dcompiler_47 || exit 1
done
look() {  # $1 name, then lines for its [default] section
    local name=$1; shift
    { printf '[default]\n'; printf '%s\n' "$@"; printf '[app]\ntest.filter_without_app = 1\noled_care = 0\n'; } > "$OUT/$name.ini"
}
look default 'source_lines = 120' 'mask_type = 1' 'mask_strength = 0.5'
look curve 'source_lines = 240' 'mask_type = 3' 'mask_strength = 0.6' 'screen_curve = 0.6' 'glow = 0.3'
look tube 'source_lines = 240' 'mask_type = 2' 'mask_strength = 0.6' 'screen_curve = 0.6' 'bezel = 2' 'bezel_fit = 1' 'glow = 0.3'
look composite 'source_lines = 240' 'cable = 3' 'composite = 1' 'mask_type = 1'
look auto 'source_lines = 120' 'picture_shape = 3'
look hdr 'source_lines = 240' 'mask_type = 1' 'hdr_output = 1'
look hdr10 'source_lines = 240' 'mask_type = 1' 'hdr_output = 1' 'hdr_game = 1'
look hdr-off 'source_lines = 240' 'mask_type = 1' 'hdr_output = 1' 'enabled_at_start = 0'

Xvfb :90 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
trap 'pkill -f "[c]ompare1[12].exe"; kill $XPID 2>/dev/null' EXIT
sleep 1
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
windows_path() { echo "Z:${1//\//\\}"; }
settings() { local p; p=$(windows_path "$OUT/$1.ini"); export PHOSPHOR_CONFIG=$p PHOSPHOR_RUST_CONFIG=$p; }

# A picture of a game that stands still: $1 name, $2 look, $3 what the log says once it is there, then the game and its
# options.
shot() {
    local which name=$1 look=$2 sign=$3 dll
    shift 3
    settings "$look"
    for which in old new; do
        dll='old\phosphor_dx.dll'
        [ $which = new ] && dll='new\phosphor_rust_dx.dll'
        rm -f "$OUT/phosphor.log"
        (cd "$OUT" && timeout 90 wine "$@" --frames 100000 --hold-at 5 --load "$dll" >/dev/null 2>&1) &
        for _ in $(seq 150); do grep -q "$sign" "$OUT/phosphor.log" 2>/dev/null && break; sleep 0.2; done
        sleep 2.5
        import -window root "$OUT/$which-$name.png" 2>/dev/null
        pkill -f "${1/#c/[c]}"
        wait $! 2>/dev/null
        mv "$OUT/phosphor.log" "$OUT/$which-$name.log" 2>/dev/null
    done
}
# The largest difference between two pictures, in levels of 255. CROP: only this part.
CROP=1280x720+0+0
apart() { convert "$OUT/$1.png" "$OUT/$2.png" -crop $CROP +repage -compose difference -composite -format '%[fx:round(maxima*255)]' info: 2>/dev/null || echo 999; }
# The log lines about the picture, without the module's name and the costs.
lines() { grep -v 'loaded\|Filter cost\|Restart' "$OUT/$1.log" | sort -u; }
same() {  # $1 name: the same picture, it is not empty, and the same lines in the log
    local n
    n=$(apart "old-$1" "new-$1")
    check "$1: the C++ module's picture ($n levels apart) and log" \
        "[ $n -le 1 ] && [ \"$(convert "$OUT/new-$1.png" -format '%[fx:mean>0.03?1:0]' info: 2>/dev/null)\" = 1 ] && diff <(lines old-$1) <(lines new-$1)"
}
R='ready (format'
now() { [ -z "${ONLY:-}" ] || [[ " $ONLY " == *" $1 "* ]]; }   # ONLY="names" for a part
picture() { now "$1" || return 0; shot "$@"; same "$1"; }

picture d3d11-rgba default "$R" compare11.exe --load-at 2
picture d3d11-bgra default "$R" compare11.exe --load-at 2 --format bgra
picture d3d11-srgb default "$R" compare11.exe --load-at 2 --format srgb
picture d3d11-rgb10 default "$R" compare11.exe --load-at 2 --format rgb10
picture d3d11-flip default "$R" compare11.exe --load-at 2 --flip
picture d3d11-msaa default "$R" compare11.exe --load-at 2 --msaa 4
picture d3d11-resized default "$R" compare11.exe --load-early --resize-at 30
picture d3d11-curve curve "$R" compare11.exe --load-at 2
picture d3d11-tube tube "$R" compare11.exe --load-at 2
picture d3d11-composite composite "$R" compare11.exe --load-at 2
picture d3d11-auto auto 'Picture area' compare11.exe --load-at 2 --letterbox
export PHOSPHOR_TEST_D3D10_FIRST=1
picture d3d10-rgba default "$R" compare11.exe --api d3d10 --load-at 2
picture d3d10-tube tube "$R" compare11.exe --api d3d10 --load-at 2
unset PHOSPHOR_TEST_D3D10_FIRST
picture d3d12-rgba default "$R" compare12.exe --load-at 2
picture d3d12-bgra default "$R" compare12.exe --load-early --format bgra
picture d3d12-rgb10 default "$R" compare12.exe --load-early --format rgb10
# Wine leaves some of the larger picture from before next to the smaller one.
CROP=1008x720+0+0
picture d3d12-resized default "$R" compare12.exe --load-early --resize-at 30
CROP=1280x720+0+0
picture d3d12-tube tube "$R" compare12.exe --load-early
picture d3d12-composite composite "$R" compare12.exe --load-early
# HDR: a game's own, and the output for a normal game, with the filter on and off.
export PHOSPHOR_TEST_HDR_DISPLAY=1
picture d3d11-scrgb hdr "$R" compare11.exe --load-early --flip --format fp16
picture d3d11-hdr10 hdr10 "$R" compare11.exe --load-at 2 --flip --format rgb10
picture d3d12-scrgb hdr "$R" compare12.exe --load-early --format fp16
picture d3d12-hdr10 hdr10 "$R" compare12.exe --load-at 2 --format rgb10
picture d3d11-output hdr "$R" compare11.exe --load-early --flip
picture d3d11-output-off hdr-off 'HDR output on' compare11.exe --load-early --flip
picture d3d12-output hdr "$R" compare12.exe --load-early
picture d3d12-output-off hdr-off 'HDR output on' compare12.exe --load-early

if now old-model; then
    rm -f "$OUT/phosphor.log"
    settings hdr
    (cd "$OUT" && timeout 90 wine compare11.exe --frames 400 --load 'new\phosphor_rust_dx.dll' --load-at 2 >/dev/null 2>&1)
    check "HDR output with an old kind of swap chain: the game isn't asked for a resize that can't help" \
        "grep -q '$R' '$OUT/phosphor.log' && ! grep -q 'HDR output' '$OUT/phosphor.log'"
fi
unset PHOSPHOR_TEST_HDR_DISPLAY

two() {  # $1 name, $2 processor, $3 module, then the game's options
    now "$1" || return 0
    local name=$1 arch=$2 dll=$3 n
    shift 3
    settings auto
    rm -f "$OUT/phosphor.log"
    (cd "$OUT" && timeout 100 wine "twogame-$arch.exe" --out "$name.txt" --load "new\\$dll" "$@" >/dev/null 2>&1)
    mv "$OUT/phosphor.log" "$OUT/$name.log"
    echo "$name: $(tr '\n' ' ' < "$OUT/$name.txt")"
    check "$name: runs to its end with every binding of the game kept, and the module stays" \
        "grep -q 'present failures 0, threads 2[0-9], unloaded 0, state lost: none' '$OUT/$name.txt' && grep -q ended '$OUT/$name.txt'"
    check "$name: both windows are filtered, each with its own black bars, found once" \
        "[ $(grep -c 'swap chain 640x480 ready' "$OUT/$name.log") = 1 ] && [ $(grep -c 'swap chain 480x360 ready' "$OUT/$name.log") = 1 ] && \
         [ $(grep -c 'Picture area: 640x360 inside 640x480' "$OUT/$name.log") = 1 ] && [ $(grep -c 'Picture area: 480x270 inside 480x360' "$OUT/$name.log") = 1 ]"
}
two two-windows x86_64 phosphor_rust_dx.dll
two two-windows-flip x86_64 phosphor_rust_dx.dll --flip
two two-windows-32 i686 phosphor_rust_dx32.dll --flip
exit $fail
