#!/usr/bin/env bash
# The preview's window under Wine, step by step, with test games: first start, every tab at every text size, settings,
# games, presets, the preset library, videos, mpv, another copy's settings, the profiles folder, the settings copy, uninstall.
# Files and answers of the window decide; pictures go to the output folder for a look by eye.
#   ../../test.sh window_test [part ...]     parts: start look settings game hdr presets library videos import folders remove
#   NEXT=<zip of a newer version> ../../test.sh window_test update     an update while a game has the filter
# Build first: ../../build.sh && ../../build.sh tests
set -uo pipefail
cd "$(dirname "$0")/../../.."
ROOT=$PWD
BIN=$ROOT/build/rust
OUT=$ROOT/build/test/rust-window
PARTS=${*:-start look settings game hdr presets library videos import folders remove}
export WINEDEBUG=-all APPKIT_TEST_NO_AUTO_CHECK=1
# Under Wine Direct3D games are OpenGL programs too: only the Direct3D filter is wanted here.
export DISPLAY=:97 PHOSPHOR_TEST_NO_GL=1
rm -rf "$OUT"
mkdir -p "$OUT/game"
fail=0
# Tries again for 4 s: the app writes a moment after a click, and this computer may be busy.
check() {
    local t=$SECONDS
    until eval "$2" >/dev/null 2>&1; do
        if [ $((SECONDS - t)) -ge 4 ]; then echo "FAIL $1"; eval "$2" 2>&1 | head -3 | sed 's/^/    /'; fail=1; return; fi
        sleep 0.3
    done
    echo "PASS $1"
}
x86_64-w64-mingw32-g++-posix -O2 -std=c++17 -static -s rust/app/tests/ui.cpp -o "$OUT/ui.exe" -luser32 || exit 1
Xvfb :97 -screen 0 3840x2160x24 >/dev/null 2>&1 &
XPID=$!
trap 'wineserver -k 2>/dev/null; kill $XPID 2>/dev/null' EXIT
sleep 1
dpi() { wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d "$1" /f >/dev/null 2>&1; }
APP=$OUT/app D=$OUT/app/Data INI=$OUT/app/Data/phosphor.ini
fresh() { stop; rm -rf "$APP"; mkdir -p "$APP"; unzip -q "$BIN"/Phosphor-Rust-*-portable.zip -d "$APP"; }
# The preview's own mark: settings without it are another program's.
note_owner() { printf 'Settings and data of Phosphor-Rust. Uninstall in the app removes them.\r\n' > "$D/about this folder.txt"; }
ready() { fresh; mkdir -p "$D"; printf '%b' "${1:-[app]\\r\\n}" > "$INI"; note_owner; }   # no first-run question
run() { (cd "$APP" && exec wine Phosphor-Rust.exe "$@" >/dev/null 2>&1) & }
ui() { timeout 90 wine "$OUT/ui.exe" "$@" 2>/dev/null | tr -d '\r'; return "${PIPESTATUS[0]}"; }
start() { run "$@"; ui wait sleep=300; }
stop() { wine taskkill /f /im Phosphor-Rust.exe >/dev/null 2>&1; wine taskkill /f /im dx11game.exe >/dev/null 2>&1; sleep 0.5; }
quit() { ui cmd=2 gone; sleep 0.3; }
shot() { import -window root "$OUT/$1.png" 2>/dev/null; }
value() { awk -v s="[$1]" -v k="$2" '{ sub(/\r$/, "") } /^\[/ { on = $0 == s } on && $1 == k || on && index($0, k "=") == 1 { sub(/^[^=]*= */, ""); sub(/ *;.*/, ""); print; exit }' "${3:-$INI}"; }
win() { winepath -w "$1" 2>/dev/null | tr -d '\r'; }
has() { case " $PARTS " in *" $1 "*) return 0 ;; esac; return 1; }
registry() { wine reg query 'HKCU\Software' /s 2>/dev/null | grep -ci phosphor; }
# The wait: Wine makes the thread that loads the filter in a signal handler of the game's main thread, and stops for good
# when that one is allocating memory at that moment, as a program does while it starts. Windows doesn't work that way.
game() { cp "$BIN/dx11game.exe" "$OUT/game/"; (cd "$OUT/game" && exec wine dx11game.exe --frames 1000000 "$@" >/dev/null 2>&1) & ui "fore=DX11 Test Game" sleep=1500; }

