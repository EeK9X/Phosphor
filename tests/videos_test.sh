#!/usr/bin/env bash
# Video players (0.16).
# Part 1, the filter: a listed video player gets the shared [video] look (Auto shape finds the stand-in's black bars),
#   only while Options > "Videos and other apps" is on, and a game that isn't listed keeps the [default] look.
# Part 2, the app under Wine on a 4K screen at 300%: the Options switch shows the Videos tab, the players switch and
#   Remove write their settings, "Add a player..." opens a file dialog, and "Edit video look" edits [video] (not
#   [default]) on the CRT filter tab. 0.17: "Export for mpv..." opens a save dialog, and a known player already open
#   before Phosphor starts is suggested. Screenshots in both themes go to the output folder for the design review.
# 0.22: "Filter browsers and Store apps" (screen copy): off by default, and on again after a restart with the settings an
#   Experimental build (0.36 to 0.39) left.
# Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/videos}")
BIN=$(pwd)/build/win
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
DIST=dist/Phosphor-$VERSION
rm -rf "$OUT"
mkdir -p "$OUT/filter" "$OUT/app/Data" /run/user/0 2>/dev/null
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
export WINEDEBUG=-all
export PHOSPHOR_TEST_NO_AUTO_CHECK=1   # the start-up update check has its own test (update_test.sh)
export DISPLAY=:95   # every Wine process, wine reg add too, must start on the virtual display
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }

# ---------------------------------------------------------------- part 1: the filter in a listed player
F="$OUT/filter"
cp "$BIN/dx11game.exe" "$BIN/phosphor_dx.dll" "$F/"
WINCONFIG="Z:$(echo "$F/phosphor.ini" | tr '/' '\\')"
Xvfb :95 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
sleep 3
wine reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1

ini() {  # $1: videos switch (0 or 1)
    cat > "$F/phosphor.ini" <<INI
[default]
source_lines = 120
picture_shape = 0
[video]
source_lines = 120
picture_shape = 3
enabled_at_start = 1
[app]
test.filter_without_app = 1
oled_care = 0
videos = $1
INI
}
run() {  # $1 name: the stand-in draws with black bars and loads the module itself
    rm -f "$F/phosphor.log"
    (cd "$F" && PHOSPHOR_CONFIG="$WINCONFIG" timeout 120 wine dx11game.exe --status-out "$1.txt" --frames 200 --letterbox \
        --load phosphor_dx.dll --load-at 5 >/dev/null 2>&1)
    cp "$F/phosphor.log" "$F/$1.log" 2>/dev/null
    echo "$1: $(tr '\n' ' ' < "$F/$1.txt")"
}
area() { grep -q "Picture area: 1280x540 inside 1280x720" "$F/$1.log" 2>/dev/null; }

printf '# players\r\n133000000000000000\tC:\\Players\\dx11game.exe\tStand-in player\r\n' > "$F/players.txt"
ini 1; run player-on
ini 0; run player-off
rm -f "$F/players.txt"
ini 1; run game
check "listed player, videos on: filtered with the video look (Auto shape found the bars)" \
    "grep -q 'output 1 api 3' '$F/player-on.txt' && area player-on"
check "listed player, videos off: the filter stays off" "grep -q 'output 0' '$F/player-off.txt' && ! area player-off"
check "a game that isn't listed keeps the default look (no Auto shape)" "grep -q 'output 1 api 3' '$F/game.txt' && ! area game"
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null

# ---------------------------------------------------------------- part 2: the app at 300%
A="$OUT/app"
cp "$DIST"/* "$A/"
printf '[app]\r\n' > "$A/Data/phosphor.ini"
printf '# players\r\n133000000000000000\tC:\\Players\\mpv.exe\tmpv\r\n' > "$A/Data/players.txt"
x86_64-w64-mingw32-g++-posix -O2 -municode tests/uidrive.cpp -o "$OUT/uidrive.exe" -static -luser32 || exit 1
Xvfb :95 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
sleep 3
wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 288 /f >/dev/null 2>&1
drive() { timeout 30 wine "$OUT/uidrive.exe" "$@" 2>/dev/null | tr -d '\r'; }
# PHOSPHOR_SCREEN_TEST_SOURCE: Wine can't copy the screen, so the screen-copy filter draws its test card (it only affects
# phosphor_screen.exe, which Phosphor starts).
start() { (cd "$A" && PHOSPHOR_SCREEN_TEST_SOURCE=1 wine Phosphor.exe >/dev/null 2>&1 &); sleep 10; }
quit() { wine taskkill /f /im Phosphor.exe >/dev/null 2>&1; sleep 4; }
shot() { import -window root -crop "${2:-2240x2000+800+140}" "$OUT/$1.png" 2>/dev/null; }   # the window, centered
value() { tr -d '\r' < "$A/Data/phosphor.ini" | awk -v s="[$1]" -v k="$2" '
    /^\[/ { in_s = ($0 == s) } in_s && $0 ~ "^"k" *=" { sub(/^[^=]*= */, ""); print; exit }'; }
