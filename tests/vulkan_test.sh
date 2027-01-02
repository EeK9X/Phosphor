#!/usr/bin/env bash
# Vulkan games on the Windows files, 64-bit and 32-bit (0.55), under Wine: the filter in 32-bit games, and HDR output
# (Experimental) with a stand-in for an HDR screen: on from the start, turned on and off while the game runs, with the
# filter off, in a game that started without it, and in the Stable build, which leaves it out.
# Wine's vulkan-1.dll loads no layers, so vkgame.exe puts the layer in itself. The way it gets into real games is tested on
# real Windows (tests/windows/dither_test.ps1).
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers (also :i386). Build first: ./build.sh windows && ./build.sh experimental
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/vulkan}")
BIN=$(pwd)/build/win
rm -rf "$OUT"
mkdir -p /run/user/0 2>/dev/null
export WINEDEBUG=-all XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0} DISPLAY=:87 PHOSPHOR_TEST_HDR_DISPLAY=1
Xvfb :87 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
for a in 64 32; do
    x86=; suffix=
    [ $a = 32 ] && x86=x86/ suffix=32
    mkdir -p "$OUT/stable$a" "$OUT/exp$a"
    cp "$BIN/${x86}vkgame.exe" "$BIN/${x86}phosphor_layer$suffix.dll" "$OUT/stable$a/"
    cp "$BIN/${x86}vkgame.exe" "$BIN/exp/${x86}phosphor_layer$suffix.dll" "$OUT/exp$a/"
done
x86_64-w64-mingw32-g++-posix -O2 -std=c++17 -municode tests/fakeapp.cpp -o "$OUT/fakeapp.exe" -static -luser32 || exit 1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }

settings() {  # $1 folder, $2 hdr_output, $3 filter on
    printf '[app]\ntest.filter_without_app = 1\noled_care = 0\n[default]\nenabled_at_start = %s\nsource_lines = 240\nmask_type = 1\nscanline_strength = 1\nhdr_output = %s\n' \
        "$3" "$2" > "$OUT/$1/new.ini"
    mv "$OUT/$1/new.ini" "$OUT/$1/phosphor.ini"
}
# $1 name, $2 folder, $3 HDR switch, $4 filter on, $5 seconds, $6 HDR switch some seconds later, or -, then the game's options
play() {
    local name=$1 dir="$OUT/$2" lib run
    lib=$(basename "$dir"/phosphor_layer*.dll)
    settings "$2" "$3" "$4"
    rm -f "$dir/phosphor.log"
    (cd "$dir" && PHOSPHOR_CONFIG="Z:$(echo "$dir/phosphor.ini" | tr '/' '\\')" timeout 90 \
        wine vkgame.exe --seconds "$5" --hold-at 5 --layer "$lib" --status-out "$name.txt" "${@:7}" >/dev/null 2>&1) &
    run=$!
    if [ "$6" != - ]; then
        for _ in $(seq 60); do grep -q '^sees' "$dir/$name.txt" 2>/dev/null && break; sleep 0.25; done
        sleep 1
        settings "$2" "$6" "$4"
        (cd "$OUT" && timeout 30 wine fakeapp.exe 5 --switch-on 3 "" >/dev/null 2>&1)   # tells the game to read its settings
    fi
    for _ in $(seq 60); do grep -q ' ready (' "$dir/phosphor.log" 2>/dev/null && break; sleep 0.25; done
    sleep 2
    for _ in $(seq 6); do   # the first shader compile can take a while
        import -display :87 -window root "$OUT/$name.png" 2>/dev/null
        shown "$name" && break
        sleep 0.5
    done
    wait $run
    mv "$dir/$name.txt" "$OUT/$name.txt" 2>/dev/null || touch "$OUT/$name.txt"
    cp "$dir/phosphor.log" "$OUT/$name.log" 2>/dev/null || touch "$OUT/$name.log"
}
status() { grep -q "^status: .* enabled $2 output 1 api 1 .* hdr $3" "$OUT/$1.txt" && grep -q 'present failures 0' "$OUT/$1.txt"; }
says() { grep -q "$2" "$OUT/$1.log"; }
fresh() { [ "$(grep -c '^new swapchain' "$OUT/$1.txt")" = "$2" ]; }
# A flat part of the picture: scanlines and mask make a filtered one vary.
varies() { [ "$(convert "$OUT/$1.png" -crop 100x100+20+5 +repage -colorspace gray -format '%[fx:standard_deviation>0.01?1:0]' info:)" = 1 ]; }
shown() { [ "$(convert "$OUT/$1.png" -colorspace gray -format '%[fx:mean>0.05?1:0]' info:)" = 1 ]; }

for a in 64 32; do
    play filter$a stable$a 0 1 6 -
    check "$a-bit: filtered" "status filter$a 1 0 && shown filter$a && varies filter$a"
    play stable$a stable$a 1 1 6 -
    check "$a-bit, Stable build: filtered without HDR" "status stable$a 1 3 && ! says stable$a 'HDR output on' && varies stable$a"
    play hdr$a exp$a 1 1 6 -
    check "$a-bit, HDR on: filtered in HDR" "status hdr$a 1 1 && says hdr$a 'HDR output on' && fresh hdr$a 0 && shown hdr$a && varies hdr$a"
    check "$a-bit, HDR on: the game isn't told of HDR formats" "grep -q '^sees .* 0 not SDR' '$OUT/hdr$a.txt'"
    play views$a exp$a 1 1 6 - --mutable 1
    check "$a-bit, HDR on, a swapchain with view formats as DXVK's: filtered in HDR" "status views$a 1 1 && varies views$a"
    play off$a exp$a 1 0 6 -
    check "$a-bit, HDR on, filter off: the game's picture, in HDR" "grep -q 'enabled 0 .* hdr 1' '$OUT/off$a.txt' && shown off$a && ! varies off$a"
    play end$a exp$a 1 1 16 0
    check "$a-bit, HDR turned off in the game: back to SDR with a new swapchain" "status end$a 1 0 && fresh end$a 1 && varies end$a"
    play late$a exp$a 0 1 16 1
    check "$a-bit, HDR turned on in a game that started without: says to restart it" "status late$a 1 7 && fresh late$a 0 && varies late$a"
    play flags$a exp$a 1 1 9 - --deferred 1
    check "$a-bit, a swapchain HDR can't take over: filtered in SDR, says so, never asked for a new one" \
        "status flags$a 1 6 && fresh flags$a 0 && varies flags$a"
    play deaf$a exp$a 1 1 16 0 --stubborn 1
    check "$a-bit, a game that keeps its swapchain: still drawn, asked at most three times" \
        "shown deaf$a && varies deaf$a && [ \$(grep -c 'asked the game' '$OUT/deaf$a.log') -le 3 ] && grep -q 'present failures 0' '$OUT/deaf$a.txt'"
done
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
