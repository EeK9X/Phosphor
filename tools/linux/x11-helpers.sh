#!/usr/bin/env bash
# Puts the small X11 libraries that not every system has, with their licenses, next to Qt. build-qt.sh runs it.
# Usage, on Debian 12 with the packages in packages.txt: tools/linux/x11-helpers.sh <Qt folder>
set -euo pipefail
mkdir -p "$1/x11" "$1/licenses"
for package in libxcb-cursor0 libxcb-icccm4 libxcb-image0 libxcb-keysyms1 libxcb-render-util0 libxcb-util1 libxkbcommon-x11-0; do
    cp -L $(dpkg -L "$package" | grep -E '\.so\.[0-9]+$') "$1/x11/"
    cp "/usr/share/doc/$package/copyright" "$1/licenses/$package.txt"
done
