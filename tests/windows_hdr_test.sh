#!/usr/bin/env bash
# Windows HDR switching (0.31, 0.44) under Wine: Phosphor turns HDR on while a listed game with its HDR switch on runs, and
# off again when the game closes, the switch goes off, Phosphor quits, or Phosphor is ended by force (the guard process).
# HDR the user turned on stays on, and a refusal by Windows is tried again. Wine has no HDR screens, so the tests'
# Phosphor.exe uses a file in place of the screen (src/app/windows_hdr.cpp); fakegame.exe --layer --hdr is the game.
# Needs: wine, xvfb. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/windows-hdr}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data" "$OUT/game" /run/user/0 2>/dev/null
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0} WINEDEBUG=-all PHOSPHOR_TEST_NO_AUTO_CHECK=1 DISPLAY=:89
SCREEN="$OUT/screen.txt"
PHOSPHOR_TEST_WINDOWS_HDR="Z:$(echo "$SCREEN" | tr '/' '\\')"
export PHOSPHOR_TEST_WINDOWS_HDR
cp dist/Phosphor-$VERSION/* "$OUT/app/"
cp build/win/test/Phosphor.exe "$OUT/app/"
x86_64-w64-mingw32-g++-posix -O2 -std=c++17 -municode -mwindows tests/fakegame.cpp src/layer/status.cpp -o "$OUT/game/conker.exe" -static || exit 1
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32 || exit 1
Xvfb :89 -screen 0 1920x1080x24 >/dev/null 2>&1 &
XPID=$!
sleep 2
wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 96 /f >/dev/null 2>&1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
screen() { tr -d '\r\n' < "$SCREEN" 2>/dev/null; }
becomes() { for _ in $(seq 60); do [ "$(screen)" = "$1" ] && return 0; sleep 0.25; done; return 1; }   # up to 15 s
note() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | sed -n 's/^exp.hdr_restore *= *//p'; }
no_note() { for _ in $(seq 20); do [ -z "$(note)" ] && return 0; sleep 0.25; done; return 1; }
processes() { wine tasklist 2>/dev/null | tr -d '\r' | grep -ci '^phosphor.exe'; }
pids() { wine tasklist 2>/dev/null | tr -d '\r' | grep -i '^phosphor.exe' | tr -s ' ,"' ' ' | cut -d' ' -f2 | sort -n; }
game() { (cd "$OUT/game" && wine conker.exe --layer --hdr >/dev/null 2>&1 &); sleep 2; }
app() { (cd "$OUT/app" && wine Phosphor.exe >/dev/null 2>&1 &); }
end_game() { wine taskkill /f /im conker.exe >/dev/null 2>&1; }
end_app() { wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 1; }
reset() {
    end_game; end_app
    printf '[default]\r\nhdr_output=1\r\n[app]\r\nclose_to_tray=0\r\n' > "$OUT/app/Data/phosphor.ini"
    printf '%s\n' "${1:-off}" > "$SCREEN"
    rm -f "$SCREEN".*
}
# "Automatically manage color for apps" of the stand-in screen, and the changes in the order they came.
color() { tr -d '\r\n' < "$SCREEN.color" 2>/dev/null; }
color_note() { tr -d '\r' < "$OUT/app/Data/phosphor.ini" | sed -n 's/^exp.color_restore *= *//p'; }
changes() { tr -d '\r' < "$SCREEN.log" 2>/dev/null | paste -sd, ; }
settled() { for _ in $(seq 60); do [ -z "$(color_note)$(note)" ] && [ "$(color)" = on ] && return 0; sleep 0.25; done; return 1; }

reset; game; app
check "a game with HDR on: Windows HDR goes on, and Phosphor notes the screen" "becomes on && [ -n \"\$(note)\" ]"
check "a guard runs next to Phosphor meanwhile" "[ \$(processes) = 2 ]"
end_game
check "the game closes: Windows HDR goes off, the note goes, the guard ends" "becomes off && no_note && sleep 1 && [ \$(processes) = 1 ]"

reset; game; app; becomes on; sleep 1
wine taskkill /f /pid "$(pids | head -1)" >/dev/null 2>&1   # the app started first, the guard after it
check "Phosphor ended by force while the game runs: Windows HDR goes off" "becomes off && no_note"
check "the guard ends after that" "sleep 1; [ \$(processes) = 0 ]"

reset; game; app; becomes on; sleep 1
wine "$OUT/uidrive.exe" - close >/dev/null 2>&1
check "Phosphor quits while the game runs: Windows HDR goes off" "becomes off && no_note && sleep 1 && [ \$(processes) = 0 ]"

reset; game; app; becomes on
touch "$SCREEN.refuse"; end_game; sleep 3
check "Windows refuses: the note stays" "[ \"\$(screen)\" = on ] && [ -n \"\$(note)\" ]"
rm "$SCREEN.refuse"; end_app
check "and it is tried again (here by the guard, after Phosphor ends)" "becomes off && no_note"

reset; printf 'exp.hdr_restore=\\\\?\\DISPLAY#TEST#1\r\n' >> "$OUT/app/Data/phosphor.ini"; echo on > "$SCREEN"; app
check "a note left by an earlier crash is undone at the next start" "becomes off && no_note"

reset; game; app; becomes on; sleep 1
touch "$SCREEN.refuse"
wine taskkill /f /pid "$(pids | head -1)" >/dev/null 2>&1
app; sleep 4; rm "$SCREEN.refuse"; sleep 11
check "Phosphor opened again right after a crash: HDR stays on for its game" "[ \"\$(screen)\" = on ] && [ -n \"\$(note)\" ]"
end_game
check "and goes off when that game closes" "becomes off && no_note"

