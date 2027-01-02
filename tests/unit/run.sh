#!/usr/bin/env bash
# Builds and runs Phosphor's backend unit tests: core_tests natively (settings, shortcuts, anti-cheat, filter
# geometry) and app_tests with MinGW under Wine (update version compare, game list). Build first: ./build.sh
# (the tests use the generated headers in build/gen).
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=build/unit
mkdir -p "$OUT"
# The four build at the same time.
jobs=()
FLAGS="-O1 -std=c++17 -Wall -Wextra -Werror -Wno-missing-field-initializers -Wno-unused-parameter -Wno-cast-function-type -Ibuild/gen -Ibuild/gen/inc"
g++ $FLAGS tests/unit/core_tests.cpp src/app/anticheat.cpp src/app/game_filter.cpp src/common/settings.cpp src/common/profiles.cpp src/common/look.cpp src/common/mpv_shader.cpp src/common/sample.cpp src/common/preset.cpp src/common/library.cpp src/common/suggest.cpp src/layer/runtime.cpp src/layer/line_finder.cpp src/layer/status.cpp src/linux/keys.cpp src/linux/game_info.cpp src/linux/link.cpp src/linux/store.cpp src/linux/editor.cpp src/common/edit.cpp src/common/report.cpp \
    -o "$OUT/core_tests" -lpthread -ldl & jobs+=($!)
x86_64-w64-mingw32-g++-posix $FLAGS -municode tests/unit/app_tests.cpp src/app/games.cpp src/app/detect.cpp src/app/anticheat.cpp \
    src/app/game_filter.cpp src/app/inject.cpp src/app/install.cpp src/app/windows_hdr.cpp src/app/dialog.cpp src/app/tip.cpp src/app/update.cpp src/common/settings.cpp src/common/profiles.cpp src/common/look.cpp src/common/preset.cpp src/common/library.cpp src/common/suggest.cpp -o "$OUT/app_tests.exe" \
    -static -static-libgcc -static-libstdc++ -lgdiplus -lgdi32 -ldwmapi -lcomdlg32 -lversion -lpsapi -lole32 -lshell32 -luuid \
    -lcomctl32 -lwinhttp -lcrypt32 -lbcrypt -ldxgi & jobs+=($!)
FIND="tests/unit/find_tests.cpp src/layer/line_finder.cpp src/layer/runtime.cpp src/layer/status.cpp src/common/settings.cpp src/common/look.cpp"
g++ $FLAGS $FIND src/common/edit.cpp src/linux/keys.cpp src/linux/game_info.cpp src/linux/link.cpp src/app/anticheat.cpp -o "$OUT/find_tests" -lpthread -ldl & jobs+=($!)
# The 32-bit one is an Experimental build, the one with Resolution: Auto.
i686-w64-mingw32-g++-posix ${FLAGS/-O1/-O2} -DPHOSPHOR_EXPERIMENTAL $FIND src/common/edit.cpp src/app/anticheat.cpp -o "$OUT/find_tests32.exe" -static -static-libgcc -static-libstdc++ -lole32 -lshell32 -luuid -lversion -lpsapi & jobs+=($!)
for job in "${jobs[@]}"; do wait "$job"; done
fail=0
echo "--- core_tests (Linux)"; "$OUT/core_tests" || fail=1
echo "--- app_tests (Wine)"; WINEDEBUG=-all wine "$OUT/app_tests.exe" | tr -d '\r'; [ "${PIPESTATUS[0]}" -eq 0 ] || fail=1
echo "--- find_tests (Linux)"; "$OUT/find_tests" || fail=1
echo "--- find_tests (32-bit, Wine)"; WINEDEBUG=-all wine "$OUT/find_tests32.exe" | tr -d '\r'; [ "${PIPESTATUS[0]}" -eq 0 ] || fail=1
exit $fail
