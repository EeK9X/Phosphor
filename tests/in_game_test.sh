#!/usr/bin/env bash
# Settings over the running game (0.54), under Wine on a 4K screen at 300%.
#  Ctrl+F5 in a filtered game opens Phosphor over it, on the CRT filter tab with that game selected; again goes back to
#  the game, and a window that was in the tray returns there.
#  Find reads the game's 217 lines, and "Use 217 lines" saves them for that game.
#  Ctrl+= and Ctrl+- raise and lower that game's lines (0.56): one by one, many while held, saved for the game, and the
#  game shows the number for two seconds, but not without Phosphor open.
#  Options: Backspace or Delete clears a shortcut, Esc keeps it, a changed one works in the running game at once, and
#  Reset shortcuts brings all of them back.
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/in-game}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
APP=$OUT/app
rm -rf "$OUT"
mkdir -p "$APP/Data" "$APP/Profiles" "$OUT/game" /run/user/0 2>/dev/null
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0} WINEDEBUG=-all PHOSPHOR_TEST_NO_AUTO_CHECK=1 DISPLAY=:93
cp dist/Phosphor-$VERSION/* "$APP/"
cp build/win/{dx11game,dither_check}.exe "$OUT/game/"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32 || exit 1
Xvfb :93 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
trap 'kill $XPID 2>/dev/null' EXIT
sleep 1
wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
drive() { timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; }
press() { drive - press "$@" >/dev/null; sleep 1; }   # a control by its name in src/app/widgets.h
shot() { import -window root "$OUT/$1.png" 2>/dev/null; }
soon() { for _ in $(seq 40); do eval "$1" && return; sleep 0.5; done; return 1; }
front() { [ "$(drive - front)" = "$1" ]; }
logged() { grep -q "$1" "$APP/Data/phosphor.log" 2>/dev/null; }
key() { tr -d '\r' < "$APP/Data/phosphor.ini" | sed -n "/^\[hotkeys\]/,/^\[/s/^$1 *= *//p" | sed 's/ *;.*//'; }
printf 'mode=portable\r\nbackup=\r\n' > "$APP/Data/install.ini"
printf '[app]\r\noled_care=0\r\n[default]\r\nsource_lines=240\r\n' > "$APP/Data/phosphor.ini"
printf '[game]\r\nprofile=1\r\n[profile]\r\nsource_lines=240\r\n[saved 1]\r\nsource_lines=240\r\n[saved 2]\r\nsource_lines=224\r\n' > "$APP/Profiles/dx11game.exe.ini"
printf '1\tZ:%s\tTest game\r\n' "$(tr / '\\' <<< "$OUT/game/dx11game.exe")" > "$APP/Data/games.txt"
(cd "$APP" && wine Phosphor.exe >/dev/null 2>&1 &)
drive - size
(cd "$OUT/game" && wine dx11game.exe --frames 1000000 --dither 217 --load "Z:$(tr / '\\' <<< "$APP/phosphor_dx.dll")" --load-at 2 >/dev/null 2>&1 &)
soon "logged 'swap chain .* ready'" || { cat "$APP/Data/phosphor.log"; shot no-game; }
sleep 3
press TAB_OPTIONS                              # another tab, so the shortcut has to change it

profile() { tr -d "\r" < "$APP/Profiles/dx11game.exe.ini" | sed -n "s/^profile=//p" | head -1; }
lines() { sed -n "/^\[profile\]/,\$s/^${1:-source_lines}=\([0-9]*\).*/\1/p" "$APP/Profiles/dx11game.exe.ini" | head -1; }   # of the look in use

# ---- the shortcut
game() { drive - focus dx11game >/dev/null; soon "front dx11game"; }
game
drive - ctrl 114 300                            # Ctrl+F3
check "Ctrl+F3 switches to the next profile" "soon '[ \"\$(profile)\" = 2 ] && [ \"\$(lines)\" = 224 ]'"
drive - ctrl 121 300
check "Ctrl+F10 is the game's Filter switch, saved too" "soon 'grep -q ^enabled_at_start=0 \"$APP/Profiles/dx11game.exe.ini\"'"
drive - ctrl 121 300; sleep 1
drive - ctrl 114 300
check "and Ctrl+F3 goes back to the first" "soon '[ \"\$(profile)\" = 1 ] && [ \"\$(lines)\" = 240 ]'"
F5=116 F7=118
drive - ctrl $F5
check "Ctrl+F5 in the game brings Phosphor to the front" "soon 'front PhosphorMainWindow'"
sleep 2; shot 1-opened
press FIND
drive Phosphor expect "This game draws 256" 0 > "$OUT/find.txt"   # waits 15 s
shot 2-find
check "Find names the width and height the game draws" "LC_ALL=C grep -q 'text: This game draws 256 .* 217' '$OUT/find.txt'"   # × comes as one byte of Windows' own
drive Phosphor button 445 >/dev/null
check "Use 256 × 217 saves both for this game" "soon '[ \"\$(lines) \$(lines source_width)\" = \"217 256\" ]'"   # Windows writes the file once per value
sleep 1; shot 3-used
drive - ctrl $F5
check "Ctrl+F5 again goes back to the game" "soon 'front dx11game'"
check "and Phosphor stays open behind it" "drive - visible | grep -q 'main visible'"
drive - close >/dev/null; soon "drive - visible | grep -q hidden"   # to the tray
drive - ctrl $F5
check "Ctrl+F5 opens it from the tray too" "soon 'front PhosphorMainWindow' && drive - visible | grep -q 'main visible'"
drive - ctrl $F5
check "and it goes back there" "soon 'front dx11game' && drive - visible | grep -q hidden"
game
drive - ctrl 123 300                            # Ctrl+F12
check "Ctrl+F12 opens the Filter Overlay over the game" "soon 'front PhosphorPicker'"
drive - ctrl 123 300
check "and closes it again" "soon 'front dx11game' && drive - visible | grep -q hidden"
drive - ctrl $F5; soon "front PhosphorMainWindow"; sleep 1
press OVERLAY; soon "front PhosphorPicker"
drive "Filter Overlay" expect "Showing:" 490 >/dev/null
check "also after Save in the Filter Overlay" "soon 'front dx11game' && drive - visible | grep -q hidden"

