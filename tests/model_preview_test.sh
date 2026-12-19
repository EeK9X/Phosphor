#!/usr/bin/env bash
# CRT model sample picture and Undo (0.18) under Wine on a 4K screen at 300% (288 DPI): the model card shows a sample
# picture; pointing at another model shows that model's sample without changing any setting, and pointing away brings
# the selected model's sample back; the sample shown while pointing is exactly the one shown after picking; Undo
# after one or more picks goes back to the values before the first pick; Custom brings back the custom values after
# a model was tried. Screenshots (dark and light, text size 100% and 150%) go to the output folder
# (default build/test/model-preview).
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/model-preview}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data"
export WINEDEBUG=-all
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
cp dist/Phosphor-$VERSION/* "$OUT/app/"
# Made-up custom values: a slot mask at 55 %.
printf '[app]\r\n[default]\r\ncrt_model=0\r\nsource_lines=240\r\nmask_type=2\r\nmask_size=4\r\nmask_strength=0.55\r\n' > "$OUT/app/Data/phosphor.ini"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
Xvfb :94 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:94 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
drive() { DISPLAY=:94 timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; sleep 1.5; }
start() { (cd "$OUT/app" && DISPLAY=:94 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10; }
quit() { DISPLAY=:94 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 4; }
ini() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[default]"{d=1;next} /^\[/{d=0} d&&$1==k{print $2}'; }
# Layout in DIPs times the scale (3 at 300% and 100% text size): model rows at x 82, y 162 + 28 per row (Custom 10 lower).
S=3
P() { echo $(( $1 * S * 7 / 6 )); }   # a DIP in screenshot pixels: the layout is 14/12 larger than the clicks below assume (uidrive scales those)
row() { echo "$(( 82 * S )) $(( (160 + 24 * $1 + ($1 == 6 ? 10 : 0)) * S ))"; }   # rows 24 DIP from 148; Custom (6) after a gap
ORIGIN=""
grab() {   # $1 name: the whole model card; $1-sample: the sample picture only
    DISPLAY=:94 import -window root "$OUT/root.png" 2>/dev/null
    read -r ox oy <<< "$ORIGIN"
    convert "$OUT/root.png" -crop $(P 248)x$(P 452)+$(( ox + $(P 16) ))+$(( oy + $(P 100) )) +repage "$OUT/$1.png"
    convert "$OUT/root.png" -crop $(P 208)x$(P 76)+$(( ox + $(P 40) ))+$(( oy + $(P 404) )) +repage "$OUT/$1-sample.png"
}
differs() { [ "$(compare -metric AE "$OUT/$1-sample.png" "$OUT/$2-sample.png" null: 2>&1 | cut -d' ' -f1)" -gt 500 ]; }
same() { [ "$(compare -metric AE "$OUT/$1-sample.png" "$OUT/$2-sample.png" null: 2>&1 | cut -d' ' -f1)" -eq 0 ]; }
away() { drive - move $(( 600 * S )) $(( 30 * S )) >/dev/null; }   # pointer on the empty tab strip

start
ORIGIN=$(drive - origin | sed -n 's/origin //p')
drive - click 450 66 >/dev/null                 # CRT filter tab
away
grab 1-custom
check "a sample picture is drawn (not a flat area)" \
    "[ \"\$(convert '$OUT/1-custom-sample.png' -colorspace gray -format '%[fx:standard_deviation>0.08]' info:)\" = 1 ]"
drive - move $(row 3) >/dev/null                # point at Home TV
grab 2-pointing-home-tv
check "pointing at Home TV shows its sample" "differs 2-pointing-home-tv 1-custom"
check "pointing changes no setting" "[ '$(ini crt_model)' = 0 ] && [ '$(ini mask_type)' = 2 ] && [ '$(ini mask_strength)' = 0.55 ]"
away
grab 3-away
check "pointing away shows the selected model's sample again" "same 3-away 1-custom"
drive - move $(row 0) >/dev/null                # point at Sony PVM, then pick it
grab 4-pointing-pvm
drive - click $(row 0) >/dev/null
away
grab 5-picked-pvm
check "picking Sony PVM applies it" "[ '$(ini crt_model)' = 1 ] && [ '$(ini mask_type)' = 1 ]"
check "the sample while pointing is the one shown after picking" "same 5-picked-pvm 4-pointing-pvm"
drive - click $(row 3) >/dev/null               # then Home TV
away
grab 6-picked-home-tv
check "picking Home TV applies it" "[ '$(ini crt_model)' = 4 ] && [ '$(ini mask_type)' = 3 ]"
drive - move $(( 224 * S )) $(( 356 * S )) >/dev/null; sleep 1   # Undo link: tooltip
DISPLAY=:94 import -window root "$OUT/7-undo-tooltip-full.png" 2>/dev/null
drive - click $(( 224 * S )) $(( 356 * S )) >/dev/null           # Undo
away
grab 8-undone
check "Undo goes back to the custom values from before the first pick" \
    "[ '$(ini crt_model)' = 0 ] && [ '$(ini mask_type)' = 2 ] && [ '$(ini mask_size)' = 4 ] && [ '$(ini mask_strength)' = 0.55 ]"
check "after Undo the custom sample shows again" "same 8-undone 1-custom"
drive - click $(( 224 * S )) $(( 356 * S )) >/dev/null           # a second click where Undo was: nothing to undo
check "Undo is gone after use" "[ '$(ini crt_model)' = 0 ] && [ '$(ini mask_type)' = 2 ]"
drive - click $(row 4) >/dev/null               # Arcade, then Custom: the custom values come back
check "picking Arcade applies it" "[ '$(ini crt_model)' = 5 ]"
drive - click $(row 6) >/dev/null
check "Custom brings back the custom values" \
    "[ '$(ini crt_model)' = 0 ] && [ '$(ini mask_type)' = 2 ] && [ '$(ini mask_size)' = 4 ] && [ '$(ini mask_strength)' = 0.55 ]"
drive - move $(row 1) >/dev/null                # screenshot: pointing at Sony BVM, dark theme
grab 9-dark-pointing-bvm
quit

# Light theme and text size 150% (the window and its layout scale by 1.5).
printf '[app]\r\ntheme=1\r\ntext_size=150\r\n' > "$OUT/app/Data/phosphor.new"
tr -d '\r' < "$OUT/app/Data/phosphor.ini" | grep -v '^\[app\]$' | sed 's/$/\r/' >> "$OUT/app/Data/phosphor.new"
mv "$OUT/app/Data/phosphor.new" "$OUT/app/Data/phosphor.ini"
start
ORIGIN=$(drive - origin | sed -n 's/origin //p')
S=5.25
row() { awk -v s=$S -v r=$1 'BEGIN{printf "%d %d", 82*s, (160 + 24*r + (r==6 ? 10 : 0))*s}'; }
drive - click $(awk -v s=$S 'BEGIN{printf "%d %d", 150*s, 22*s}') >/dev/null   # CRT filter tab
drive - wheel $(row 3) -10 >/dev/null           # scroll down: the window is taller than the screen at 150%
drive - move $(awk -v s=$S 'BEGIN{printf "%d %d", 82*s, 22*s}') >/dev/null
DISPLAY=:94 import -window root "$OUT/10-light-150-scrolled.png" 2>/dev/null
check "text size 150% opens the CRT filter tab with the custom values" "[ '$(ini source_lines)' = 240 ] && [ '$(ini mask_type)' = 2 ]"
quit
rm -f "$OUT/root.png"
kill $XPID 2>/dev/null
exit $fail
