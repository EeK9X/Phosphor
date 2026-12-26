#!/usr/bin/env bash
# Quitting Phosphor switches the filter off in a running game, and opening it again brings it back.
# 0.13: a game started with the app closed waits for it. 0.31 removed "Filter after Phosphor quits": an old
# [app] filter_when_closed = 1 no longer keeps the filter without the app.
# A stand-in app (fakeapp.exe) opens the control block; the Direct3D 11 stand-in game loads phosphor_dx.dll.
# Checks the log and the picture (scanlines or flat bars) for a clean quit, a reopen and a crash.
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/quit}")
BIN=$(pwd)/build/win
mkdir -p "$OUT" /run/user/0 2>/dev/null
export WINEDEBUG=-all
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
x86_64-w64-mingw32-g++-posix -O2 -std=c++17 -municode tests/fakeapp.cpp -o "$OUT/fakeapp.exe" -static -luser32 || exit 1
cp "$BIN/dx11game.exe" "$BIN/phosphor_dx.dll" "$OUT/"
cat > "$OUT/phosphor.ini" <<INI
[default]
source_lines = 120
mask = 1
mask_strength = 0.5
INI
WINCONFIG="Z:$(echo "$OUT/phosphor.ini" | tr '/' '\\')"
rm -f "$OUT/phosphor.log" "$OUT"/*.png
Xvfb :95 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
spread() { convert "$OUT/$1.png" -crop 1x48+1200+120 +repage -colorspace gray -format "%[fx:maxima-minima]" info:; }
snap() { import -display :95 -window root "$OUT/$1.png" 2>/dev/null; }
app() { (cd "$OUT" && DISPLAY=:95 wine fakeapp.exe "$@" > "$OUT/fakeapp.txt" 2>/dev/null &); }
game() { (cd "$OUT" && DISPLAY=:95 PHOSPHOR_CONFIG="$WINCONFIG" timeout 120 wine dx11game.exe --frames 1000000 \
          --load phosphor_dx.dll --load-at 2 >/dev/null 2>&1 &); }
# Waits up to 40 s for a line in the log (the stand-in app stays open for 26 s).
logged() { for _ in $(seq 160); do grep -q "$1" "$OUT/phosphor.log" 2>/dev/null && return 0; sleep 0.25; done; return 1; }

# Takes the picture once the filter shows in it, or after 20 s: on a slow machine the first filtered frame takes a while.
snap_filtered() {
    for _ in $(seq 40); do
        snap "$1"; awk "BEGIN{exit !($(spread "$1") > 0.15)}" && return
        sleep 0.5
    done
}

# 1. Clean quit, then reopen
app 26; sleep 3
game; snap_filtered open1
logged 'Filter off: Phosphor was closed'; sleep 1; snap quit1
app 30; snap_filtered reopen1
pkill -f dx11game.exe; pkill -f fakeapp.exe; sleep 2
cp "$OUT/phosphor.log" "$OUT/clean.log" 2>/dev/null; rm -f "$OUT/phosphor.log"
# 2. Crash (guiWindow left set)
app 26 --crash; sleep 3
game; snap_filtered open2
logged 'Filter off: Phosphor was closed'; sleep 1; snap crash2
pkill -f dx11game.exe; pkill -f fakeapp.exe; sleep 2
cp "$OUT/phosphor.log" "$OUT/crash.log" 2>/dev/null; rm -f "$OUT/phosphor.log"
# 3. Game started with the app closed (0.13 default): no filter until the app opens
game; sleep 8; snap noapp3
app 30; snap_filtered appopen3
pkill -f dx11game.exe; pkill -f fakeapp.exe; sleep 2
cp "$OUT/phosphor.log" "$OUT/noapp.log" 2>/dev/null; rm -f "$OUT/phosphor.log"
# 4. An old "Filter after Phosphor quits" value (removed in 0.31): still no filter without the app, off after a quit
printf '[app]\nfilter_when_closed = 1\n' >> "$OUT/phosphor.ini"
game; sleep 8; snap optin4
app 5; sleep 9; snap optquit4
pkill -f dx11game.exe; pkill -f fakeapp.exe; sleep 2
cp "$OUT/phosphor.log" "$OUT/optin.log" 2>/dev/null
pkill -f fakeapp.exe
rm -f "$OUT/phosphor.log"
# 5. Off with Ctrl+F10 in the game, then on again with the app's switch (0.6: the switch did nothing after the shortcut,
#    because the filter's own saved state was still on). The app keeps the shortcut's state, then sends "on".
sed -i '/filter_when_closed/d' "$OUT/phosphor.ini"
game; logged 'Filter waiting'
app 60 --ctrl-f10 4 --switch-on 15 dx11game.exe
logged 'Filter off (shortcut'; sleep 1; snap keyoff5
logged 'Filter on (Phosphor app)'; sleep 1; snap appon5
pkill -f dx11game.exe; pkill -f fakeapp.exe; sleep 2
cp "$OUT/fakeapp.txt" "$OUT/shortcut-app.txt"
cp "$OUT/phosphor.log" "$OUT/shortcut.log" 2>/dev/null; rm -f "$OUT/phosphor.log"
# 6. Hold to compare (Ctrl+F6, 0.43): no filter while the keys are held, back when they're let go
game; logged 'Filter waiting'
app 60 --hold-ctrl-f6 12; snap_filtered before6
for _ in $(seq 60); do snap held6; awk "BEGIN{exit !($(spread held6) < 0.05)}" && break; sleep 0.25; done
sleep 9; snap after6
pkill -f dx11game.exe; pkill -f fakeapp.exe; sleep 2
cp "$OUT/phosphor.log" "$OUT/compare.log" 2>/dev/null
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null

for s in open1 quit1 reopen1 open2 crash2 noapp3 appopen3 optin4 optquit4 keyoff5 appon5 before6 held6 after6; do echo "$s spread $(spread $s)"; done
check "filter on while the app is open" "awk 'BEGIN{exit !($(spread open1) > 0.15)}'"
check "filter off after a clean quit" "awk 'BEGIN{exit !($(spread quit1) < 0.05)}'"
check "filter back when the app opens again" "awk 'BEGIN{exit !($(spread reopen1) > 0.15)}'"
check "log: off on quit, back on reopen" "grep -q 'Filter off: Phosphor was closed' '$OUT/clean.log' && grep -q 'Filter back on' '$OUT/clean.log'"
check "filter on before the crash" "awk 'BEGIN{exit !($(spread open2) > 0.15)}'"
check "filter off after the app crashed" "awk 'BEGIN{exit !($(spread crash2) < 0.05)}' && grep -q 'Filter off: Phosphor was closed' '$OUT/crash.log'"
check "no filter in a game started with the app closed" "awk 'BEGIN{exit !($(spread noapp3) < 0.05)}' && grep -q 'Filter waiting' '$OUT/noapp.log'"
check "filter switches on when the app opens" "awk 'BEGIN{exit !($(spread appopen3) > 0.15)}' && grep -q 'Filter back on' '$OUT/noapp.log'"
check "old filter_when_closed: no filter with the app closed" "awk 'BEGIN{exit !($(spread optin4) < 0.05)}'"
check "old filter_when_closed: filter off after the app quits" "awk 'BEGIN{exit !($(spread optquit4) < 0.05)}' && ! grep -q 'the filter stays' '$OUT/optin.log'"
check "Ctrl+F10 in the game turns the filter off" "awk 'BEGIN{exit !($(spread keyoff5) < 0.05)}' && grep -q 'Filter off (shortcut' '$OUT/shortcut.log'"
check "the app sees the new state when it is told of Ctrl+F10" "grep -q 'shortcut filter=0' '$OUT/shortcut-app.txt'"
check "the app's switch turns it on again after Ctrl+F10" "awk 'BEGIN{exit !($(spread appon5) > 0.15)}' && grep -q 'Filter on (Phosphor app)' '$OUT/shortcut.log'"
check "holding Ctrl+F6 shows the game without the filter, letting go brings it back" "awk 'BEGIN{exit !($(spread before6) > 0.15 && $(spread held6) < 0.05 && $(spread after6) > 0.15)}'"
check "holding Ctrl+F6 doesn't switch the filter off" "! grep -q 'Filter off (shortcut' '$OUT/compare.log'"
echo "--- logs"; cat "$OUT/clean.log" "$OUT/crash.log" "$OUT/noapp.log" "$OUT/optin.log" 2>/dev/null | grep -v "Filter cost"
exit $fail
