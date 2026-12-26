#!/usr/bin/env bash
# Runs one of ../tests/*.sh under Wine, one at a time on this computer.
#   ./test.sh dx12_test          against the Rust version (./build.sh games && ./build.sh tests first)
#   ./test.sh --old dx12_test    against the C++ version (../build.sh windows first)
set -euo pipefail
cd "$(dirname "$0")/.."
tree=$PWD/build/rust-src
[ "${1:-}" = --old ] && { tree=$PWD; shift; }
name=${1:?which test}
shift
export WINEPREFIX=${WINEPREFIX:-/tmp/phosphor-prefix}
exec 9>"/tmp/$(basename "$WINEPREFIX").lock"   # one test at a time in a prefix
flock 9
run() { env -i ONLY="${ONLY:-}" NEXT="${NEXT:-}" PATH=/usr/bin:/bin HOME="$HOME" WINEPREFIX="$WINEPREFIX" WINEDEBUG=-all XDG_RUNTIME_DIR=/tmp/xdg "$@"; }
mkdir -p /tmp/xdg && chmod 700 /tmp/xdg
[ -d "$WINEPREFIX/drive_c" ] || run xvfb-run -a wineboot -i >/dev/null 2>&1
script=$tree/tests/$name.sh
for part in layer app dx screen; do
    [ -f "$PWD/rust/$part/tests/$name.sh" ] && script=$PWD/rust/$part/tests/$name.sh
done
run bash "$script" "$@" 9>&-
