#!/usr/bin/env bash
# Files that aren't Phosphor's survive it (0.47), under Wine: Phosphor unzipped into a folder that is already in use, with
# the settings copy in another one. Checks a start, saving and deleting game profiles, a profiles folder whose drive isn't
# connected, and both uninstall choices. The copy starts loose in the picked folder, as 0.46 left it.
# Needs: wine, xvfb. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/other-files}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT"
export WINEDEBUG=-all PHOSPHOR_TEST_NO_AUTO_CHECK=1
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
Xvfb :92 -screen 0 1920x1080x24 >/dev/null 2>&1 &
XPID=$!
trap 'kill $XPID 2>/dev/null' EXIT
sleep 1
export DISPLAY=:92
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
drive() { timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; }
APP=$OUT/Downloads COPY=$OUT/Documents
OWN=$COPY/"Phosphor Settings"
OTHERS=("$APP/notes.txt.old" "$APP/Data/thesis.docx" "$APP/Data/update/driver.zip" "$APP/Profiles/other.ini" "$APP/Presets/other.phosphor"
        "$COPY/essay.txt" "$COPY/Profiles/other.ini" "$COPY/Presets/other.phosphor")
PROFILE='; Phosphor profile for x. Missing values come from [default] in phosphor.ini.\r\n[profile]\r\nglow=0.5\r\n'
untouched() { local f; for f in "${OTHERS[@]}"; do [ "$(cat "$f" 2>/dev/null)" = mine ] || { echo "  gone: ${f#"$OUT"/}"; return 1; }; done; }
fresh() {   # $1: a line for phosphor.ini
    rm -rf "$APP" "$COPY"
    mkdir -p "$APP/Data/update/new" "$APP/Profiles" "$APP/Presets" "$COPY/Profiles" "$COPY/Presets"
    cp dist/Phosphor-$VERSION/* "$APP/"
    local f; for f in "${OTHERS[@]}"; do printf mine > "$f"; done
    printf x > "$APP/phosphor_dx.dll.old"
    printf x > "$APP/phosphor_dx.dll.1.old"
    printf 'mode=portable\r\nbackup=Z:%s\r\n' "$(tr / '\\' <<< "$COPY")" > "$APP/Data/install.ini"
    printf "[default]\r\nglow=0.4\r\n$1\r\n[mygame.exe]\r\nglow=0.5\r\n" > "$APP/Data/phosphor.ini"   # 0.6 kept games there: a start saves mygame's profile
    printf '[default]\r\n' > "$COPY/phosphor.ini"
    printf "$PROFILE" > "$COPY/Profiles/saved.exe.ini"
}
start() { (cd "$APP" && wine Phosphor.exe >/dev/null 2>&1 &); for _ in $(seq 40); do sleep 0.5; [ -f "$OWN/games.txt" ] && break; done; sleep 2; }
quit() { wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 1; }
uninstall() {
    (cd "$APP" && wine Phosphor.exe --uninstall >/dev/null 2>&1 &)
    drive Phosphor wait >/dev/null; drive Phosphor button "$1" >/dev/null; sleep 3
    drive Phosphor wait >/dev/null; drive Phosphor button 1 >/dev/null
    for _ in $(seq 40); do sleep 0.5; [ -e "$APP/Phosphor.exe" ] || break; done; sleep 1
}

fresh ""
start
check "start: other files are untouched" untouched
check "start: Phosphor's own .old files are cleared" "[ ! -e '$APP/phosphor_dx.dll.old' ] && [ ! -e '$APP/phosphor_dx.dll.1.old' ]"
check "start: the loose copy moved into a folder of its own" "[ -f '$OWN/phosphor.ini' ] && [ -f '$OWN/Profiles/saved.exe.ini' ] && [ ! -e '$COPY/phosphor.ini' ] && [ ! -e '$COPY/Profiles/saved.exe.ini' ]"
check "start: a saved game profile is in the copy" "[ -f '$OWN/Profiles/mygame.exe.ini' ]"
check "start: install.ini names the new folder" "grep -q 'Phosphor Settings' '$APP/Data/install.ini'"
quit
uninstall 201
check "keep my settings: other files are untouched" untouched
check "keep my settings: the copy stays" "[ -f '$OWN/phosphor.ini' ] && [ -f '$OWN/Profiles/mygame.exe.ini' ]"
check "keep my settings: nothing else of Phosphor's is left" "[ ! -e '$APP/Phosphor.exe' ] && [ ! -e '$APP/Data/install.ini' ] && [ ! -e '$APP/Data/update/new' ] && [ ! -e '$APP/Profiles/mygame.exe.ini' ]"
quit

# A power cut can leave the settings files empty, or full of zeros.
printf '1\tC:\\Games\\listed.exe\tListed\r\n' > "$OUT/games.txt"
fresh ""
mkdir -p "$OWN"
mv "$COPY/phosphor.ini" "$COPY/Profiles/saved.exe.ini" "$OWN/"
printf '[default]\r\nglow=0.7\r\n' > "$OWN/phosphor.ini"
: > "$APP/Data/phosphor.ini"
head -c 64 /dev/zero > "$APP/Data/games.txt"
cp "$OUT/games.txt" "$OWN/games.txt"
start
check "blank settings files: the copy is kept" "grep -q 'glow=0.7' '$OWN/phosphor.ini' && grep -q 'listed.exe' '$OWN/games.txt'"
check "blank settings files: Phosphor takes them from the copy" "grep -q 'glow=0.7' '$APP/Data/phosphor.ini' && grep -q 'listed.exe' '$APP/Data/games.txt'"
quit

fresh "[paths]\r\nprofiles=Q:\\\\\\\\Unplugged"
start
check "profiles drive not connected: the profiles in the copy stay" "[ -f '$OWN/Profiles/saved.exe.ini' ]"
quit
uninstall 203
check "delete everything: other files are untouched" untouched
check "delete everything: the copy is gone" "[ ! -e '$OWN' ]"
check "delete everything: Phosphor's files are gone" "[ ! -e '$APP/Phosphor.exe' ] && [ ! -e '$APP/Data/phosphor.ini' ]"
quit
[ $fail = 0 ] && echo "All good" || exit 1
