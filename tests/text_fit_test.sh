#!/usr/bin/env bash
# No text is cut off, on any tab, settings page or preset window, under Wine on a 4K screen at 300%.
# Old bugs: 0.39.0 showed two of the three lines of the note under About > Updates (fixed in 0.39.2); 0.37.0's Browse
# presets first left the category out of the names in All.
# Uses a test build that checks each text it draws against its box (tests/text_check.h) and opens with the made-up games
# of the README pictures. It counts lines at Segoe UI's height; the width is that of the font Wine has.
# Steps wait for the text they need, not for a fixed time.
# Needs: wine, xvfb, imagemagick. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/text-fit}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" "$OUT/app/Presets/Downloaded" /run/user/0 2>/dev/null
export WINEDEBUG=-all XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0} DISPLAY=:92
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
./build.sh textcheck > "$OUT/build.txt" 2>&1 || { tail -20 "$OUT/build.txt"; echo "FAIL the test build"; exit 1; }
cp dist/Phosphor-$VERSION/* "$OUT/app/"
cp build/win/textcheck/Phosphor.exe "$OUT/app/"
cp presets/*.phosphor "$OUT/app/Presets/Downloaded/"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
Xvfb :92 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
for _ in $(seq 40); do [ -e /tmp/.X11-unix/X92 ] && break; sleep 0.25; done
wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
drive() { timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; }
shot() { import -window root "$OUT/$1.png" 2>/dev/null; }
LOG=
start() {   # $1 log name; the app writes each text it draws there
    LOG="$OUT/$1.log"
    : > "$LOG"
    (cd "$OUT/app" && PHOSPHOR_TEST_TEXT_LOG="Z:$(echo "$LOG" | tr '/' '\\')" wine Phosphor.exe --screenshot-demo videos >/dev/null 2>&1 &)
    drawn "Browsers and apps" || { kill $XPID; exit 1; }
}
quit() {
    wine taskkill /f /im Phosphor.exe >/dev/null 2>&1
    for _ in $(seq 40); do wine tasklist 2>/dev/null | grep -qi '^Phosphor.exe' || break; sleep 0.25; done
}
drawn() {   # waits until a text starting with $1 is on screen
    for _ in $(seq 120); do grep -qF ": $1" "$LOG" && return 0; sleep 0.25; done
    check "\"$1\" is drawn" false
    return 1
}
click() { drive - click $(( $1 * SIZE / 100 )) $(( $2 * SIZE / 100 )) >/dev/null; }
settled() {   # waits until the page is drawn to the end: no new text for a second
    local n=-1 now
    for _ in $(seq 30); do now=$(wc -l < "$LOG"); [ "$now" = "$n" ] && return; n=$now; sleep 1; done
}
fits() {   # $1 name, $2 what counts as cut off (default: also a line that ends in an ellipsis), $3 texts expected at least; layout faults always count
    settled
    check "$1: every text fits ($(wc -l < "$LOG") texts)" "[ \$(wc -l < '$LOG') -gt ${3:-100} ] && ! grep -E '^(${2:-CUT|DOTS}|LAYOUT) ' '$LOG' | sed 's/^/    /' | grep ."
}
ini() { printf "[app]\r\ntext_size=$SIZE\r\nvideos=1\r\n$1" > "$OUT/app/Data/phosphor.ini"; }

# Clicks in uidrive's 12 px layout, 3 px per DIP at 100% text size.
for SIZE in ${SIZES:-100 70 150}; do
    names=$(for i in $(seq 14); do printf 'tool%s.exe, ' $i; done)
    ini "not_games=${names%, }\r\n"
    start "size-$SIZE"
    click 168 66;   drawn "Your games"
    click 1265 66;  drawn "Check at startup"
    click 400 858;  drawn "MinHook"
    [ $SIZE = 100 ] && shot 1-about
    click 168 66;   drawn "Hidden programs (14)"
    # The dialog has room for 12 programs and says there are more (0.31 review).
    click 1620 561
    text=$(drive Phosphor expect "Hidden programs" 1)
    click 1008 66;  drawn "OLED pixel shift"
    check "text size $SIZE%: the list of hidden programs says when it shows only 12 of them" "echo \"\$text\" | grep -q 'Showing 12 of 14'"
    # Start in the tray shows only while Start with Windows is on.
    click 588 753;  drawn "Start in the tray"
    click 588 753
    click 714 66;   drawn "Resolution"
    click 510 1548   # the model's tube and bezel: shows the settings that need a curve or a bezel
    for page in "1166 Mask strength" "1361 Edge ringing" "1555 White point" "1749 Curve shape" "1944 Picture size"; do
        click "${page%% *}" 408
        drawn "${page#* }"
    done
    fits "text size $SIZE%, all tabs, settings pages and the hidden programs"
    if [ $SIZE = 100 ]; then
        # Browse presets, on All: names with their category.
        : > "$LOG"
        drive - send 9103 >/dev/null
        drawn "Arcade: "
        drive "Browse presets" expect "Groups:" 0 >/dev/null
        shot 2-browse
        fits "Browse presets" CUT 20   # each row shows its description on one line; the preview has all of it
        check "Browse presets: All shows names with their category" "[ \$(grep -oE ': (Arcade|Console): .*' '$LOG' | sort -u | wc -l) -ge 4 ]"
        drive "Browse presets" expect "Groups:" 2 >/dev/null
        # Pick over the game: CRT models (a model is in use), then presets.
        : > "$LOG"
        click 1458 234   # its button, on the CRT filter tab
        drawn "Up and Down try a CRT model"
        drive "Pick over the game" expect "Showing:" 492 >/dev/null
        drawn "Up and Down try a preset"
        shot 3-panel
        fits "Pick over the game" CUT 10
        drive "Pick over the game" expect "Showing:" 491 >/dev/null
    fi
    quit
done

# The dialogs a person meets first and last, and those with text boxes or rows to click.
dialog() {   # $1 name, $2 text to wait for, $3 button
    drive Phosphor expect "$2" "$3" > "$OUT/dialog.txt"
    check "the $1 dialog opens" "grep -qF \"$2\" '$OUT/dialog.txt'"
}
plain() { (cd "$OUT/app" && PHOSPHOR_TEST_TEXT_LOG="Z:$(echo "$LOG" | tr '/' '\\\\')" wine Phosphor.exe "$@" >/dev/null 2>&1 &); }
LOG="$OUT/dialogs.log"; : > "$LOG"
rm -rf "$OUT/app/Data"
plain
dialog "first start" "How should Phosphor keep its settings?" 101
dialog "settings copy" "Keep a copy of your settings?" 300
drawn "Your games"
click 714 66
drive - send 9100 >/dev/null
dialog "Save preset" "Save preset" 2
click 1668 579
drive - pick 12 >/dev/null
dialog "Custom resolution" "Custom resolution" 442
quit
plain --uninstall
dialog Uninstall "Uninstall Phosphor?" 2
fits "the first start, Save preset, Custom resolution and Uninstall dialogs" CUT 30
quit
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