dpi 96
if has start; then
    echo "== First start"
    fresh
    BEFORE=$(registry)   # an app that a test before ended by force leaves an entry, which the next start clears
    run
    ui dialog=101 sleep=300 dialog=102
    ui wait own=0:0 is=0:0 2>&1 | grep -v '^$'
    check "after Start fresh the window opens on Games" "ui own=0:0 is=9:0"
    check "the settings file is there, commented" "grep -q '^; Phosphor settings' '$INI'"
    check "nothing outside the app folder" "[ \"\$(registry)\" -le '$BEFORE' ] && ! find \"\$WINEPREFIX/drive_c/users\" -iname '*phosphor*' | grep -q ."
    run
    sleep 1
    check "a second start leaves one running" "[ \$(wine tasklist 2>/dev/null | grep -c Phosphor-Rust.exe) = 1 ]"
    ui close sleep=300
    check "closing goes to the tray" "wine tasklist 2>/dev/null | grep -q Phosphor-Rust.exe && ! ui sleep=1 >/dev/null || wine tasklist 2>/dev/null | grep -q Phosphor-Rust.exe"
    run
    check "a start brings the window back" "ui wait"
    ui press=12 press=401 close
    check "with Quit, closing ends it" "ui gone && [ \"\$(value app close_to_tray)\" = 0 ]"
    rm "$APP/phosphor_rust_layer.dll"
    start
    check "a missing file is said" "ui own=9:1"
    stop
fi

if has look; then
    echo "== Every page at every text size"
    ready '[app]\r\nvideos=1\r\n'
    dpi 288
    start
    ui press=10 >/dev/null
    for size in 0 1 2 3 4; do
        ui press=13 press=$((425 + size)) sleep=400 >/dev/null
        bad=
        for page in 10 11 13 14 "12 70" "12 71" "12 72" "12 73" "12 74" "12 75"; do
            ui $(printf 'press=%s ' $page) sleep=120 is=0:0 is=1:0 is=9:0 >"$OUT/t" || bad="$bad $page ($(tr '\n' ' ' < "$OUT/t"))"
            [ "$size" = 0 ] || [ "$size" = 4 ] || [ "$size" = 2 ] && shot "look-$size-${page// /-}"
        done
        check "text size $((size + 1)) of 5: nothing cut off, nothing outside, no control twice" "[ -z \"$bad\" ]"
        [ -z "$bad" ] || echo "    $bad"
    done
    ui press=13 press=427 press=421 sleep=300 is=4:0 >/dev/null
    check "Light theme" "[ \"\$(value app theme)\" = 1 ]"
    for page in 10 11 12 13 14; do ui press=$page sleep=100; shot "light-$page"; done
    ui press=13 press=420 >/dev/null
    check "Dark theme again, both kept in the file" "[ \"\$(value app theme)\" = 0 ] && [ \"\$(value app text_size)\" = 100 ]"
    quit
    dpi 96
fi

if has settings; then
    echo "== Settings"
    ready '[default]\r\ncrt_model=1\r\n[app]\r\n; mine\r\nmine=1\r\n[other]\r\nx=1\r\n'
    start
    ui press=11 press=54 sleep=500 own=3:5
    check "a CRT model is saved by itself" "[ \"\$(value default crt_model)\" = 5 ]"
    ui press=44 sleep=500
    check "Undo brings the first one back" "[ \"\$(value default crt_model)\" = 1 ] && ui own=3:1"
    ui press=42 sleep=500
    check "the filter switch" "[ \"\$(value default enabled_at_start)\" = 0 ]"
    # Every slider and choice: focus it, one step, saved.
    for t in "70 140 scanline_strength 9:key=37" "71 100 mask_type 0" "71 110 mask_size 0" "71 120 mask_strength s" "71 130 mask_highlights s" \
        "72 110 ringing s" "72 120 blur s" "72 130 glow s" "73 100 gamma s" "73 110 color_temperature s" "73 120 saturation s" \
        "73 140 brightness s" "74 100 screen_curve s" "74 120 convergence s" "74 130 corner_focus s" "74 140 black_level s"; do
        set -- $t
        was=$(value default "$3")
        [ "$3" != mask_size ] || ui press=71 press=101
        ui press=$1 press=$2 key=39 key=39 sleep=500
        [ "$(value default "$3")" != "$was" ] || ui press=$2 key=37 key=37 sleep=500
        check "$3 changes by keyboard and is saved" "[ \"\$(value default $3)\" != '$was' ]"
    done
    check "other lines of the file stay" "grep -q '^; mine' '$INI' && [ \"\$(value other x)\" = 1 ] && [ \"\$(value app mine)\" = 1 ]"
    ui press=74 press=46 sleep=500
    check "Reset page changes only that page" "[ \"\$(value default screen_curve)\" = 0.00 ] && [ \"\$(value default gamma)\" != 2.40 ]"
    quit; ready '[default]\r\ncrt_model=1\r\npicture_shape=1\r\nbezel_size=1.20\r\n'; start
    ui press=11 press=70 press=46 press=75 press=46 sleep=500
    check "two pages are reset" "[ \"\$(value default picture_shape) \$(value default bezel_size)\" = '0 1.00' ]"
    ui press=44 sleep=500
    check "Undo brings back both" "[ \"\$(value default picture_shape) \$(value default bezel_size)\" = '1 1.20' ]"
    quit; ready '[default]\r\ncrt_model=1\r\n[app]\r\n; mine\r\nmine=1\r\n[other]\r\nx=1\r\n'; start; ui press=11
    ui press=13 sleep=1 >/dev/null
    for t in "402 oled_care" "406 videos" "407 exp.old_games"; do
        set -- $t
        was=$(value app "$2"); ui press=12 sleep=1 >/dev/null; ui press=$1 sleep=300
        check "Options: $2" "[ \"\$(value app $2)\" != '$was' ]"
        [ "$1" != 406 ] || ui press=13 press=406 sleep=200
    done
    ui press=12 press=410 front
    xdotool key ctrl+F5 2>/dev/null; sleep 0.5
    check "a shortcut is taken from the keyboard" "[ \"\$(value hotkeys toggle)\" = Ctrl+F5 ]"
    ui press=411 front; xdotool key ctrl+F5 2>/dev/null; sleep 0.5
    check "one in use is refused" "[ \"\$(value hotkeys mask)\" = Ctrl+F11 ]"
    shot shortcut-refused
    ui press=416 sleep=300
    check "Reset shortcuts" "[ \"\$(value hotkeys toggle)\" = Ctrl+F10 ]"
    ui press=403 sleep=300 nodialog || ui dialog=100
    check "Start with Windows" "wine reg query 'HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run' 2>/dev/null | grep -q 'Phosphor-Rust.*autostart'"
    ui press=404 press=403 sleep=300
    check "and off again" "! wine reg query 'HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run' 2>/dev/null | grep -q Phosphor-Rust"
    quit
    printf '[app]\r\n[default]\r\ncrt_model=3\r\ngamma=nan\r\nblur=99\r\nmask_type=-7\r\n' > "$INI"
    start; ui press=11 sleep=300 >/dev/null
    check "broken values load as safe ones" "ui is=9:0 own=3:3"
    quit
