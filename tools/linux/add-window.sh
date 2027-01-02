#!/usr/bin/env bash
# Builds the settings window and puts it in the Linux folder, with the parts of Qt it needs. build.sh runs it.
# Usage: tools/linux/add-window.sh <Qt folder, from build-qt.sh> <Linux folder>
# Needs g++-12 (its C++ library is the one on Ubuntu 22.04 and newer) and patchelf.
set -euo pipefail
cd "$(dirname "$0")/../.."
QT=$1 OUT=$2/window OBJ=build/linux/window
rm -rf "$OBJ" "$OUT"
mkdir -p "$OBJ" "$OUT/lib" "$OUT/plugins" "$OUT/licenses"

# At the same time: Qt's headers make each file slow
pids=() objects=()
for f in src/linux/window/*.cpp src/linux/{editor,link,store,game_info,keys,glibc_compat}.cpp src/app/anticheat.cpp src/layer/status.cpp \
         src/common/{settings,profiles,edit,look,preset,library,report,sample}.cpp; do
    objects+=("$OBJ/$(basename "$f" .cpp).o")
    g++-12 -O2 -std=c++20 -fPIC -Wall -Wextra -Wno-missing-field-initializers -Ibuild/gen \
        -isystem "$QT/include" $(printf -- "-isystem $QT/include/Qt%s " Core Gui Widgets Network) -c "$f" -o "${objects[-1]}" & pids+=($!)
done
for p in "${pids[@]}"; do wait "$p"; done
g++-12 "${objects[@]}" -o "$OUT/phosphor-window" -L"$QT/lib" -Wl,-rpath-link,"$QT/lib" -lQt6Widgets -lQt6Network -lQt6Gui -lQt6Core

printf '[Paths]\nPrefix = .\nPlugins = plugins\n' > "$OUT/qt.conf"
python3 - src/app/phosphor.ico "$OUT/phosphor.png" <<'PY'
import struct, sys   # the 128-pixel picture in the Windows icon, already a PNG
d = open(sys.argv[1], "rb").read()
for i in range(struct.unpack_from("<H", d, 4)[0]):
    width, size, at = struct.unpack_from("<B7xII", d, 6 + 16 * i)
    if width == 128: open(sys.argv[2], "wb").write(d[at:at + size])
PY
for plugin in platforms/libqxcb.so platforms/libqwayland.so platformthemes/libqxdgdesktopportal.so \
              wayland-shell-integration/libxdg-shell.so tls/libqopensslbackend.so; do
    mkdir -p "$OUT/plugins/$(dirname "$plugin")"
    cp "$QT/plugins/$plugin" "$OUT/plugins/$plugin"
done
cp -r "$QT/plugins/wayland-decoration-client" "$OUT/plugins/"   # window frames where the desktop leaves them to the program (GNOME)

# The Qt libraries those need, and the X11 helpers that not every system has
cp -L "$QT"/x11/*.so.* "$OUT/lib/"
while read -r name; do cp -L "$QT/lib/$name" "$OUT/lib/$name"; done < <(LD_LIBRARY_PATH="$QT/lib" ldd "$OUT/phosphor-window" "$OUT"/plugins/*/*.so | awk '$1 ~ /^libQt6/ { print $1 }' | sort -u)
strip --strip-unneeded "$OUT/phosphor-window" "$OUT"/lib/* "$OUT"/plugins/*/*.so
patchelf --set-rpath '$ORIGIN/lib' "$OUT/phosphor-window"
for f in "$OUT"/lib/*; do patchelf --set-rpath '$ORIGIN' "$f"; done
for f in "$OUT"/plugins/*/*.so; do patchelf --set-rpath '$ORIGIN/../../lib' "$f"; done

cp "$QT/licenses/"* "$OUT/licenses/"
cp tools/linux/QT.txt "$OUT/licenses/README.txt"
