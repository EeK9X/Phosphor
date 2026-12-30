#!/usr/bin/env bash
# Preset library (0.21) under Wine on a 4K screen at 300% (288 DPI), against a local stand-in for GitHub's contents
# API (tests/update_server.py) with made-up presets. Checks: nothing is asked of GitHub until the person presses
# "Get new presets"; no request carries a token (a leftover one is removed); new presets are listed (one needing a newer Phosphor is counted, not
# added) and "Add them" writes them to Presets\Downloaded; the Presets menu shows them under "Downloaded"; a second check
# finds nothing new; a changed preset is offered as an update; a download that fails its SHA-256 adds nothing; an older
# library is refused; Remove keeps a preset out of later checks until "Bring back"; the person's own presets are never
# touched. The Games tab's presets button (0.52): the daily check turns it blue, it opens the list, Use goes to the
# CRT filter tab, and the library is left alone with the daily check off or when it was never used. Screenshots (dark
# 300%, light 300%) go to the output folder (default build/test/preset-library).
# Needs: wine, xvfb, imagemagick, python3. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/preset-library}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" "$OUT/app/Presets" "$OUT/srv"
export WINEDEBUG=-all
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
cp dist/Phosphor-$VERSION/* "$OUT/app/"
cp build/win/test/Phosphor.exe "$OUT/app/"   # the same program, able to use the local server
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32
printf '[app]\r\n[default]\r\ncrt_model=1\r\n' > "$OUT/app/Data/phosphor.ini"
# One of the person's own presets, which must never change.
printf '[preset]\nformat=1\nname=Test grille\n[look]\nmask_type=1\nglow=0.50\n' > "$OUT/app/Presets/Test grille.phosphor"
OWN=$(sha256sum "$OUT/app/Presets/Test grille.phosphor" | cut -d' ' -f1)

# Made-up library presets (the stand-in serves files by their base name).
preset() {  # file name look
    printf '[preset]\nformat=1\nname=%s\nauthor=Library test\nmade_with=0.21.0\n\n[look]\n%s\n' "$2" "$3" > "$OUT/srv/$1"
}
preset test-grille.phosphor "Test grille" 'mask_type=1'
preset test-slot.phosphor "Test slot" 'mask_type=2'
printf '[preset]\nformat=1\nname=From the future\nmin_version=99.0.0\n[look]\nmask_type=3\n' > "$OUT/srv/test-future.phosphor"
sha() { sha256sum "$OUT/srv/$1" | cut -d' ' -f1; }
index() {  # version, then files
    local v=$1; shift
    { printf '; made-up library\n[library]\nformat=1\nversion=%s\n[presets]\n' "$v"
      for f in "$@"; do printf '%s=%s\n' "$f" "$(sha "$f")"; done; } > "$OUT/srv/library.txt"
}
index 1 test-grille.phosphor test-slot.phosphor test-future.phosphor

PORT=18766
python3 -I tests/update_server.py "$OUT/srv" $PORT > "$OUT/server.log" 2>&1 &
SPID=$!
Xvfb :96 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:96 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
drive() { DISPLAY=:96 timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; sleep 1.5; }
start() { (cd "$OUT/app" && DISPLAY=:96 PHOSPHOR_TEST_UPDATE_SERVER=127.0.0.1:$PORT wine Phosphor.exe >/dev/null 2>&1 &); sleep 10; }
quit() { DISPLAY=:96 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 4; }
shot() { DISPLAY=:96 import -window root "$OUT/$1.png" 2>/dev/null; }
expect() { drive Phosphor expect "$@"; }                  # <text in the dialog> <button id, 0 = none>
D="$OUT/app/Presets/Downloaded"
S=3
getnew() { drive - send 9105 >/dev/null; }

start
drive - click 450 66 >/dev/null                         # CRT filter tab
check "nothing is asked of GitHub at start" "[ ! -s '$OUT/server.log' ]"

# Two new presets, one more that needs a newer Phosphor. A token left by a build from before the public release is
# removed and never sent.
printf 'Token=github_pat_TEST_0123456789abcdefghij\r\n' > "$OUT/app/Data/update.ini"
getnew
OUTTXT=$(expect "2 new presets" 0)
shot 2-new-presets
echo "$OUTTXT" | sed 's/^/    /'
check "the new presets are named" "echo \"\$OUTTXT\" | grep -q 'Test grille' && echo \"\$OUTTXT\" | grep -q 'Test slot'"
check "a preset needing a newer Phosphor is counted, not listed" "echo \"\$OUTTXT\" | grep -q '1 more preset needs a newer Phosphor' && ! echo \"\$OUTTXT\" | grep -q 'From the future'"
check "it says the person's own presets are never changed" "echo \"\$OUTTXT\" | grep -q 'never changed'"
expect "2 new presets" 471 >/dev/null                   # Add them
OUTTXT=$(drive "Browse presets" expect "Groups:" 2)
check "Add them opens the list with them in it" "echo \"\$OUTTXT\" | grep -q 'Test slot: .*Downloaded'"
check "Add them writes both into Presets\\Downloaded" "[ -f '$D/test-grille.phosphor' ] && [ -f '$D/test-slot.phosphor' ] && [ ! -f '$D/test-future.phosphor' ]"
check "downloaded files are the exact published bytes" "[ \"\$(sha256sum '$D/test-slot.phosphor' | cut -d' ' -f1)\" = \"\$(sha test-slot.phosphor)\" ]"
check "library.ini remembers version 1 and the date" "grep -q '^version=1' '$D/library.ini' && grep -q '^checked=20' '$D/library.ini'"
check "a same-named own preset is untouched" "[ \"\$(sha256sum '$OUT/app/Presets/Test grille.phosphor' | cut -d' ' -f1)\" = '$OWN' ]"

# The Presets menu: own presets, then "Downloaded".
drive - click $(( 220 * S )) $(( 131 * S )) >/dev/null
shot 3-menu
MENU=$(drive - menu)
echo "$MENU" | sed 's/^/    /'
# Wine doesn't let another process read a popup menu's items, so the "Downloaded" group and "Get new presets" are
# checked in the screenshot (3-menu); the menu's commands are tested below by sending their ids.
check "the Presets menu opens" "echo \"\$MENU\" | grep -q 'menu open'"

# Using a downloaded preset applies it like any other.
drive - send $(( 9200 + 2 )) >/dev/null                 # Test grille (own), Test grille, Test slot
sleep 1
check "using a downloaded preset applies its look" "tr -d '\r' < '$OUT/app/Data/phosphor.ini' | grep -q '^mask_type=2'"

# Nothing new.
getnew
OUTTXT=$(expect "No new presets" 0)
shot 4-nothing-new
expect "No new presets" 1 >/dev/null
check "a second check finds nothing new" "echo \"\$OUTTXT\" | grep -q 'every preset'"

# A changed preset is offered as an update.
preset test-slot.phosphor "Test slot" 'mask_type=2
glow=0.25'
index 3 test-grille.phosphor test-slot.phosphor test-future.phosphor
getnew
OUTTXT=$(expect "Updated presets" 471)
check "a changed preset is offered as an update" "echo \"\$OUTTXT\" | grep -q 'Update it'"
drive "Browse presets" expect "Groups:" 2 >/dev/null
check "a preset that needs a newer Phosphor is looked for again after an update" "grep -q '^version=2' '$D/library.ini'"
check "Update them replaces the file" "grep -q 'glow=0.25' '$D/test-slot.phosphor'"

# A download that doesn't match its SHA-256 adds nothing.
preset test-bad.phosphor "Tampered" 'mask_type=3'
index 4 test-grille.phosphor test-slot.phosphor test-bad.phosphor
echo "glow=0.90" >> "$OUT/srv/test-bad.phosphor"
getnew
OUTTXT=$(expect "safety check" 1)
check "a download with a wrong checksum is refused" "[ -n \"\$OUTTXT\" ] && [ ! -f '$D/test-bad.phosphor' ]"
check "the refused check keeps the remembered version" "grep -q '^version=2' '$D/library.ini'"

# An older library than the one already used is refused.
index 1 test-grille.phosphor test-slot.phosphor
getnew
OUTTXT=$(expect "older than" 1)
check "an older library is refused" "[ -n \"\$OUTTXT\" ]"

# Remove a downloaded preset in Browse presets (0.37, was Manage presets): Remove, not Rename or Delete.
index 4 test-grille.phosphor test-slot.phosphor
browse() { drive "Browse presets" expect "Groups:" "$@"; }
drive - send 9103 >/dev/null
OUTTXT=$(browse 0)
echo "$OUTTXT" | sed 's/^/    /'
check "Browse presets marks downloaded presets" "echo \"\$OUTTXT\" | grep -q 'Test slot: .*Downloaded'"
check "Browse presets shows when the library was last checked" "echo \"\$OUTTXT\" | grep -qE 'last checked|checked just now'"
shot 5-browse
browse 602 >/dev/null                                   # Test slot (own Test grille, Test grille, Test slot)
browse 471 >/dev/null                                   # More...
OUTTXT=$(expect "Remove" 0)
shot 6-details
check "a downloaded preset has Remove and no Rename" "echo \"\$OUTTXT\" | grep -q 'Remove' && ! echo \"\$OUTTXT\" | grep -q 'Rename'"
expect "Remove" 440 >/dev/null
expect "won't add it again" 100 >/dev/null
sleep 1
check "Remove deletes the file and remembers it" "[ ! -f '$D/test-slot.phosphor' ] && grep -q '^removed=test-slot.phosphor' '$D/library.ini'"
browse 2 >/dev/null

# A later check doesn't add it again, but offers to bring it back.
getnew
OUTTXT=$(expect "Bring back 1 preset" 0)
check "a removed preset isn't added again" "[ ! -f '$D/test-slot.phosphor' ]"
expect "Bring back 1 preset" 472 >/dev/null
drive "Browse presets" expect "Groups:" 2 >/dev/null
check "Bring back adds it and forgets the removal" "[ -f '$D/test-slot.phosphor' ] && ! grep -q '^removed=' '$D/library.ini'"
check "the own preset is still untouched" "[ \"\$(sha256sum '$OUT/app/Presets/Test grille.phosphor' | cut -d' ' -f1)\" = '$OWN' ]"

# GitHub's hourly limit (0.41): the API says 403, so the index and the presets come from the plain address, and the API
# is asked once for the whole check. When the plain address is limited too, the message says so.
preset test-more.phosphor "Test more" 'mask_type=1'
index 5 test-grille.phosphor test-slot.phosphor test-more.phosphor
echo 403 > "$OUT/srv/limited"
n=$(wc -l < "$OUT/server.log")
getnew
OUTTXT=$(expect "1 new preset" 2)                       # Not now
asked() { sed -n "$((n + 1)),\$p" "$OUT/server.log" | grep -c "$1"; }   # requests since line $n of the log
check "at GitHub's limit a new preset is still found, from the plain address" "echo \"\$OUTTXT\" | grep -q 'Test more' && [ \$(asked '^GET /EeK9X/Phosphor/builds/presets/test-more.phosphor auth=no') -eq 1 ]"
check "the whole preset check asks the limited API once" "[ \$(asked '^GET /repos/') -eq 1 ]"
echo 429 > "$OUT/srv/limited-plain"
getnew
OUTTXT=$(expect "limiting requests" 1)
check "when the plain address is limited too, it says so" "[ -n \"\$OUTTXT\" ]"
rm -f "$OUT/srv/limited" "$OUT/srv/limited-plain"
index 4 test-grille.phosphor test-slot.phosphor

check "no library request carried a token, and the leftover token is gone" \
    "! grep -q 'auth=yes' '$OUT/server.log' && grep -q 'contents/presets/library.txt?ref=builds' '$OUT/server.log' && ! grep -q Token '$OUT/app/Data/update.ini' 2>/dev/null"
quit

# The presets button on the Games tab (0.52), and the look for new presets nobody asked for.
printf '{"version": "%s", "notes": "x", "zip": "x.zip", "sha256": ""}' "$VERSION" > "$OUT/srv/latest.json"
start_auto() { rm -f "$OUT/app/Data/update.ini"; [ -z "${1:-}" ] || printf "$1" > "$OUT/app/Data/update.ini"
    n=$(wc -l < "$OUT/server.log")
    (cd "$OUT/app" && env -u PHOSPHOR_TEST_NO_AUTO_CHECK PHOSPHOR_TEST_AUTO_CHECK_DELAY_MS=500 DISPLAY=:96 PHOSPHOR_TEST_UPDATE_SERVER=127.0.0.1:$PORT wine Phosphor.exe >/dev/null 2>&1 &); sleep 11
    ORIGIN=$(drive - origin | sed -n 's/origin //p'); }
# Accent-colored pixels in an area of the window: size, x, y (screen pixels; clicks use 6/7 of them), color.
pixels() { shot button; convert "$OUT/button.png" -crop "$1+$(( ${ORIGIN% *} + $2 ))+$(( ${ORIGIN#* } + $3 ))" +repage -fuzz 6% -fill 'rgb(255,0,255)' -opaque "rgb($4)" \
    -fill black +opaque 'rgb(255,0,255)' -format '%[fx:int(mean.r*w*h)]' info: 2>/dev/null; }
button_blue() { pixels 540x90 1875 1866 36,113,204; }
PRESETS="$(( 613 * S )) $(( 546 * S ))"
start_auto
b=$(button_blue)
check "nothing changed in the library: the daily check reads the index only, and the button stays plain ($b blue)" "[ \$(asked 'library.txt') -eq 1 ] && [ \$(asked '[.]phosphor') -eq 0 ] && [ \${b:-9} -lt 100 ]"
n=$(wc -l < "$OUT/server.log")
drive - click $PRESETS >/dev/null
sleep 3
OUTTXT=$(browse 0)
shot 8-browse-from-games
check "the button opens the presets list, which says there is nothing new" "echo \"\$OUTTXT\" | grep -q 'No new presets, checked just now' && [ \$(asked 'library.txt') -eq 1 ]"
browse 602 >/dev/null                                   # Test slot
browse 470 >/dev/null                                   # Use
sleep 2
b=$(pixels 300x16 400 142 74,166,255)
check "Use goes to the CRT filter tab with the look ($b pixels under its name)" "[ \${b:-0} -gt 300 ] && tr -d '\r' < '$OUT/app/Data/phosphor.ini' | grep -q '^mask_type=2'"
quit
preset test-more.phosphor "Test more" 'mask_type=1'
index 5 test-grille.phosphor test-slot.phosphor test-more.phosphor
start_auto
b=$(button_blue)
shot 9-new-presets-button
check "a new preset: the daily check turns the button blue ($b blue), adds nothing" "[ \${b:-0} -gt 15000 ] && [ ! -f '$D/test-more.phosphor' ]"
drive - click $PRESETS >/dev/null
OUTTXT=$(expect "1 new preset" 471)                     # Add
drive "Browse presets" expect "Groups:" 2 >/dev/null
sleep 2
b=$(button_blue)
check "a click shows it and asks; once added, the button is plain again ($b blue)" "echo \"\$OUTTXT\" | grep -q 'Test more' && [ -f '$D/test-more.phosphor' ] && [ \${b:-9} -lt 100 ]"
quit
start_auto 'AutoCheck=0\r\n'
drive - click $PRESETS >/dev/null
OUTTXT=$(browse 2)
check "with the daily check off, neither the start nor opening the list asks GitHub" "[ -n \"\$OUTTXT\" ] && [ \$(wc -l < '$OUT/server.log') -eq $n ]"
quit
mv "$D" "$OUT/kept"; mv "$OUT/app/Presets/Test grille.phosphor" "$OUT/"
start_auto
check "someone who never used the library isn't asked about: only the version is read" "[ \$(asked 'latest.json') -eq 1 ] && [ \$(asked 'library.txt') -eq 0 ]"
drive - click $PRESETS >/dev/null
OUTTXT=$(expect "3 new presets" 2)
check "with no presets the button gets them" "[ -n \"\$OUTTXT\" ]"
quit
rm -rf "$D"; mv "$OUT/kept" "$D"; mv "$OUT/Test grille.phosphor" "$OUT/app/Presets/"

# Light theme: the "no new presets" message at 300%.
printf '[app]\r\ntheme=1\r\n[default]\r\ncrt_model=1\r\n' > "$OUT/app/Data/phosphor.ini"
start
drive - click 450 66 >/dev/null
getnew
expect "No new presets" 0 >/dev/null
shot 7-light-nothing-new
expect "No new presets" 1 >/dev/null
quit
kill $SPID $XPID 2>/dev/null
exit $fail
