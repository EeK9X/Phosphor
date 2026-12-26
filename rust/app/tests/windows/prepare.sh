#!/usr/bin/env bash
# Puts the preview's zip and its test for a real Windows desktop into a folder (default ../../../../build/app-rust).
# On Windows, in that folder: powershell -ExecutionPolicy Bypass -File app_test.ps1 .
set -euo pipefail
cd "$(dirname "$0")/../../../.."
OUT=$(realpath -m "${1:-build/app-rust}")
mkdir -p "$OUT/x86"
rust/build.sh all
cp build/rust/Phosphor-Rust-*-portable.zip rust/app/tests/windows/{app_test,speed}.ps1 "$OUT/"
flags="-O2 -std=c++17 -w -static -s"
x86_64-w64-mingw32-g++-posix $flags rust/app/tests/ui.cpp -o "$OUT/ui.exe" -luser32
inc="-Ibuild/gen -Ibuild/gen/inc"
mkdir -p build/app-rust-src
cp -r tests build/app-rust-src/
ln -sfn "$PWD/src" build/app-rust-src/src
sed -i -f rust/names.sed build/app-rust-src/tests/*.cpp
for arch in x86_64 i686; do
    to=$OUT; [ $arch = i686 ] && to=$OUT/x86
    $arch-w64-mingw32-g++-posix $flags $inc build/app-rust-src/tests/dx11game.cpp -o "$to/dx11game.exe" -ld3d11 -ld3d10 -ldxgi -ldxguid
done
x86_64-w64-mingw32-g++-posix $flags $inc build/app-rust-src/tests/dx12game.cpp -o "$OUT/dx12game.exe" -ld3d12 -ldxgi -ldxguid
x86_64-w64-mingw32-g++-posix $flags -municode rust/app/tests/windows/speed.cpp -o "$OUT/speed.exe" -lpsapi
