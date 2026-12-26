#!/usr/bin/env bash
# First start, tabs, themes and uninstall under Wine on a 4K screen at 300% (288 DPI), driven like a user would.
# Checks: a fresh folder asks how to keep the settings (Portable/Standard) and whether to keep a copy, the answer is
# written to the Data folder and nothing outside it, the window shows the version and opens dark, every tab opens, About shows the Ko-fi link,
# Light theme is light, uninstall Cancel leaves everything, "keep my settings" leaves a copy in AppData, and
# "delete everything" removes Phosphor's files and settings and says so. Screenshots go to the output folder
# (default build/test/firstrun).
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/firstrun}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT"
export WINEDEBUG=-all
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
Xvfb :94 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
export DISPLAY=:94
wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
ROAMING=$(winepath -u "$(wine cmd /c echo %APPDATA% 2>/dev/null | tr -d '\r')" 2>/dev/null)
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
drive() { timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; }
quit() { wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 4; }
shot() { import -window root -crop "${2:-3200x2160+0+0}" "$OUT/$1.png" 2>/dev/null; }
# Brightness (0-255) of the window background at a point of the screen.
light() { convert "$OUT/$1.png" -format "%[fx:int(255*p{$2,$3}.intensity)]" info: 2>/dev/null; }
fresh() {   # a new portable folder, as unzipped, and no settings copy from earlier runs
    rm -rf "$OUT/app" "$ROAMING/Phosphor Settings"
    mkdir -p "$OUT/app"
    cp dist/Phosphor-$VERSION/* "$OUT/app/"
}

# --- First start: Portable, no copy
fresh
(cd "$OUT/app" && wine Phosphor.exe >/dev/null 2>&1 &)
drive Phosphor wait > "$OUT/first-1.txt"
shot 1-first-start 3840x2160+0+0
check "first start asks how to keep the settings" "grep -q 'How should Phosphor keep its settings' '$OUT/first-1.txt'"
check "Portable and Standard are offered" "grep -q 'Portable' '$OUT/first-1.txt' && grep -q 'Standard' '$OUT/first-1.txt'"
drive Phosphor button 101 >/dev/null; sleep 2         # Portable
drive Phosphor wait > "$OUT/first-2.txt"
shot 2-copy-question 3840x2160+0+0
check "then asks whether to keep a copy" "grep -q 'Keep a copy of your settings' '$OUT/first-2.txt'"
check "no copy is a choice" "grep -q 'No copy' '$OUT/first-2.txt'"
drive Phosphor button 300 >/dev/null; sleep 8         # No copy
drive - size > "$OUT/size.txt"
check "the main window opens with the version in its title" "grep -q 'title Phosphor $VERSION' '$OUT/size.txt'"
check "portable: settings are in the Data folder" "[ -f '$OUT/app/Data/install.ini' ]"
check "no copy outside the folder" "[ ! -e '$ROAMING/Phosphor Settings' ]"
shot 3-games-dark
check "opens dark (background $(light 3-games-dark 1800 1500))" "[ $(light 3-games-dark 1800 1500) -lt 80 ]"
# Every tab (300%: tab centers at 3x their 100% positions).
for tab in "games 168" "filter 450" "options 744" "about 1002"; do
    set -- $tab
    drive - click "$2" 66 >/dev/null; sleep 2
    shot "4-tab-$1-dark"
    check "tab $1 opens and draws" "[ \$(convert '$OUT/4-tab-$1-dark.png' -format '%k' info:) -gt 20 ]"
done
# About: the Ko-fi support link is drawn in the link color (accent blue) under the license line.
kofi=$(convert "$OUT/4-tab-about-dark.png" -crop 760x80+780+690 +repage -fuzz 12% -fill 'rgb(255,0,255)' -opaque 'rgb(74,166,255)' \
    -fill black +opaque 'rgb(255,0,255)' -format '%[fx:int(mean.r*w*h)]' info: 2>/dev/null)
check "About shows the Ko-fi support link ($kofi link pixels)" "[ \${kofi:-0} -gt 1000 ]"
# About: the project link (github.com/EeK9X/Phosphor) under "Source code" on the right, 344 DIP right and 226 DIP
# below the Ko-fi link (202 before 0.39.2's taller Updates card), also in the link color.
src=$(convert "$OUT/4-tab-about-dark.png" -crop 700x80+1990+1640 +repage -fuzz 12% -fill 'rgb(255,0,255)' -opaque 'rgb(74,166,255)' \
    -fill black +opaque 'rgb(255,0,255)' -format '%[fx:int(mean.r*w*h)]' info: 2>/dev/null)
check "About shows the source code link ($src link pixels)" "[ \${src:-0} -gt 1000 ]"
cmp -s "$OUT/4-tab-games-dark.png" "$OUT/4-tab-options-dark.png" && { echo "FAIL tabs show different pages"; fail=1; } || echo "PASS tabs show different pages"
drive - click 168 66 >/dev/null; sleep 1
quit
# Light theme (Options > Theme writes theme=1).
sed -i 's/^theme=.*\r\?$//' "$OUT/app/Data/phosphor.ini"
if grep -q '^\[app\]' "$OUT/app/Data/phosphor.ini" 2>/dev/null; then
    sed -i 's/^\[app\]\r\?$/[app]\r\ntheme=1\r/' "$OUT/app/Data/phosphor.ini"
else
    printf '\r\n[app]\r\ntheme=1\r\n' >> "$OUT/app/Data/phosphor.ini"
fi
(cd "$OUT/app" && wine Phosphor.exe >/dev/null 2>&1 &); sleep 10
shot 5-games-light
check "Light theme is light (background $(light 5-games-light 1800 1500))" "[ $(light 5-games-light 1800 1500) -gt 170 ]"
quit

# --- Uninstall: Cancel leaves everything
(cd "$OUT/app" && wine Phosphor.exe --uninstall >/dev/null 2>&1 &)
drive Phosphor wait > "$OUT/uninstall-1.txt"
shot 6-uninstall 3840x2160+0+0
check "uninstall asks first" "grep -q 'Uninstall Phosphor?' '$OUT/uninstall-1.txt'"
check "uninstall offers keep and delete" "grep -q 'Uninstall and keep my settings' '$OUT/uninstall-1.txt' && grep -q 'Uninstall and delete everything' '$OUT/uninstall-1.txt'"
drive Phosphor button 2 >/dev/null; sleep 4          # Cancel
check "Cancel removes nothing" "[ -f '$OUT/app/Phosphor.exe' ] && [ -f '$OUT/app/phosphor_layer.dll' ] && [ -f '$OUT/app/Data/install.ini' ]"
quit

# --- Uninstall and keep my settings: the copy is in AppData\Roaming\Phosphor Settings
(cd "$OUT/app" && wine Phosphor.exe --uninstall >/dev/null 2>&1 &)
drive Phosphor wait >/dev/null
drive Phosphor button 201 >/dev/null; sleep 4
drive Phosphor wait > "$OUT/uninstall-2.txt"
shot 7-uninstalled-kept 3840x2160+0+0
check "keep: says where the settings are" "grep -q 'Phosphor is uninstalled' '$OUT/uninstall-2.txt' && grep -q 'Phosphor Settings' '$OUT/uninstall-2.txt'"
check "keep: settings copied to AppData" "[ -f '$ROAMING/Phosphor Settings/phosphor.ini' ]"
drive Phosphor button 1 >/dev/null; sleep 8
check "keep: Phosphor's files are gone" "[ ! -e '$OUT/app/phosphor_layer.dll' ] && [ ! -e '$OUT/app/phosphor_dx.dll' ] && [ ! -e '$OUT/app/Data/install.ini' ]"
quit

# --- Uninstall and delete everything
fresh
mkdir -p "$OUT/app/Data"   # portable, set up before
printf '[app]\r\ntheme=0\r\n' > "$OUT/app/Data/phosphor.ini"
(cd "$OUT/app" && wine Phosphor.exe --uninstall >/dev/null 2>&1 &)
drive Phosphor wait >/dev/null
drive Phosphor button 203 >/dev/null; sleep 4
drive Phosphor wait > "$OUT/uninstall-3.txt"
shot 8-uninstalled-deleted 3840x2160+0+0
check "delete: says nothing is kept" "grep -q 'Nothing of Phosphor' '$OUT/uninstall-3.txt'"
drive Phosphor button 1 >/dev/null; sleep 8
check "delete: settings and files are gone" "[ ! -e '$OUT/app/Data/phosphor.ini' ] && [ ! -e '$OUT/app/phosphor_layer.dll' ]"
check "delete: no copy outside the folder" "[ ! -e '$ROAMING/Phosphor Settings' ]"
quit

# --- First start with a settings copy whose profiles folder is on another computer: this PC's folder is used instead
fresh
mkdir -p "$ROAMING/Phosphor Settings/Profiles"
printf '[app]\r\ntheme=1\r\n[paths]\r\nprofiles=\\\\phosphor-test.invalid\\share\r\n' > "$ROAMING/Phosphor Settings/phosphor.ini"
printf '[profile]\r\nglow=0.5\r\n' > "$ROAMING/Phosphor Settings/Profiles/mygame.exe.ini"
(cd "$OUT/app" && wine Phosphor.exe >/dev/null 2>&1 &)
drive Phosphor wait >/dev/null
drive Phosphor button 101 >/dev/null; sleep 2         # Portable
drive Phosphor wait >/dev/null
drive Phosphor button 300 >/dev/null; sleep 4         # No copy
drive Phosphor wait > "$OUT/restore.txt"
shot 9-restored-profiles 3840x2160+0+0
check "restore: says the profiles are now on this PC" "grep -q 'Your profiles are now on this PC' '$OUT/restore.txt'"
drive Phosphor button 1 >/dev/null; sleep 6
check "restore: the settings came back without the other computer" "grep -q '^theme=1' '$OUT/app/Data/phosphor.ini' && ! grep -q 'phosphor-test' '$OUT/app/Data/phosphor.ini'"
check "restore: the game's profile is in Phosphor's own folder" "[ -f '$OUT/app/Profiles/mygame.exe.ini' ]"
quit

# --- "Don't restore", then a copy in the same place: the old copy is kept beside the new one
fresh
rm -rf "$ROAMING/Phosphor Settings (old)"
mkdir -p "$ROAMING/Phosphor Settings/Profiles"
printf '[app]\r\ntheme=1\r\n' > "$ROAMING/Phosphor Settings/phosphor.ini"
printf '1\tC:\\Games\\mygame.exe\tMy game\r\n' > "$ROAMING/Phosphor Settings/games.txt"
printf '[profile]\r\nglow=0.5\r\n' > "$ROAMING/Phosphor Settings/Profiles/mygame.exe.ini"
(cd "$OUT/app" && wine Phosphor.exe >/dev/null 2>&1 &)
drive Phosphor wait >/dev/null
drive Phosphor button 402 >/dev/null; sleep 2         # Don't restore
drive Phosphor button 101 >/dev/null; sleep 2         # Portable
drive Phosphor wait > "$OUT/keep-old.txt"
shot 10-older-copy-kept 3840x2160+0+0
check "don't restore: says the older copy is kept" "grep -q 'is kept as Phosphor Settings (old)' '$OUT/keep-old.txt'"
drive Phosphor button 301 >/dev/null; sleep 8         # Copy to my Windows account
OLD="$ROAMING/Phosphor Settings (old)"
check "don't restore: the old settings, game list and profile are kept" "grep -q '^theme=1' '$OLD/phosphor.ini' && grep -q 'mygame.exe' '$OLD/games.txt' && [ -f '$OLD/Profiles/mygame.exe.ini' ]"
check "don't restore: Phosphor starts fresh, with a copy of its own" "[ -f '$ROAMING/Phosphor Settings/games.txt' ] && ! grep -q 'mygame.exe' '$ROAMING/Phosphor Settings/games.txt' '$OUT/app/Data/games.txt'"
quit
rm -rf "$ROAMING/Phosphor Settings" "$OLD"

wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 96 /f >/dev/null 2>&1
kill $XPID 2>/dev/null
exit $fail