click() { drive - click "$1" "$2" >/dev/null; sleep "${3:-1}"; }
# Positions: DIP x 3 (300%). Tabs with Videos on: Games, Videos, CRT filter, Options, About.

start
shot 1-games-before 3840x420+0+0
click 744 66                                    # Options (Videos off: the fourth tab is About)
shot 2-options-dark
click 738 960                                   # Options > General > Videos and other apps
check "Videos and other apps is off by default, on after a click" "[ '$(value app videos)' = 1 ]"
shot 3-options-videos-on
click 168 66                                    # Games, to compare the tab strip
shot 3b-tabs-after 3840x420+0+0
check "a Videos tab appears in the tab strip" \
    "[ \$(compare -metric AE '$OUT/1-games-before.png' '$OUT/3b-tabs-after.png' null: 2>&1 | cut -d' ' -f1) -gt 500 ]"
click 426 66                                    # Videos tab
shot 4-videos-dark
check "the Videos tab draws" "[ \$(convert '$OUT/4-videos-dark.png' -format '%k' info:) -gt 20 ]"
click 1890 264                                  # Filter video players: off
check "the players switch turns off" "[ '$(value app video_players)' = 0 ]"
click 1890 264
check "the players switch turns on again" "[ '$(value app video_players)' = 1 ]"
click 270 1506 0                                # Add a player...
drive "Add a video player to Phosphor" cancel-window > "$OUT/add.txt"
check "Add a player... opens a file dialog" "grep -q '^window' '$OUT/add.txt'"
sleep 2
click 678 1506 0                                # Export for mpv...
drive "Export the video look for mpv" cancel-window > "$OUT/mpv.txt"
check "Export for mpv... opens a save dialog" "grep -q '^window' '$OUT/mpv.txt'"
sleep 2
# Saved into the shaders folder of a portable mpv (portable_config next to mpv.exe): Phosphor offers to add the line.
M="$OUT/mpv/portable_config"
mkdir -p "$M/shaders" && printf 'volume=80' > "$M/mpv.conf"
click 678 1506 0
drive "Export the video look for mpv" save-as "Z:$(echo "$M/shaders/phosphor-crt.glsl" | tr '/' '\\')" > /dev/null
drive Phosphor wait > "$OUT/mpv-saved.txt"
shot 4b-mpv-saved-dark
drive Phosphor button 1 > /dev/null; sleep 2   # Add to mpv.conf
drive Phosphor wait > "$OUT/mpv-added.txt"; drive Phosphor button 1 > /dev/null
sleep 1
check "with mpv in the player list, the dialog warns that the look would be drawn twice" "grep -q 'drawn twice' '$OUT/mpv-saved.txt'"
check "the save dialog offers to add the line to mpv.conf" "grep -q 'Saved the video look for mpv' '$OUT/mpv-saved.txt' && grep -q 'Added to mpv.conf' '$OUT/mpv-added.txt'"
check "Export for mpv saves the shader" "grep -q '//!HOOK MAIN' '$M/shaders/phosphor-crt.glsl' && grep -q 'Phosphor $VERSION' '$M/shaders/phosphor-crt.glsl'"
check "the shader has the video look (480 lines)" "grep -q '//!HEIGHT 480' '$M/shaders/phosphor-crt.glsl'"
check "Add to mpv.conf adds the line after the user's own settings" \
    "tr -d '\r' < '$M/mpv.conf' | grep -qx 'glsl-shaders-append=\"~~/shaders/phosphor-crt.glsl\"' && grep -q '^volume=80' '$M/mpv.conf'"
