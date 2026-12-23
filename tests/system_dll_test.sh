#!/usr/bin/env bash
# Phosphor's programs take Windows' DLLs from the system folder, also when files with the same names sit next to them.
# Needs: wine, xvfb. Build first: ./build.sh windows
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/system-dll}")
VERSION=$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)
rm -rf "$OUT"
mkdir -p "$OUT/app/Data"
cp dist/Phosphor-$VERSION/* "$OUT/app/"
cp build/win/dx11game.exe "$OUT/app/control.exe"   # linked to dxgi.dll and d3d11.dll the usual way
echo '[app]' > "$OUT/app/Data/phosphor.ini"
names="dwmapi version dxgi winhttp bcrypt d3d11"
for n in $names; do echo "not a DLL" > "$OUT/app/$n.dll"; done
export WINEDEBUG=-all,+loaddll,err+module PHOSPHOR_TEST_NO_AUTO_CHECK=1 DISPLAY=:93
# Wine prefers its own DLLs to files in the program's folder; look for files first, as Windows does.
export WINEDLLOVERRIDES="mscoree,mshtml=;${names// /,}=n,b"
Xvfb :93 -screen 0 1024x768x24 >/dev/null 2>&1 &
XPID=$!
sleep 1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
runs() {   # still running after 10 s, with Windows' own dwmapi.dll
    (cd "$OUT/app" && timeout -k 2 10 wine "$1" > "$OUT/$1.log" 2>&1)
    local code=$?
    { [ $code = 124 ] || [ $code = 137 ]; } && ! grep -q 'err:module' "$OUT/$1.log" &&
        grep -qi 'Loaded L"C:\\\\windows\\\\system32\\\\dwmapi.dll"' "$OUT/$1.log"
}
check "a program linked the usual way doesn't start (the test works)" "! runs control.exe && grep -q 'err:module:import_dll' '$OUT/control.exe.log'"
check "Phosphor.exe starts and uses Windows' own DLLs" "runs Phosphor.exe"
wineserver -k 2>/dev/null
(cd "$OUT/app" && timeout -k 2 10 wine phosphor_screen.exe > "$OUT/screen.log" 2>&1)
check "phosphor_screen.exe starts with those files next to it" "! grep -q 'err:module' '$OUT/screen.log' && grep -q 'Screen copy filter' '$OUT/app/Data/phosphor.log'"
kill $XPID 2>/dev/null
exit $fail
