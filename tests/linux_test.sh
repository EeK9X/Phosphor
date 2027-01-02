#!/usr/bin/env bash
# The Linux version as it ships (dist/Phosphor-<version>-linux), on Mesa's software Vulkan driver and virtual displays:
# the launcher, the filter in Linux, Windows (Wine) and OpenGL programs, the shortcuts on X11 and Wayland, and anti-cheat.
# Needs: xvfb, xdotool, imagemagick, vulkan-tools (vkcube), mesa-vulkan-drivers (also :i386), mesa-utils, weston, wine.
# Build first: ./build.sh
set -uo pipefail
cd "$(dirname "$0")/.."
REPO=$(pwd)
OUT=$(realpath -m "${1:-build/test/linux}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/run"
chmod 700 "$OUT/run"
VK_ICD_FILENAMES=$(ls /usr/share/vulkan/icd.d/lvp_icd*.json | paste -sd:)
export VK_ICD_FILENAMES WINEDEBUG=-all
unset PHOSPHOR_CONFIG PHOSPHOR_ENABLE
WINE=/usr/bin/wine
# The settings window's side of the link with running games
g++ -O1 -std=c++17 tests/linux_link_tool.cpp src/linux/link.cpp src/common/settings.cpp -o "$OUT/link" || exit 1
link() { PHOSPHOR_CONFIG=$P/Data/phosphor.ini "$OUT/link" "$@"; }
wait_link() { for _ in $(seq 20); do link list | grep -q "$1" && return 0; sleep 0.25; done; return 1; }

# Each part runs in its own copy of the folder, on its own display, so parts can run at the same time.
part() {  # $1 name, $2 display
    P=$OUT/$1 D=:$2
    mkdir -p "$P"
    tar -C "$P" --strip-components=1 -xf "dist/Phosphor-$VERSION-linux.tar.xz"
    LOG=$P/Data/phosphor.log
    "$P/phosphor" --help > "$P/help.txt"
    printf '[default]\nsource_lines = 120\nmask = 1\nmask_strength = 0.5\n' > "$P/Data/phosphor.ini"
    Xvfb "$D" -screen 0 1280x720x24 >/dev/null 2>&1 &
    XPID=$!
    export DISPLAY=$D
    sleep 1
}
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fi; }
wait_log() { for _ in $(seq 60); do grep -q "$1" "$LOG" 2>/dev/null && return 0; sleep 0.25; done; return 1; }
shot() { import -display "$D" -window root "$P/$1.png"; }
# Scanlines on the gray bar of the Windows test games: the brightness must vary down a column.
spread() { convert "$P/$1.png" -crop 1x48+1200+120 +repage -colorspace gray -format "%[fx:maxima-minima]" info:; }
# A busy machine can take seconds from the swapchain to the first picture on screen.
wait_scanlines() {
    for _ in $(seq 40); do shot filtered; awk "BEGIN{exit !($(spread filtered) > 0.15)}" && return 0; sleep 0.5; done; return 1
}
key() { xdotool keydown ctrl keydown "$1"; sleep 0.2; xdotool keyup "$1" keyup ctrl; sleep 0.5; }

x11() {
    part x11 71
    check "the first start makes the settings file and names the launch line" \
        "[ -d '$P/Data/Profiles' ] && grep -q '\"$P/phosphor\" %command%' '$P/help.txt'"
    "$P/phosphor" vkcube --width 640 --height 480 --c 100000 >/dev/null 2>&1 &
    check "a Linux Vulkan game started with the launcher is filtered" "wait_log 'Swapchain 640x480 ready'"
    local w; w=$(xwininfo -root -children | awk '$1 ~ /^0x/ {print $1; exit}')   # vkcube's window has no name
    xdotool windowfocus "$w"; sleep 0.5
    shot on; key F10; shot off
    check "Ctrl+F10 turns the filter off in the game with the focus" "wait_log 'Filter off (shortcut Ctrl+F10)'"
    check "the picture changes with it" "[ $(compare -metric AE "$P/on.png" "$P/off.png" null: 2>&1 | cut -d. -f1) -gt 20000 ]"
    printf '[default]\nsource_lines = 200\n' > "$P/Data/phosphor.ini"
    key F9
    check "Ctrl+F9 reads the settings again" "wait_log 'Settings reloaded.*Source 200 lines'"
    # Another window takes the focus: the same keys are not for the game.
    xmessage -name other hello & sleep 1
    xdotool windowfocus "$(xdotool search --name other | head -1)"; sleep 0.3
    key F11
    check "shortcuts are ignored while another window has the focus" "! grep -q 'Mask:' '$LOG'"
    xdotool windowfocus "$w"; sleep 0.3; key F11
    check "and work again afterward" "grep -q 'Mask:' '$LOG'"
    key F8
    check "the preset shortcuts reach the window" "wait_link '^vkcube running .* presets=0/1'"
    key F5
    check "Open settings reaches the window" "wait_link '^vkcube running .* settings=1'"
    key equal                                  # the filter is off since the first Ctrl+F10
    check "the shortcuts for lines do nothing while the filter is off" "wait_link '^vkcube running .* steps=0 '"
    key F10; key equal
    check "the shortcut for more lines reaches the window" "wait_link '^vkcube running .* steps=1 '"
    key minus; key minus
    check "and the one for fewer lines" "wait_link '^vkcube running .* steps=-1 '"
    link set vkcube 240 0
    check "the window's changes reach the running game" "wait_link '^vkcube running lines=240 filter=0'"
    kill %3 %2 2>/dev/null; wait %2 2>/dev/null
    check "a game that ended is seen as ended" "wait_link '^vkcube ended'"
}

