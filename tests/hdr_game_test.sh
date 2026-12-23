#!/usr/bin/env bash
# Games that run in their own HDR (0.44, Experimental) under Wine, Direct3D 11 and 12, HDR10 and scRGB: filtered in the
# game's own format when the HDR switch is on; a 10-bit picture whose kind can't be known is left alone until the user says
# what it is; the Stable build leaves HDR games unfiltered. Also runs hdrcheck.exe: patches of known brightness through the
# real parameters and shaders keep their brightness and color.
# A game that says itself that its picture is HDR10 is tested on real Windows (tests/windows/hdr_game_test.ps1): Wine
# refuses that color space. Wine also has no HDR displays: PHOSPHOR_TEST_HDR_DISPLAY=1 stands in for Windows HDR being on.
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers. Build first: ./build.sh windows && ./build.sh experimental
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/hdr-game}")
BIN=$(pwd)/build/win
rm -rf "$OUT"
mkdir -p "$OUT/exp" "$OUT/stable" /run/user/0 2>/dev/null
export WINEDEBUG=-all XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0} DISPLAY=:88
Xvfb :88 -screen 0 1280x800x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
cp "$BIN/dx11game.exe" "$BIN/dx12game.exe" "$BIN/exp/phosphor_dx.dll" "$OUT/exp/"
cp "$BIN/dx11game.exe" "$BIN/dx12game.exe" "$BIN/phosphor_dx.dll" "$OUT/stable/"
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }

(cd "$BIN" && timeout 300 wine hdrcheck.exe 2>/dev/null | tr -d '\r') > "$OUT/hdrcheck.txt"
grep '^FAIL' "$OUT/hdrcheck.txt"
check "brightness and color of known patches are kept, HDR10 and scRGB" \
    "! grep -q '^FAIL' '$OUT/hdrcheck.txt' && [ \$(grep -c '^PASS' '$OUT/hdrcheck.txt') = 32 ]"

# $1 name, $2 build (exp or stable), $3 game, $4 settings, then the game's options
shot() {
    local name=$1 dir="$OUT/$2" game=$3 settings=$4
    shift 4
    rm -f "$dir/phosphor.log"
    printf '[app]\ntest.filter_without_app = 1\noled_care = 0\n[default]\nsource_lines = 240\nmask_type = 1\nscanline_strength = 1\n%b\n' "$settings" > "$dir/phosphor.ini"
    [ "$game" = dx11game ] && set -- --flip "$@"
    (cd "$dir" && PHOSPHOR_TEST_HDR_DISPLAY=1 PHOSPHOR_CONFIG="Z:$(echo "$dir/phosphor.ini" | tr '/' '\\')" timeout 90 \
        wine $game.exe --frames 600 --hold-at 5 --load phosphor_dx.dll --load-at 2 --status-out "$name.txt" "$@" >/dev/null 2>&1) &
    local run=$!
    # The picture is taken once the module says what it did, before the game ends.
    for _ in $(seq 40); do grep -q "own HDR\|can't be told\|Filter\|filter" "$dir/phosphor.log" 2>/dev/null && break; sleep 0.5; done
    sleep 3
    import -display :88 -window root "$OUT/$name.png" 2>/dev/null
    wait $run
    cp "$dir/phosphor.log" "$OUT/$name.log" 2>/dev/null || touch "$OUT/$name.log"
    mv "$dir/$name.txt" "$OUT/$name.txt" 2>/dev/null || touch "$OUT/$name.txt"
}
says() { grep -q "$2" "$OUT/$1.log"; }
hdr() { grep -q "^status: .* hdr $2" "$OUT/$1.txt" && grep -q 'present failures 0' "$OUT/$1.txt"; }
# How much the last, gray bar varies: scanlines and mask make a filtered one vary, an unfiltered one is flat.
varies() { [ "$(convert "$OUT/$1.png" -crop 40x200+1100+100 +repage -colorspace gray -format '%[fx:standard_deviation>0.01?1:0]' info:)" = 1 ]; }
shown() { [ "$(convert "$OUT/$1.png" -crop 900x400+20+100 +repage -colorspace gray -format '%[fx:mean>0.05?1:0]' info:)" = 1 ]; }

for g in dx11game dx12game; do
    shot $g-scrgb exp $g 'hdr_output = 1' --format fp16
    check "$g, scRGB: filtered" "says $g-scrgb 'own HDR (scRGB); filtered' && hdr $g-scrgb 4 && shown $g-scrgb && varies $g-scrgb"
    shot $g-ask exp $g 'hdr_output = 1' --format rgb10 --frames 6000   # unfiltered frames are quick
    check "$g, 10 bits of unknown kind: left alone, and asks" "says $g-ask \"can't be told apart\" && hdr $g-ask 5 && shown $g-ask && ! varies $g-ask"
    shot $g-hdr10 exp $g 'hdr_output = 1\nhdr_game = 1' --format rgb10
    check "$g, the user says HDR: filtered as HDR10" "says $g-hdr10 'own HDR (HDR10); filtered' && hdr $g-hdr10 4 && shown $g-hdr10 && varies $g-hdr10"
    shot $g-sdr exp $g 'hdr_output = 1\nhdr_game = 2' --format rgb10
    check "$g, the user says SDR: filtered as SDR" "! says $g-sdr 'own HDR' && shown $g-sdr && varies $g-sdr"
    shot $g-off exp $g 'hdr_output = 0' --format fp16 --frames 6000
    check "$g, HDR switch off: left unfiltered" "says $g-off 'not filtered' && shown $g-off && ! varies $g-off"
    shot $g-stable stable $g 'hdr_output = 1' --format fp16 --frames 6000
    check "$g, Stable build: left unfiltered" "says $g-stable 'not filtered' && shown $g-stable && ! varies $g-stable"
done
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
