#!/usr/bin/env bash
# Update check and install under Wine, against a local stand-in for GitHub's contents API (tests/update_server.py).
# Checks: nothing published yet, no request ever carries a token and a token left by an earlier build is removed,
# up to date, a newer version with a wrong checksum is refused, a newer version installs (files swapped, the new
# Phosphor starts and says so, *.old and Data\update cleaned up, settings kept), the update channel (Experimental asks
# first, reads latest-experimental.json; with none, the channel gives Stable), and no connection.
# Screenshots of the About tab after each step go to the output folder (default build/test/update).
# Needs: wine, xvfb, imagemagick, python3. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/update}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" "$OUT/srv"
export WINEDEBUG=-all
BIN=build/win
cp dist/Phosphor-$VERSION/* "$OUT/app/"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32

# The "newer" package: this build with a marker in README.txt, called 99.0.0.
mkdir -p "$OUT/pkg"
cp dist/Phosphor-$VERSION/* "$OUT/pkg/"
echo "UPDATED-PACKAGE-MARKER" >> "$OUT/pkg/README.txt"
(cd "$OUT/pkg" && zip -qX "../srv/Phosphor-99.0.0-portable.zip" *)
GOOD=$(sha256sum "$OUT/srv/Phosphor-99.0.0-portable.zip" | cut -d' ' -f1)
latest() {  # $1 version, $2 sha256
    printf '{"version": "%s", "notes": "Test notes line one.\\nLine two.", "zip": "Phosphor-99.0.0-portable.zip", "sha256": "%s"}' \
        "$1" "$2" > "$OUT/srv/latest.json"
}

PORT=18765
python3 -I tests/update_server.py "$OUT/srv" $PORT > "$OUT/server.log" 2>&1 &
SPID=$!
Xvfb :94 -screen 0 1920x1080x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
DISPLAY=:94 wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 96 /f >/dev/null 2>&1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
settle() { for _ in $(seq 40); do eval "$1" && return; sleep 0.5; done; }   # waits up to 20 s for a file the app writes
drive() { DISPLAY=:94 timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; }
start() { (cd "$OUT/app" && DISPLAY=:94 PHOSPHOR_TEST_UPDATE_SERVER=127.0.0.1:$PORT wine Phosphor.exe >/dev/null 2>&1 &); sleep 10; }
shot() { DISPLAY=:94 import -window root "$OUT/$1.png" 2>/dev/null; }
# About tab, then Check for updates (client pixels at 100%).
about() { drive - click 334 22 >/dev/null; sleep 1; }
press_check() { drive - click 479 208 >/dev/null; sleep 4; }
channel() { drive - click "$1" 162 >/dev/null; sleep 2; }   # Update channel: 572 Stable, 634 Experimental

start
about
press_check
shot 1-not-published
check "nothing published yet: the API was asked, without a token" "grep -q 'GET /repos/EeK9X/Phosphor/contents/latest.json?ref=builds auth=no' '$OUT/server.log'"

# A token left in update.ini by a build from before the public release.
printf 'Token=github_pat_TEST_0123456789abcdefghij\r\nTokenEnc=0123abcd\r\n' > "$OUT/app/Data/update.ini"
latest "$VERSION" "$GOOD"
press_check
shot 2-up-to-date
settle "! grep -q 'Token' '$OUT/app/Data/update.ini' 2>/dev/null"
check "a token left by an earlier build is removed" "! grep -q 'Token' '$OUT/app/Data/update.ini' 2>/dev/null"
check "up to date, asked without a token" "[ \$(grep -c 'latest.json?ref=builds auth=no' '$OUT/server.log') -ge 2 ]"

latest 99.0.0 0000000000000000000000000000000000000000000000000000000000000000
press_check
drive Phosphor button 1 > "$OUT/dialog-bad.txt"   # Install update
sleep 5
shot 3-bad-checksum
check "newer version offered with its notes" "grep -q 'Phosphor 99.0.0 is available' '$OUT/dialog-bad.txt' && grep -q 'Test notes line one' '$OUT/dialog-bad.txt'"
check "zip fetched from the file host without a token" "grep -q 'GET /cdn/Phosphor-99.0.0-portable.zip auth=no' '$OUT/server.log'"
check "wrong checksum: nothing replaced" "! grep -q UPDATED-PACKAGE-MARKER '$OUT/app/README.txt' && ! ls '$OUT/app/'*.old >/dev/null 2>&1"

cp "$OUT/app/Data/phosphor.ini" "$OUT/settings-before.ini"
latest 99.0.0 "$GOOD"
press_check
drive Phosphor button 1 > "$OUT/dialog-good.txt"
for i in $(seq 60); do grep -q UPDATED-PACKAGE-MARKER "$OUT/app/README.txt" && break; sleep 1; done
sleep 4
drive Phosphor wait > "$OUT/updated.txt"           # the new Phosphor's "updated" message
drive Phosphor command 1 >/dev/null
sleep 3
shot 4-after-update
check "update installed: new files in place" "grep -q UPDATED-PACKAGE-MARKER '$OUT/app/README.txt'"
check "the new Phosphor started and said so" "grep -q 'Phosphor is updated to' '$OUT/updated.txt'"
check "old files and the download cleaned up" "! ls '$OUT/app/'*.old >/dev/null 2>&1 && [ ! -d '$OUT/app/Data/update' ]"
check "settings kept, with a backup" "cmp -s '$OUT/settings-before.ini' '$OUT/app/Data/phosphor.ini' && [ -f '$OUT/app/Data/settings.pre-update.ini' ]"

# Update channels: Experimental asks first, then the check reads latest-experimental.json and offers that build even at
# the same version; Stable again needs no question.
about
channel 634
drive Phosphor button 2 > "$OUT/dialog-channel-cancel.txt"   # Cancel
sleep 2
check "Experimental asks first, and Cancel keeps Stable" "grep -q 'Use Experimental builds' '$OUT/dialog-channel-cancel.txt' && ! grep -q '^Channel=' '$OUT/app/Data/update.ini'"
channel 634
drive Phosphor button 1 >/dev/null   # Use Experimental
sleep 2
settle "grep -q '^Channel=experimental' '$OUT/app/Data/update.ini'"
cat "$OUT/app/Data/update.ini" > "$OUT/update-ini-experimental.txt"
check "the channel is saved" "grep -q '^Channel=experimental' '$OUT/app/Data/update.ini'"
# No experimental features right now: no latest-experimental.json, so the channel gives Stable and says so.
latest 99.0.0 "$GOOD"
press_check
drive Phosphor button 2 > "$OUT/dialog-empty-experimental.txt"   # Not now
check "empty Experimental channel: Stable is offered and the check says why" "grep -q 'Phosphor 99.0.0 is available' '$OUT/dialog-empty-experimental.txt' && grep -q 'No experimental features right now' '$OUT/dialog-empty-experimental.txt' && ! grep -q 'Switch to' '$OUT/dialog-empty-experimental.txt' && grep -q 'latest-experimental.json?ref=builds auth=no' '$OUT/server.log'"
# With experimental features, each Experimental build matches Stable's version.
latest "$VERSION" "$GOOD"
printf '{"version": "%s", "notes": "Experimental notes.", "zip": "Phosphor-99.0.0-portable.zip", "sha256": "%s", "channel": "experimental"}' \
    "$VERSION" "$GOOD" > "$OUT/srv/latest-experimental.json"
press_check
shot 4b-experimental-offered
drive Phosphor button 2 > "$OUT/dialog-experimental.txt"   # Not now
check "the Experimental build is offered at the same version" "grep -q 'Switch to Phosphor $VERSION Experimental' '$OUT/dialog-experimental.txt' && grep -q 'latest-experimental.json?ref=builds auth=no' '$OUT/server.log'"
check "the switch says it is the Experimental build of the same version" "grep -q 'This installs the Experimental build of the same version' '$OUT/dialog-experimental.txt'"
channel 572
check "Stable again: no question, the channel line goes" "! grep -q '^Channel=' '$OUT/app/Data/update.ini' 2>/dev/null"
check "no request ever carried a token" "! grep -q 'auth=yes' '$OUT/server.log'"

kill $SPID 2>/dev/null; sleep 1
about
press_check
sleep 4
shot 5-offline

DISPLAY=:94 wineserver -k 2>/dev/null
kill $XPID 2>/dev/null
cat "$OUT/server.log"
exit $fail
