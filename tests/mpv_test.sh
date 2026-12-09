#!/usr/bin/env bash
# Export for mpv (0.17): the exported shader in a real mpv, on Vulkan (Mesa's software renderer, lavapipe, on a virtual
# screen), with mpv's video output gpu-next (and gpu: loads without errors).
# mpv must load both passes without errors, and the picture must change: scanlines (rows alternate in brightness on a
# flat color), the bezel frame around a smaller picture, and the same video unfiltered for comparison.
# Needs: mpv, ffmpeg, xvfb, imagemagick, g++. Build first: ./build.sh (for build/gen).
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-build/test/mpv}")
rm -rf "$OUT"
mkdir -p "$OUT" /run/user/0 2>/dev/null
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
export DISPLAY=:96
DEVICE=$(mpv --vulkan-device=help 2>&1 | sed -n "s/^  '\\([^']*\\)'.*/\\1/p" | head -1)
echo "Vulkan device: ${DEVICE:-none}"
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }

g++ -O1 -std=c++17 -Ibuild/gen tests/mpv_export.cpp src/common/mpv_shader.cpp src/common/look.cpp src/common/settings.cpp \
    -o "$OUT/mpv_export" || exit 1
"$OUT/mpv_export" > "$OUT/look.glsl"
"$OUT/mpv_export" 1 4 1 > "$OUT/bezel.glsl"
# A 640x360 test card, and a flat gray one for the scanline check.
ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=30 -t 20 -pix_fmt yuv420p "$OUT/card.mp4" || exit 1
ffmpeg -loglevel error -y -f lavfi -i color=c=0xb0b0b0:size=640x360:rate=30 -t 20 -pix_fmt yuv420p "$OUT/gray.mp4" || exit 1
cat > "$OUT/shot.lua" <<'LUA'
-- A picture of the screen (mpv's window, borderless at the top left) once playback is well under way, then quit.
local done = false
mp.add_periodic_timer(0.25, function()
    if done or mp.get_property_number("playback-time", 0) < 3 then return end
    done = true
    mp.command_native({name = "subprocess", playback_only = false,
                       args = {"import", "-window", "root", "-crop", "1280x720+0+0", os.getenv("SHOT")}})
    mp.command("quit")
end)
LUA

Xvfb :96 -screen 0 1920x1080x24 >/dev/null 2>&1 &
XPID=$!
sleep 3
# $1 name, $2 video, $3 shader (or empty), $4 video output (gpu-next unless given).
play() {
    SHOT="$OUT/$1.png" timeout 120 mpv --no-config --vo="${4:-gpu-next}" --gpu-api=vulkan --vulkan-device="$DEVICE" \
        --geometry=1280x720+0+0 --no-border --script="$OUT/shot.lua" ${3:+--glsl-shaders="$3"} --msg-level=all=v "$2" \
        > "$OUT/$1.log" 2>&1
}
mean() { convert "$OUT/$1.png" ${2:+-crop $2 +repage} -format '%[fx:mean]' info:; }
# Brightness change from one screen row to the next, on average, in the middle of the picture: scanlines make it large.
rowstep() {
    convert "$OUT/$1.png" -crop 200x200+540+260 +repage -colorspace gray -scale 1x200! -depth 8 txt:- |
        awk -F'[(,)]' 'NR > 1 { v = $5 + 0; if (NR > 2) { d = v - p; s += (d < 0 ? -d : d); n++ } p = v } END { print (n ? s / n : 0) }'
}

play plain "$OUT/card.mp4" ""
play look "$OUT/card.mp4" "$OUT/look.glsl"
play bezel "$OUT/card.mp4" "$OUT/bezel.glsl"
play gray-plain "$OUT/gray.mp4" ""
play gray-look "$OUT/gray.mp4" "$OUT/look.glsl"
# The older video output (vo=gpu): the shader must load there too. Its screen picture isn't checked, because with the
# software renderer it often comes out black even without a shader.
play old-gpu "$OUT/card.mp4" "$OUT/look.glsl" gpu
kill $XPID 2>/dev/null; wait $XPID 2>/dev/null

check "mpv loads the shader's two passes" \
    "grep -q 'hook pass: Phosphor CRT: signal' '$OUT/look.log' && grep -q 'hook pass: Phosphor CRT: tube' '$OUT/look.log'"
check "no shader errors" "! grep -iE 'shader.*(error|fail)|compil.*(error|fail)|failed to (compile|link)' '$OUT/look.log' '$OUT/bezel.log' '$OUT/old-gpu.log'"
check "vo=gpu plays with the shader" "grep -q 'VO: \\[gpu\\]' '$OUT/old-gpu.log'"
check "the filtered picture shows" "[ -f '$OUT/look.png' ] && awk 'BEGIN { exit !($(mean look) > 0.2) }'"
check "the filtered picture differs from mpv's own" \
    "[ \$(compare -metric AE -fuzz 8% '$OUT/plain.png' '$OUT/look.png' null: 2>&1 | cut -d' ' -f1 | cut -d. -f1) -gt 100000 ]"
echo "row-to-row change on flat gray: plain $(rowstep gray-plain), filtered $(rowstep gray-look)"
check "scanlines: rows alternate in brightness on a flat color" \
    "awk 'BEGIN { exit !($(rowstep gray-look) > 4 && $(rowstep gray-plain) < 1) }'"
check "bezel: dark frame at the window's edge, the picture inside it" \
    "awk 'BEGIN { exit !($(mean bezel 1280x40+0+0) < 0.08 && $(mean bezel 400x200+440+260) > 0.2) }'"
exit $fail
