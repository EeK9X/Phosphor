#!/usr/bin/env bash
# Preset library (0.21) under Wine on a 4K screen at 300% (288 DPI), against a local stand-in for GitHub's contents
# API (tests/update_server.py) with made-up presets. Checks: nothing is asked of GitHub until the person presses
# "Get new presets"; no request carries a token (a leftover one is removed); new presets are listed (one needing a newer Phosphor is counted, not
# added) and "Add them" writes them to Presets\Downloaded; the Presets menu shows them under "Downloaded"; a second check
# finds nothing new; a changed preset is offered as an update; a download that fails its SHA-256 adds nothing; an older
# library is refused; Remove keeps a preset out of later checks until "Bring back"; the person's own presets are never
# touched. Screenshots (dark 300%, light 300%) go to the output folder (default build/test/preset-library).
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
OUTTXT=$(expect "Downloaded" 1)
check "Add them confirms where to find them" "echo \"\$OUTTXT\" | grep -q 'Presets added'"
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
index 2 test-grille.phosphor test-slot.phosphor test-future.phosphor
getnew
OUTTXT=$(expect "Updated presets" 471)
check "a changed preset is offered as an update" "echo \"\$OUTTXT\" | grep -q 'Update it'"
expect "Downloaded" 1 >/dev/null
check "Update them replaces the file" "grep -q 'glow=0.25' '$D/test-slot.phosphor' && grep -q '^version=2' '$D/library.ini'"

# A download that doesn't match its SHA-256 adds nothing.
preset test-bad.phosphor "Tampered" 'mask_type=3'
index 3 test-grille.phosphor test-slot.phosphor test-bad.phosphor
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
check "Browse presets shows when the library was last checked" "echo \"\$OUTTXT\" | grep -q 'last checked'"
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
expect "Downloaded" 1 >/dev/null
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
