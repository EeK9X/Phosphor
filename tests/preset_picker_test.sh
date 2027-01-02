#!/usr/bin/env bash
# Choosing among many presets (0.37) under Wine on a 4K screen at 300% (288 DPI), with the 44 presets Phosphor comes with
# and one of the person's own:
#   - the presets list on the CRT filter tab has a closed group per category, and a preset picked there is used;
#   - Browse all fits the screen, lists the groups with their counts, filters by group and by search, changes nothing
#     until Use (arrow keys only move the selection), and Use applies the preset;
#   - Filter Overlay hides the main window behind a small panel at the bottom left; a pick applies at once, Undo puts
#     the look back, Save keeps it as the game's profile, CRT models can be picked too, and an arrow key applies only
#     once it rests;
#   - the in-game preset shortcuts (a stand-in game that behaves like the layer) step to the next and previous preset
#     and the game gets the look;
#   - a second game that comes up while the panel or a dialog is open leaves picks, Undo and Remove with the first.
# Screenshots (dark 300%, light 300%, text size 150%) go to the output folder (default build/test/preset-picker).
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/preset-picker}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" "$OUT/app/Presets" "$OUT/game"
export WINEDEBUG=-all
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
mkdir -p /run/user/0 2>/dev/null && export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
cp dist/Phosphor-$VERSION/* "$OUT/app/"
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
check() {   # waits up to 10 s: a slow machine may still be writing the file it looks at
    for _ in $(seq 20); do eval "$2" && echo "PASS $1" && return; sleep 0.5; done
    echo "FAIL $1"; fail=1
}
drive() { DISPLAY=:97 timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; sleep 1.5; }
start() { (cd "$OUT/app" && DISPLAY=:97 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10; }
quit() { DISPLAY=:97 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 4; }
shot() { DISPLAY=:97 import -window root "$OUT/$1.png" 2>/dev/null; }
ini() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[default]"{d=1;next} /^\[/{d=0} d&&$1==k{print $2}'; }
browse() { drive "Browse presets" expect "Groups:" "$@"; }
picker() { drive "Filter Overlay" expect "Showing:" "$@"; }
pick_over() { drive - press OVERLAY >/dev/null; }

start
drive - press TAB_FILTER >/dev/null                         # CRT filter tab

# The list: a group per category. Custom is the first, Arcade the second; its first preset is Bold lines (slot mask 0.40).
drive - press LOOKS 1 >/dev/null
check "the groups start closed" "drive - state PRESET_GROUP+1 | grep -q '^o' && drive - state PRESET+1 | grep -q 'not shown'"
drive - press PRESET_GROUP+1 >/dev/null
shot 1-list-group
drive - press PRESET+1 >/dev/null
sleep 1
check "a preset picked in a category is used" "[ \"\$(ini mask_type)\" = 2 ] && [ \"\$(ini mask_strength)\" = 0.40 ] && [ \"\$(ini crt_model)\" = 0 ]"

# Browse presets.
BEFORE=$(tr -d '\r' < "$OUT/app/Data/phosphor.ini" | md5sum)
drive - press BROWSE >/dev/null
OUTTXT=$(browse 0)
echo "$OUTTXT" | head -3 | sed 's/^/    /'
echo "$OUTTXT" | grep 'Bold lines' | sed 's/^/    /'
shot 2-browse
check "Browse presets lists the groups with their counts" \
    "echo \"\$OUTTXT\" | grep -q 'Groups: All 45, Custom 1, Arcade 5, Console 11, Game 4, Look 6, Monitor 5, PC 4, TV 9'"
check "Browse presets lists every preset" "[ \$(echo \"\$OUTTXT\" | grep -c '^  text: [>*] ') = 45 ]"
check "Browse presets selects the preset in use" "echo \"\$OUTTXT\" | grep -q '^  text: \\* Bold lines: In use'"
RECT=$(drive - rect PhosphorBrowse)
read -r _ L T R B <<< "$RECT"
check "Browse presets fits a 4K screen at 300% ($RECT)" "[ $L -ge 0 ] && [ $T -ge 0 ] && [ $R -le 3840 ] && [ $B -le 2160 ]"
browse 488 >/dev/null                                   # the TV group
OUTTXT=$(browse 0)
check "a group shows only its presets" "echo \"\$OUTTXT\" | grep -q 'Group: TV' && [ \$(echo \"\$OUTTXT\" | grep -c '^  text: [>*] ') = 9 ]"
drive - key PhosphorBrowse 40 >/dev/null                # Down: TV: Black-and-white set
OUTTXT=$(browse 0)
check "arrow keys move the selection" "echo \"\$OUTTXT\" | grep -q 'Selected: Black-and-white set'"
check "nothing changes before Use" "[ \"\$(tr -d '\r' < '$OUT/app/Data/phosphor.ini' | md5sum)\" = '$BEFORE' ]"
shot 3-browse-tv
browse 470 >/dev/null                                   # Use
sleep 1
check "Use applies the preset" "[ \"\$(ini saturation)\" = 0.00 ] && [ \"\$(ini cable)\" = 4 ]"
drive - press BROWSE >/dev/null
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
check "Close changes nothing" "[ \"\$(ini saturation)\" = 0.00 ]"

# Filter Overlay, which needs a running game: this one has no profile, so it uses the default look (TV, Black-and-white
# set), and the panel opens at its group.
check "without a running game there is nothing to put it over" "drive - state OVERLAY | grep -q '^disabled'"
mkdir -p "$OUT/first" "$OUT/app/Profiles"
cp "$OUT/game/conker.exe" "$OUT/first/first.exe"
look() {   # the look a game uses now: $1 game, $2 key; without a profile, the default one
    local v; v=$(cat "$OUT/app/Profiles/$1.exe.ini" 2>/dev/null | tr -d '\r' | awk -F' *= *' -v k="$2" '/^\[/{d=$0=="[profile]"} d&&$1==k{print $2}')
    echo "${v:-$(ini "$2")}"
}
run() { (cd "$OUT/$1" && DISPLAY=:97 wine $2.exe --layer >/dev/null 2>&1 &); sleep 6; }
stop() { DISPLAY=:97 wine taskkill /f /im $1.exe >/dev/null 2>&1; sleep 3; }
printf '1\tZ:%s\tFirst\r\n1\tZ:%s\tConker\r\n' "$(tr / '\\' <<< "$OUT/first/first.exe")" "$(tr / '\\' <<< "$OUT/game/conker.exe")" > "$OUT/app/Data/games.txt"
quit; run first first; start
drive - press TAB_FILTER >/dev/null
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
check "a pick applies at once" "[ \"\$(look first cable)\" = 0 ] && [ \"\$(look first saturation)\" = 1.00 ]"
picker 491 >/dev/null                                   # Undo
sleep 1
check "Undo puts the look back" "[ \"\$(look first cable)\" = 4 ] && [ \"\$(look first saturation)\" = 0.00 ]"
check "the main window comes back" "drive - visible | grep -q 'main visible'"

pick_over
picker 493 >/dev/null                                   # CRT models
OUTTXT=$(picker $(( 700 + 1 )))                         # Sony BVM
sleep 1
shot 6-picker-models
check "CRT models can be picked" "[ \"\$(look first crt_model)\" = 2 ]"
picker 490 >/dev/null                                   # Save
sleep 1
check "Save keeps the pick as the game's first profile" "grep -q '^\[saved 1\]' '$OUT/app/Profiles/first.exe.ini' && [ \"\$(look first crt_model)\" = 2 ] && drive - visible | grep -q 'main visible'"

pick_over
picker 0 >/dev/null
drive - key PhosphorPicker 40 >/dev/null                # Down: the next model (Trinitron TV) once it rests
sleep 1
check "an arrow key applies once the selection rests" "[ \"\$(look first crt_model)\" = 3 ]"
drive - key PhosphorPicker 27 >/dev/null                # Esc: undo
sleep 1
check "Esc undoes" "[ \"\$(look first crt_model)\" = 2 ]"

stop first

# The in-game shortcuts: a stand-in game asks for the next preset twice, then the previous one. It has no profile,
# so it starts from the default look, Black-and-white set; the one after it in the list is European TV (slot mask 0.40).
(cd "$OUT/game" && DISPLAY=:97 wine conker.exe --layer >/dev/null 2>&1 &)
sleep 6
drive - key FakeGame 119 >/dev/null                     # F8: next preset
sleep 2
LOG=$(tr -d '\r' < "$OUT/game/fakegame.log" 2>/dev/null)
check "the next-preset shortcut sends the next preset to the game, with the filter still on" "echo \"\$LOG\" | tail -1 | grep -q 'exe=conker.exe enabled=1.*mask=2 .*maskStr=0.40'"
drive - key FakeGame 119 >/dev/null
sleep 2
drive - key FakeGame 118 >/dev/null                     # F7: previous preset
sleep 2
LOG=$(tr -d '\r' < "$OUT/game/fakegame.log" 2>/dev/null)
echo "$LOG" | grep 'exe=conker' | tail -3 | sed 's/^/    game: /'
check "next again, then previous, comes back to it" \
    "[ \"\$(echo \"\$LOG\" | grep 'exe=conker' | tail -1 | sed 's/.*mask=/mask=/')\" = \"\$(echo \"\$LOG\" | grep 'exe=conker' | tail -3 | head -1 | sed 's/.*mask=/mask=/')\" ] && [ \"\$(echo \"\$LOG\" | grep 'exe=conker' | tail -2 | head -1 | sed 's/.*mask=/mask=/')\" != \"\$(echo \"\$LOG\" | grep 'exe=conker' | tail -1 | sed 's/.*mask=/mask=/')\" ]"
DISPLAY=:97 wine taskkill /f /im conker.exe >/dev/null 2>&1

# A second game comes up while the panel or a dialog is open for the first: Undo, picks and Remove stay with the first
# game, and the second one is selected once the panel or dialog closes (0.49).
quit
printf '[profile]\r\ncrt_model=1\r\nglow=0.11\r\n' > "$OUT/app/Profiles/first.exe.ini"
printf '[profile]\r\ncrt_model=5\r\nglow=0.55\r\n' > "$OUT/app/Profiles/conker.exe.ini"
CONKER=$(md5sum < "$OUT/app/Profiles/conker.exe.ini")
kept() { [ "$(md5sum < "$OUT/app/Profiles/conker.exe.ini" 2>/dev/null)" = "$CONKER" ]; }
run first first
start
drive - press TAB_FILTER >/dev/null
pick_over
picker 493 >/dev/null                                   # CRT models
picker $(( 700 + 1 )) >/dev/null                        # Sony BVM
sleep 1
check "the panel's pick is saved for the first game" "[ \"\$(look first crt_model)\" = 2 ]"
run game conker
shot 10-second-game
picker $(( 700 + 2 )) >/dev/null                        # Trinitron TV
sleep 1
check "a pick after a second game came up is still for the first" "[ \"\$(look first crt_model)\" = 3 ] && kept"
picker 491 >/dev/null                                   # Undo
sleep 1
check "Undo after a second game came up puts the first game's look back" "[ \"\$(look first crt_model)\" = 1 ]"
check "the second game's settings stay as they were" "kept"
shot 11-second-game-selected
drive - press TAB_GAMES >/dev/null
drive - press REMOVE >/dev/null
drive Phosphor wait > "$OUT/remove-second.txt"
check "the second game is selected once the panel closes" "grep -q 'Remove Conker' '$OUT/remove-second.txt'"
drive Phosphor button 2 >/dev/null                      # Cancel
stop conker
drive - press REMOVE >/dev/null
drive Phosphor wait > "$OUT/remove-first.txt"
run game conker
drive Phosphor button 100 >/dev/null                    # Remove
sleep 1
check "Remove deletes the settings of the game it asked about" "grep -q 'Remove First' '$OUT/remove-first.txt' && [ ! -e '$OUT/app/Profiles/first.exe.ini' ] && kept"
stop conker; stop first

quit

# Light theme at text size 150%: the Browse window and the panel.
printf '[app]\r\ntheme=1\r\ntext_size=150\r\n' > "$OUT/app/Data/phosphor.new"
tr -d '\r' < "$OUT/app/Data/phosphor.ini" | grep -v '^\[app\]$' | sed 's/$/\r/' >> "$OUT/app/Data/phosphor.new"
mv "$OUT/app/Data/phosphor.new" "$OUT/app/Data/phosphor.ini"
run first first; start
drive - press TAB_FILTER >/dev/null
drive - press BROWSE >/dev/null
browse 0 >/dev/null
shot 8-light-browse
browse 2 >/dev/null
pick_over
picker 0 >/dev/null
shot 9-light-picker
check "the button opens the panel at text size 150%" "picker 0 | grep -q Showing:"
picker 491 >/dev/null
quit
kill $XPID 2>/dev/null
exit $fail
