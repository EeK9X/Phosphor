#!/usr/bin/env bash
# Update check and install under Wine, against a local stand-in for GitHub's contents API (tests/update_server.py).
# Checks: nothing published yet, no request ever carries a token and a token left by an earlier build is removed,
# up to date, a newer version with a wrong checksum is refused, a newer version installs (files swapped, the new
# Phosphor starts and says so, *.old and Data\update cleaned up, settings kept), the update channel (Experimental asks
# first, reads latest-experimental.json; with none, the channel gives Stable), GitHub's hourly limit, and no connection.
# Screenshots after each step go to the output folder (default build/test/update).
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
cp build/win/test/Phosphor.exe "$OUT/app/"   # the same program, able to use the local server
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32

# The "newer" package: this build with a marker in README.txt, called 99.0.0.
mkdir -p "$OUT/pkg"
cp dist/Phosphor-$VERSION/* "$OUT/pkg/"
cp build/win/test/Phosphor.exe "$OUT/pkg/"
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
start() { (cd "$OUT/app" && DISPLAY=:94 PHOSPHOR_TEST_NO_AUTO_CHECK=1 PHOSPHOR_TEST_UPDATE_SERVER=127.0.0.1:$PORT wine Phosphor.exe >/dev/null 2>&1 &); sleep 10; }
# The check at start (0.39) after a short delay, with the real once-a-day rule.
start_auto() { (cd "$OUT/app" && DISPLAY=:94 PHOSPHOR_TEST_AUTO_CHECK_DELAY_MS=${1:-500} PHOSPHOR_TEST_UPDATE_SERVER=127.0.0.1:$PORT wine Phosphor.exe >/dev/null 2>&1 &); sleep 8; }
quit_app() { DISPLAY=:94 wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 4; }
reqs() { grep -c 'latest.json?ref=builds' "$OUT/server.log"; }
dialog_shows() { DISPLAY=:94 timeout 30 wine "$OUT/uidrive.exe" Phosphor wait >/dev/null 2>&1; [ $? -ne 2 ]; }   # exit 2: no dialog in 10 s
shot() { DISPLAY=:94 import -window root "$OUT/$1.png" 2>/dev/null; }
# The tabs and the update button on the Games tab (client pixels at 100%).
games() { drive - click 56 22 >/dev/null; sleep 1; }
about() { drive - click 334 22 >/dev/null; sleep 1; }
press_check() { games; drive - click 452 546 >/dev/null; sleep 4; }
# Blue pixels in an area of the window: $1 its size, $2 and $3 its corner, in screen pixels (clicks use
# 6/7 of them), $4 the blue (the dot's).
blue() { shot dotcheck; convert "$OUT/dotcheck.png" -crop $1+$((OX+$2))+$((OY+$3)) +repage -fuzz 6% -fill 'rgb(255,0,255)' -opaque "rgb(${4:-74,166,255})" \
    -fill black +opaque 'rgb(255,0,255)' -format '%[fx:int(mean.r*w*h)]' info: 2>/dev/null; }
channel() { about; drive - click "$1" 124 >/dev/null; sleep "${2:-2}"; }   # Update channel: 542 Stable, 634 Experimental
failed() { drive Phosphor button 1; }   # closes the message about a check or download that failed, and prints it

start
press_check
failed > "$OUT/dialog-not-published.txt"
shot 1-not-published
check "nothing published yet: a message says so" "grep -q \"Couldn't update\" '$OUT/dialog-not-published.txt'"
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
failed > "$OUT/dialog-bad-refused.txt"
shot 3-bad-checksum
ORIGIN=$(drive - origin | sed -n 's/origin //p'); OX=${ORIGIN% *}; OY=${ORIGIN#* }
# The window is dimmed until the message has closed, which takes Wine 2 seconds without a window manager.
for _ in $(seq 20); do button=$(blue 150x24 452 624 36,113,204); [ "${button:-0}" -gt 1500 ] && break; sleep 0.3; done
check "after a failed download the button still offers the version ($button blue pixels)" "[ \${button:-0} -gt 1500 ]"
check "wrong checksum: a message says so" "grep -q \"Couldn't update\" '$OUT/dialog-bad-refused.txt'"
check "newer version offered with its notes" "grep -q 'Phosphor 99.0.0 is available' '$OUT/dialog-bad.txt' && grep -q 'Test notes line one' '$OUT/dialog-bad.txt'"
check "zip fetched from the file host without a token" "grep -q 'GET /cdn/Phosphor-99.0.0-portable.zip auth=no' '$OUT/server.log'"
check "wrong checksum: nothing replaced" "! grep -q UPDATED-PACKAGE-MARKER '$OUT/app/README.txt' && ! ls '$OUT/app/'*.old >/dev/null 2>&1"

# No published checksum: refused before anything is downloaded.
latest 99.0.0 ""
n=$(wc -l < "$OUT/server.log")
press_check
drive Phosphor button 1 > "$OUT/dialog-no-checksum.txt"   # Install update
sleep 5
failed >/dev/null
shot 3b-no-checksum
check "no published checksum: nothing downloaded or replaced" "grep -q 'Phosphor 99.0.0 is available' '$OUT/dialog-no-checksum.txt' && [ \$(sed -n '$((n + 1)),\$p' '$OUT/server.log' | grep -c '\.zip') -eq 0 ] && ! grep -q UPDATED-PACKAGE-MARKER '$OUT/app/README.txt' && ! ls '$OUT/app/'*.old >/dev/null 2>&1"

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
channel 634
drive Phosphor button 2 > "$OUT/dialog-channel-cancel.txt"   # Cancel
sleep 2
check "Experimental asks first, and Cancel keeps Stable" "grep -q 'Use Experimental builds' '$OUT/dialog-channel-cancel.txt' && ! grep -q '^Channel=' '$OUT/app/Data/update.ini'"
# No experimental features right now: no latest-experimental.json, so the channel gives Stable and says so.
latest 99.0.0 "$GOOD"
channel 634
drive Phosphor button 1 >/dev/null   # Use Experimental: checks that channel at once
sleep 4
drive Phosphor button 2 > "$OUT/dialog-empty-experimental.txt"   # Not now
sleep 2
settle "grep -q '^Channel=experimental' '$OUT/app/Data/update.ini'"
cat "$OUT/app/Data/update.ini" > "$OUT/update-ini-experimental.txt"
check "the channel is saved" "grep -q '^Channel=experimental' '$OUT/app/Data/update.ini'"
check "empty Experimental channel: Stable is offered and the check says why" "grep -q 'Phosphor 99.0.0 is available' '$OUT/dialog-empty-experimental.txt' && grep -q 'No experimental features right now' '$OUT/dialog-empty-experimental.txt' && ! grep -q 'Switch to' '$OUT/dialog-empty-experimental.txt' && grep -q 'latest-experimental.json?ref=builds auth=no' '$OUT/server.log'"
# With experimental features, each Experimental build matches Stable's version.
latest "$VERSION" "$GOOD"
printf '{"version": "%s", "notes": "Experimental notes.", "zip": "Phosphor-99.0.0-portable.zip", "sha256": "%s", "channel": "experimental"}' \
    "$VERSION" "$GOOD" > "$OUT/srv/latest-experimental.json"
press_check
shot 4b-experimental-offered
drive Phosphor button 2 > "$OUT/dialog-experimental.txt"   # Not now
sleep 2
check "the Experimental build is offered at the same version" "grep -q 'Switch to Phosphor $VERSION Experimental' '$OUT/dialog-experimental.txt' && grep -q 'latest-experimental.json?ref=builds auth=no' '$OUT/server.log'"
check "the switch says it is the Experimental build of the same version" "grep -q 'This installs the Experimental build of the same version' '$OUT/dialog-experimental.txt'"
channel 542 4
check "Stable again: no question, the channel line goes" "! grep -q '^Channel=' '$OUT/app/Data/update.ini' 2>/dev/null"
check "no request ever carried a token" "! grep -q 'auth=yes' '$OUT/server.log'"

# GitHub's hourly limit (0.41): the API says 403, so the check and the download go on from the plain address, and each
# asks the API only once. The app is on the Stable channel here.
asked() { sed -n "$((n + 1)),\$p" "$OUT/server.log" | grep -c "$1"; }   # requests since line $n of the log
latest 99.0.0 0000000000000000000000000000000000000000000000000000000000000000
echo 403 > "$OUT/srv/limited"
n=$(wc -l < "$OUT/server.log")
press_check
drive Phosphor button 1 > "$OUT/dialog-limited.txt"   # Install update; the wrong checksum stops it after the download
sleep 5
failed >/dev/null
shot 4c-limited-bad-checksum
check "at GitHub's limit the newer version is still offered, from the plain address" "grep -q 'Phosphor 99.0.0 is available' '$OUT/dialog-limited.txt' && [ \$(asked '^GET /EeK9X/Phosphor/builds/latest.json auth=no') -eq 1 ]"
check "at GitHub's limit the zip comes from the plain address too" "[ \$(asked '^GET /EeK9X/Phosphor/builds/Phosphor-99.0.0-portable.zip auth=no') -eq 1 ] && [ \$(asked '^GET /cdn/') -eq 0 ]"
check "the check and the download each ask the limited API once" "[ \$(asked '^GET /repos/') -eq 2 ]"
# On the Experimental channel one check reads two files: the second one goes straight to the plain address.
cp "$OUT/app/Data/update.ini" "$OUT/update-ini-stable.txt" 2>/dev/null
printf 'Channel=experimental\r\n' > "$OUT/app/Data/update.ini"
echo 429 > "$OUT/srv/limited"
n=$(wc -l < "$OUT/server.log")
press_check
drive Phosphor button 2 >/dev/null
sleep 2
check "a check that reads two files leaves the limited API alone after the first" "[ \$(asked '^GET /repos/') -eq 1 ] && [ \$(asked '^GET /EeK9X/Phosphor/builds/latest') -eq 2 ]"
# The plain address can give an old Experimental file next to a new Stable one: no offer to go back to Stable.
latest 99.0.0 "$GOOD"
sed -i 's/"version": "[^"]*"/"version": "0.1.0"/' "$OUT/srv/latest-experimental.json"
press_check
failed > "$OUT/dialog-behind.txt"
shot 4d-experimental-behind
check "an Experimental file that is behind offers nothing: a message says to wait" "grep -q 'still updating its files' '$OUT/dialog-behind.txt' && ! grep -q 'is available' '$OUT/dialog-behind.txt'"
rm -f "$OUT/app/Data/update.ini"
# The offered zip was replaced by a newer publish: a message says to check again in 5 minutes.
mv "$OUT/srv/Phosphor-99.0.0-portable.zip" "$OUT/replaced.zip"
press_check
drive Phosphor button 1 >/dev/null
sleep 4
failed > "$OUT/dialog-replaced.txt"
shot 4e-zip-replaced
check "a replaced zip: a message says to check again in 5 minutes" "grep -q 'again in 5 minutes' '$OUT/dialog-replaced.txt'"
check "a replaced zip installs nothing" "[ ! -d '$OUT/app/Data/update/new' ] && ! ls '$OUT/app/'*.old >/dev/null 2>&1"
mv "$OUT/replaced.zip" "$OUT/srv/Phosphor-99.0.0-portable.zip"
rm -f "$OUT/srv/limited"

# Check at startup (0.39): once a day, silent apart from the button on the Games tab and a dot on that tab, never downloads, can be turned off.
quit_app
rm -f "$OUT/app/Data/update.ini"
latest 99.0.0 "$GOOD"
n0=$(reqs); z0=$(grep -c '^GET /cdn/' "$OUT/server.log")
start_auto
shot 5a-startup-check-found
check "start-up check: the first start asks GitHub once, without a token" "[ \$(( \$(reqs) - n0 )) -eq 1 ] && ! grep -q 'auth=yes' '$OUT/server.log'"
check "start-up check: only the day is saved (the check is on by default)" "grep -q '^LastCheck=[0-9]' '$OUT/app/Data/update.ini' && ! grep -q AutoCheck '$OUT/app/Data/update.ini'"
check "start-up check: a newer version shows no dialog and downloads nothing" "! dialog_shows && [ \$(grep -c '^GET /cdn/' '$OUT/server.log') -eq $z0 ]"
ORIGIN=$(drive - origin | sed -n 's/origin //p'); OX=${ORIGIN% *}; OY=${ORIGIN#* }
button=$(blue 150x24 452 624 36,113,204)
check "start-up check: the button on the Games tab turns blue ($button pixels)" "[ \${button:-0} -gt 1500 ]"
check "start-up check: no dot while the Games tab is open" "[ \$(blue 110x30 0 6) -lt 5 ]"
quit_app
# With another tab open when the answer comes, the Games tab gets a dot until it is opened.
rm -f "$OUT/app/Data/update.ini"
start_auto 12000
about; sleep 10
dot=$(blue 110x30 0 6)
check "start-up check: a dot on the Games tab while another tab is open ($dot dot pixels)" "[ \${dot:-0} -gt 20 ]"
games
check "start-up check: opening the Games tab clears the dot" "[ \$(blue 110x30 0 6) -lt 5 ]"
quit_app
n1=$(reqs)
start_auto
check "start-up check: a second start the same day asks nothing" "[ \$(reqs) -eq $n1 ]"
quit_app
# A day later (the saved day moved back 25 hours): it asks again. The check being off: it never asks.
printf '# Update settings.\r\nLastCheck=%s\r\n' $(( $(date +%s) - 90000 )) > "$OUT/app/Data/update.ini"
start_auto
check "start-up check: a day later it asks again and saves the new day" "[ \$(reqs) -eq $((n1+1)) ] && [ \$(sed -n 's/^LastCheck=//p' '$OUT/app/Data/update.ini' | tr -d '\r') -gt \$(( \$(date +%s) - 120 )) ]"
quit_app
printf '# Update settings.\r\nAutoCheck=0\r\n' > "$OUT/app/Data/update.ini"
n2=$(reqs)
start_auto
check "start-up check: turned off, a start asks nothing" "[ \$(reqs) -eq $n2 ]"
about
drive - click 520 168 >/dev/null; sleep 2       # the Check at startup switch: on again
check "the daily check's switch turns it back on (the AutoCheck line goes)" "! grep -q AutoCheck '$OUT/app/Data/update.ini' 2>/dev/null"
shot 5b-check-at-startup-switch
check "the other tabs show no dot without a newer version" "[ \$(blue 110x30 0 6) -lt 5 ]"
quit_app
rm -f "$OUT/app/Data/update.ini"
# Offline at start: silent, and no day saved, so the next start tries again.
kill $SPID 2>/dev/null; sleep 1
start_auto
check "start-up check: offline is silent and saves no day" "! dialog_shows && ! grep -q LastCheck '$OUT/app/Data/update.ini' 2>/dev/null"
quit_app
start
about
press_check
sleep 4
shot 5-offline

DISPLAY=:94 wineserver -k 2>/dev/null
kill $XPID 2>/dev/null
cat "$OUT/server.log"
exit $fail
