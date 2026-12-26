#!/usr/bin/env bash
# 0.31 (EeK's testing): every settings page has its own "Reset <page>" link, and a game without its own settings always
# shows Discard next to "Save for this game". On a 4K screen at 300%, with the default settings: Game type set to
# Pixel art and Mask to Dot, then "Reset Picture" puts only Game type back; Undo brings it back again, also after a second page or another CRT model.
# Screenshots go to the output folder (default build/test/page-reset).
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/page-reset}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" /run/user/0 2>/dev/null
export WINEDEBUG=-all XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
cp dist/Phosphor-$VERSION/* "$OUT/app/"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
Xvfb :93 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:93 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
drive() { DISPLAY=:93 timeout 30 wine "$OUT/uidrive.exe" "$@" >/dev/null 2>&1; sleep 1.5; }
ini() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[default]"{d=1;next} /^\[/{d=0} d&&$1==k{sub(/ *;.*/, "", $2); print $2}'; }
appshot() { DISPLAY=:93 import -window root -crop 2200x1700+840+212 "$OUT/$1.png" 2>/dev/null; }
# A value 0.30 and older left behind ("Filter after Phosphor quits", removed in 0.31): cleaned up at start.
printf '[app]\r\nfilter_when_closed=1\r\n[default]\r\n' > "$OUT/app/Data/phosphor.ini"
(cd "$OUT/app" && DISPLAY=:93 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10
drive - click 450 66                       # CRT filter tab
check "the old filter_when_closed value is removed at start" "! grep -q filter_when_closed '$OUT/app/Data/phosphor.ini'"
drive - click 972 408                      # Picture page
drive - click 1852 729                     # Game type: Pixel art
check "Game type set to Pixel art" "[ \"$(ini decimate_x)\" = 1 ]"
drive - click 1166 408                     # Screen page
drive - click 1960 580                     # Mask: Dot (fourth segment)
mask=$(ini mask_type)
check "Mask set to Dot" "[ \"$mask\" = 3 ]"
drive - click 972 408                      # Picture page
appshot reset-1-picture
drive - click 2010 1431                    # Reset Picture
appshot reset-2-after
check "Reset Picture puts Game type back to 3D" "[ \"$(ini decimate_x)\" = 0 ]"
check "Reset Picture leaves the Screen page alone" "[ \"$(ini mask_type)\" = 3 ]"
drive - click 700 1067                     # Undo, on the CRT model card
check "Undo brings the Picture page back (Pixel art)" "[ \"$(ini decimate_x)\" = 1 ]"
# Two pages reset in a row: one Undo brings both back (0.49). Before it, the second reset dropped the first one's Undo.
drive - click 2010 1431                    # Reset Picture
drive - click 1166 408                     # Screen page
drive - click 2010 1431                    # Reset Screen
check "two pages reset" "[ \"$(ini decimate_x)\" = 0 ] && [ \"$(ini mask_type)\" != 3 ]"
drive - click 700 1067                     # Undo
check "one Undo brings both pages back" "[ \"$(ini decimate_x)\" = 1 ] && [ \"$(ini mask_type)\" = 3 ]"
# A page reset, then another CRT model and back: the look is as before, the page isn't, so Undo stays (0.49).
drive - click 246 480                      # Sony PVM
drive - click 972 408                      # Picture page
drive - click 1852 729                     # Game type: Pixel art (a change by hand ends the Undo before it)
drive - click 1426 729                     # Game type: 3D
drive - click 1852 729                     # Game type: Pixel art
drive - click 2010 1431                    # Reset Picture
drive - click 246 696                      # Home TV
drive - click 246 480                      # Sony PVM again
check "another model and back keeps the reset page" "[ \"$(ini crt_model)\" = 1 ] && [ \"$(ini decimate_x)\" = 0 ]"
drive - click 700 1067                     # Undo
check "Undo still brings the reset page back" "[ \"$(ini crt_model)\" = 1 ] && [ \"$(ini decimate_x)\" = 1 ]"
DISPLAY=:93 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