click 1920 828                                  # Remove the listed player (mpv)
check "Remove takes the player off the list" "! grep -q 'mpv.exe' '$A/Data/players.txt'"
shot 5-videos-empty-dark
# 0.22: Screen copy for browsers and apps (rebuilt in 0.36). Off by default; it runs
# phosphor_screen.exe only while on with apps listed.
running() { wine tasklist 2>/dev/null | grep -qi phosphor_screen.exe; }
check "the zip has the filter program" "[ -f '$A/phosphor_screen.exe' ]"
check "Screen copy is off by default" "[ -z '$(value app exp.screen_filter)' ] || [ '$(value app exp.screen_filter)' = 0 ]"
click 1890 384 2                                # Filter browsers and Store apps: on
check "the screen copy switch turns on" "[ '$(value app exp.screen_filter)' = 1 ]"
check "with no apps listed, nothing runs" "! running"
click 1920 828 3                                # Add, on the first suggestion (Photos, which comes with Windows)
check "Photos is suggested and Add lists it by name" "grep -q 'Photos.exe' '$A/Data/screen_apps.txt'"
check "the screen-copy filter runs while on with an app listed" "running"
shot 5b-videos-screen-dark
click 1890 384 4                                # off
check "the switch turns it off, and the filter program quits" "[ '$(value app exp.screen_filter)' = 0 ] && ! running"
click 1920 828                                  # Remove Photos
check "Remove takes the app off the list" "! grep -q 'Photos.exe' '$A/Data/screen_apps.txt'"
click 1265 66                                   # About: the update channel (0.20)
shot 5c-about-dark
click 426 66                                    # Videos again
click 1830 528 2                                # Edit video look: the CRT filter tab, video section
shot 6-filter-video-dark
click 1575 579                                  # Resolution: opens its list (the video line counts)
drive - pick 1 >/dev/null; sleep 1             # 288p
click 1575 729                                  # Shape: its list (Game type is hidden for videos)
shot 6b-shape-list-dark
drive - pick 0 >/dev/null; sleep 1             # Fill
check "Edit video look edits [video]: 288 lines" "[ '$(value video source_lines)' = 288 ]"
check "Edit video look edits [video]: shape" "[ '$(value video picture_shape)' = 0 ]"
check "the default settings are untouched" "[ -z '$(value default source_lines)' ] || [ '$(value default source_lines)' != 288 ]"
click 1575 729
drive - pick 4 >/dev/null; sleep 1
check "Shape: Stretch to 4:3" "[ '$(value video picture_shape)' = 4 ]"
click 1575 729
drive - pick 3 >/dev/null; sleep 1
check "Shape: Auto" "[ '$(value video picture_shape)' = 3 ]"
click 1008 66                                   # Options
click 738 960                                   # Videos and other apps: off again
check "Videos and other apps turns off" "[ '$(value app videos)' = 0 ]"
click 168 66                                    # Games
shot 7-tabs-off 3840x420+0+0
check "the Videos tab is gone again" \
    "[ \$(compare -metric AE '$OUT/1-games-before.png' '$OUT/7-tabs-off.png' null: 2>&1 | cut -d' ' -f1) -lt 50 ]"
click 744 66                                    # Options (four tabs again)
click 738 960                                   # on, for the light screenshots
quit
# Light theme, reopened: the Videos tab stays (the switch is saved).
sed -i 's/^\[app\]\r\?$/[app]\r\ntheme=1\r/' "$A/Data/phosphor.ini"
# A known player (a stand-in named vlc.exe) already open before Phosphor starts, never brought to the front since.
mkdir -p "$OUT/vlc" && cp "$BIN/dx11game.exe" "$OUT/vlc/vlc.exe"
(cd "$OUT/vlc" && wine vlc.exe --frames 2000000 >/dev/null 2>&1 &)
sleep 5
start
check "the switch is kept after a restart" "[ '$(value app videos)' = 1 ]"
click 426 66
shot 8-videos-light
click 1920 828                                  # Add, on the first suggestion
check "a player open before Phosphor started is suggested, and Add lists it" "grep -qi 'vlc.exe' '$A/Data/players.txt'"
click 1920 828                                  # Remove it again
click 1008 66                                   # Options
shot 9-options-light
click 714 66                                    # CRT filter
shot 10-filter-light
click 1265 66                                   # About
shot 11-about-light
click 1902 558 2                                # Update channel: Experimental (asks first)
shot 12-channel-question-light 3840x2160+0+0
drive Phosphor button 2 > "$OUT/channel-dialog.txt"   # Cancel
sleep 1
check "About: picking the Experimental channel asks first, and Cancel changes nothing" \
    "grep -q 'Use Experimental builds' '$OUT/channel-dialog.txt' && [ ! -f '$A/Data/update.ini' ]"
quit
# Settings from an Experimental build (0.36 to 0.39): the screen copy was on with an app listed.
sed -i '/^exp.screen_filter/d; s/^\[app\]\r\?$/[app]\r\nexp.screen_filter=1\r/' "$A/Data/phosphor.ini"
printf '# apps\r\n133000000000000000\tMicrosoft.Photos.exe\tPhotos\r\n' > "$A/Data/screen_apps.txt"
start
check "settings from an Experimental build carry over: the screen copy runs and its app stays listed" \
    "running && [ '$(value app exp.screen_filter)' = 1 ] && grep -q 'Photos.exe' '$A/Data/screen_apps.txt'"
quit
wine taskkill /f /im vlc.exe >/dev/null 2>&1
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null
exit $fail
