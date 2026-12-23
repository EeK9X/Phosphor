#!/usr/bin/env bash
# The Linux settings window: every tab at each text size, theme and window width, and what its controls do, then the
# window as it ships, started through the launcher on X11.
# Needs xvfb, xdotool, g++-12 and Qt (tools/linux/build-qt.sh). Build first: PHOSPHOR_QT=<Qt folder> ./build.sh linux
# Usage: tests/linux_window_test.sh [--network | --pictures <folder>]   (more in tests/linux_window_test.cpp)
set -euo pipefail
cd "$(dirname "$0")/.."
QT=$(realpath "${PHOSPHOR_QT:-build/qt}") OUT=$(realpath -m build/test/linux-window) OBJ=build/linux/window
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
export LANG=C.UTF-8
unset LC_ALL
rm -rf "$OUT"
mkdir -p "$OUT/Data" "$OUT/app" "$OUT/locale"
localedef -i de_DE -f UTF-8 "$OUT/locale/de_DE.UTF-8"   # a decimal comma
g++-12 -O1 -std=c++20 -fPIC -Wall -Wextra -isystem "$QT/include" $(printf -- "-isystem $QT/include/Qt%s " Core Gui Widgets Network) \
    tests/linux_window_test.cpp $(ls "$OBJ"/*.o | grep -v /main.o) -o "$OUT/test" \
    -L"$QT/lib" -Wl,-rpath,"$QT/lib" -lQt6Widgets -lQt6Network -lQt6Gui -lQt6Core
PHOSPHOR_CONFIG=$OUT/Data/phosphor.ini QT_QPA_PLATFORM=offscreen QT_PLUGIN_PATH=$QT/plugins LC_NUMERIC=de_DE.UTF-8 LOCPATH=$OUT/locale "$OUT/test" "$@"
[ $# = 0 ] || exit 0

tar -C "$OUT/app" --strip-components=1 -xzf "dist/Phosphor-$VERSION-linux.tar.gz"
env -u WAYLAND_DISPLAY -u PHOSPHOR_CONFIG xvfb-run -a -s "-screen 0 1280x720x24" bash -c '
    "$1/phosphor" & pid=$!
    for _ in $(seq 40); do xdotool search --name "^Phosphor $2$" >/dev/null 2>&1 && found=1 && break; sleep 0.25; done
    kill $pid
    [ "${found:-}" ]' _ "$OUT/app" "$VERSION" || { echo "FAIL: phosphor without a game opens the window"; exit 1; }
[ -s "$OUT/app/Data/phosphor.ini" ] || { echo "FAIL: the first start makes the settings file"; exit 1; }
echo "PASS: the window as it ships opens on X11"