GONE='\\?\DISPLAY#GONE#2'
reset; printf 'exp.hdr_restore=%s\r\n' "$GONE" >> "$OUT/app/Data/phosphor.ini"; game; app; becomes on; sleep 1
check "a screen that is away stays noted next to the game's" "[ \"\$(note)\" = '$GONE|\\\\?\\DISPLAY#TEST#1' ]"
end_game
check "the game's screen goes off, the other one stays noted" "becomes off && sleep 1 && [ \"\$(note)\" = '$GONE' ]"

reset on; game; app; sleep 6
check "HDR the user turned on: Phosphor notes nothing" "[ -z \"\$(note)\" ] && [ \$(processes) = 1 ]"
end_game; sleep 3
check "and it stays on when the game closes" "[ \"\$(screen)\" = on ]"
# A listed video player (0.51): the same for its video look, and a game that needs HDR comes first.
player() { (cd "$OUT/player" && wine mpv.exe --layer --hdr >/dev/null 2>&1 &); sleep 2; }
end_player() { wine taskkill /f /im mpv.exe >/dev/null 2>&1; }
mkdir "$OUT/player"; cp "$OUT/game/conker.exe" "$OUT/player/mpv.exe"
printf '# players\r\n133000000000000000\t%s\tmpv\r\n' "Z:$(echo "$OUT/player/mpv.exe" | tr '/' '\\')" > "$OUT/app/Data/players.txt"
reset; printf 'videos=1\r\n[video]\r\nhdr_output=1\r\n' >> "$OUT/app/Data/phosphor.ini"; app; sleep 8; player
check "a listed video player with HDR on: Windows HDR goes on, with its note" "becomes on && [ -n \"\$(note)\" ]"
end_player
check "the player closes: Windows HDR goes off, the note goes" "becomes off && no_note"
player; becomes on; game; sleep 4; end_player; sleep 4
check "a game that needs HDR keeps it on when the player closes" "[ \"\$(screen)\" = on ] && [ -n \"\$(note)\" ]"
end_game
check "and it goes off when the game closes too" "becomes off && no_note"
player; becomes on; echo off > "$SCREEN"
(cd "$OUT/game" && wine conker.exe --layer >/dev/null 2>&1 &); sleep 5; end_game; sleep 5
check "HDR the user turned off while the player runs stays off when a game comes and goes" "[ \"\$(screen)\" = off ]"
end_player; sleep 3; player; becomes on; sleep 1
wine "$OUT/uidrive.exe" - press TAB_VIDEOS >/dev/null 2>&1; sleep 1; wine "$OUT/uidrive.exe" - press VID_PLAYERS >/dev/null 2>&1
check "Filter video players off: Windows HDR goes off while the player runs" "becomes off && no_note && tr -d '\r' < '$OUT/app/Data/phosphor.ini' | grep -q '^video_players *= *0'"
end_player
reset; app; sleep 8; player; sleep 6
check "Videos tab off: a player changes nothing" "[ \"\$(screen)\" = off ] && [ -z \"\$(note)\" ]"
end_player; end_app

# Windows 11 24H2 and later with "Automatically manage color for apps" on (0.52): switched off and on once after HDR.
CYCLE="hdr on,hdr off,color off,color on"
managed() { reset; echo "${1:-on}" > "$SCREEN.color"; game; app; becomes on; sleep 1; }
managed; end_game
check "colors managed by Windows: refreshed once after HDR goes off, in that order" "becomes off && sleep 1 && settled && [ \"\$(changes)\" = '$CYCLE' ]"
check "and the guard ends" "sleep 1; [ \$(processes) = 1 ]"
managed off; end_game; becomes off; sleep 3
check "color setting off: never touched" "[ \"\$(changes)\" = 'hdr on,hdr off' ] && [ \"\$(color)\" = off ] && [ -z \"\$(color_note)\" ]"
managed; touch "$SCREEN.late"; end_game
check "every change shows late: the same order, and the setting ends on" "becomes off && sleep 3 && settled && [ \"\$(changes)\" = '$CYCLE' ]"
managed; touch "$SCREEN.color.refuse"; end_game; becomes off; sleep 4
check "turning it on again is refused: the note stays" "[ \"\$(color)\" = off ] && [ -n \"\$(color_note)\" ]"
rm "$SCREEN.color.refuse"; end_app
check "and the guard turns it on after Phosphor ends" "settled"
managed; wine "$OUT/uidrive.exe" - close >/dev/null 2>&1
check "Phosphor quits while the game runs: refreshed by the guard, which then ends" "becomes off && settled && [ \"\$(changes)\" = '$CYCLE' ] && sleep 1 && [ \$(processes) = 0 ]"
managed; wine taskkill /f /pid "$(pids | head -1)" >/dev/null 2>&1
check "Phosphor ended by force: refreshed too" "becomes off && settled && [ \"\$(changes)\" = '$CYCLE' ]"
reset; printf 'exp.color_restore=\\\\?\\DISPLAY#TEST#1\r\n' >> "$OUT/app/Data/phosphor.ini"; echo off > "$SCREEN.color"; app
check "a crash halfway: the next start only turns the setting on" "settled && [ \"\$(changes)\" = 'color on' ]"
managed; touch "$SCREEN.late"; end_game; sleep 1; game
check "a game starts during the refresh: HDR waits for it, then goes on" "sleep 5; [ \"\$(changes)\" = '$CYCLE,hdr on' ] && [ \"\$(color)\" = on ]"
end_game; end_app
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
