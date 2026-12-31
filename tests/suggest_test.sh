#!/usr/bin/env bash
# Preset suggestions (0.38) under Wine on a 4K screen at 300% (288 DPI), with the 44 library presets downloaded and a
# stand-in for RetroArch (tests/fakegame.cpp named retroarch.exe, with made-up Genesis Plus GX and Snes9x cores):
#   - nothing is suggested until Phosphor is on for the game; then the card suggests the Genesis preset;
#   - "Try it" uses it on RetroArch's Sega Genesis look (the game gets it at once) without saving anything;
#   - "Save for this game" keeps it as the Genesis look only (retroarch.exe@mega_drive);
#   - loading other content (another core, a new window title) sends RetroArch's own look, and going back to the
#     Genesis core sends the saved Genesis look again: each console keeps its own look;
#   - "Not now" hides the SNES suggestion for good; the Presets menu's "Suggest presets for emulators" turns them off
#     and on (on brings back what "Not now" hid);
#   - "Get new presets" brings a newer suggestions list from the library ([data] suggest.txt) and the app uses it.
# Screenshots (dark 300%, light 300%, text size 150%) go to the output folder (default build/test/suggest).
# Needs: wine, xvfb, imagemagick, python3. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/suggest}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" "$OUT/app/Presets/Downloaded" "$OUT/game" "$OUT/srv"
export WINEDEBUG=-all
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
mkdir -p /run/user/0 2>/dev/null && export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
cp dist/Phosphor-$VERSION/* "$OUT/app/"
cp build/win/test/Phosphor.exe "$OUT/app/"   # the same program, able to use the local server
cp presets/*.phosphor "$OUT/app/Presets/Downloaded/"
printf '[app]\r\n[default]\r\ncrt_model=1\r\nsource_lines=240\r\n' > "$OUT/app/Data/phosphor.ini"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
x86_64-w64-mingw32-g++-posix -O2 -municode -mwindows tests/fakegame.cpp src/layer/status.cpp -o "$OUT/game/retroarch.exe" -static \
    -luser32 -lgdi32
echo 'int retro_api_version(void) { return 1; }' > "$OUT/core.c"
for c in genesis_plus_gx snes9x; do x86_64-w64-mingw32-gcc -shared -O2 "$OUT/core.c" -o "$OUT/game/${c}_libretro.dll"; done

# The library stand-in: the repository's index plus a newer suggestions list (version 99) that adds a made-up core.
cp presets/*.phosphor "$OUT/srv/"
sed 's/^version=.*/version=99/' presets/suggest.txt > "$OUT/srv/suggest.txt"
sed -i 's/^\[cores\]$/[cores]\nmade_up_core=nes/' "$OUT/srv/suggest.txt"
{ sed -n '1,/^\[data\]/p' presets/library.txt | sed 's/^version=.*/version=99/'; echo "suggest.txt=$(sha256sum "$OUT/srv/suggest.txt" | cut -d' ' -f1)"; } > "$OUT/srv/library.txt"
PORT=18767
python3 -I tests/update_server.py "$OUT/srv" $PORT > "$OUT/server.log" 2>&1 &
SPID=$!

Xvfb :95 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:95 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
drive() { DISPLAY=:95 timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; sleep 1.5; }
start() { (cd "$OUT/app" && DISPLAY=:95 PHOSPHOR_TEST_UPDATE_SERVER=127.0.0.1:$PORT wine Phosphor.exe >/dev/null 2>&1 &); sleep 10; }
quit() { DISPLAY=:95 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 4; }
shot() { DISPLAY=:95 import -window root -crop 2200x900+840+212 "$OUT/$1.png" 2>/dev/null; }
app() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | awk -F' *= *' -v k="$1" '$0=="[app]"{d=1;next} /^\[/{d=0} d&&$1==k{print $2}'; }
last() { tr -d '\r' < "$OUT/game/fakegame.log" 2>/dev/null | grep '^exe=retroarch.exe' | tail -1; }
look() {  # the mask values a preset file sets, as a pattern for fakegame.log's lines
    awk -F= '$1=="mask_type"{m=$2} $1=="mask_strength"{ms=$2} END{printf "mask=%d .*maskStr=%.2f", m, ms}' "presets/$1"
}
S=3
TRY="$(( 424 * S )) $(( 152 * S ))"      # "Try it" on the game card (left of "Not now", the status area's right end)
NOTNOW="$(( 492 * S )) $(( 152 * S ))"
SAVE="$(( 605 * S )) $(( 516 * S ))"     # "Save for this game" on the CRT filter tab
TOGGLE="$(( 558 * S )) $(( 88 * S ))"    # "Use Phosphor"
GENESIS=$(look console-genesis-composite.phosphor)

