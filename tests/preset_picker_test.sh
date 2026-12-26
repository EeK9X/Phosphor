#!/usr/bin/env bash
# Choosing among many presets (0.37) under Wine on a 4K screen at 300% (288 DPI), with the 44 presets this repository
# publishes as downloaded presets and one of the person's own:
#   - the Presets menu groups the downloaded presets in category submenus, and a preset picked there is used;
#   - Browse presets fits the screen, lists the groups with their counts, filters by group and by search, changes
#     nothing until Use (arrow keys only move the selection), and Use applies the preset;
#   - Pick over the game hides the main window behind a small panel at the bottom left; a pick applies at once, Undo
#     puts the look back, Keep keeps it, CRT models can be picked too, and an arrow key applies only once it rests;
#   - the in-game preset shortcuts (a stand-in game that behaves like the layer) step to the next and previous preset
#     and the game gets the look;
#   - a second game that comes up while the panel or a dialog is open leaves picks, Undo and Reset with the first;
#   - Options lists the five in-game shortcuts.
# Screenshots (dark 300%, light 300%, text size 150%) go to the output folder (default build/test/preset-picker).
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/preset-picker}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" "$OUT/app/Presets/Downloaded" "$OUT/game"
export WINEDEBUG=-all
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
mkdir -p /run/user/0 2>/dev/null && export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
cp dist/Phosphor-$VERSION/* "$OUT/app/"
cp presets/*.phosphor "$OUT/app/Presets/Downloaded/"
printf '[app]\r\n[default]\r\ncrt_model=1\r\nsource_lines=240\r\n' > "$OUT/app/Data/phosphor.ini"
printf '[preset]\r\nformat=1\r\nname=My look\r\ndescription=Made-up own preset\r\n[look]\r\nmask_type=2\r\nmask_strength=0.55\r\n' > "$OUT/app/Presets/My look.phosphor"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
x86_64-w64-mingw32-g++-posix -O2 -municode -mwindows tests/fakegame.cpp src/layer/status.cpp -o "$OUT/game/conker.exe" -static \
    -luser32 -lgdi32
Xvfb :97 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:97 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
drive() { DISPLAY=:97 timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; sleep 1.5; }
start() { (cd "$OUT/app" && DISPLAY=:97 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10; }
quit() { DISPLAY=:97 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 4; }
shot() { DISPLAY=:97 import -window root "$OUT/$1.png" 2>/dev/null; }
ini() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[default]"{d=1;next} /^\[/{d=0} d&&$1==k{print $2}'; }
browse() { drive "Browse presets" expect "Groups:" "$@"; }
picker() { drive "Pick over the game" expect "Showing:" "$@"; }
S=3
pick_over() { drive - click $(( 486 * S )) $(( 78 * S )) >/dev/null; }   # the button at the top of the CRT filter tab
RESET="$(( 602 * S )) $(( 516 * S ))"                     # "Use defaults…", under the settings

start
drive - click 450 66 >/dev/null                         # CRT filter tab

# The menu: own presets, then a submenu per category. Down x4 reaches Arcade (Use on, My look, Downloaded, Arcade:
# Wine's menus stop on grayed lines), Right opens it, Enter picks its first preset (Arcade: Bold lines, slot mask 0.40).
drive - click $(( 220 * S )) $(( 131 * S )) >/dev/null
drive - menukeys 40 40 40 40 >/dev/null
drive - menukeys 39 >/dev/null
sleep 1
shot 1-menu-submenu
drive - menukeys 13 >/dev/null
sleep 1
check "a preset picked in a category submenu is used" "[ '$(ini mask_type)' = 2 ] && [ '$(ini mask_strength)' = 0.40 ] && [ '$(ini crt_model)' = 0 ]"

# Browse presets.
BEFORE=$(tr -d '\r' < "$OUT/app/Data/phosphor.ini" | md5sum)
drive - send 9103 >/dev/null
OUTTXT=$(browse 0)
echo "$OUTTXT" | head -3 | sed 's/^/    /'
echo "$OUTTXT" | grep 'Bold lines' | sed 's/^/    /'
shot 2-browse
check "Browse presets lists the groups with their counts" \
    "echo \"\$OUTTXT\" | grep -q 'Groups: All 45, Yours 1, Arcade 5, Console 11, Game 4, Look 6, Monitor 5, PC 4, TV 9'"
check "Browse presets lists every preset" "[ \$(echo \"\$OUTTXT\" | grep -c '^  text: [>*] ') = 45 ]"
check "Browse presets selects the preset in use" "echo \"\$OUTTXT\" | grep -q '^  text: \\* Arcade: Bold lines: In use'"
RECT=$(drive - rect PhosphorBrowse)
read -r _ L T R B <<< "$RECT"
check "Browse presets fits a 4K screen at 300% ($RECT)" "[ $L -ge 0 ] && [ $T -ge 0 ] && [ $R -le 3840 ] && [ $B -le 2160 ]"
browse 488 >/dev/null                                   # the TV group
OUTTXT=$(browse 0)
check "a group shows only its presets" "echo \"\$OUTTXT\" | grep -q 'Group: TV' && [ \$(echo \"\$OUTTXT\" | grep -c '^  text: [>*] ') = 9 ]"
drive - key PhosphorBrowse 40 >/dev/null                # Down: TV: Black-and-white set
OUTTXT=$(browse 0)
check "arrow keys move the selection" "echo \"\$OUTTXT\" | grep -q 'Selected: TV: Black-and-white set'"
check "nothing changes before Use" "[ \"\$(tr -d '\r' < '$OUT/app/Data/phosphor.ini' | md5sum)\" = '$BEFORE' ]"
shot 3-browse-tv
browse 470 >/dev/null                                   # Use
sleep 1
check "Use applies the preset" "[ '$(ini saturation)' = 0.00 ] && [ '$(ini cable)' = 4 ]"
drive - send 9103 >/dev/null
browse 480 >/dev/null                                   # All
drive "Browse presets" field 0 "trinitron" >/dev/null
OUTTXT=$(browse 0)
echo "$OUTTXT" | grep 'text: [>*] ' | sed 's/^/    /'
check "search finds the presets that mention it, and only those" \
    "[ \$(echo \"\$OUTTXT\" | grep -c '^  text: [>*] ') -ge 3 ] && ! echo \"\$OUTTXT\" | grep '^  text: [>*] ' | grep -qvi trinitron"
shot 4-browse-search
drive "Browse presets" field 0 "no such preset" >/dev/null
OUTTXT=$(browse 0)
check "a search without results says so" "echo \"\$OUTTXT\" | grep -q 'No presets match'"
browse 2 >/dev/null                                     # Close
sleep 1
check "Close changes nothing" "[ '$(ini saturation)' = 0.00 ]"

# Pick over the game: opens at the group of the preset in use (TV, Black-and-white set).
pick_over
OUTTXT=$(picker 0)
echo "$OUTTXT" | head -6 | sed 's/^/    /'
shot 5-picker
check "the panel opens at the group of the preset in use" "echo \"\$OUTTXT\" | grep -q 'Group: TV' && echo \"\$OUTTXT\" | grep -q 'Black-and-white set \[in the game\]'"
check "the main window steps aside" "drive - visible | grep -q 'main hidden'"
RECT=$(drive - rect PhosphorPicker)
read -r _ L T R B <<< "$RECT"
check "the panel sits at the bottom left ($RECT)" "[ $L -ge 0 ] && [ $L -le 120 ] && [ $B -le 2160 ] && [ $B -ge 1900 ] && [ $T -ge 0 ]"
picker $(( 700 + 2 )) >/dev/null                        # European TV, RGB SCART
sleep 1
check "a pick applies at once" "[ '$(ini cable)' = 0 ] && [ '$(ini saturation)' = 1.00 ]"
picker 491 >/dev/null                                   # Undo
sleep 1
check "Undo puts the look back" "[ '$(ini cable)' = 4 ] && [ '$(ini saturation)' = 0.00 ]"
check "the main window comes back" "drive - visible | grep -q 'main visible'"

pick_over
picker 493 >/dev/null                                   # CRT models
OUTTXT=$(picker $(( 700 + 1 )))                         # Sony BVM
sleep 1
shot 6-picker-models
check "CRT models can be picked" "[ '$(ini crt_model)' = 2 ]"
picker 490 >/dev/null                                   # Keep
sleep 1
check "Keep keeps the pick" "[ '$(ini crt_model)' = 2 ] && drive - visible | grep -q 'main visible'"

pick_over
picker 0 >/dev/null
drive - key PhosphorPicker 40 >/dev/null                # Down: the next model (Trinitron TV) once it rests
sleep 1
check "an arrow key applies once the selection rests" "[ '$(ini crt_model)' = 3 ]"
drive - key PhosphorPicker 27 >/dev/null                # Esc: undo
sleep 1
check "Esc undoes" "[ '$(ini crt_model)' = 2 ]"

# The in-game shortcuts: a stand-in game asks for the next preset twice, then the previous one. Presets in the menu's
# order: My look (slot mask 0.55), then Arcade: Bold lines (slot 0.50)...
(cd "$OUT/game" && DISPLAY=:97 wine conker.exe --layer >/dev/null 2>&1 &)
sleep 6
drive - key FakeGame 119 >/dev/null                     # F8: next preset
sleep 2
LOG=$(tr -d '\r' < "$OUT/game/fakegame.log" 2>/dev/null)
check "the next-preset shortcut sends the first preset to the game" "echo \"\$LOG\" | tail -1 | grep -q 'exe=conker.exe.*mask=2 .*maskStr=0.55'"
drive - key FakeGame 119 >/dev/null
sleep 2
drive - key FakeGame 118 >/dev/null                     # F7: previous preset
sleep 2
LOG=$(tr -d '\r' < "$OUT/game/fakegame.log" 2>/dev/null)
echo "$LOG" | grep 'exe=conker' | tail -3 | sed 's/^/    game: /'
check "next again, then previous, comes back to it" \
    "[ \"\$(echo \"\$LOG\" | grep 'exe=conker' | tail -1 | sed 's/.*mask=/mask=/')\" = \"\$(echo \"\$LOG\" | grep 'exe=conker' | tail -3 | head -1 | sed 's/.*mask=/mask=/')\" ] && [ \"\$(echo \"\$LOG\" | grep 'exe=conker' | tail -2 | head -1 | sed 's/.*mask=/mask=/')\" != \"\$(echo \"\$LOG\" | grep 'exe=conker' | tail -1 | sed 's/.*mask=/mask=/')\" ]"
# The button is blue only while the game shown runs. The last click was on it, so it has the lighter blue of a button
# being pointed at, which nothing else on the tab has then.
blue() { shot "$1"; convert "$OUT/$1.png" -format '%c' histogram:info:- | awk -F: '/#2E80DE/{n=$1} END{print n+0}'; }
RUNNING=$(blue 7-running)
DISPLAY=:97 wine taskkill /f /im conker.exe >/dev/null 2>&1

sleep 6
ENDED=$(blue 7-ended)
check "the button is blue while the game runs, plain after it ends ($RUNNING, then $ENDED blue pixels)" "[ $RUNNING -gt 20000 ] && [ $ENDED -eq 0 ]"

# A second game comes up while the panel or a dialog is open for the first: Undo, picks and Reset stay with the first
# game, and the second one is selected once the panel or dialog closes (0.49).
quit
mkdir -p "$OUT/first" "$OUT/app/Profiles"
cp "$OUT/game/conker.exe" "$OUT/first/first.exe"
look() { cat "$OUT/app/Profiles/$1.exe.ini" 2>/dev/null | tr -d "\r" | awk -F' *= *' '$1=="crt_model"{print $2}'; }
run() { (cd "$OUT/$1" && DISPLAY=:97 wine $2.exe --layer >/dev/null 2>&1 &); sleep 6; }
stop() { DISPLAY=:97 wine taskkill /f /im $1.exe >/dev/null 2>&1; sleep 3; }
printf '1\tZ:%s\tFirst\r\n1\tZ:%s\tConker\r\n' "$(tr / '\\' <<< "$OUT/first/first.exe")" "$(tr / '\\' <<< "$OUT/game/conker.exe")" > "$OUT/app/Data/games.txt"
printf '[profile]\r\ncrt_model=1\r\nglow=0.11\r\n' > "$OUT/app/Profiles/first.exe.ini"
printf '[profile]\r\ncrt_model=5\r\nglow=0.55\r\n' > "$OUT/app/Profiles/conker.exe.ini"
CONKER=$(md5sum < "$OUT/app/Profiles/conker.exe.ini")
kept() { [ "$(md5sum < "$OUT/app/Profiles/conker.exe.ini" 2>/dev/null)" = "$CONKER" ]; }
run first first
start
drive - click 450 66 >/dev/null
pick_over
picker 493 >/dev/null                                   # CRT models
picker $(( 700 + 1 )) >/dev/null                        # Sony BVM
sleep 1
check "the panel's pick is saved for the first game" "[ '$(look first)' = 2 ]"
run game conker
shot 10-second-game
picker $(( 700 + 2 )) >/dev/null                        # Trinitron TV
sleep 1
check "a pick after a second game came up is still for the first" "[ '$(look first)' = 3 ] && kept"
picker 491 >/dev/null                                   # Undo
sleep 1
check "Undo after a second game came up puts the first game's look back" "[ '$(look first)' = 1 ]"
check "the second game's settings stay as they were" "kept"
shot 11-second-game-selected
drive - click $RESET >/dev/null
drive Phosphor wait > "$OUT/reset-second.txt"
check "the second game is selected once the panel closes" "grep -q 'Use default settings for Conker' '$OUT/reset-second.txt'"
drive Phosphor button 2 >/dev/null                      # Cancel
stop conker
drive - click $RESET >/dev/null
drive Phosphor wait > "$OUT/reset-first.txt"
run game conker
drive Phosphor button 100 >/dev/null                    # Reset
sleep 1
check "Reset deletes the settings of the game it asked about" "grep -q 'Use default settings for First' '$OUT/reset-first.txt' && [ ! -e '$OUT/app/Profiles/first.exe.ini' ] && kept"
stop conker; stop first

# Options: the five in-game shortcuts.
drive - click 744 66 >/dev/null                         # Options tab
sleep 1
shot 7-options
quit

# Light theme at text size 150%: the Browse window and the panel.
printf '[app]\r\ntheme=1\r\ntext_size=150\r\n' > "$OUT/app/Data/phosphor.new"
tr -d '\r' < "$OUT/app/Data/phosphor.ini" | grep -v '^\[app\]$' | sed 's/$/\r/' >> "$OUT/app/Data/phosphor.new"
mv "$OUT/app/Data/phosphor.new" "$OUT/app/Data/phosphor.ini"
start
drive - click $(awk -v s=5.25 'BEGIN{printf "%d %d", 150*s, 22*s}') >/dev/null    # CRT filter tab at 150%
drive - send 9103 >/dev/null
browse 0 >/dev/null
shot 8-light-browse
browse 2 >/dev/null
drive - click $(awk -v s=4.5 'BEGIN{printf "%d %d", 486*s, 78*s}') >/dev/null    # Pick over the game at 150%
picker 0 >/dev/null
shot 9-light-picker
check "the button opens the panel at text size 150%" "picker 0 | grep -q Showing:"
picker 491 >/dev/null
quit
kill $XPID 2>/dev/null
exit $fail