wayland() {
    part wayland 72
    export XDG_RUNTIME_DIR=$OUT/run
    weston --backend=x11-backend.so --renderer=pixman --width=1280 --height=720 --socket=phosphor-test --idle-time=0 \
        > "$P/weston.log" 2>&1 &
    sleep 3
    WAYLAND_DISPLAY=phosphor-test "$P/phosphor" vkcube-wayland --width 640 --height 480 --c 100000 > "$P/game.log" 2>&1 &
    check "a Wayland game is filtered" "wait_log 'Swapchain 640x480 ready'"
    sleep 1
    xdotool mousemove 640 380 click 1; sleep 0.5
    key F10
    check "Ctrl+F10 works in a Wayland game" "wait_log 'Filter off (shortcut Ctrl+F10)'"
    kill %3; wait %3 2>/dev/null
    check "the game's connection stays healthy" "! grep -qi 'error' '$P/game.log'"
    kill %2 2>/dev/null
}

wine_game() {  # $1 name, $2 display, $3 exe
    part "$1" "$2"
    cp "$3" "$P/game.exe"
    printf '[profile]\nsource_lines = 120\nmask = 1\nmask_strength = 0.5\n' > "$P/Data/Profiles/game.exe.ini"
    printf '[default]\nsource_lines = 480\n' > "$P/Data/phosphor.ini"
    export WINEPREFIX=$P/prefix XDG_RUNTIME_DIR=$OUT/run
    timeout 120 "$WINE" reg add 'HKCU\Software\Wine\Direct3D' /v renderer /t REG_SZ /d vulkan /f >/dev/null 2>&1
    (cd "$P" && timeout 60 "$P/phosphor" "$WINE" game.exe --frames 100000 --dither 217 >/dev/null 2>&1) &
    check "$1: a Windows game in Wine is filtered, by its own name" "wait_log '\[game.exe\] Swapchain 1280x720 ready'"
    check "$1: its own profile applies (scanlines)" "wait_scanlines"
    check "$1: Find reads the lines it draws (Vulkan)" "[ \"\$(link find game.exe)\" = 'lines=217 width=256 finer=0 bars=0' ]"
    link set game.exe 240 1
    check "$1: the window's changes reach it" "wait_link '^game.exe running lines=240 filter=1'"
    wineserver -k 2>/dev/null; wineserver -w   # of this part's prefix
    rm -rf "$WINEPREFIX"   # it links to the whole disk, which CI's upload of the pictures would follow
}

opengl() {
    part opengl 76
    # LIBGL_ALWAYS_SOFTWARE and GALLIUM_DRIVER: only for Zink on a software driver, as here
    LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=zink timeout 20 "$P/phosphor" --opengl glxgears -geometry 640x480 >/dev/null 2>&1 &
    check "an OpenGL game is filtered with --opengl" "wait_log 'Swapchain 640x480 ready'"
    kill %2 2>/dev/null
}

anticheat() {
    part anticheat 77
    mkdir -p "$P/game/bin/x64" "$P/game/BattlEye"
    cp "$(command -v vkcube)" "$P/game/bin/x64/thegame"
    timeout 4 "$P/phosphor" "$P/game/bin/x64/thegame" --c 100000 > "$P/out.txt" 2>&1 &
    check "the window can tell which game runs without the filter, and why" "wait_link '^thegame running .*BattlEye'"
    wait %2 2>/dev/null
    check "the launcher starts a game with BattlEye without the filter" "grep -q 'uses BattlEye' '$P/out.txt' && [ ! -e '$LOG' ]"
    # A launcher in between hides the game from ours: the filter itself has to step aside.
    printf '#!/bin/sh\nexec "%s" "$@"\n' "$P/game/bin/x64/thegame" > "$P/start.sh"; chmod +x "$P/start.sh"
    timeout 4 "$P/phosphor" "$P/start.sh" --c 100000 >/dev/null 2>&1
    check "the filter steps aside when another launcher starts such a game" \
        "grep -q 'Filter off: this game uses BattlEye' '$LOG' && ! grep -q 'Swapchain' '$LOG'"
}

run() { ( "$@"; kill "$XPID" 2>/dev/null ) > "$OUT/$1${2:+-$2}.result" 2>/dev/null; }
run x11 & run wayland & run opengl & run anticheat &
run wine_game d3d11 73 "$REPO/build/win/dx11game.exe" & run wine_game d3d12 74 "$REPO/build/win/dx12game.exe" &
run wine_game d3d11-32bit 75 "$REPO/build/win/x86/dx11game.exe" &
wait
cat "$OUT"/*.result
# 14 + 3 + 1 + 3 + 3 games x 4: a part that stopped early must not pass
[ "$(grep -h -c '^PASS' "$OUT"/*.result | paste -sd+ | bc)" -eq 33 ] && ! grep -q '^FAIL' "$OUT"/*.result