start
(cd "$OUT/game" && DISPLAY=:95 wine retroarch.exe --layer --core genesis_plus_gx_libretro.dll --core2 snes9x_libretro.dll >/dev/null 2>&1 &)
sleep 6
drive - click 100 66 >/dev/null                         # Games tab (the game is in front)
shot 1-not-listed
BEFORE=$(last)
drive - click $TRY >/dev/null                           # nothing there yet: Phosphor isn't on for the game
check "no suggestion before Phosphor is on for the game" "[ \"\$(last)\" = \"\$BEFORE\" ]"
drive - click $TOGGLE >/dev/null
sleep 3
shot 2-suggestion
drive - click $TRY >/dev/null
sleep 2
check "Try it sends the Genesis preset to RetroArch at once" "last | grep -q -- '$GENESIS'"
check "Try it saves nothing yet" "[ ! -e '$OUT/app/Profiles/retroarch.exe@mega_drive.ini' ] && [ ! -e '$OUT/app/Profiles/retroarch.exe.ini' ]"
shot 3-tried
G1=$(last)
drive - click $SAVE >/dev/null
check "Save for this game keeps it as RetroArch's Genesis look" "grep -q 'mask_type' '$OUT/app/Profiles/retroarch.exe@mega_drive.ini' 2>/dev/null"
check "RetroArch's own look is not touched" "[ ! -e '$OUT/app/Profiles/retroarch.exe.ini' ]"

# Other content: the SNES core. RetroArch gets its own (here the default) look, then the Genesis look comes back.
drive - key FakeGame 117 >/dev/null                     # F6
sleep 4
SNES=$(last)
echo "    game: $SNES"
check "another console sends RetroArch's own look" "[ \"\$(tr -d '\\r' < '$OUT/game/fakegame.log' | grep -c '^exe=retroarch')\" -ge 2 ] && [ \"\$SNES\" != \"\$G1\" ]"
drive - click 100 66 >/dev/null
shot 4-snes-suggestion
drive - click $NOTNOW >/dev/null
check "Not now remembers the SNES look's suggestion" "app suggest_off | grep -q 'retroarch.exe@snes'"
AFTER=$(last)
drive - click $TRY >/dev/null
check "after Not now there is no suggestion to try" "[ \"\$(last)\" = \"\$AFTER\" ]"
drive - key FakeGame 117 >/dev/null                     # F6: back to Genesis Plus GX
sleep 4
check "going back to the Genesis core sends the saved Genesis look" "[ \"\$(last)\" = \"\$G1\" ]"

# Ctrl+= in the game (0.56): the console's look changes, not RetroArch's own.
lines() { tr -d '\r' < "$OUT/app/Profiles/retroarch.exe@mega_drive.ini" | sed -n 's/^source_lines=//p'; }
WAS=$(lines)
drive - key FakeGame 120 >/dev/null                     # F9
sleep 2
check "one line more goes to the Genesis look" "[ -n '$WAS' ] && [ \"\$(lines)\" = $((WAS + 1)) ] && last | grep -q ' lines=$((WAS + 1)) '"
check "and RetroArch's own look stays as it was" "[ ! -e '$OUT/app/Profiles/retroarch.exe.ini' ]"

# The Presets menu switch (its commands reach the window while the CRT filter tab shows).
drive - click 450 66 >/dev/null
drive - send 9107 >/dev/null
check "Suggest presets for emulators turns off" "[ \"\$(app suggest_presets)\" = 0 ]"
drive - send 9107 >/dev/null
check "turning it on again brings back what Not now hid" "[ \"\$(app suggest_presets)\" = 1 ] && [ -z \"\$(app suggest_off)\" ]"

# A newer list from the library.
drive - send 9105 >/dev/null
OUTTXT=$(drive Phosphor expect "preset" 0)
echo "$OUTTXT" | head -3 | sed 's/^/    /'
drive Phosphor expect "preset" 1 >/dev/null
check "Get new presets saves the newer suggestions list" "grep -q 'made_up_core=nes' '$OUT/app/Presets/Downloaded/suggest.txt' 2>/dev/null"
check "it is the exact published file" "[ \"\$(sha256sum '$OUT/app/Presets/Downloaded/suggest.txt' | cut -d' ' -f1)\" = \"\$(sha256sum '$OUT/srv/suggest.txt' | cut -d' ' -f1)\" ]"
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
    case $setting in *150*) drive - click $(awk -v s=5.25 'BEGIN{printf "%d %d", 40*s, 22*s}') >/dev/null; DISPLAY=:95 import -window root "$OUT/5-light-150.png" 2>/dev/null ;;
                     *) drive - click 100 66 >/dev/null; shot 6-dark-300 ;; esac
    DISPLAY=:95 wine taskkill /f /im retroarch.exe >/dev/null 2>&1
    quit
done
kill $SPID $XPID 2>/dev/null
wait $XPID 2>/dev/null
exit $fail
