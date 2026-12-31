#!/usr/bin/env bash
# "Not a game" and its two ways back (0.55), under Wine on a 4K screen at 300%: Undo, on the same button right after the
# click, and "Hidden programs" above the game list, there only while something is hidden.
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/hidden-programs}")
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
trap 'wine taskkill /f /im Phosphor.exe /im courier.exe /im harbor.exe /im notepad.exe >/dev/null 2>&1; kill $XPID 2>/dev/null' EXIT
sleep 1
wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
drive() { timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; sleep 1; }
shot() { import -window root "$OUT/$1.png" 2>/dev/null; }
hidden() { grep -qiE '^not_games *=.*courier\.exe' "$APP/Data/phosphor.ini"; }
button() { drive - click 1824 396 >/dev/null; }   # the card's button: Not a game, then Undo
printf 'mode=portable\r\nbackup=\r\n' > "$APP/Data/install.ini"
printf '[app]\r\noled_care=0\r\n[default]\r\nsource_lines=240\r\n' > "$APP/Data/phosphor.ini"

(cd "$OUT/game" && wine courier.exe --seconds 600 >/dev/null 2>&1 &)
sleep 4
(cd "$APP" && wine Phosphor.exe >/dev/null 2>&1 &)
sleep 8
shot 1-found
drive - click 1896 561 >/dev/null
check "nothing hidden: no link to a list" "! timeout 30 wine '$OUT/uidrive.exe' Phosphor wait >/dev/null 2>&1"
button; shot 2-hidden
check "Not a game hides the program" "hidden"
button; shot 3-undone
check "the same button undoes it" "! hidden"
button
check "it was found again, so it can be hidden again" "hidden"
drive - click 744 66 >/dev/null; drive - click 168 66 >/dev/null; shot 4-came-back
button
check "after leaving the tab the card is free for the next game" "hidden"
drive - click 1896 561 >/dev/null
drive Phosphor wait > "$OUT/list.txt"; shot 5-list
check "Hidden programs lists it" "grep -q 'Hidden programs' '$OUT/list.txt' && grep -qi 'courier.exe' '$OUT/list.txt'"
drive Phosphor button 1000 >/dev/null
check "a click on it there shows it again" "! hidden"
drive Phosphor button 1 >/dev/null; shot 6-shown-again
button
check "and the card has it back" "hidden"
button
drive - doubleclick 1824 396 >/dev/null
check "a double-click hides it, too" "hidden"
button

# Undo stays Undo when Phosphor comes back to the front and another program could take the card.
cp "$OUT/game/courier.exe" "$OUT/game/harbor.exe"
(cd "$OUT/game" && wine harbor.exe --seconds 600 >/dev/null 2>&1 &)
sleep 5; shot 7-harbor
button
check "one of the two programs is hidden" "grep -qiE '^not_games *=.*(harbor|courier)' '$APP/Data/phosphor.ini'"
(wine notepad >/dev/null 2>&1 &); sleep 3
drive - focus Notepad >/dev/null; drive - focus PhosphorMainWindow >/dev/null; shot 8-back
button
check "back in Phosphor, the button still undoes it, and hides nothing else" "! grep -qiE '^not_games *=.*(harbor|courier)' '$APP/Data/phosphor.ini'"
exit $fail
