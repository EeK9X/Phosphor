#!/usr/bin/env bash
# A game's three profiles, saving and the games list (0.58), under Wine on a 4K screen at 300%: Add starts a profile from
# the look in use and Save keeps it; the numbers in the game's row switch; unsaved changes wait through a restart;
# Autosave saves each change and Undo changes still goes back; the list sorts and filters, and its switches save.
# Screenshots go to the output folder (default build/test/profiles).
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/profiles}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
APP=$OUT/app
rm -rf "$OUT"
mkdir -p "$APP/Data" "$APP/Profiles" /run/user/0 2>/dev/null
export WINEDEBUG=-all PHOSPHOR_TEST_NO_AUTO_CHECK=1 DISPLAY=:93 XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
cp dist/Phosphor-$VERSION/* "$APP/"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32 || exit 1
Xvfb :93 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
trap 'kill $XPID 2>/dev/null' EXIT
sleep 1
wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
fail=0
check() {   # waits up to 10 s: a slow machine may still be writing the file it looks at
    for _ in $(seq 20); do eval "$2" && echo "PASS $1" && return; sleep 0.5; done
    echo "FAIL $1"; fail=1
}
drive() { timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; }
press() { drive - press "$@" >/dev/null; sleep 0.7; }   # a control by its name in src/app/widgets.h
state() { drive - state "$1"; }
start() { (cd "$APP" && wine Phosphor.exe >/dev/null 2>&1 &); sleep 8; }
quit() { wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 2; }
shot() { import -window root "$OUT/$1.png" 2>/dev/null; }
value() {   # $1 section, $2 key, $3 game (default alpha)
    cat "$APP/Profiles/${3:-alpha}.exe.ini" 2>/dev/null | tr -d '\r' | awk -F' *= *' -v s="[$1]" -v k="$2" '/^\[/{d=$0==s;next} d&&$1==k{print $2}'
}
section() { grep -q "^\[$1\]" "$APP/Profiles/alpha.exe.ini" 2>/dev/null; }
app() { tr -d '\r' < "$APP/Data/phosphor.ini" | sed -n "s/^$1 *= *//p"; }
printf 'mode=portable\r\nbackup=\r\n' > "$APP/Data/install.ini"
printf '[app]\r\n[default]\r\nsource_lines=240\r\n' > "$APP/Data/phosphor.ini"
# Added in the order beta, gamma, alpha; gamma was played last.
printf '1\tC:\\G\\beta.exe\tBeta\r\n2\tC:\\G\\gamma.exe\tGamma\t9\r\n3\tC:\\G\\alpha.exe\tAlpha\r\n' > "$APP/Data/games.txt"

start
# ---- the list: the menu's "Show" heading counts as a line; Alpha's place read from the row that stays selected
press ROW+2; press TAB_FILTER; shot 1-default
press TAB_GAMES
place() { for i in 1 2 3; do state ROW+$i | grep -q '^on' && echo $i && return; done; echo gone; }
check "sorted by last played, then date added: Gamma, Alpha, Beta" "[ \"\$(place)\" = 2 ]"
press SORT; shot 2-sort; drive - pick 1 >/dev/null; sleep 1
check "A to Z puts Alpha first" "[ \"\$(place)\" = 1 ]"
press ROW_ON+1
check "its switch turns the filter off for that game" "[ \"\$(value game enabled_at_start)\" = 0 ] && state ROW_ON+1 | grep -q '^off'"
press SORT; drive - pick 5 >/dev/null; sleep 1; shot 3-only-on
check "the list can show only the games with the filter on" "state ROW+2 | grep -q '^o' && state ROW+3 | grep -q 'not shown'"
press SORT; drive - pick 4 >/dev/null; sleep 1
check "and all of them again" "state ROW+3 | grep -q '^o'"
press ROW_ON+1
check "the switch turns it on again" "[ \"\$(value game enabled_at_start)\" != 0 ]"

# ---- profiles
press ROW+1; press OPEN_CRT
check "CRT settings opens the game's look, on Default" "state PROFILE | grep -q ' 0\$' && state SAVE | grep -q '^off'"
press PROFILE 1; shot 4-added
check "Add starts profile 1 and saves nothing by itself" "state PROFILE | grep -q ' 1\$' && ! section 'saved 1'"
press MODEL+2
check "Save is there for the change, and nothing is saved before it" "state SAVE | grep -q '^off' && ! section 'saved 1'"
press SAVE
check "Save keeps it as profile 1" "section 'saved 1' && [ \"\$(value 'saved 1' crt_model)\" = 2 ] && state SAVE | grep -q '^disabled'"
press PROFILE 2; press MODEL+5; press SAVE; shot 5-two
check "a second profile keeps its own look" "[ \"\$(value 'saved 2' crt_model)\" = 5 ] && [ \"\$(value 'saved 1' crt_model)\" = 2 ]"
press TAB_GAMES; shot 6-row
press ROW_PROFILE+1 0
check "the numbers in the game's row switch profiles" "[ \"\$(value game profile)\" = 1 ] && [ \"\$(value profile crt_model)\" = 2 ]"

# ---- unsaved changes wait through a restart
press TAB_FILTER; press MODEL+1
check "a change is used at once and not saved" "[ \"\$(value profile crt_model)\" = 1 ] && [ \"\$(value 'saved 1' crt_model)\" = 2 ]"
quit; start
press TAB_GAMES; press ROW+1; press OPEN_CRT; shot 7-after-restart
check "after a restart it is still there, to save or undo" "state MODEL+1 | grep -q '^on' && state SAVE | grep -q '^off' && state UNDO | grep -q '^off'"
press UNDO
check "Undo changes goes back to the saved profile" "[ \"\$(value profile crt_model)\" = 2 ] && state MODEL+2 | grep -q '^on' && state UNDO | grep -q '^disabled'"
press MODEL+1; press PROFILE 2; press PROFILE 1
check "a change waits while another profile is in use" "state MODEL+1 | grep -q '^on' && state SAVE | grep -q '^off'"
press UNDO

# ---- Autosave, off at first
press MODEL+4                                   # not saved yet
press TAB_OPTIONS
check "Autosave is off at first" "state OPT_AUTOSAVE | grep -q '^off'"
press OPT_AUTOSAVE
check "its switch is saved" "[ \"\$(app autosave)\" = 1 ]"
check "turning it on saves what was waiting" "[ \"\$(value 'saved 1' crt_model)\" = 4 ]"
press TAB_FILTER; press UNDO
check "and Undo changes still goes back to the profile from before" "[ \"\$(value 'saved 1' crt_model)\" = 2 ]"
press MODEL+3; shot 8-autosave
check "with Autosave a change is saved at once, and there is no Save button" "[ \"\$(value 'saved 1' crt_model)\" = 3 ] && state SAVE | grep -q 'not shown'"
press UNDO
check "Undo changes still goes back" "[ \"\$(value 'saved 1' crt_model)\" = 2 ]"

# ---- Remove
press TAB_GAMES; press ROW+1; press REMOVE
drive Phosphor button 100 > "$OUT/remove.txt"
for _ in $(seq 40); do grep -q alpha "$APP/Data/games.txt" || break; sleep 0.25; done; sleep 0.5
check "Remove says it deletes the profiles, and does" "grep -q 'Remove Alpha' '$OUT/remove.txt' && grep -q 'profiles' '$OUT/remove.txt' && [ ! -e '$APP/Profiles/alpha.exe.ini' ] && ! grep -q alpha '$APP/Data/games.txt'"
quit
exit $fail
