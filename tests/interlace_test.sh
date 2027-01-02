#!/usr/bin/env bash
# 480i (0.45, Experimental) under Wine. The math: hdrcheck.exe --480i (both fields as bright as the whole picture, their
# lines half a line apart, each with its own lines of the picture). In a stand-in game that holds one picture: the lines
# move from frame to frame in the Experimental build, and stay still in the Stable build, at 480p, and when the game is slow
# (a full-size window on a software driver runs at about 20 fps). In the app: 480i is
# in the Experimental build's Resolution list only, and picking it is saved.
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers. Build first: ./build.sh windows && ./build.sh experimental
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/interlace}")
BIN=$(pwd)/build/win
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/exp" "$OUT/stable" "$OUT/app/Data" "$OUT/app-stable/Data" /run/user/0 2>/dev/null
export WINEDEBUG=-all XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0} PHOSPHOR_TEST_NO_AUTO_CHECK=1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }

export DISPLAY=:87
Xvfb :87 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
(cd "$BIN" && timeout 300 wine hdrcheck.exe --480i 2>/dev/null | tr -d '\r') | tee "$OUT/math.txt"
check "brightness, line places and picture lines of both fields" "! grep -q '^FAIL' '$OUT/math.txt' && [ \$(grep -c '^PASS' '$OUT/math.txt') = 12 ]"

cp "$BIN/dx11game.exe" "$BIN/exp/phosphor_dx.dll" "$OUT/exp/"
cp "$BIN/dx11game.exe" "$BIN/phosphor_dx.dll" "$OUT/stable/"
# $1 name, $2 build, $3 interlaced, then the game's options. Prints how many different pictures ten screenshots of a held picture show.
pictures() {
    local name=$1 dir="$OUT/$2" on=$3
    shift 3
    rm -f "$dir/phosphor.log"
    printf '[app]\ntest.filter_without_app = 1\noled_care = 0\n[default]\nsource_lines = 480\ninterlaced = %s\nmask_type = 0\nscanline_strength = 1\n' "$on" > "$dir/phosphor.ini"
    (cd "$dir" && PHOSPHOR_CONFIG="Z:$(echo "$dir/phosphor.ini" | tr '/' '\\')" timeout 90 \
        wine dx11game.exe --seconds 20 --hold-at 5 --flip --load phosphor_dx.dll --load-at 2 "$@" >/dev/null 2>&1) &
    local run=$!
    sleep 10
    for i in $(seq 10); do import -window root "$OUT/$name-$i.png" 2>/dev/null; sleep 0.13; done
    wait $run
    cp "$dir/phosphor.log" "$OUT/$name.log" 2>/dev/null
    for i in $(seq 10); do convert "$OUT/$name-$i.png" -crop 300x200+50+50 +repage rgb:- | sha256sum; done | sort -u | wc -l
}
moving=$(pictures exp-480i exp 1 --small)
plain=$(pictures exp-480p exp 0 --small)
stable=$(pictures stable-480i stable 1 --small)
slow=$(pictures exp-slow exp 1 --small --slow)   # slow on purpose: a fast machine drew the big window at over 40 fps
echo "different pictures: 480i $moving, 480p $plain, Stable build $stable, slow game $slow"
check "480i in a game: the lines move" "[ $moving -ge 2 ] && grep -q '480i: every other line each frame' '$OUT/exp-480i.log'"
[ $moving -ge 2 ] || cat "$OUT/exp-480i.log"   # "too slow": the machine, not the filter
check "480p: a held picture stays still" "[ $plain = 1 ]"
check "a slow game gets every line" "[ $slow = 1 ] && ! grep -q '480i: every other' '$OUT/exp-slow.log'"
check "the Stable build ignores the setting" "[ $stable = 1 ] && ! grep -q '480i' '$OUT/stable-480i.log'"
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null

# The app at 4K / 300 %, as pc_monitor_test.sh.
cp dist/Phosphor-$VERSION-experimental/* "$OUT/app/"
cp dist/Phosphor-$VERSION/* "$OUT/app-stable/"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
export DISPLAY=:93
Xvfb :93 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
drive() { timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; }
ini() { tr -d '\r' < "$OUT/$1/Data/phosphor.ini" | awk -F' *= *' -v k="$2" '$0=="[default]"{d=1;next} /^\[/{d=0} d&&$1==k{sub(/ *;.*/, "", $2); print $2}'; }
# $1 folder, $2 line: opens the Resolution list, takes its picture, picks that line (from 0; the Experimental one starts with Auto)
choose() {
    printf '[app]\r\n[default]\r\ncrt_model=1\r\nsource_lines=240\r\n' > "$OUT/$1/Data/phosphor.ini"
    (cd "$OUT/$1" && wine Phosphor.exe >/dev/null 2>&1 &); sleep 10
    drive - click 450 66 >/dev/null; sleep 1.5    # CRT filter tab
    drive - click 1668 579 >/dev/null; sleep 0.5  # Resolution
    import -window root "$OUT/$1-list.png" 2>/dev/null
    drive - pick $2 >/dev/null; sleep 1.5
    import -window root "$OUT/$1-picked.png" 2>/dev/null
}
choose app 5
check "Experimental: 480i is in the list and picking it is saved" "[ '$(ini app source_lines)' = 480 ] && [ '$(ini app interlaced)' = 1 ]"
drive - click 1668 579 >/dev/null; sleep 0.5
drive - pick 4 >/dev/null; sleep 1.5
check "480p turns it off again" "[ '$(ini app source_lines)' = 480 ] && [ '$(ini app interlaced)' = 0 ]"
wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
choose app-stable 4
check "Stable: the list goes from 480p to 720p" "[ '$(ini app-stable source_lines)' = 720 ] && [ '$(ini app-stable interlaced)' = 0 ]"
wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
