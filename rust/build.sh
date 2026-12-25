#!/usr/bin/env bash
# Builds the Rust version's Windows files into ../build/rust: the app, and the parts for games.
#   ./build.sh          everything that ships
#   ./build.sh games    only the parts for games
#   ./build.sh tests    the stand-in games and tools the tests in ../tests use, with the preview's names
# Needs what ../build.sh needs, and Rust with the targets in rust-toolchain.toml.
set -euo pipefail
cd "$(dirname "$0")"
OUT=$(realpath -m ../build/rust)
WHAT=${1:-all}
mkdir -p "$OUT/x86"

games() {
    cargo build -q --locked --profile ingame --target x86_64-pc-windows-gnu -p phosphor-dx -p phosphor-layer
    cargo build -q --locked --profile ingame --target i686-pc-windows-gnu -p phosphor-dx
    cargo build -q --locked --release --target i686-pc-windows-gnu -p phosphor-load32
    cargo build -q --locked --release --target x86_64-pc-windows-gnu -p phosphor-screen
    local x64=target/x86_64-pc-windows-gnu x86=target/i686-pc-windows-gnu
    cp "$x64/ingame/phosphor_rust_dx.dll" "$x64/ingame/phosphor_rust_layer.dll" "$x64/release/phosphor_rust_screen.exe" "$OUT/"
    cp "$x86/ingame/phosphor_rust_dx.dll" "$OUT/x86/phosphor_rust_dx32.dll"
    cp "$x86/release/phosphor_rust_load32.exe" "$OUT/"
    cp layer/phosphor_rust_layer.json "$OUT/"
    # Windows' own DLLs only: anything else would be missing on a PC.
    local f other
    for f in "$OUT"/*.dll "$OUT"/x86/*.dll "$OUT"/phosphor_*.exe; do
        other=$(x86_64-w64-mingw32-objdump -p "$f" | sed -n 's/.*DLL Name: //p' |
            grep -viE '^((advapi32|bcrypt|bcryptprimitives|combase|comdlg32|d3d11|dcomp|dwmapi|dxgi|gdi32|gdiplus|kernel32|msvcrt|ntdll|ole32|oleaut32|psapi|shell32|user32|userenv|winhttp|ws2_32)\.dll|api-ms-win-.*)$' || true)
        [ -z "$other" ] || { echo "$f needs files that aren't part of Windows:" $other >&2; exit 1; }
    done
}

# ../tests with the preview's names, in ../build/rust-src, where build/win is this build.
tests() {
    local src=../build/rust-src f o arch C inc
    rm -rf "$src"
    mkdir -p "$src/build"
    cp -r ../tests "$src/tests"
    grep -rlIE '' "$src/tests" --include='*.sh' --include='*.cpp' --include='*.h' | xargs sed -i -f names.sed
    ln -s ../../src "$src/src"
    ln -s ../../presets "$src/presets"
    ln -s "$OUT" "$src/build/win"
    inc="-O2 -std=c++17 -w -I$(realpath ../build/gen) -I$(realpath ../build/gen/inc)"
    local link="-static -static-libgcc -static-libstdc++ -s"
    for arch in x86_64 i686; do
        o=$OUT; [ $arch = i686 ] && o=$OUT/x86
        C=$arch-w64-mingw32-g++-posix
        $C $inc "$src/tests/dx11game.cpp" -o "$o/dx11game.exe" $link -ld3d11 -ld3d10 -ldxgi -ldxguid &
        $C $inc "$src/tests/glgame.cpp" -o "$o/glgame.exe" $link -lopengl32 -lgdi32 &
        $C $inc "$src/tests/dx9game.cpp" -o "$o/dx9game.exe" $link -ld3d9 &
    done
    x86_64-w64-mingw32-g++-posix $inc "$src/tests/dx12game.cpp" -o "$OUT/dx12game.exe" $link -ld3d12 -ldxgi -ldxguid &
    wait
    cp ../build/win/sm3check.exe "$OUT/"   # it only compares shaders, which both versions share
    mkdir -p "$OUT/exp/x86"                # the preview has the experimental features in its one build
    for f in phosphor_rust_dx.dll phosphor_rust_layer.dll x86/phosphor_rust_dx32.dll; do ln -sf "$OUT/$f" "$OUT/exp/$f"; done
}

case "$WHAT" in
    games) games ;;
    tests) tests ;;
    all) games ;;
    *) sed -n '2,6p' "$0"; exit 1 ;;
esac
