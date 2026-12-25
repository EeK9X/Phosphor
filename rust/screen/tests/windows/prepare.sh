#!/usr/bin/env bash
# Puts the screen copy and its tests for a real Windows desktop into a folder (default ../../../../build/screen-rust).
# On Windows, in that folder:
#   powershell -ExecutionPolicy Bypass -File screen_test.ps1 .      ../../../../tests/windows, with the preview's names
#   powershell -ExecutionPolicy Bypass -File browser_test.ps1 .     the same; needs video.webm (.github/workflows/ci.yml)
#   powershell -ExecutionPolicy Bypass -File alone_test.ps1 .
set -euo pipefail
cd "$(dirname "$0")/../../../.."
OUT=$(realpath -m "${1:-build/screen-rust}")
mkdir -p "$OUT"
(cd rust && cargo build -q --locked --release --target x86_64-pc-windows-gnu -p phosphor-screen)
cp rust/target/x86_64-pc-windows-gnu/release/phosphor_rust_screen.exe rust/screen/tests/windows/alone_test.ps1 "$OUT/"
cp tests/windows/video.html "$OUT/"
for f in screen_test browser_test; do
    sed -f rust/names.sed -e 's/PhosphorScreen\(Copy\|Overlay\|Notice\)/PhosphorRustScreen\1/g' "tests/windows/$f.ps1" > "$OUT/$f.ps1"
done
G="x86_64-w64-mingw32-g++-posix -O2 -municode -static -s"
$G -mwindows tests/fullscreen_app.cpp -o "$OUT/msedge.exe" -luser32 -lgdi32
$G tests/oldgame.cpp -o "$OUT/oldgame.exe" -lddraw -ldxguid -luser32
$G rust/screen/tests/drive.cpp -o "$OUT/drive.exe" -luser32
