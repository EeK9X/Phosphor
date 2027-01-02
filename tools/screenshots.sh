#!/bin/bash
# README pictures (docs/screenshots/), per the app rules' "README screenshots": the screenshot build
# (./build.sh screenshots) under Wine with Microsoft's Segoe UI Variable, at LogPixels 480 (500%) on a 6400x5200
# Xvfb screen, Dark theme, default size and text size, one tab at a time with made-up games, client area cropped
# exactly and downscaled once.
#
#   tools/screenshots.sh <dev-rules snippets/screenshots folder> [Wine prefix to start from]
#
# A given prefix is copied, so it is left as it was; without one a new prefix is made. The fonts are downloaded
# into that copy only: their license forbids sharing them, so they never go in the repo. Check every picture at 100%.
# Needs: wine, xvfb, xdotool, imagemagick, curl, unzip, python3-fonttools, fonts-dejavu-core, and the build tools.
set -euo pipefail
snippets=$(cd "${1:?usage: tools/screenshots.sh <snippets folder> [Wine prefix]}" && pwd)
base=${2:-}
cd "$(dirname "$0")/.."
ROOT=$(pwd)
OUTDIR="$ROOT/docs/screenshots"
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
WINE=${WINE:-wine}
TMP=$(mktemp -d)
XPID=
clean() { env -i PATH=/usr/bin:/bin:/usr/local/bin HOME="$HOME" DISPLAY="${DISPLAY:-}" XDG_RUNTIME_DIR="$TMP/xdg" \
          WINEPREFIX="${WINEPREFIX:-}" WINEDEBUG=-all "$@"; }   # Wine aborts with a full environment
cleanup() { clean wineserver -k 2>/dev/null || true; [ -z "$XPID" ] || kill "$XPID" 2>/dev/null || true; sleep 1; rm -rf "$TMP" || true; }
trap cleanup EXIT

./build.sh windows
./build.sh screenshots
export WINEPREFIX="$TMP/prefix" WINEDEBUG=-all
mkdir -p -m700 "$TMP/xdg"
Xvfb :78 -screen 0 6400x5200x24 >/dev/null 2>&1 & XPID=$!
export DISPLAY=:78
sleep 1
if [ -n "$base" ]; then cp -a "$base" "$WINEPREFIX"; else clean wineboot -i >/dev/null 2>&1 || true; fi
clean wineserver -w
PATH=/usr/bin:$PATH clean bash "$snippets/setup-segoe-wine.sh" "$WINEPREFIX"   # the system python3 has fontTools
clean "$WINE" reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 480 /f >/dev/null 2>&1
clean wineserver -w

mkdir -p "$OUTDIR"
for tab in games filter videos shortcuts options; do
    D="$TMP/app-$tab"   # a fresh portable folder per picture: the demo writes its made-up games into Data
    cp -r "dist/Phosphor-$VERSION-screenshots" "$D"
    (cd "$D" && clean "$WINE" "$D/Phosphor.exe" --screenshot-demo "$tab" >/dev/null 2>&1 &)
    for _ in $(seq 60); do xdotool search --onlyvisible --name '^Phosphor [0-9]' >/dev/null 2>&1 && break; sleep 1; done
    sleep 6   # let it draw
    bash "$snippets/capture-window.sh" '^Phosphor [0-9]' "$OUTDIR/$tab.png"
    clean wineserver -k || true
    sleep 2
done
echo "Pictures in docs/screenshots/. Check each at 100% before committing."
