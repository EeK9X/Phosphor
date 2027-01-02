#!/usr/bin/env bash
# Old games through the screen copy (0.43, Experimental) under Wine: the Experimental Phosphor.exe with a stand-in
# DirectDraw game that fills the screen. Off by default; switched on, phosphor_screen.exe runs for the listed game with
# the game's own settings, and stops when the game ends. Nothing is loaded into the game. A game that isn't listed, or
# has anti-cheat next to it, is left alone. Wine can't copy the screen, so the filter draws its test card;
# tests/windows/old_games_test.ps1 checks the real picture on Windows.
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows && ./build.sh experimental
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/old}")
DIST=dist/Phosphor-$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)-experimental   # by version: an older build may be there too
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" "$OUT/game" /run/user/0 2>/dev/null
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
export WINEDEBUG=-all PHOSPHOR_TEST_NO_AUTO_CHECK=1 DISPLAY=:95
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
cp "$DIST"/* "$OUT/app/"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/oldgame.cpp -o "$OUT/game/oldgame.exe" -static -lddraw -ldxguid -luser32 || exit 1
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32 || exit 1
WINGAME="Z:$(echo "$OUT/game/oldgame.exe" | tr '/' '\\')"
D="$OUT/app/Data"
Xvfb :95 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 3
wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1

running() { wine tasklist 2>/dev/null | grep -qi phosphor_screen.exe; }
value() { tr -d '\r' < "$D/phosphor.ini" | sed -n "s/^$1 *= *//p" | head -1; }
stop() { wine taskkill /f /im "$1" >/dev/null 2>&1; }
run() {  # $1 name, $2 exp.old_games, $3 listed (1/0)
    rm -f "$D/phosphor.log"
    printf '[default]\r\nsource_lines=240\r\n[app]\r\nexp.old_games=%s\r\n' "$2" > "$D/phosphor.ini"
    printf '# games\r\n' > "$D/games.txt"
    mkdir -p "$OUT/app/Profiles"
    printf '[profile]\r\nsource_lines=200\r\n' > "$OUT/app/Profiles/oldgame.exe.ini"
    [ "$3" = 1 ] && printf '133000000000000000\t%s\tOld game\r\n' "$WINGAME" >> "$D/games.txt"
    # The game first: Wine doesn't tell other programs about a new window in front, so Phosphor looks when it starts.
    (cd "$OUT/game" && wine oldgame.exe 60 ${4:-} > "$OUT/$1.txt" 2>/dev/null &)
    sleep 4
    (cd "$OUT/app" && PHOSPHOR_SCREEN_TEST_SOURCE=1 wine Phosphor.exe >/dev/null 2>&1 &)
    sleep 12
    running && touch "$OUT/$1.ran"
}
finish() {
    stop oldgame.exe; sleep 4
    running && touch "$OUT/$1.stayed"
    stop Phosphor.exe; sleep 2
    cp "$D/phosphor.log" "$OUT/$1.log" 2>/dev/null || touch "$OUT/$1.log"
}
run on 1 1 --front; finish on
run off 0 1; finish off
run unlisted 1 0; finish unlisted
mkdir "$OUT/game/EasyAntiCheat"
run anticheat 1 1; finish anticheat
rmdir "$OUT/game/EasyAntiCheat"
# The switch on Options (five rows in the Experimental build, 36 apart).
run switch 0 1
stop oldgame.exe; sleep 3
timeout 30 wine "$OUT/uidrive.exe" - press TAB_OPTIONS >/dev/null 2>&1; sleep 1
import -window root -crop 2240x2000+800+140 "$OUT/options.png" 2>/dev/null
timeout 30 wine "$OUT/uidrive.exe" - press OPT_OLDGAMES >/dev/null 2>&1; sleep 1
switched=$(value exp.old_games)
finish switch
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null

cat "$OUT/on.txt" "$OUT/on.log"
check "the stand-in draws with DirectDraw" "grep -q 'DirectDraw .* borderless' '$OUT/on.txt'"
check "on: the screen copy starts for the old game" "[ -e '$OUT/on.ran' ] && grep -q 'Screen copy started.*OldGame' '$OUT/on.log'"
check "it uses the game's own settings" "grep -q 'settings of oldgame.exe' '$OUT/on.log'"
check "nothing is loaded into the game" "! grep -q '^\[oldgame.exe\]' '$OUT/on.log'"
check "it stops when the game ends" "[ ! -e '$OUT/on.stayed' ]"
check "off (the default): the screen copy doesn't run" "[ ! -e '$OUT/off.ran' ]"
check "a game Phosphor isn't on for is left alone" "[ ! -e '$OUT/unlisted.ran' ]"
check "a game with anti-cheat is left alone" "[ ! -e '$OUT/anticheat.ran' ]"
check "Options, DirectX 8 and older switches it on" "[ '$switched' = 1 ]"
exit $fail
