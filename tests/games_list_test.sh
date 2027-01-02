#!/usr/bin/env bash
# The game list (0.48), under Wine on a 4K screen at 300%.
# Part 1: two listed games with the same file name. Remove takes the selected one and keeps the look they share; removing
#   the last one deletes the look.
# Part 2: a listed game that has anti-cheat now is left out of the Vulkan loader's list. One whose anti-cheat shows only
#   while it runs leaves Phosphor's list, and its look stays.
# Part 3: a game that is still open from before an update. A game started after the update gets the filter, and the new
#   Phosphor leaves the old game's control block alone.
# Part 4: anti-cheat shows up in a game that has the filter already: the filter stops there.
# Part 5: games that have vulkan-1.dll loaded but draw with OpenGL or Direct3D 11, as Godot games do on a card without Vulkan.
# Part 6: the game card when the filter can't draw in a game.
# Part 7: games that start while Phosphor is open and get their graphics API seconds after their window.
# Part 8: the game card when the filter hasn't shown, and Save report after the game has closed.
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/games-list}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
APP=$OUT/app
rm -rf "$OUT"
mkdir -p "$APP/Data" "$APP/Profiles" "$OUT"/{one,two,online/BattlEye,hidden,conker,dx11} /run/user/0 2>/dev/null
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
export WINEDEBUG=-all PHOSPHOR_TEST_NO_AUTO_CHECK=1 DISPLAY=:93
cp dist/Phosphor-$VERSION/* "$APP/"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32 || exit 1
x86_64-w64-mingw32-g++-posix -O2 -municode -mwindows tests/fakegame.cpp src/layer/status.cpp -o "$OUT/hidden/hidden.exe" -static -luser32 -lgdi32 || exit 1
cp "$OUT/hidden/hidden.exe" "$OUT/conker/conker.exe"
echo 'int x(void) { return 1; }' > "$OUT/dll.c"
x86_64-w64-mingw32-gcc -shared "$OUT/dll.c" -o "$OUT/hidden/BEClient_x64.dll"   # by name only
cp build/win/dx11game.exe "$OUT/dx11/"
Xvfb :93 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
trap 'kill $XPID 2>/dev/null' EXIT
sleep 1
wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
fail=0
check() {   # waits up to 10 s: a slow machine may still be writing the file it looks at
    for _ in $(seq 20); do eval "$2" && echo "PASS $1" && return; sleep 0.5; done
    echo "FAIL $1"; fail=1
}
drive() { timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; sleep 1; }
start() { (cd "$APP" && wine Phosphor.exe >/dev/null 2>&1 &); sleep "${1:-8}"; }
quit() { wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2; }
settle() { for _ in $(seq 60); do eval "$1" && return; sleep 0.5; done; }   # up to 30 s
win() { echo "Z:$(tr / '\\' <<< "$1")"; }
list() { local g; for g in "$@"; do printf '1\t%s\t%s\r\n' "$(win "$OUT/$g")" "$g"; done > "$APP/Data/games.txt"; }
listed() { grep -qF "$(win "$OUT/$1")" "$APP/Data/games.txt"; }
loader() { grep -q "$1" "$APP/Data/vk_loader_settings.json" 2>/dev/null; }
row() { drive - press "ROW+$1" >/dev/null; }   # the list's n-th row (0: Default settings)
printf 'mode=portable\r\nbackup=\r\n' > "$APP/Data/install.ini"
printf '[app]\r\noled_care=0\r\n[default]\r\nsource_lines=120\r\n' > "$APP/Data/phosphor.ini"

# ---- part 1
list one/game.exe two/game.exe
printf '[profile]\r\nglow=0.5\r\n' > "$APP/Profiles/game.exe.ini"
start
row 2
drive - press REMOVE >/dev/null
drive Phosphor button 100 > "$OUT/remove-shared.txt"
settle "! listed two/game.exe"
check "same file name: Remove says the settings stay" "grep -q 'Remove two/game.exe' '$OUT/remove-shared.txt' && grep -q 'Its profiles stay' '$OUT/remove-shared.txt'"
check "same file name: the selected game is the one removed" "listed one/game.exe && ! listed two/game.exe"
check "same file name: the shared look stays" "grep -q 'glow=0.5' '$APP/Profiles/game.exe.ini'"
row 1
drive - press REMOVE >/dev/null
drive Phosphor button 100 > "$OUT/remove-last.txt"
settle "! listed one/game.exe && [ ! -e '$APP/Profiles/game.exe.ini' ]"
check "the last game with that name: Remove deletes the look" "grep -q 'deletes its saved profile' '$OUT/remove-last.txt' && ! listed one/game.exe && [ ! -e '$APP/Profiles/game.exe.ini' ]"
quit

# ---- part 2
list one/game.exe online/online.exe hidden/hidden.exe
printf '[profile]\r\nglow=0.5\r\n' > "$APP/Profiles/hidden.exe.ini"
start
import -window root "$OUT/anti-cheat-row.png" 2>/dev/null
check "anti-cheat next to a listed game: not on the Vulkan loader's list" "loader game.exe && ! loader online.exe"
check "anti-cheat next to a listed game: it stays on Phosphor's list" "listed online/online.exe"
check "before it runs, the other game is on both lists" "loader hidden.exe && listed hidden/hidden.exe"
quit
(cd "$OUT/hidden" && wine "$(win "$OUT/hidden/hidden.exe")" --dll BEClient_x64.dll >/dev/null 2>&1 &)
drive - focus FakeGame >/dev/null   # waits for its window
start   # Wine doesn't tell Phosphor about a game that comes up later
import -window root "$OUT/anti-cheat-running.png" 2>/dev/null
check "anti-cheat in a running game: it leaves both lists" "! loader hidden.exe && ! listed hidden/hidden.exe && loader game.exe"
check "anti-cheat in a running game: its look stays" "[ -f '$APP/Profiles/hidden.exe.ini' ]"
wine taskkill /f /im hidden.exe >/dev/null 2>&1
quit

# ---- part 3, on a plain screen: Direct3D 11 fails under Wine on one that was at 300%
wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 96 /f >/dev/null 2>&1
sleep 4; kill $XPID; wait $XPID 2>/dev/null
Xvfb :93 -screen 0 1920x1080x24 >/dev/null 2>&1 &
XPID=$!
sleep 2
list conker/conker.exe dx11/dx11game.exe
rm -f "$APP/Data/phosphor.log"
(cd "$OUT/conker" && wine "$(win "$OUT/conker/conker.exe")" --layer --before-update >/dev/null 2>&1 &)
settle "[ -f '$OUT/conker/fakegame.log' ]"
start
import -window root "$OUT/before-update.png" 2>/dev/null
(cd "$OUT/dx11" && timeout 100 wine "$(win "$OUT/dx11/dx11game.exe")" --frames 1000000 --load "$(win "$APP/phosphor_dx.dll")" --load-at 2 >/dev/null 2>&1 &)
settle "grep -q 'Filter o[fn].*Phosphor app\|loaded. Filter on' '$APP/Data/phosphor.log' 2>/dev/null"; sleep 4
cp "$APP/Data/phosphor.log" "$OUT/" 2>/dev/null
check "a game started after the update has the filter" "grep -q 'dx11game.exe.*loaded. Filter on' '$OUT/phosphor.log' && ! grep -q 'Filter waiting' '$OUT/phosphor.log'"
check "the game from before the update is left alone" "! grep -q 'old block changed' '$OUT/conker/fakegame.log'"

# ---- part 4: the filter is in a game when Phosphor finds anti-cheat there
wine taskkill /f /im conker.exe >/dev/null 2>&1
quit
mkdir "$OUT/dx11/BattlEye"
start
settle "grep -q 'Filter off: this game uses anti-cheat' '$APP/Data/phosphor.log'"
check "anti-cheat in a game that has the filter: the filter stops" "grep -q 'dx11game.exe.*Filter off: this game uses anti-cheat' '$APP/Data/phosphor.log'"
wine taskkill /f /im dx11game.exe >/dev/null 2>&1
quit

# ---- part 5: until 0.51.0, vulkan-1.dll alone counted as a Vulkan game, and the filter never went in
rmdir "$OUT/dx11/BattlEye"
mkdir "$OUT/gl"; cp build/win/glgame.exe "$OUT/gl/"
list gl/glgame.exe dx11/dx11game.exe
for g in gl/glgame.exe dx11/dx11game.exe; do
    rm -f "$APP/Data/phosphor.log"
    (cd "$OUT/${g%/*}" && timeout 100 wine "$(win "$OUT/$g")" --frames 1000000 --load vulkan-1.dll --load-early >/dev/null 2>&1 &); sleep 6
    start 4
    settle "grep -q '${g#*/}.* ready' '$APP/Data/phosphor.log'"
    check "${g#*/} with vulkan-1.dll loaded gets the filter" "grep -q '${g#*/}.* ready' '$APP/Data/phosphor.log'"
    wine taskkill /f /im "${g#*/}" >/dev/null 2>&1
    quit