fi

if has game; then
    echo "== A game"
    ready
    start
    game
    check "a started game is found" "ui sleep=1500 own=5:1 own=4:1"
    ui press=10 press=20
    check "switched on: the filter runs in it" "ui own=11:1 own=4:2 && grep -q 'dx11game.exe' '$D/games.txt'"
    sleep 1; shot game-on
    # The picture itself: the first screen pixels of the color bars show the mask.
    colors() { import -window root -crop 200x100+200+60 "$OUT/crop.png"; identify -format %k "$OUT/crop.png"; }
    ON=$(colors)
    ui press=21 press=54 sleep=300
    check "a game's changes wait for Save" "ui own=6:1 && [ ! -f '$D/Profiles/dx11game.exe.ini' ]"
    ui press=48 sleep=300
    check "Save writes its profile" "ui own=6:0 && [ \"\$(value game crt_model '$D/Profiles/dx11game.exe.ini')\" = 5 ] || grep -q 'crt_model *= *5' '$D/Profiles/dx11game.exe.ini'"
    shot game-profile
    ui press=42 sleep=1500
    OFF=$(colors)
    check "the switch turns the picture off in the game ($ON colors, then $OFF)" "[ $OFF -lt $ON ]"
    ui press=42 sleep=1000
    ui press=41 sleep=600 own=7:1; shot game-picker
    check "Pick over the game opens" "ui own=7:1"
    ui key=40 sleep=300 press=752 sleep=200 press=753 sleep=300
    check "and closes" "ui own=7:0"
    ui cmd=2 gone
    sleep 1.5
    AFTER=$(colors)
    check "after quitting the game shows its own picture" "[ $AFTER = $OFF ]"
    check "the Vulkan loader is as before" "! wine reg query 'HKCU\\Software\\Khronos' /s 2>/dev/null | grep -qi phosphor"
    start
    check "open again: the filter is back" "ui own=11:1"
    ui press=10 press=25 key=40 sleep=100 key=46 sleep=500
    ui nodialog || ui dialog=1
    check "removed: the list is empty and the filter goes" "ui own=4:1 && ! grep -q 'dx11game.exe' '$D/games.txt'"
    wine taskkill /f /im dx11game.exe >/dev/null 2>&1
    check "the game's end is seen" "ui own=5:0"
    game; ui own=5:1 press=22 sleep=300; ui nodialog || ui dialog=1
    check "Not a game" "ui own=5:0 && [ \"\$(value app not_games)\" = dx11game.exe ]"
    ui press=12 press=405 sleep=200 own=1:1; shot not-games; ui key=27 own=1:0
    stop

    ready
    start
    game; ui own=5:1 press=20 own=11:1
    mkdir -p "$OUT/game/EasyAntiCheat"
    ui activate sleep=500
    check "anti-cheat that comes later: the filter goes off at once" "grep -q 'Filter off: anti-cheat' '$D/phosphor.log'"
    ui press=10; shot game-anticheat
    stop
    start
    rm "$D/phosphor.log"
    game; ui own=5:1 sleep=1500
    check "and stays out from then on" "[ ! -f '$D/phosphor.log' ] && grep -q dx11game.exe '$D/games.txt'"
    rm -r "$OUT/game/EasyAntiCheat"
    stop
fi

