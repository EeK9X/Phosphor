#!/usr/bin/env bash
# Runs the Direct3D 12 stand-in game under Wine (vkd3d on Mesa's software Vulkan driver) on a virtual X display,
# loads phosphor_dx.dll into it while it runs (the way Phosphor.exe does), and saves screenshots.
# Checks: the filter draws, the status block reports Direct3D 12, ResizeBuffers still works, unsupported formats pass through.
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/dx12}")
BIN=$(pwd)/build/win
mkdir -p "$OUT"
export WINEDEBUG=-all
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
# Wine's DXGI starts an OpenGL context when a second thread makes a factory; on Xvfb that deadlocks with Vulkan
# presents (a Wine/Mesa issue, not Windows). The Vulkan renderer avoids it.
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
cp "$BIN/dx12game.exe" "$BIN/phosphor_dx.dll" "$OUT/"

cat > "$OUT/phosphor.ini" <<INI
[default]
source_lines = 120
mask = 1
mask_strength = 0.5
# 0.13: these tests load the module with no app running; without this the filter waits for the app.
[app]
test.filter_without_app = 1
INI
WINCONFIG=$(winepath -w "$OUT/phosphor.ini" 2>/dev/null)
rm -f "$OUT/phosphor.log"

Xvfb :96 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
fail=0

shot() {  # $1 name, $2.. game arguments; screenshot after 8 s, then stop the game
    (cd "$OUT" && DISPLAY=:96 PHOSPHOR_CONFIG="$WINCONFIG" timeout 60 wine dx12game.exe --frames 100000 --hold-at 5 \
        --status-out "$1.txt" "${@:2}" >/dev/null 2>&1 &)
    sleep "${WAIT:-8}"
    import -display :96 -window root "$OUT/$1.png" 2>/dev/null
    pkill -f dx12game.exe; sleep 1
}

run() {  # $1 name, $2.. game arguments; runs to the end and prints the game's report
    (cd "$OUT" && DISPLAY=:96 PHOSPHOR_CONFIG="$WINCONFIG" timeout 60 wine dx12game.exe --status-out "$1.txt" "${@:2}" \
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

shot plain
shot filtered --load phosphor_dx.dll --load-at 2
for m in hold again; do shot $m --old-overlay $m --load phosphor_dx.dll --load-at 2; done
WAIT=14 shot closes --old-overlay closes --load phosphor_dx.dll --load-at 2
run beside --seconds 12 --old-overlay again --load phosphor_dx.dll --load-at 10
run late --frames 240 --load phosphor_dx.dll --load-at 60
run resize --frames 300 --load phosphor_dx.dll --load-at 20 --resize-at 150
run bgra --frames 240 --format bgra --load phosphor_dx.dll --load-at 10
run early --frames 120 --load phosphor_dx.dll --load-early
run rgb10 --frames 120 --format rgb10 --load phosphor_dx.dll --load-early
run fp16 --frames 120 --format fp16 --load phosphor_dx.dll --load-at 10
run ownlate --frames 240 --own-runtime --load phosphor_dx.dll --load-at 60
run beam --frames 240 --beam --load phosphor_dx.dll --load-at 60
run mixed --frames 240 --mixed --load phosphor_dx.dll --load-at 60
run askhdr --frames 240 --load phosphor_dx.dll --load-early --ask-hdr-at 60   # filtered to the end

# Rows 0..359 hold the color bars; x=1200 is the gray bar. With 120 source lines on 720 output lines each line is 6 pixels high:
# the filter draws dark gaps between lines, so the bars' brightness must vary down a column.
spread() { convert "$OUT/$1.png" -crop 1x48+1200+120 +repage -colorspace gray -format "%[fx:maxima-minima]" info:; }
check "plain picture has flat bars" "awk 'BEGIN{exit !($(spread plain) < 0.05)}'"
check "filtered picture has scanlines" "awk 'BEGIN{exit !($(spread filtered) > 0.15)}'"
# Until 0.54.2 the filter was gone after one picture in such a game (old_overlay.h), and the shortcuts did nothing.
for m in hold again closes; do
    check "the filter stays next to an overlay that keeps writing over Present ($m)" "awk 'BEGIN{exit !($(spread $m) > 0.15)}'"
done
check "and the overlay keeps working" "keeps '$OUT/beside.txt'"
check "status block reports Direct3D 12, filtered" "grep -q 'output 1 api 2' '$OUT/late.txt'"
check "ResizeBuffers works with the filter loaded" "grep -q 'resize at frame 150: hr=0x00000000' '$OUT/resize.txt' && grep -q 'present failures 0' '$OUT/resize.txt'"
check "swap chains made after loading are filtered (exact queue)" "grep -q 'output 1 api 2' '$OUT/early.txt'"
# Before 0.52.0 the filter watched only Windows' own Direct3D 12, so these games never got it.
check "a game with a Direct3D 12 runtime of its own is filtered" "grep -q 'own runtime' '$OUT/ownlate.txt' && grep -q 'output 1 api 2' '$OUT/ownlate.txt' && grep -q 'present failures 0' '$OUT/ownlate.txt'"
# Until 0.54.1 the filter took the queue used last. On Windows that ends the game's graphics device (games_test.ps1 there).
for g in beam mixed; do
    check "a game that draws on two queues is filtered on the swap chain's own: $g" "grep -q 'output 1 api 2' '$OUT/$g.txt' && grep -q 'present failures 0' '$OUT/$g.txt'"
done
check "the queue comes from the swap chain itself, also with two in use" "! grep -q 'Its queue: the one .*used last' '$OUT/phosphor.log' && grep -q 'Its queue: the one its swap chain holds (direct queues seen: 2)' '$OUT/phosphor.log'"
check "10-bit SDR swap chains are filtered" "grep -q 'output 1 api 2' '$OUT/rgb10.txt'"
check "BGRA swap chains are filtered" "grep -q 'output 1 api 2' '$OUT/bgra.txt'"
# Before 0.25 a game that only asked whether HDR10 works counted as an HDR game, and the filter stepped aside.
check "a game that asks about HDR10 stays filtered" "grep -q 'asked about HDR10: hr=0x00000000' '$OUT/askhdr.txt' && grep -q 'output 1 api 2' '$OUT/askhdr.txt'"
check "FP16 (HDR) swap chains pass through" "grep -q 'output 2 api 2' '$OUT/fp16.txt' && grep -q 'present failures 0' '$OUT/fp16.txt'"

kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
echo "--- phosphor.log"; tail -20 "$OUT/phosphor.log" 2>/dev/null
exit $fail
