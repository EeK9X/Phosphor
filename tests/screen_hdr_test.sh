#!/usr/bin/env bash
# HDR through a copy of the screen (0.55, Experimental) under Wine: the Experimental Phosphor.exe with stand-in Direct3D 9
# and OpenGL games. With "On, screen copy" picked, phosphor_screen.exe filters the game in HDR and nothing is loaded into the
# game; with plain "On" the filter goes into the game as always and nothing is copied. Wine can't copy the screen, so the
# filter draws its test card, with a stand-in for an HDR screen; tests/windows/screen_hdr_test.ps1 checks the real picture.
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows && ./build.sh experimental
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/screen-hdr}")
DIST=dist/Phosphor-$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)-experimental
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" "$OUT/game" /run/user/0 2>/dev/null
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0} WINEDEBUG=-all PHOSPHOR_TEST_NO_AUTO_CHECK=1 DISPLAY=:86 \
    PHOSPHOR_TEST_HDR_DISPLAY=1 PHOSPHOR_SCREEN_TEST_SOURCE=1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
cp "$DIST"/* "$OUT/app/"
cp build/win/{dx9game,glgame}.exe "$OUT/game/"
D="$OUT/app/Data"
Xvfb :86 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
# Wine draws Direct3D 9 with OpenGL here. A test before this one may have left Vulkan on: Phosphor then takes the game for a
# Vulkan one, which gets HDR without a copy.
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d gl /f >/dev/null 2>&1
running() { wine tasklist 2>/dev/null | grep -qi phosphor_screen.exe; }
run() {  # $1 name, $2 game, $3 hdr_game
    rm -f "$D/phosphor.log"
    printf '[default]\r\nsource_lines=240\r\nhdr_output=1\r\nhdr_game=%s\r\n[app]\r\noled_care=0\r\n' "$3" > "$D/phosphor.ini"
    printf '# games\r\n133000000000000000\tZ:%s\tTest game\r\n' "$(echo "$OUT/game/$2" | tr '/' '\\')" > "$D/games.txt"
    (cd "$OUT/game" && wine "$2" --frames 100000 --front 1 >/dev/null 2>&1 &)
    sleep 3
    (cd "$OUT/app" && PHOSPHOR_SCREEN_DUMP="Z:$(echo "$OUT/$1.bmp" | tr '/' '\\')" wine Phosphor.exe >/dev/null 2>&1 &)
    for _ in $(seq 40); do grep -q 'Screen copy: overlay shown\|swap chain .* ready\|OpenGL .* ready' "$D/phosphor.log" 2>/dev/null && break; sleep 0.5; done
    [ "$3" = 3 ] && for _ in $(seq 40); do [ -s "$OUT/$1.bmp" ] && break; sleep 0.5; done   # the 30th picture
    sleep 2
    running && touch "$OUT/$1.ran"
    wine taskkill /f /im "$2" >/dev/null 2>&1; sleep 3
    running && touch "$OUT/$1.stayed"
    wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 1
    cp "$D/phosphor.log" "$OUT/$1.log" 2>/dev/null || touch "$OUT/$1.log"
}
for g in dx9game glgame; do
    run $g-copy $g.exe 3
    check "$g, On, screen copy: filtered in HDR through the copy" \
        "[ -e '$OUT/$g-copy.ran' ] && grep -q 'HDR output on' '$OUT/$g-copy.log' && grep -q 'Direct3D 11 swap chain .* ready' '$OUT/$g-copy.log'"
    check "$g: nothing is loaded into the game" "! grep -q '^\[$g.exe\]' '$OUT/$g-copy.log'"
    check "$g: the copy stops when the game ends" "[ ! -e '$OUT/$g-copy.stayed' ]"
    check "$g: the test card comes out with scanlines (its gray ramp, below what the 8-bit file cuts off)" \
        "[ \"\$(convert '$OUT/$g-copy.bmp' -crop 100x100+500+560 +repage -colorspace gray -format '%[fx:mean>0.02&&standard_deviation>0.05?1:0]' info:)\" = 1 ]"
done
run plain dx9game.exe 0
check "plain On: the filter goes into the game and nothing is copied" "[ ! -e '$OUT/plain.ran' ] && grep -q '^\[dx9game.exe\]' '$OUT/plain.log'"
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