# ---- more and fewer lines, from the 217 saved above, while Phosphor shows the default settings
number() {   # the one in the game's picture
    import -window root "$OUT/$1.png" 2>/dev/null
    { head -c 54 /dev/zero; convert "$OUT/$1.png" -crop 1280x720+0+0 +repage -depth 8 bgra:-; } > "$OUT/game/$1.bmp"
    (cd "$OUT/game" && wine dither_check.exe number "$1.bmp" 2>/dev/null | tr -d '\r')
}
MORE=187 FEWER=189
drive - ctrl $F5; soon "front PhosphorMainWindow"
press GAME_PICK; drive - pick 0 >/dev/null; sleep 1   # Settings for: Default settings
drive - close >/dev/null; soon "drive - visible | grep -q hidden"
game
sleep 3                                         # Wine is busy for a second when another window comes to the front
drive - ctrl 122 300; sleep 1                   # Ctrl+F11: the next mask
drive - ctrl $MORE 200                           # a busy machine shows it a little later
check "Ctrl+= shows one line more in the game" "soon '[ \"\$(number 6-more)\" = 218 ]'"
check "and saves it for this game" "soon '[ \"\$(lines)\" = 218 ]'"
drive - ctrl $FEWER 200; drive - ctrl $FEWER 200   # held for 0.4 s it would repeat
check "with the mask just picked with Ctrl+F11" "soon '[ \"\$(lines mask_type)\" = 2 ]'"
check "Ctrl+- takes one off, each time it is pressed" "soon '[ \"\$(lines)\" = 216 ]'"
sleep 2
check "the number goes away again" "[ \"\$(number 7-gone)\" = none ]"
drive - ctrl $FEWER 4000
check "held, it goes on down to 120 lines and no further" "soon '[ \"\$(lines)\" = 120 ]'"
check "Phosphor stays where it was" "front dx11game && drive - visible | grep -q hidden"

# ---- Options
drive - ctrl $F5; soon "front PhosphorMainWindow"
press TAB_KEYS
shot 4-shortcuts
key_to() { press "$1"; drive - key PhosphorMainWindow "$2" >/dev/null; sleep 0.5; }   # a shortcut's box, a key
key_to KEY_SETTINGS 27
check "Esc keeps the shortcut" "[ -z '$(key settings)' ]"
key_to KEY_TOGGLE 8                             # Backspace
check "Backspace clears a shortcut" "soon '[ \"\$(key toggle)\" = none ]'"
key_to KEY_MASK 46                              # Delete
check "Delete clears one too" "soon '[ \"\$(key mask)\" = none ]'"
key_to KEY_SETTINGS $F7
check "another key opens settings from now on" "soon '[ \"\$(key settings)\" = F7 ]'"
shot 5-cleared
game
toggles() { grep -c 'Filter o[nf]* (shortcut' "$APP/Data/phosphor.log"; }
BEFORE=$(toggles)
drive - ctrl 121 >/dev/null; sleep 1            # Ctrl+F10, cleared
check "a cleared shortcut does nothing in the running game" "[ $BEFORE -gt 0 ] && [ \$(toggles) = $BEFORE ]"
drive - ctrl $F5; sleep 1
check "nor does the old one" "front dx11game"
drive - ctrl $F7; soon "front PhosphorMainWindow"   # F7 alone is the shortcut now: Ctrl+F7 is not
check "keys with Ctrl are another shortcut" "front dx11game"
press KEY_RESET
check "Reset shortcuts brings all of them back" "soon '[ \"\$(key settings) \$(key toggle)\" = \"Ctrl+F5 Ctrl+F10\" ]'"

# ---- without Phosphor nothing changes, so the game shows no number
wine taskkill /f /im Phosphor.exe /im dx11game.exe >/dev/null 2>&1; sleep 3
sed -i 's/^\[app\]/[app]\r\ntest.filter_without_app=1/' "$APP/Data/phosphor.ini"
rm -f "$APP/Data/phosphor.log"
(cd "$OUT/game" && wine dx11game.exe --frames 1000000 --dither 217 --load "Z:$(tr / '\\' <<< "$APP/phosphor_dx.dll")" --load-at 2 >/dev/null 2>&1 &)
soon "logged 'swap chain .* ready'"; sleep 3
game; sleep 3
drive - ctrl $MORE 200; sleep 0.5
check "without Phosphor open Ctrl+= shows no number" "[ \"\$(number 8-closed)\" = none ]"
drive - ctrl 121 300; sleep 1
check "while the filter runs" "logged 'Filter off (shortcut'"
exit $fail