if has game; then
    ready; mkdir -p "$OUT/crashed"; echo '{"name": "VK_LAYER_PHOSPHOR_rust_crt"}' > "$OUT/crashed/vk_loader_settings.json"
    K='HKCU\Software\Khronos\Vulkan\LoaderSettings'
    wine reg add "$K" /v "$(win "$OUT/crashed/vk_loader_settings.json")" /t REG_DWORD /d 0 /f >/dev/null 2>&1
    start
    check "what a crashed copy in another folder left for Vulkan is cleared away" "ui own=9:0 && ! wine reg query '$K' 2>/dev/null | grep -q crashed"
    stop
fi

if has game; then
    ready '[app]\r\n[default]\r\ncrt_model=1\r\n'
    cp "$BIN/dx11game.exe" "$OUT/game/second.exe"
    second() { (cd "$OUT/game" && exec wine second.exe --api d3d10 --frames 1000000 >/dev/null 2>&1) & ui "fore=DX10 Test Game" sleep=1500; }
    start
    second; ui own=5:1 press=10 press=20 own=11:1 press=11 press=54 sleep=300 press=48 sleep=300 own=6:0
    SECOND=$(md5sum "$D/Profiles/second.exe.ini")
    wine taskkill /f /im second.exe >/dev/null 2>&1; ui own=5:0
    game; ui own=5:1 press=10 press=20 own=11:1 press=11 press=53 sleep=300 press=48 sleep=300 own=6:0
    OWN=$(ui own=3)
    ui max maxed=1 press=41 own=7:1 maxed=0 sleep=600 key=40 sleep=300
    PICKED=$(ui own=3) PID=$(ui own=10)
    second
    wine taskkill /f /im dx11game.exe >/dev/null 2>&1
    check "two games: the second one runs on" "[ \"\$(ui own=10)\" != '$PID' ] && ui own=5:1"
    check "two games, Pick over the game: the look picked" "[ '$PICKED' != '$OWN' ] && [ \"\$(ui own=3)\" = '$PICKED' ]"
    ui press=752 sleep=500 press=753 own=7:0
    check "two games, Undo: the first game" "[ \"\$(ui own=3)\" = '$OWN' ]"
    check "two games, Undo: the second game" "[ \"\$(md5sum '$D/Profiles/second.exe.ini')\" = '$SECOND' ]"
    check "a maximized window comes back maximized" "ui maxed=1"
    wine taskkill /f /im second.exe >/dev/null 2>&1
    stop
fi

if has hdr; then
    echo "== Windows HDR (a file stands in for the screen)"
    SCREEN=$OUT/screen.txt SRC=$ROOT/build/rust-src
    export PHOSPHOR_TEST_WINDOWS_HDR; PHOSPHOR_TEST_WINDOWS_HDR=$(win "$OUT")\\screen.txt
    sed -f rust/names.sed src/layer/status.cpp > "$OUT/status.cpp"
    x86_64-w64-mingw32-g++-posix -O2 -std=c++17 -w -municode -mwindows -Isrc/layer "$SRC/tests/fakegame.cpp" "$OUT/status.cpp" -o "$OUT/game/conker.exe" -static || exit 1
    screen() { tr -d '\r\n' < "$SCREEN" 2>/dev/null; }
    becomes() { for _ in $(seq 60); do [ "$(screen)" = "$1" ] && return 0; sleep 0.25; done; return 1; }
    note() { value app exp.hdr_restore; }
    pids() { wine tasklist 2>/dev/null | tr -d '\r' | grep -i '^phosphor-rust.exe' | tr -s ' ,"' ' ' | cut -d' ' -f2 | sort -n; }
    hdr_game() { (cd "$OUT/game" && exec wine conker.exe --layer --hdr >/dev/null 2>&1) & sleep 2; }
    end_game() { wine taskkill /f /im conker.exe >/dev/null 2>&1; }
    again() {
        end_game; ready "[default]\r\nhdr_output=1\r\n[app]\r\nclose_to_tray=0\r\n${2:-}"
        printf '%s\n' "$1" > "$SCREEN"; rm -f "$SCREEN.refuse"
    }
    TEST='\\?\DISPLAY#TEST#1' GONE='\\?\DISPLAY#GONE#2'
    again off; hdr_game; start
    check "a game with HDR on: Windows HDR goes on, the screen is noted, a guard runs" "becomes on && [ \"\$(note)\" = '$TEST' ] && [ \$(pids | wc -l) = 2 ]"
    end_game
    check "the game closes: HDR goes off, the note goes, the guard ends" "becomes off && [ -z \"\$(note)\" ] && [ \$(pids | wc -l) = 1 ]"
    again off; hdr_game; start; becomes on; sleep 1
    wine taskkill /f /pid "$(pids | head -1)" >/dev/null 2>&1   # the app started first, the guard after it
    check "ended by force while the game runs: HDR goes off" "becomes off && [ -z \"\$(note)\" ] && [ \$(pids | wc -l) = 0 ]"
    again off; hdr_game; start; becomes on; quit
    check "Quit while the game runs: HDR goes off" "becomes off && [ -z \"\$(note)\" ] && [ \$(pids | wc -l) = 0 ]"
    again on "exp.hdr_restore=$(echo "$TEST" | sed 's/\\/\\\\/g')\r\n"; start
    check "a note from an earlier crash is undone at the next start" "becomes off && [ -z \"\$(note)\" ]"
    again off "exp.hdr_restore=$(echo "$GONE" | sed 's/\\/\\\\/g')\r\n"; hdr_game; start; becomes on; sleep 1
    check "a screen that is away stays noted next to the game's" "[ \"\$(note)\" = '$GONE|$TEST' ]"
    end_game
    check "the game's screen goes off, the other one stays noted" "becomes off && [ \"\$(note)\" = '$GONE' ]"
    again on; hdr_game; start; sleep 5
    check "HDR the person turned on isn't noted" "[ -z \"\$(note)\" ] && [ \$(pids | wc -l) = 1 ]"
    end_game; sleep 3
    check "and stays on when the game closes" "[ \"\$(screen)\" = on ]"
    unset PHOSPHOR_TEST_WINDOWS_HDR
    stop
