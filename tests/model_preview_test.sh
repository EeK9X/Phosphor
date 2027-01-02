#!/usr/bin/env bash
# CRT model sample picture and Undo (0.18) under Wine on a 4K screen at 300% (288 DPI): the model card shows a sample
# picture; pointing at another model shows that model's sample without changing any setting, and pointing away brings
# the selected model's sample back; the sample shown while pointing is exactly the one shown after picking; Undo
# changes after one or more picks goes back to what was saved; Manual brings back the custom values after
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
check() {   # waits up to 10 s: a slow machine may still be writing the file it looks at
    for _ in $(seq 20); do eval "$2" && echo "PASS $1" && return; sleep 0.5; done
    echo "FAIL $1"; fail=1
}
drive() { DISPLAY=:94 timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; sleep 1.5; }
start() { (cd "$OUT/app" && DISPLAY=:94 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10; }
quit() { DISPLAY=:94 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 4; }
ini() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[default]"{d=1;next} /^\[/{d=0} d&&$1==k{print $2}'; }
ORIGIN=""
grab() {   # $1 name: the whole window; $1-sample: the sample picture only
    DISPLAY=:94 import -window root "$OUT/$1.png" 2>/dev/null
    read -r ox oy <<< "$ORIGIN"
    convert "$OUT/$1.png" -crop "${W}x$H+$((ox + L))+$((oy + T))" +repage "$OUT/$1-sample.png"
}
differs() { [ "$(compare -metric AE "$OUT/$1-sample.png" "$OUT/$2-sample.png" null: 2>&1 | cut -d' ' -f1)" -gt 500 ]; }
same() { [ "$(compare -metric AE "$OUT/$1-sample.png" "$OUT/$2-sample.png" null: 2>&1 | cut -d' ' -f1)" -eq 0 ]; }
away() { drive - point TAB_GAMES >/dev/null; }

start
ORIGIN=$(drive - origin | sed -n 's/origin //p')
drive - press TAB_FILTER >/dev/null
read -r _ _ L T R B <<< "$(drive - where SAMPLE)"; W=$((R - L)) H=$(((B - T) * 3 / 5))   # above the name shown while pointing
away
grab 1-custom
check "a sample picture is drawn (not a flat area)" \
    "[ \"\$(convert '$OUT/1-custom-sample.png' -colorspace gray -format '%[fx:standard_deviation>0.08]' info:)\" = 1 ]"
drive - point MODEL+4 >/dev/null                # point at Home TV
check "pointing at Home TV shows its sample" "grab 2-pointing-home-tv; differs 2-pointing-home-tv 1-custom"
check "pointing changes no setting" "[ \"\$(ini crt_model)\" = 0 ] && [ \"\$(ini mask_type)\" = 2 ] && [ \"\$(ini mask_strength)\" = 0.55 ]"
away
check "pointing away shows the selected model's sample again" "grab 3-away; same 3-away 1-custom"
drive - point MODEL+1 >/dev/null; sleep 2       # point at Sony PVM, then pick it
for _ in $(seq 20); do grab 4-pointing-pvm; differs 4-pointing-pvm 1-custom && break; sleep 0.5; done
drive - press MODEL+1 >/dev/null
away
check "picking Sony PVM applies it" "[ \"\$(ini crt_model)\" = 1 ] && [ \"\$(ini mask_type)\" = 1 ]"
check "the sample while pointing is the one shown after picking" "grab 5-picked-pvm; same 5-picked-pvm 4-pointing-pvm"
drive - press MODEL+4 >/dev/null               # then Home TV
away
grab 6-picked-home-tv
check "picking Home TV applies it" "[ \"\$(ini crt_model)\" = 4 ] && [ \"\$(ini mask_type)\" = 3 ]"
drive - press UNDO >/dev/null
away
check "Undo goes back to the saved values" \
    "[ \"\$(ini crt_model)\" = 0 ] && [ \"\$(ini mask_type)\" = 2 ] && [ \"\$(ini mask_size)\" = 4 ] && [ \"\$(ini mask_strength)\" = 0.55 ]"
check "after Undo the custom sample shows again" "grab 8-undone; same 8-undone 1-custom"
check "Undo is off after use" "drive - state UNDO | grep -q disabled"
drive - press MODEL+5 >/dev/null               # Arcade, then Manual: the custom values come back
check "picking Arcade applies it" "[ \"\$(ini crt_model)\" = 5 ]"
drive - press MODEL+0 >/dev/null
check "Manual brings back the custom values" \
    "[ \"\$(ini crt_model)\" = 0 ] && [ \"\$(ini mask_type)\" = 2 ] && [ \"\$(ini mask_size)\" = 4 ] && [ \"\$(ini mask_strength)\" = 0.55 ]"
drive - point MODEL+2 >/dev/null                # screenshot: pointing at Sony BVM, dark theme
grab 9-dark-pointing-bvm
quit

# Light theme and text size 150% (the window and its layout scale by 1.5).
printf '[app]\r\ntheme=1\r\ntext_size=150\r\n' > "$OUT/app/Data/phosphor.new"
tr -d '\r' < "$OUT/app/Data/phosphor.ini" | grep -v '^\[app\]$' | sed 's/$/\r/' >> "$OUT/app/Data/phosphor.new"
mv "$OUT/app/Data/phosphor.new" "$OUT/app/Data/phosphor.ini"
start
ORIGIN=$(drive - origin | sed -n 's/origin //p')
drive - press TAB_FILTER >/dev/null
drive - wheel 1000 1200 -10 >/dev/null           # scroll down: the window is taller than the screen at 150%
DISPLAY=:94 import -window root "$OUT/10-light-150-scrolled.png" 2>/dev/null
check "text size 150% opens the CRT filter tab with the custom values" "[ \"\$(ini source_lines)\" = 240 ] && [ \"\$(ini mask_type)\" = 2 ]"
quit
kill $XPID 2>/dev/null
exit $fail
