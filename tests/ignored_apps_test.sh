#!/usr/bin/env bash
# "Ignore" and "Ignored apps" (0.58), under Wine on a 4K screen at 300%: the check box beside a program's name takes it off
# the top row and, unchecked, brings it back; the window lists the person's own apps and the built-in ones, and each can
# be unchecked, added or brought back by adding it as a game.
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/ignored-apps}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
APP=$OUT/app
rm -rf "$OUT"
mkdir -p "$APP/Data" "$APP/Profiles" "$OUT/game" /run/user/0 2>/dev/null
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
export WINEDEBUG=-all PHOSPHOR_TEST_NO_AUTO_CHECK=1 DISPLAY=:96
cp dist/Phosphor-$VERSION/* "$APP/"
cp build/win/dx11game.exe "$OUT/game/courier.exe"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32 || exit 1
Xvfb :96 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
trap 'wine taskkill /f /im Phosphor.exe /im courier.exe /im harbor.exe /im notepad.exe /im obs64.exe >/dev/null 2>&1; kill $XPID 2>/dev/null' EXIT
sleep 1
wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
fail=0
check() {   # waits up to 10 s: a slow machine may still be writing the file it looks at
    for _ in $(seq 20); do eval "$2" && echo "PASS $1" && return; sleep 0.5; done
    echo "FAIL $1"; fail=1
}
drive() { timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; sleep 1; }
shot() { import -window root "$OUT/$1.png" 2>/dev/null; }
app() { tr -d '\r' < "$APP/Data/phosphor.ini" | sed -n "s/^$1 *= *//p"; }
ignored() { app not_games | grep -qi "$1"; }
state() { drive - state "$1"; }
printf 'mode=portable\r\nbackup=\r\n' > "$APP/Data/install.ini"
printf '[app]\r\noled_care=0\r\n[default]\r\nsource_lines=240\r\n' > "$APP/Data/phosphor.ini"

(cd "$OUT/game" && wine courier.exe --seconds 600 >/dev/null 2>&1 &)
sleep 4
(cd "$APP" && wine Phosphor.exe >/dev/null 2>&1 &)
sleep 8
shot 1-found
check "a program that comes up has an Ignore box, unchecked" "state IGNORE | grep -q '^off'"
drive - press IGNORE >/dev/null; shot 2-ignored
check "Ignore saves it and stays there, checked" "ignored courier.exe && state IGNORE | grep -q '^on'"
check "an ignored program has no Filter switch" "state NOW_ON | grep -q 'not shown'"
drive - press IGNORE >/dev/null; shot 3-back
check "unchecking it brings the program back" "! ignored courier.exe && state IGNORE | grep -q '^off' && state NOW_ON | grep -q '^off'"
drive - press2 IGNORE >/dev/null
check "a double-click is one click" "ignored courier.exe"
drive - press TAB_OPTIONS >/dev/null; drive - press TAB_GAMES >/dev/null; shot 4-tab-left
check "after leaving the tab the row is free for the next game" "state IGNORE | grep -q 'not shown'"

# The window: own apps first, the built-in groups closed.
drive - press IGNORED >/dev/null
drive Phosphor expect "Ignored apps" 0 > "$OUT/list.txt"; shot 5-list
check "Ignored apps lists it under Added by you" "grep -q 'Added by you' '$OUT/list.txt' && grep -qi 'courier.exe' '$OUT/list.txt' && grep -q 'Built in' '$OUT/list.txt'"
check "the built-in groups start closed" "! grep -qi 'obs64.exe' '$OUT/list.txt'"
drive Phosphor button 1000 >/dev/null
check "unchecked there, it isn't ignored" "! ignored courier.exe"
drive Phosphor button 1000 >/dev/null
check "and can be checked again before the window closes" "ignored courier.exe"
drive Phosphor button 1000 >/dev/null
# A built-in one: open each group until it shows.
GROUP=; for g in 0 1 2 3 4 5 6 7 8 9; do
    drive Phosphor button $((2000 + g)) >/dev/null
    drive Phosphor expect "Ignored apps" 0 > "$OUT/group.txt"
    if grep -qi 'obs64.exe' "$OUT/group.txt"; then GROUP=$g; break; fi
    drive Phosphor button $((2000 + g)) >/dev/null
done
shot 6-group
check "a built-in group opens (group $GROUP)" "[ -n '$GROUP' ]"
INDEX=$(grep -io '[a-z0-9_ .+-]*\.exe' "$OUT/group.txt" | grep -vi courier | grep -in 'obs64.exe' | head -1 | cut -d: -f1)
drive Phosphor button $((3000 + GROUP * 100 + INDEX - 1)) >/dev/null; shot 7-unchecked
check "a built-in app can be unchecked" "app not_ignored | grep -qi '^obs64.exe$' && ! ignored obs64.exe"

# Add app: a file of its own.
drive Phosphor button 450 >/dev/null
cp "$OUT/game/courier.exe" "$OUT/game/harbor.exe"
drive "Add an app to ignore" save-as "Z:$(tr / '\\' <<< "$OUT/game/harbor.exe")" >/dev/null
sleep 1; shot 8-added
check "Add app adds a program" "ignored harbor.exe"
drive Phosphor button 1 >/dev/null; shot 9-closed
check "the app unchecked there is back on the top row" "state IGNORE | grep -q '^off'"

# Ignored programs never take the row; adding one as a game takes it off the list.
(cd "$OUT/game" && wine harbor.exe --seconds 600 >/dev/null 2>&1 &)
sleep 5; shot 10-harbor
drive - press IGNORE >/dev/null
check "the row held the program that isn't ignored" "ignored courier.exe"
drive - press ADD >/dev/null
drive "Add a game to Phosphor" save-as "Z:$(tr / '\\' <<< "$OUT/game/harbor.exe")" >/dev/null
sleep 2; shot 11-added-as-game
check "adding an ignored program as a game takes it off the list" "grep -qi 'harbor.exe' '$APP/Data/games.txt' && ! ignored harbor.exe"
exit $fail