fi

if has update; then
    echo "== Update with a game open"
    ready
    SITE=$OUT/site NAME=$(basename "$NEXT") NEW=$(basename "$NEXT" -portable.zip)
    NEW=${NEW#Phosphor-Rust-}
    mkdir -p "$SITE/api" "$SITE/raw"
    cp "$NEXT" "$SITE/raw/"
    offer() { printf '{"version": "%s", "notes": "Test", "zip": "%s", "sha256": "%s"}' "$NEW" "$NAME" "$1" | tee "$SITE/raw/latest.json" > "$SITE/api/latest.json"; }
    python3 -m http.server 8197 --bind 127.0.0.1 --directory "$SITE" >/dev/null 2>&1 &
    WEB=$!
    export APPKIT_TEST_UPDATE_SERVER=http://127.0.0.1:8197
    echo mine > "$APP/my notes.txt"
    start
    game; ui own=5:1 press=20 own=11:1 press=11 press=54 sleep=600
    BEFORE=$(md5sum "$INI" "$D/games.txt")
    offer "$(printf '0%.0s' $(seq 64))"
    ui press=13 press=500 sleep=1500 press=500 sleep=3000; shot update-damaged
    check "a download with another checksum changes nothing" "unzip -p '$BIN'/Phosphor-Rust-*-portable.zip Phosphor-Rust.exe | cmp - '$APP/Phosphor-Rust.exe'"
    offer "$(sha256sum "$NEXT" | cut -d' ' -f1)"
    ui press=500 sleep=1500; shot update-offered
    ui press=500 gone
    ui wait sleep=2000
    for f in $(unzip -Z1 "$NEXT"); do unzip -p "$NEXT" "$f" | cmp -s - "$APP/$f" || echo "    $f is not the new one"; done > "$OUT/t"
    check "every file is the new version's" "[ ! -s '$OUT/t' ]"
    cat "$OUT/t"
    check "the new version runs" "ui own=5:1"
    check "settings, games and own files are kept" "[ \"\$(md5sum '$INI' '$D/games.txt')\" = '$BEFORE' ] && [ -f '$APP/my notes.txt' ]"
    check "the game still runs" "ui 'fore=DX11 Test Game'"
    ui press=10 sleep=500; shot update-game
    ui own=11
    wine taskkill /f /im dx11game.exe >/dev/null 2>&1
    ui own=5:0
    game
    check "the game started again gets the new filter" "ui own=11:1 && tail -30 '$D/phosphor.log' | grep -q 'Phosphor $NEW loaded'"
    quit; start; sleep 1
    check "nothing is left of the update" "[ -z \"\$(find '$APP' -path '*old[0-9]*')\" ]"
    find "$APP" -newer "$SITE/raw/latest.json" -type f | sed "s|$APP/|    |"
    unset APPKIT_TEST_UPDATE_SERVER
    kill $WEB
    stop
fi

if has presets; then
    echo "== Presets"
    ready '[default]\r\ncrt_model=1\r\n'
    printf '[preset]\nformat=1\nname=My look\nauthor=Me\n[look]\nmask_type=2\nglow=0.33\nblack_level=0.020\n' > "$OUT/look.phosphor"
    export APPKIT_TEST_PICK; APPKIT_TEST_PICK=$(win "$OUT/look.phosphor")
    start
    ui press=11 cmd=9101 own=1:1; shot preset-import
    ui press=601 own=1:0 sleep=300
    check "Add and use: in the folder and in use" "[ -f '$D/Presets/My look.phosphor' ] && [ \"\$(value default black_level)\" = 0.020 ]"
    ui press=44 sleep=300 cmd=9200 sleep=500
    check "chosen from the menu" "[ \"\$(value default glow)\" = 0.33 ]"
    ui cmd=9100 own=1:1 sleep=100; shot preset-save
    ui press=601 dialog=11 sleep=300 own=1:0
    check "saved as a new preset" "[ \$(ls '$D/Presets/' | grep -c phosphor) = 2 ]"
    ui cmd=9103 own=1:1 sleep=200; shot preset-browse
    ui key=27 own=1:0
    printf '[preset]\nformat=1\nname=Bad\n[look]\nmask_type=999\nzz' > "$OUT/look.phosphor"
    head -c 3000000 /dev/urandom >> "$OUT/look.phosphor"
    ui cmd=9101 sleep=500; shot preset-damaged
    ui dialog=2
    check "a damaged preset is refused" "ui own=1:0 && [ \$(ls '$D/Presets/' | grep -c phosphor) = 2 ]"
    unset APPKIT_TEST_PICK
    quit
fi

if has library; then
    echo "== Preset library"
    ready
    W=$OUT/web; mkdir -p "$W/api/presets"; ln -s api "$W/raw"
    printf '[preset]\nformat=1\nname=Own\n[look]\nglow=0.5\n' > "$OUT/own.phosphor"
    mkdir -p "$D/Presets"; cp "$OUT/own.phosphor" "$D/Presets/Test grille.phosphor"
    one() { printf '[preset]\nformat=1\nname=%s\nauthor=Test\n%s\n[look]\n%s\n' "$2" "${4:-}" "$3" > "$W/api/presets/$1"; }
    index() { v=$1; shift; { printf '[library]\nformat=1\nversion=%s\n[presets]\n' "$v"; for f; do echo "$f=$(sha256sum "$W/api/presets/$f" | cut -d' ' -f1)"; done; } > "$W/api/presets/library.txt"; }
    one grille.phosphor "Test grille" mask_type=1; one slot.phosphor "Test slot" mask_type=2; one future.phosphor Later mask_type=3 min_version=99.0.0
    index 1 grille.phosphor slot.phosphor future.phosphor
    python3 -I -m http.server 18797 --bind 127.0.0.1 -d "$W" > "$OUT/web.log" 2>&1 & WEB=$!
    export PHOSPHOR_TEST_LIBRARY_SERVER=http://127.0.0.1:18797
    start
    check "nothing is asked before the person asks" "! grep -q GET '$OUT/web.log'"
    L=$D/Presets/Downloaded
    ui press=11 cmd=9105 sleep=1500; shot library-new
    ui dialog=10 sleep=800; shot library-added; ui nodialog || ui dialog=2
    check "new presets are added, one for a later version isn't" "[ -f '$L/grille.phosphor' ] && [ -f '$L/slot.phosphor' ] && [ ! -f '$L/future.phosphor' ]"
    check "the person's own is untouched" "cmp -s '$OUT/own.phosphor' '$D/Presets/Test grille.phosphor'"
    one slot.phosphor "Test slot" mask_type=3; index 2 grille.phosphor slot.phosphor; echo x >> "$W/api/presets/slot.phosphor"
    ui cmd=9105 sleep=1500 dialog=10 sleep=800; shot library-bad; ui nodialog || ui dialog=2
    check "a wrong checksum changes nothing" "grep -q mask_type=2 '$L/slot.phosphor'"
    index 1 grille.phosphor
    ui cmd=9105 sleep=1500; shot library-older; ui dialog=2
    check "an older library is refused" "[ -f '$L/slot.phosphor' ]"
    quit; ready; start
    one console-snes-rgb-pvm.phosphor "Console: SNES" mask_type=2; index 3 console-snes-rgb-pvm.phosphor
    cp "$BIN/dx11game.exe" "$OUT/game/snes9x.exe"
    (cd "$OUT/game" && exec wine snes9x.exe --frames 1000000 >/dev/null 2>&1) &
    ui "fore=DX11 Test Game" sleep=1500 press=10 press=20 own=11:1 sleep=300; shot library-suggestion
    ui press=23 sleep=2000 dialog=10 sleep=1000; shot library-got
    check "Get it on a suggested preset adds it, then tries it in the game" "[ -f '$L/console-snes-rgb-pvm.phosphor' ] && ui nodialog own=0:2 own=6:1"
    wine taskkill /f /im snes9x.exe >/dev/null 2>&1
    kill $WEB; unset PHOSPHOR_TEST_LIBRARY_SERVER
    quit
fi

if has videos; then
    echo "== Videos"
    ready '[app]\r\nvideos=1\r\n'
    mkdir -p "$OUT/players/mpv/shaders"; cp "$BIN/dx11game.exe" "$OUT/players/mpv/mpv.exe"
    printf 'vo=gpu\n[fast]\nscale=bilinear\n' > "$OUT/players/mpv/mpv.conf"
    export APPKIT_TEST_PICK; APPKIT_TEST_PICK=$(win "$OUT/players/mpv/mpv.exe")
    start
    ui press=11 press=303 sleep=500
    check "a player is added" "grep -q 'mpv.exe' '$D/players.txt'"
    (cd "$OUT/players/mpv" && exec wine mpv.exe --frames 1000000 >/dev/null 2>&1) &
    ui "fore=DX11 Test Game" >/dev/null
    check "it gets the filter, and isn't shown as a game" "grep -q 'mpv.exe. Direct3D 11 swap chain' '$D/phosphor.log' && ui own=5:0"
    shot videos
    ui press=300 sleep=300; check "Filter video players off is kept" "[ \"\$(value app video_players)\" = 0 ]"
    ui press=300 press=302 sleep=300 own=0:2; shot video-look
    ui press=54 sleep=500
    check "the video look is apart from the games'" "[ \"\$(value video crt_model)\" = 5 ] && [ \"\$(value default crt_model)\" != 5 ]"
    ui press=11 press=310 sleep=300
    check "Remove" "! grep -q 'mpv.exe' '$D/players.txt'"
    APPKIT_TEST_PICK=
    wine taskkill /f /im mpv.exe >/dev/null 2>&1
    quit; unset APPKIT_TEST_PICK
fi

if has import; then
    echo "== The normal version's settings"
    N=$OUT/normal; rm -rf "$N"; mkdir -p "$N/Data" "$N/Profiles" "$N/Presets/Downloaded"
    printf '; theirs\r\n[default]\r\ncrt_model=5\r\ngamma=2.50\r\n[video]\r\ncrt_model=2\r\n[hotkeys]\r\ntoggle=Ctrl+F2\r\n[app]\r\nvideos=1\r\nexp.hdr_restore=x\r\ntheme=1\r\n' > "$N/Data/phosphor.ini"
    printf '1\tC:\\Games\\Halo\\halo.exe\tHalo\n2\tC:\\B\\halo.exe\tOther\n' > "$N/Data/games.txt"
    printf '[game]\r\ncrt_model=3\r\n' > "$N/Profiles/halo.exe.ini"
    printf '[preset]\nformat=1\nname=Old one\n[look]\nglow=0.2\n' > "$N/Presets/Old one.phosphor"
    find "$N" -type f -exec touch -d '2020-01-02 03:04:05' {} +
    sums() { find "$N" -type f -printf '%p %T@ ' -exec sha256sum {} \; | sort; }
    BEFORE=$(sums)
    ready '[default]\r\ncrt_model=1\r\n'
    export APPKIT_TEST_PICK; APPKIT_TEST_PICK=$(win "$N")
    start
    ui press=12 press=433 sleep=500; shot import-question
    ui dialog=1 sleep=1000; shot import-done; ui dialog=1
    check "settings, video look, shortcuts and options come over" "[ \"\$(value default crt_model)\" = 5 ] && [ \"\$(value video crt_model)\" = 2 ] && [ \"\$(value hotkeys toggle)\" = Ctrl+F2 ] && [ \"\$(value app videos)\" = 1 ]"
    check "its note about Windows HDR stays behind" "[ -z \"\$(value app exp.hdr_restore)\" ]"
    check "games, profiles and presets too" "[ \$(grep -c halo.exe '$D/games.txt') = 2 ] && [ -f '$D/Profiles/halo.exe.ini' ] && [ -f '$D/Presets/Old one.phosphor' ]"
    check "nothing there changed, not even a date" "[ \"\$(sums)\" = \"\$BEFORE\" ]"
    check "the new theme shows at once" "ui is=4:0"
    quit
    # A settings copy whose profiles folder is on a drive that isn't there.
    printf '[default]\r\ncrt_model=5\r\n[paths]\r\nprofiles=Q:\\\\looks\r\n' > "$OUT/copy.ini"
    N="$OUT/Phosphor Settings"; rm -rf "$N"; mkdir -p "$N/Profiles"; mv "$OUT/copy.ini" "$N/phosphor.ini"
    printf '[profile]\r\ncrt_model=3\r\n' > "$N/Profiles/doom.exe.ini"
    ready; APPKIT_TEST_PICK=$(win "$N"); start
    ui press=12 press=433 sleep=500 dialog=1 sleep=1000 dialog=1
    check "a settings copy brings its profiles, also when it names a folder that is away" "grep -q '^profiles=Q:' '$N/phosphor.ini' && [ -f '$D/Profiles/doom.exe.ini' ] && [ -z \"\$(value paths profiles)\" ]"
    quit; unset APPKIT_TEST_PICK
    # Unzipped into the normal version's folder.
    ready; rm "$D/about this folder.txt"; echo x > "$D/games.txt"
    BEFORE=$(find "$D" -type f -exec sha256sum {} + | sort)
    run; ui dialog=2 sleep=1500; ui dialog=2 >/dev/null
    check "in the normal version's folder it stops and leaves Data alone" "! wine tasklist 2>/dev/null | grep -q Phosphor-Rust.exe && [ \"\$(find '$D' -type f -exec sha256sum {} + | sort)\" = '$BEFORE' ]"
fi

if has folders; then
    echo "== Profiles folder and settings copy"
    ready
    mkdir -p "$D/Profiles"; printf '[profile]\r\ncrt_model=3\r\n' > "$D/Profiles/halo.exe.ini"
    P=$OUT/mine; mkdir -p "$P"; echo keep > "$P/notes.ini"; echo keep > "$P/halo.exe.ini"
    export APPKIT_TEST_PICK; APPKIT_TEST_PICK=$(win "$P")
    start
    ui press=12 press=431 sleep=500
    check "profiles go into a folder of their own" "[ -f '$P/Phosphor Profiles/halo.exe.ini' ] && [ \"\$(cat '$P/halo.exe.ini' '$P/notes.ini' | sort -u)\" = keep ]"
    check "and the choice is kept" "value paths profiles | grep -q 'Phosphor Profiles'"
    # Back to its own folder, where the older ones still are: the ones in use win.
    sed -i 's/crt_model=3/crt_model=4/' "$P/Phosphor Profiles/halo.exe.ini"
    quit; APPKIT_TEST_PICK=$(win "$D/Profiles"); start; ui press=12 press=431 sleep=500
    check "back in its own folder the profiles in use are kept, and the older ones beside them" "grep -q crt_model=4 '$D/Profiles/halo.exe.ini' && grep -q crt_model=3 '$D/Profiles/halo.exe (previous).ini' && [ -z \"\$(value paths profiles)\" ]"
    quit; APPKIT_TEST_PICK=$(win "$P"); start; ui press=12 press=431 sleep=500
    ui press=432 sleep=300; shot copy-question
    ui dialog=101 sleep=800
    C="$P/Phosphor-Rust Settings"
    check "a settings copy is made" "[ -f \"\$C/phosphor.ini\" ]"
    check "with the profiles from their own folder, and nothing else from there" "[ \"\$(ls \"\$C/Profiles\")\" = \"\$(printf 'halo.exe (previous).ini\nhalo.exe.ini')\" ]"
    ui press=11 press=52 sleep=800
    check "and follows changes" "cmp -s \"\$C/phosphor.ini\" '$INI'"
    quit
    # A new download finds the copy when its folder is picked.
    fresh; APPKIT_TEST_PICK=$(win "$C"); run
    ui dialog=100 wait sleep=500; ui nodialog || ui dialog=2
    check "a new copy of the app restores it" "[ \"\$(value default crt_model)\" = \"\$(value default crt_model \"\$C/phosphor.ini\")\" ] && [ -f '$D/Profiles/halo.exe.ini' ]"
    quit
    # From another computer: its network folder isn't asked for.
    sed -i 's/^profiles *=.*/profiles=\\\\\\\\other-pc\\\\looks\r/' "$C/phosphor.ini"; SET=$(grep -c other-pc "$C/phosphor.ini")
    fresh; run
    ui dialog=100 dialog=2 wait sleep=500; ui nodialog || ui dialog=2
    check "a profiles folder on another computer is left out" "[ $SET = 1 ] && [ -z \"\$(value paths profiles)\" ] && [ -f '$D/Profiles/halo.exe.ini' ]"
    quit; unset APPKIT_TEST_PICK
fi

if has remove; then
    echo "== Uninstall"
    BEFORE=$(registry)
    for how in cancel keep delete; do
        ready; echo mine > "$APP/holiday.jpg"; mkdir -p "$APP/Notes" "$D/Profiles"; echo mine > "$APP/Notes/a.txt"; echo '[profile]' > "$D/Profiles/x.exe.ini"
        E=$OUT/elsewhere; mkdir -p "$E"; echo '[profile]' > "$E/y.exe.ini"; printf '[paths]\r\nprofiles=%s\r\n' "$(win "$E")" >> "$INI"
        export APPKIT_TEST_PICK; APPKIT_TEST_PICK=$(win "$OUT"); rm -rf "$OUT/Phosphor-Rust Settings"
        start; ui press=12 press=54 >/dev/null; ui press=12 press=434 sleep=400; shot "uninstall-$how"
        case $how in
            cancel) ui dialog=2 sleep=500; check "Cancel removes nothing" "[ -f '$APP/Phosphor-Rust.exe' ] && [ -f '$INI' ] && ui is=9:0"; quit ;;
            keep) ui dialog=100 dialog=2 gone; sleep 4
                check "Keep: the settings are in the folder picked, the app is gone" "find '$OUT/Phosphor-Rust Settings' -name phosphor.ini | grep -q . && [ ! -e '$APP/Phosphor-Rust.exe' ]"
                check "with profiles from a folder of the person's own, which stays" "[ -f '$OUT/Phosphor-Rust Settings/Profiles/y.exe.ini' ] && [ -f '$E/y.exe.ini' ]" ;;
            delete) ui dialog=101 dialog=2 gone; sleep 4
                check "Delete: only other people's files are left" "[ \"\$(cd '$APP' && find . -type f | sort | tr '\\n' ' ')\" = './Notes/a.txt ./holiday.jpg ' ]"
                find "$APP" | sed 's/^/    /' ;;
        esac
    done
    check "nothing in the registry" "[ \"\$(registry)\" = '$BEFORE' ]"
fi
exit $fail
