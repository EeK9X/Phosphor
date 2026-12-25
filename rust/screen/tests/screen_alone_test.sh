#!/usr/bin/env bash
# The screen copy without the app, under Wine: a small program (drive.cpp) starts it and talks to it as the app does, a
# window over the whole screen (../../../tests/fullscreen_app.cpp) is the old game, and a test card stands in for the
# screen, which Wine can't copy. The filter itself: ../../../tests/screen_test.sh.
# Start it with ../../test.sh screen_alone_test. Needs: wine, xvfb, ../../build.sh games, and ../../../build.sh windows for
# the installed version's screen copy.
set -uo pipefail
cd "$(dirname "$0")/../../.."
OUT=$(realpath -m "${1:-build/test/screen-alone}")
export WINEDEBUG=-all DISPLAY=:92
rm -rf "$OUT"
mkdir -p "$OUT/app/Data/Profiles" "$OUT/game" "$OUT/guarded/EasyAntiCheat" "$OUT/old/Data"
G="x86_64-w64-mingw32-g++-posix -O2 -municode -static -s"
$G -mwindows tests/fullscreen_app.cpp -o "$OUT/game/oldgame.exe" -luser32 -lgdi32 &
$G rust/screen/tests/drive.cpp -o "$OUT/drive.exe" -luser32 &
wait
cp "$OUT/game/oldgame.exe" "$OUT/guarded/guarded.exe"
cp build/rust/phosphor_rust_screen.exe "$OUT/app/"
cp build/win/phosphor_screen.exe "$OUT/old/"
for n in dwmapi dxgi d3d11 dcomp version; do echo "not a DLL" > "$OUT/app/$n.dll"; done
# Look for those first, as Windows does; Wine prefers its own.
export WINEDLLOVERRIDES="mscoree,mshtml=;dwmapi,dxgi,d3d11,dcomp,version=n,b"
D=$OUT/app/Data
printf '[default]\r\nsource_lines=240\r\n[app]\r\ntest.filter_without_app=1\r\noled_care=0\r\n' > "$D/phosphor.ini"
printf '[app]\r\n' > "$OUT/old/Data/phosphor.ini"
printf '[profile]\r\nsource_lines=200\r\n' > "$D/Profiles/oldgame.exe.ini"
Xvfb :92 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
trap 'kill $XPID 2>/dev/null' EXIT
sleep 1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
drive() { wine "$OUT/drive.exe" "$@" 2>/dev/null | tr -d '\r'; }
until_() { for _ in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }   # half seconds, condition
log() { cat "$D/phosphor.log" 2>/dev/null; }
app() { (cd "$OUT/app" && env "${@:3}" PHOSPHOR_SCREEN_TEST_SOURCE=1 wine ../drive.exe app phosphor_rust_screen.exe "$1" "$2" >/dev/null 2>&1 &); }
stop() { wine taskkill /f /im "$1" >/dev/null 2>&1; }
running() { [ "$(drive pid phosphor_rust_screen.exe)" != 0 ]; }
shown() { drive look | grep -q '^overlay shown'; }

# An old game: found, let go of, named again; it ends; the app ends.
(cd "$OUT/game" && wine oldgame.exe 60 >/dev/null 2>&1 &)
sleep 2
pid=$(drive pid oldgame.exe)
app "$pid" 100
check "an old game in full screen: the filter comes on" "until_ 30 shown"
drive look
check "it covers the game's screen" "drive look | grep -q '^overlay shown 0,0 1280x720'"
check "with the game's own settings" "log | grep -q 'settings of oldgame.exe'"
check "files next to it that are named like Windows' DLLs change nothing" "log | grep -q 'swap chain 1280x720 ready'"
(cd "$OUT/app" && PHOSPHOR_SCREEN_TEST_SOURCE=1 timeout 10 wine phosphor_rust_screen.exe >/dev/null 2>&1)
check "a second one ends at once" "[ $? = 0 ]"
drive game 0
check "switched off: the filter goes" "until_ 6 '! shown'"
check "and the program stays" running
drive game "$pid"
check "switched on again: the filter is back" "until_ 20 shown"
stop oldgame.exe
check "the game ends: the filter goes by itself" "until_ 6 '! shown'"
sleep 2
idle=$(drive cpu phosphor_rust_screen.exe 5)
echo "processor time in 5 s without the game in front: $idle"
check "at rest it uses next to nothing" "awk 'BEGIN { exit !(${idle% ms} <= 20) }'"
stop drive.exe
check "the app ends, however: so does the screen copy" "until_ 10 '! running'"
log > "$OUT/game.log"
rm -f "$D/phosphor.log"

# The copy breaks off, as when the graphics driver restarts.
(cd "$OUT/game" && wine oldgame.exe 40 >/dev/null 2>&1 &)
sleep 2
app "$(drive pid oldgame.exe)" 30 PHOSPHOR_SCREEN_TEST_LOST=1
check "the copy breaks off: it starts again by itself" "until_ 50 '[ \$(log | grep -c \"Screen copy started\") = 2 ]'"
check "and the filter is back" "until_ 20 '[ \$(log | grep -c \"overlay shown\") = 2 ]' && shown"
drive close PhosphorRustScreenOverlay
check "asked to close, it ends" "until_ 10 '! running'"
log > "$OUT/lost.log"
rm -f "$D/phosphor.log"
stop drive.exe

(cd "$OUT/app" && PHOSPHOR_SCREEN_TEST_SOURCE=1 timeout 10 wine phosphor_rust_screen.exe --parent 4000000 --game 1 >/dev/null 2>&1)
check "without its app it doesn't stay" "[ $? = 0 ] && ! log | grep -q running"

# The installed version's screen copy runs.
(cd "$OUT/old" && PHOSPHOR_SCREEN_TEST_SOURCE=1 wine ../drive.exe app phosphor_screen.exe 0 14 >/dev/null 2>&1 &)
until_ 10 '[ "$(drive pid phosphor_screen.exe)" != 0 ]'; sleep 1
app "$(drive pid oldgame.exe)" 8
sleep 3
check "next to the installed version's screen copy it stays off" "log | grep -q 'so this one stays off' && ! log | grep -q started"
stop oldgame.exe; stop phosphor_screen.exe; until_ 20 '! running'
log > "$OUT/other.log"
rm -f "$D/phosphor.log"

(cd "$OUT/guarded" && wine guarded.exe 12 >/dev/null 2>&1 &)
sleep 2
app "$(drive pid guarded.exe)" 6
sleep 3
check "a game with anti-cheat is left alone" "log | grep -q 'so it is left alone' && ! log | grep -q started"
log > "$OUT/guarded.log"
exit $fail