done
red() { convert "$OUT/card-$1.png" -fuzz 12% -fill white -opaque "#F57878" -fill black +opaque white -format '%[fx:int(mean*w*h)]' info:; }
turns_red() {   # a picture of the card, again until a slow machine shows the warning
    import -window root "$OUT/card-cant-draw.png" 2>/dev/null
    [ "$(red cant-draw)" -gt $(($(red drawing) + 200)) ]
}

# ---- part 6: a game the filter can't draw in; until 0.52.0 the card said "Filter on."
list conker/conker.exe
for state in drawing cant-draw; do
    (cd "$OUT/conker" && wine "$(win "$OUT/conker/conker.exe")" --layer --$state >/dev/null 2>&1 &); sleep 4
    start
    if [ $state = drawing ]; then
        import -window root "$OUT/card-drawing.png" 2>/dev/null
        check "the game card offers no report while the filter draws" "drive - state REPORT | grep -q '^not shown'"
    else check "the game card turns red when the filter can't draw" turns_red; fi
    wine taskkill /f /im conker.exe >/dev/null 2>&1
    quit
done

# ---- part 7: until 0.55.0 Phosphor looked at a game once, as its window came up (slow_start.h)
for g in gl/glgame.exe dx11/dx11game.exe; do cp "build/win/late/${g#*/}" "$OUT/$g"; done
list gl/glgame.exe dx11/dx11game.exe
rm -f "$APP/Data/phosphor.log"
start
for g in gl/glgame.exe dx11/dx11game.exe; do
    (cd "$OUT/${g%/*}" && timeout 100 wine "$(win "$OUT/$g")" --frames 1000000 --slow-start vulkan >/dev/null 2>&1 &)
    settle "grep -q '${g#*/}.* ready' '$APP/Data/phosphor.log'"
    check "${g#*/} gets the filter although its graphics API came late" "grep -q '${g#*/}.* ready' '$APP/Data/phosphor.log'"
    wine taskkill /f /im "${g#*/}" >/dev/null 2>&1
    sleep 2
