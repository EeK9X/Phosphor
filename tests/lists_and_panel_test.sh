#!/usr/bin/env bash
# Under Wine on a 4K screen at 300%, with a stand-in game running:
#   - a press on the button of an open list closes the list, and the next one opens it again;
#   - when the panel of Pick over the game closes, with Keep, Undo or Esc, the game is in front and Phosphor's window behind it;
#   - starting Phosphor again with the panel open closes the panel, keeps the pick and brings up a window that works;
#   - without the game running, the panel gives way to Phosphor's window as before.
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/lists-and-panel}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" "$OUT/game" /run/user/0 2>/dev/null
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0} WINEDEBUG=-all PHOSPHOR_TEST_NO_AUTO_CHECK=1 DISPLAY=:92
cp dist/Phosphor-$VERSION/* "$OUT/app/"
printf '[app]\r\n[default]\r\ncrt_model=1\r\nsource_lines=240\r\n' > "$OUT/app/Data/phosphor.ini"
printf '1\tZ:%s\tConker\r\n' "$(tr / '\\' <<< "$OUT/game/conker.exe")" > "$OUT/app/Data/games.txt"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32 || exit 1
x86_64-w64-mingw32-g++-posix -O2 -municode -mwindows tests/fakegame.cpp src/layer/status.cpp -o "$OUT/game/conker.exe" -static -luser32 -lgdi32 || exit 1
Xvfb :92 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
trap 'kill $XPID 2>/dev/null' EXIT
sleep 1
wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
drive() { timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; }
soon() { for _ in $(seq 20); do eval "$1" && return; sleep 0.5; done; return 1; }
press() { drive - mouseclick $(($1 * 3)) $(($2 * 3)) >/dev/null; sleep 0.7; }   # in the layout's units
menu() { [ "$(drive - menushown)" = "$1" ]; }
front() { [ "$(drive - front)" = "$1" ]; }
windows() { [ "$(drive - windows | sed 's/ *$//')" = "$1" ]; }
picker() { drive "Pick over the game" expect "Showing:" "$1" >/dev/null; }
model() { tr -d "\r" 2>/dev/null < "$OUT/app/Profiles/conker.exe.ini" | sed -n "s/^crt_model *= *//p"; }
shot() { import -window root "$OUT/$1.png" 2>/dev/null; }

(cd "$OUT/game" && wine conker.exe --layer >/dev/null 2>&1 &)
sleep 3
(cd "$OUT/app" && wine Phosphor.exe >/dev/null 2>&1 &)
soon "drive - visible | grep -q 'main visible'"; sleep 3
press 150 22                                   # CRT filter tab
shot 1-tab

list() {  # $1 name, $2 $3 its button
    press $2 $3
    check "$1: a press opens the list" "menu 'menu open'"
    press $2 $3
    check "$1: a press on its button closes it" "menu 'no menu'"
    press $2 $3
    check "$1: and the next one opens it again" "menu 'menu open'"
    drive - menukeys 27 >/dev/null; sleep 0.5
}
list "Presets" 220 131
list "Resolution" 480 193

over() { press 486 78; soon "front PhosphorPicker" || shot no-panel; picker 493; }   # Pick over the game, CRT models
over
picker 701; sleep 1                            # Sony BVM
picker 490                                     # Keep
check "after Keep the game is in front" "soon 'front FakeGame'"
check "and Phosphor's window is behind it, ready for use" "windows 'FakeGame PhosphorMainWindow'"
check "the pick is saved for the game" "soon '[ \"\$(model)\" = 2 ]'"
shot 2-kept
drive - focus PhosphorMainWindow; sleep 1
over
picker 702; sleep 1
picker 491                                     # Undo
check "after Undo too" "soon 'front FakeGame' && windows 'FakeGame PhosphorMainWindow' && soon '[ \"\$(model)\" = 2 ]'"
drive - focus PhosphorMainWindow; sleep 1
over
drive - key PhosphorPicker 27
check "and after Esc" "soon 'front FakeGame' && windows 'FakeGame PhosphorMainWindow'"

drive - focus PhosphorMainWindow; sleep 1
over
picker 702; sleep 1                            # Trinitron TV
(cd "$OUT/app" && timeout 20 wine Phosphor.exe >/dev/null 2>&1)
check "starting Phosphor again with the panel open brings up its window alone" "soon 'windows \"PhosphorMainWindow FakeGame\"'"
shot 3-again
check "in front, with the pick kept" "front PhosphorMainWindow && [ \"\$(model)\" = 3 ]"
drive - close
check "and it can be closed" "soon \"drive - visible | grep -q 'main hidden'\""
(cd "$OUT/app" && timeout 20 wine Phosphor.exe >/dev/null 2>&1)
soon "front PhosphorMainWindow"

over
wine taskkill /f /im conker.exe >/dev/null 2>&1; sleep 4
picker 490
check "without the game, Keep goes back to Phosphor's window" "soon 'front PhosphorMainWindow' && windows PhosphorMainWindow"
wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
exit $fail
