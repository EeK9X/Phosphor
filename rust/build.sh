#!/usr/bin/env bash
# Builds the Rust version's Windows files into ../build/rust: the app, and the parts for games.
#   ./build.sh          everything that ships, and its zip
#   ./build.sh games    only the parts for games
#   ./build.sh app      only the app
#   ./build.sh tests    the stand-in games and tools the tests in ../tests use, with the preview's names
# Needs what ../build.sh needs, and Rust with the targets in rust-toolchain.toml.
set -euo pipefail
cd "$(dirname "$0")"
OUT=$(realpath -m ../build/rust)
WHAT=${1:-all}
mkdir -p "$OUT/x86"

# No path of the building computer in the files.
FLAGS="\"-Ctarget-feature=+crt-static\""
for p in "$(realpath ..)=phosphor" "${CARGO_HOME:-$HOME/.cargo}=packages" "$(rustc --print sysroot)=rust" "$HOME=home"; do
    FLAGS="\"--remap-path-prefix=$p\",$FLAGS"
done
build() {   # build <target> <profile> <packages...>
    local target=$1 profile=$2
    shift 2
    cargo build -q --locked --profile "$profile" --target "$target" --config "target.$target.rustflags=[$FLAGS]" "${@/#/-p}"
}

# Copies a program and makes it load the DLLs it needs from Windows' System folder only, not one that lies next to it.
program() {
    cp "$1" "$2/"
    python3 -I appkit/check-exe.py --protect "$2/$(basename "$1")"
}

# Every file: Windows' own DLLs only, no path of this computer, and thread-locals that work wherever Windows loads it.
check() {
    local f other
    for f; do
        other=$(x86_64-w64-mingw32-objdump -p "$f" | sed -n 's/.*DLL Name: //p' |
            grep -viE '^((advapi32|bcrypt|bcryptprimitives|combase|comctl32|comdlg32|d3d11|dcomp|dwmapi|dxgi|gdi32|gdiplus|imm32|kernel32|msvcrt|ntdll|ole32|oleaut32|psapi|shell32|shlwapi|user32|userenv|uxtheme|version|winhttp|ws2_32)\.dll|api-ms-win-.*)$' || true)
        [ -z "$other" ] || { echo "$f needs files that aren't part of Windows:" $other >&2; exit 1; }
        # -c instead of -q: with -q strings dies of the closed pipe and pipefail hides the find.
        [ "$(strings -a "$f" | grep -cF -e "$HOME" -e "$(realpath ..)" || true)" = 0 ] || { echo "$f names folders of this computer" >&2; exit 1; }
    done
    python3 -I appkit/check-exe.py "$@"
}

games() {
    build x86_64-pc-windows-gnu ingame phosphor-dx phosphor-layer
    build i686-pc-windows-gnu ingame phosphor-dx
    build i686-pc-windows-gnu release phosphor-load32
    build x86_64-pc-windows-gnu release phosphor-screen
    local x64=target/x86_64-pc-windows-gnu x86=target/i686-pc-windows-gnu
    cp "$x64/ingame/phosphor_rust_dx.dll" "$x64/ingame/phosphor_rust_layer.dll" "$OUT/"
    program "$x64/release/phosphor_rust_screen.exe" "$OUT"
    cp "$x86/ingame/phosphor_rust_dx.dll" "$OUT/x86/phosphor_rust_dx32.dll"
    cp "$x86/release/phosphor_rust_load32.exe" "$OUT/"
    cp layer/phosphor_rust_layer.json "$OUT/"
    check "$OUT"/phosphor_rust_*.dll "$OUT"/x86/phosphor_rust_dx32.dll "$OUT"/phosphor_rust_*.exe
}

app() {
    build x86_64-pc-windows-gnu release phosphor-app
    program target/x86_64-pc-windows-gnu/release/Phosphor-Rust.exe "$OUT"
    check "$OUT/Phosphor-Rust.exe"
}

# The zip people download: Phosphor-Rust-<version>-portable.zip, with the files at its top level.
package() {
    local version dir
    version=$(sed -n 's/^version = "\(.*\)"/\1/p' app/Cargo.toml)
    dir=$OUT/zip
    rm -rf "$dir" "$OUT"/Phosphor-Rust-*-portable.zip
    mkdir -p "$dir"
    cp "$OUT"/Phosphor-Rust.exe "$OUT"/phosphor_rust_{dx,layer}.dll "$OUT"/x86/phosphor_rust_dx32.dll "$OUT"/phosphor_rust_layer.json \
        "$OUT"/phosphor_rust_{screen,load32}.exe "$dir/"
    sed 's/$/\r/' ../LICENSE.txt > "$dir/LICENSE.txt"
    sed 's/$/\r/' app/README.txt > "$dir/README.txt"
    { cat appkit/THIRD-PARTY.txt; printf "\n\nMinHook and the Hacker Disassembler Engine\n\n"; tr -d "\357\273\277" < ../third_party/minhook/LICENSE.txt; } |
        tr -d "\r" | sed 's/$/\r/' > "$dir/THIRD-PARTY.txt"
    find "$dir" -exec touch -d "$(git log -1 --format=%cI)" {} +
    (cd "$dir" && zip -q -X -9 "$OUT/Phosphor-Rust-$version-portable.zip" *)
    echo "$OUT/Phosphor-Rust-$version-portable.zip"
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
    app) app ;;
    package) package ;;
    all) games; app; package ;;
    *) sed -n '2,7p' "$0"; exit 1 ;;
esac
