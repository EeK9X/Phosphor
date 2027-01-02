#!/usr/bin/env bash
# Preset suggestions (0.38) under Wine on a 4K screen at 300% (288 DPI), with a stand-in for RetroArch
# (tests/fakegame.cpp named retroarch.exe, with made-up Genesis Plus GX and Snes9x cores):
#   - nothing is suggested until the Filter switch is on for the game; then the top row suggests the Genesis preset;
#   - "Try it" uses it on RetroArch's Sega Genesis look (the game gets it at once), opens the CRT filter tab and saves
#     no profile; Save keeps it as the Genesis look only (retroarch.exe@mega_drive);
#   - loading other content (another core, a new window title) sends RetroArch's own look, and going back to the
#     Genesis core sends the saved Genesis look again: each console keeps its own look;
#   - "Not now" hides the SNES suggestion for good.
# Screenshots (dark 300%, light text size 150%) go to the output folder (default build/test/suggest).
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/suggest}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" "$OUT/game"
export WINEDEBUG=-all
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
mkdir -p /run/user/0 2>/dev/null && export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
cp dist/Phosphor-$VERSION/* "$OUT/app/"
printf '[app]\r\n[default]\r\ncrt_model=1\r\nsource_lines=240\r\n' > "$OUT/app/Data/phosphor.ini"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
x86_64-w64-mingw32-g++-posix -O2 -municode -mwindows tests/fakegame.cpp src/layer/status.cpp -o "$OUT/game/retroarch.exe" -static \
    -luser32 -lgdi32
echo 'int retro_api_version(void) { return 1; }' > "$OUT/core.c"
for c in genesis_plus_gx snes9x; do x86_64-w64-mingw32-gcc -shared -O2 "$OUT/core.c" -o "$OUT/game/${c}_libretro.dll"; done

Xvfb :95 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:95 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
fail=0
check() {   # waits up to 10 s: a slow machine may still be writing the file it looks at
    for _ in $(seq 20); do eval "$2" && echo "PASS $1" && return; sleep 0.5; done
    echo "FAIL $1"; fail=1
}
drive() { DISPLAY=:95 timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; sleep 1.5; }
start() { (cd "$OUT/app" && DISPLAY=:95 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10; }
quit() { DISPLAY=:95 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 4; }
shot() { DISPLAY=:95 import -window root -crop 2200x900+840+212 "$OUT/$1.png" 2>/dev/null; }
app() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[app]"{d=1;next} /^\[/{d=0} d&&$1==k{print $2}'; }
last() { tr -d '\r' < "$OUT/game/fakegame.log" 2>/dev/null | grep '^exe=retroarch.exe' | tail -1; }
look() {  # the mask values a preset file sets, as a pattern for fakegame.log's lines
    awk -F= '$1=="mask_type"{m=$2} $1=="mask_strength"{ms=$2} END{printf "mask=%d .*maskStr=%.2f", m, ms}' "presets/$1"
}
saved() { grep -q '^\[saved 1\]' "$OUT/app/Profiles/$1.ini" 2>/dev/null; }
GENESIS=$(look console-genesis-composite.phosphor)

start
(cd "$OUT/game" && DISPLAY=:95 wine retroarch.exe --layer --core genesis_plus_gx_libretro.dll --core2 snes9x_libretro.dll >/dev/null 2>&1 &)
sleep 6
drive - press TAB_GAMES >/dev/null
shot 1-not-listed
check "no suggestion before the filter is on for the game" "drive - state TRY | grep -q 'not shown'"
drive - press NOW_ON >/dev/null
sleep 3
shot 2-suggestion
drive - press TRY >/dev/null
sleep 2
check "Try it sends the Genesis preset to RetroArch at once" "last | grep -q -- '$GENESIS'"
check "Try it opens the CRT filter tab and saves no profile yet" "drive - state SAVE | grep -q '^off\|^on' && ! saved retroarch.exe@mega_drive && ! saved retroarch.exe"
shot 3-tried
G1=$(last)
drive - press SAVE >/dev/null
check "Save keeps it as RetroArch's Genesis look" "saved retroarch.exe@mega_drive"
check "RetroArch's own look is not touched" "! grep -q '^mask_type' '$OUT/app/Profiles/retroarch.exe.ini' 2>/dev/null"

# Other content: the SNES core. RetroArch gets its own (here the default) look, then the Genesis look comes back.
drive - key FakeGame 117 >/dev/null                     # F6
sleep 4
SNES=$(last)
echo "    game: $SNES"
check "another console sends RetroArch's own look" "[ \"\$(tr -d '\\r' < '$OUT/game/fakegame.log' | grep -c '^exe=retroarch')\" -ge 2 ] && [ \"\$SNES\" != \"\$G1\" ]"
drive - press TAB_GAMES >/dev/null
shot 4-snes-suggestion
drive - press NOT_NOW >/dev/null
check "Not now remembers the SNES look's suggestion" "app suggest_off | grep -q 'retroarch.exe@snes'"
check "after Not now there is no suggestion to try" "drive - state TRY | grep -q 'not shown'"
drive - key FakeGame 117 >/dev/null                     # F6: back to Genesis Plus GX
sleep 4
check "going back to the Genesis core sends the saved Genesis look" "[ \"\$(last)\" = \"\$G1\" ]"

# Ctrl+= in the game (0.56): the console's look changes, not RetroArch's own.
lines() { tr -d '\r' < "$OUT/app/Profiles/retroarch.exe@mega_drive.ini" | awk -F' *= *' '/^\[/{d=$0=="[profile]"} d&&$1=="source_lines"{print $2}'; }
WAS=$(lines)
drive - key FakeGame 120 >/dev/null                     # F9
sleep 2
check "one line more goes to the Genesis look" "[ -n '$WAS' ] && [ \"\$(lines)\" = $((WAS + 1)) ] && last | grep -q ' lines=$((WAS + 1)) '"
check "and RetroArch's own look stays as it was" "! grep -q '^mask_type' '$OUT/app/Profiles/retroarch.exe.ini' 2>/dev/null"

DISPLAY=:95 wine taskkill /f /im retroarch.exe >/dev/null 2>&1
quit

# Light theme at text size 150%, then dark at 100% for the fit check: the suggestion line with the game listed.
for setting in 'theme=1\r\ntext_size=150' 'theme=0\r\ntext_size=100'; do
    tr -d '\r' < "$OUT/app/Data/phosphor.ini" | grep -vE '^(theme|text_size|suggest_off)=' | sed "s/^\[app\]$/[app]\n$setting/" | sed 's/$/\r/' > "$OUT/app/Data/phosphor.new"
    mv "$OUT/app/Data/phosphor.new" "$OUT/app/Data/phosphor.ini"
    rm -f "$OUT/app/Profiles/retroarch.exe@snes.ini"
    start
    (cd "$OUT/game" && DISPLAY=:95 wine retroarch.exe --layer --core snes9x_libretro.dll >/dev/null 2>&1 &)
    sleep 6
    drive - press TAB_GAMES >/dev/null
    DISPLAY=:95 import -window root "$OUT/5-$(tr -dc 0-9 <<< "${setting#*size}").png" 2>/dev/null
    check "the suggestion shows with ${setting/'\r\n'/, }" "drive - state TRY | grep -q '^off\|^on'"
    if [[ $setting = *100 ]]; then   # the SNES look is selected, and only Genesis has a saved one
        drive - press REMOVE >/dev/null
        drive Phosphor button 100 > "$OUT/remove.txt"
        sleep 1
        check "Remove says it deletes the profile of the other console, and does" "grep -q 'deletes its saved profile' '$OUT/remove.txt' && ! saved retroarch.exe@mega_drive"
        check "and the filter goes off in the running game" "last | grep -q 'enabled=0'"
    fi
    DISPLAY=:95 wine taskkill /f /im retroarch.exe >/dev/null 2>&1
    quit
done
kill $XPID 2>/dev/null
wait $XPID 2>/dev/null
exit $fail