done
quit

# ---- part 8: a game whose picture Phosphor saw once and never filtered; until 0.54.0 the card said "Filter on."
# Then Save report, after the game has closed: its button under About on the Options tab.
list conker/conker.exe
rm -f "$APP/Data/Phosphor report.txt"
printf '[conker.exe] made up: C:\\\\Users\\\\Somebody Private\\\\x.dll\r\n' >> "$APP/Data/phosphor.log"
(cd "$OUT/conker" && wine "$(win "$OUT/conker/conker.exe")" --layer --one-picture >/dev/null 2>&1 &); sleep 4
start
check "the game card warns when the filter hasn't shown" "drive - state REPORT | grep -q '^off'"   # the button beside its words, which the report below repeats
import -window root "$OUT/card-not-shown.png" 2>/dev/null
wine taskkill /f /im conker.exe >/dev/null 2>&1; sleep 2
drive - press TAB_OPTIONS >/dev/null
drive - press REPORT >/dev/null
settle "[ -s '$APP/Data/Phosphor report.txt' ]"
REPORT="$OUT/report.txt"
tr -d '\r' < "$APP/Data/Phosphor report.txt" > "$REPORT"
import -window root "$OUT/after-report.png" 2>/dev/null
check "Save report: the closed game and what the card said" "grep -q '(conker.exe), closed' '$REPORT' && grep -q \"Games tab: The filter hasn't shown\" '$REPORT'"
check "Save report: version, Windows and the log" "grep -q 'Phosphor: $VERSION' '$REPORT' && grep -q 'System: Windows' '$REPORT' && grep -q 'made up: x.dll' '$REPORT'"
check "Save report: no folder names" "[ -s '$REPORT' ] && ! grep -qE 'Private|[A-Z]:\\\\|$(basename "$HOME")/' '$REPORT'"
quit
[ $fail = 0 ] && echo "All good" || exit 1
