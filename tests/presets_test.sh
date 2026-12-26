#!/usr/bin/env bash
# Presets (0.20) under Wine on a 4K screen at 300% (288 DPI): the Presets link opens its menu; saving the settings
# shown as a preset writes a canonical .phosphor file and shows its name on the Custom row; using a preset after
# picking a model brings its values back; importing a file and pasting from the clipboard show a confirmation with a
# sample picture and add the preset (Add and use / Add to presets); a damaged file and text that isn't a preset are refused;
# values that are NaN or out of range are cleaned; a name clash offers Keep both; Browse presets (0.37, was Manage
# presets) lists them and its More... deletes a preset after a confirmation, copies one as text and renames one. Screenshots (dark 300%, light 150%) go to the output folder (default build/test/presets).
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/presets}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" "$OUT/files"
export WINEDEBUG=-all
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
cp dist/Phosphor-$VERSION/* "$OUT/app/"
# Made-up custom values: a slot mask at 55 %, 240 lines.
printf '[app]\r\n[default]\r\ncrt_model=0\r\nsource_lines=240\r\nmask_type=2\r\nmask_size=4\r\nmask_strength=0.55\r\nglow=0.12\r\n' > "$OUT/app/Data/phosphor.ini"
# Made-up shared presets.
printf '; shared\r\n[preset]\r\nformat=1\r\nname=Shared one\r\nauthor=Someone\r\ndescription=Shadow mask, soft glow\r\nmade_with=0.20.0\r\n\r\n[look]\r\nmask_type=3\r\nmask_size=6\r\nmask_strength=0.40\r\nglow=0.30\r\nscreen_curve=0.40\r\nbezel=4\r\n' > "$OUT/files/shared.phosphor"
printf '[preset]\nformat=1\nname=Pasted\n[look]\nmask_type=1\nmask_size=2\nblur=nan\nbrightness=9\n' > "$OUT/files/pasted.txt"
printf '[preset]\nformat=1\nname=Pasted\n[look]\nmask_type=0\n' > "$OUT/files/pasted2.txt"
printf 'just some text, not a preset\n' > "$OUT/files/garbage.txt"
printf 'MZ\0\0\0binary' > "$OUT/files/damaged.phosphor"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
Xvfb :95 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:95 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
drive() { DISPLAY=:95 timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; sleep 1.5; }
start() { (cd "$OUT/app" && DISPLAY=:95 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10; }
quit() { DISPLAY=:95 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 4; }
shot() { DISPLAY=:95 import -window root "$OUT/$1.png" 2>/dev/null; }
ini() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[default]"{d=1;next} /^\[/{d=0} d&&$1==k{print $2}'; }
key() { tr -d '\r' < "$1" | awk -F'=' -v k="$2" '$1==k{print $2}'; }
P="$OUT/app/Presets"
expect() { drive Phosphor expect "$@"; }                  # <text in the dialog> <button id, 0 = none>
waitfile() { for _ in $(seq 1 40); do [ -e "$1" ] && return 0; sleep 0.25; done; return 1; }
gonefile() { for _ in $(seq 1 40); do [ ! -e "$1" ] && return 0; sleep 0.25; done; return 1; }
winpath() { DISPLAY=:95 winepath -w "$1" 2>/dev/null | tr -d '\r'; }
S=3
row() { echo "$(( 82 * S )) $(( (162 + 28 * $1 + ($1 == 5 ? 10 : 0)) * S ))"; }

start
drive - click 450 66 >/dev/null                         # CRT filter tab

# The Presets link opens its menu.
drive - click $(( 220 * S )) $(( 131 * S )) >/dev/null
shot 1-menu
MENU=$(drive - menu)
check "the Presets link opens the menu" "echo \"\$MENU\" | grep -q 'menu open'"
check "Esc closes the menu" "drive - size | grep -q client"

# Save the settings shown as a preset.
drive - send 9100 >/dev/null
expect "Save preset" 0 >/dev/null
drive Phosphor field 0 "Slot test" >/dev/null
drive Phosphor field 2 "Tester" >/dev/null
shot 2-save-dialog
drive Phosphor button 423 >/dev/null
F="$P/Slot test.phosphor"
waitfile "$F"
check "saving writes Presets\\Slot test.phosphor" "[ -f '$F' ]"
check "the file has the name, author and version" "[ \"\$(key '$F' name)\" = 'Slot test' ] && [ \"\$(key '$F' author)\" = Tester ] && [ \"\$(key '$F' made_with)\" = $VERSION ]"
check "the file has the look values" "[ \"\$(key '$F' mask_type)\" = 2 ] && [ \"\$(key '$F' mask_strength)\" = 0.55 ] && [ \"\$(key '$F' glow)\" = 0.12 ]"
check "the file has no per-game values" "! grep -q 'source_lines\|picture_shape\|enabled_at_start' '$F'"
check "the file is in canonical form (LF, no BOM, no spaces around =)" "! grep -q \$'\\r' '$F' && ! grep -q ' = ' '$F' && [ \"\$(head -c 3 '$F' | od -An -tx1 | tr -d ' ')\" != efbbbf ]"
check "the author is remembered" "grep -q 'preset_author=Tester' '$OUT/app/Data/phosphor.ini'"
drive - move $(( 600 * S )) $(( 30 * S )) >/dev/null
shot 3-custom-row-shows-preset

# An empty name is refused in the dialog.
drive - send 9100 >/dev/null
expect "Save preset" 0 >/dev/null
drive Phosphor field 0 "   " >/dev/null
drive Phosphor button 423 >/dev/null
OUTTXT=$(expect "Type a name" 2)                       # then Cancel
check "an empty name keeps the dialog open with a message" "echo \"\$OUTTXT\" | grep -q 'Type a name for the preset'"

# Pick a model, then use the preset: its values come back.
drive - click $(row 0) >/dev/null
check "picking Sony PVM applies it" "[ '$(ini crt_model)' = 1 ]"
drive - send 9200 >/dev/null
sleep 1
check "using the preset brings its values back" "[ '$(ini crt_model)' = 0 ] && [ '$(ini mask_type)' = 2 ] && [ '$(ini mask_strength)' = 0.55 ] && [ '$(ini source_lines)' = 240 ]"

# Import a file: confirmation with a sample, then Add and use.
drive - send 9101 >/dev/null
drive "Import a Phosphor preset" save-as "$(winpath "$OUT/files/shared.phosphor")" >/dev/null
OUTTXT=$(expect "Shadow mask, soft glow" 0)
check "the import question shows the description and author" "echo \"\$OUTTXT\" | grep -q 'By Someone'"
check "the import question mentions its tube and bezel" "echo \"\$OUTTXT\" | grep -q 'Includes its own tube and bezel'"
shot 4-import-dialog
drive Phosphor button 430 >/dev/null
waitfile "$P/Shared one.phosphor"; sleep 1
check "Add and use adds the file" "[ -f '$P/Shared one.phosphor' ]"
check "Add and use applies its look, keeps the line count and the tube (switch off)" \
    "[ '$(ini mask_type)' = 3 ] && [ '$(ini mask_size)' = 6 ] && [ '$(ini source_lines)' = 240 ] && [ '$(ini bezel)' != 4 ]"

# Paste from the clipboard: Add only. NaN and out-of-range values are cleaned.
drive - clip "$(winpath "$OUT/files/pasted.txt")" >/dev/null
drive - send 9102 >/dev/null
expect "Add to presets" 431 >/dev/null
waitfile "$P/Pasted.phosphor"
check "Add only adds the pasted preset" "[ -f '$P/Pasted.phosphor' ]"
check "Add only leaves the settings alone" "[ '$(ini mask_type)' = 3 ]"
check "NaN is replaced and out-of-range values are clamped" "[ \"\$(key '$P/Pasted.phosphor' blur)\" != nan ] && [ \"\$(key '$P/Pasted.phosphor' brightness)\" = 2.00 ]"

# The same name again: Keep both.
drive - clip "$(winpath "$OUT/files/pasted2.txt")" >/dev/null
drive - send 9102 >/dev/null
expect "Add to presets" 431 >/dev/null
OUTTXT=$(expect "already exists" 411)
check "a name clash asks Replace or Keep both" "echo \"\$OUTTXT\" | grep -q 'Keep both'"
waitfile "$P/Pasted (2).phosphor"
check "Keep both saves Pasted (2)" "[ -f '$P/Pasted (2).phosphor' ] && [ \"\$(key '$P/Pasted (2).phosphor' name)\" = 'Pasted (2)' ]"

# Text that isn't a preset, and a damaged file.
drive - clip "$(winpath "$OUT/files/garbage.txt")" >/dev/null
drive - send 9102 >/dev/null
OUTTXT=$(expect "clipboard" 1)
check "pasting other text says the clipboard has no preset" "echo \"\$OUTTXT\" | grep -q \"clipboard doesn't have a Phosphor preset\""
drive - send 9101 >/dev/null
drive "Import a Phosphor preset" save-as "$(winpath "$OUT/files/damaged.phosphor")" >/dev/null
OUTTXT=$(expect "preset" 1)
check "a damaged file is refused" "echo \"\$OUTTXT\" | grep -q \"isn't a Phosphor preset\""
check "nothing was added for them" "[ \$(ls '$P' | wc -l) = 4 ]"

# The menu with presets in it (screenshot: the one in use is checked).
drive - click $(( 220 * S )) $(( 131 * S )) >/dev/null
shot 5a-menu-with-presets
drive - menu >/dev/null

# Browse presets: open one (sorted: Pasted, Pasted (2), Shared one, Slot test), delete it after a confirmation.
browse() { drive "Browse presets" expect "Groups:" "$@"; }
drive - send 9103 >/dev/null
OUTTXT=$(browse 0)
shot 5-browse
check "Browse presets lists them" "echo \"\$OUTTXT\" | grep -q '[>*] Pasted (2):' && echo \"\$OUTTXT\" | grep -q '[>*] Slot test:'"
check "Browse presets marks the one in use" "echo \"\$OUTTXT\" | grep -q 'Shared one: In use'"
browse 601 >/dev/null                                   # select Pasted (2)
browse 471 >/dev/null                                   # More...
expect "Copy as text" 0 >/dev/null
shot 6-preset-details
drive Phosphor button 440 >/dev/null                    # Delete
OUTTXT=$(expect "This can't be undone" 100)
check "Delete asks first" "echo \"\$OUTTXT\" | grep -q 'Export it first'"
gonefile "$P/Pasted (2).phosphor"
check "Delete removes the file" "[ ! -f '$P/Pasted (2).phosphor' ] && [ -f '$P/Pasted.phosphor' ]"
# Copy as text and Rename (Pasted, Shared one, Slot test).
OUTTXT=$(browse 602)                                    # select Slot test
echo "$OUTTXT" | sed "s/^/    list: /"
check "Browse presets drops a deleted preset from its list" "! echo \"\$OUTTXT\" | grep -q 'Pasted (2):'"
browse 471 >/dev/null                                   # More...
expect "Copy as text" 442 | sed "s/^/    details: /"             # Copy as text
sleep 1
CLIP=$(drive - getclip); echo "$CLIP" | head -5 | sed "s/^/    clip: /"
check "Copy as text puts the preset on the clipboard" "echo \"\$CLIP\" | grep -q 'name=Slot test' && echo \"\$CLIP\" | grep -q 'mask_strength=0.55'"
expect "Copied" 441 >/dev/null                          # Rename...
expect "Rename preset" 0 >/dev/null
drive Phosphor field 0 "Slot renamed" >/dev/null
drive Phosphor button 423 >/dev/null
waitfile "$P/Slot renamed.phosphor"
gonefile "$P/Slot test.phosphor"                         # removed right after the new one is written
check "Rename writes the new file and removes the old one" "[ -f '$P/Slot renamed.phosphor' ] && [ ! -f '$P/Slot test.phosphor' ] && [ \"\$(key '$P/Slot renamed.phosphor' name)\" = 'Slot renamed' ]"
expect "Copy as text" 2 >/dev/null               # back to the list
OUTTXT=$(browse 2)                                      # Close
check "Browse presets shows the new name" "echo \"\$OUTTXT\" | grep -q 'Slot renamed:'"
quit

# Light theme and text size 150%: the model card with the preset in use.
printf '[app]\r\ntheme=1\r\ntext_size=150\r\n' > "$OUT/app/Data/phosphor.new"
tr -d '\r' < "$OUT/app/Data/phosphor.ini" | grep -v '^\[app\]$' | sed 's/$/\r/' >> "$OUT/app/Data/phosphor.new"
mv "$OUT/app/Data/phosphor.new" "$OUT/app/Data/phosphor.ini"
start
drive - click $(awk -v s=5.25 'BEGIN{printf "%d %d", 150*s, 22*s}') >/dev/null
drive - move $(awk -v s=5.25 'BEGIN{printf "%d %d", 600*s, 22*s}') >/dev/null
shot 7-light-150
check "text size 150% keeps the preset in use" "[ '$(ini mask_type)' = 3 ]"
quit

# 0.31 review: a preset that differs from the look in use only in its Black level did nothing, and presets reached
# through the video look carried Game type, which videos don't have.
rm -rf "$P"; mkdir -p "$P"
printf '[preset]\nformat=1\nname=A plain\n[look]\nmask_type=2\nmask_strength=0.55\n' > "$P/A plain.phosphor"
printf '[preset]\nformat=1\nname=B lifted black\n[look]\nmask_type=2\nmask_strength=0.55\nblack_level=0.050\n' > "$P/B lifted black.phosphor"
printf '[preset]\nformat=1\nname=C pixel art\n[look]\nmask_type=3\nmask_strength=0.40\ngame_type=1\n' > "$P/C pixel art.phosphor"
printf '[app]\r\nvideos=1\r\n[default]\r\n[video]\r\nenabled_at_start=1\r\n' > "$OUT/app/Data/phosphor.ini"
invideo() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[video]"{d=1;next} /^\[/{d=0} d&&$1==k{print $2}'; }
waitset() { for _ in $(seq 1 40); do [ "$($1 $2)" = "$3" ] && return 0; sleep 0.25; done; echo "    $1 $2 is '$($1 $2)', expected $3"; return 1; }
(cd "$OUT/app" && DISPLAY=:95 wine Phosphor.exe >/dev/null 2>&1 &)
drive - size >/dev/null                                 # waits for the window
drive - click 714 66 >/dev/null                         # CRT filter tab (Videos is shown)
drive - send 9200 >/dev/null
check "a preset is used" "waitset ini mask_strength 0.55"
drive - send 9201 >/dev/null
check "a preset that changes only the Black level is applied" "waitset ini black_level 0.050"
drive - send 9202 >/dev/null
check "a preset with a Game type sets it for games" "waitset ini mask_type 3 && waitset ini decimate_x 1"
drive - click 426 66 >/dev/null                         # Videos tab
drive - click 1830 528 >/dev/null                       # Edit video look
drive - send 9202 >/dev/null
check "in the video look the same preset leaves Game type alone" "waitset invideo mask_type 3 && [ \"\$(invideo decimate_x)\" != 1 ]"
drive - send 9100 >/dev/null
expect "Save preset" 0 >/dev/null
drive Phosphor field 0 "From videos" >/dev/null
drive Phosphor button 423 >/dev/null
check "a preset saved from the video look has no Game type" "waitfile '$P/From videos.phosphor' && ! grep -q game_type '$P/From videos.phosphor'"
quit
rm -f "$OUT/root.png"
kill $XPID 2>/dev/null
exit $fail
