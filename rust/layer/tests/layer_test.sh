#!/usr/bin/env bash
# Runs the Vulkan stand-in game under Wine (Mesa's software Vulkan driver, with Khronos validation below the layer) with
# phosphor_rust_layer.dll, and with the C++ version's layer, and compares the pictures.
# Start it with ../../test.sh layer_test. Needs: wine, xvfb, imagemagick, mesa-vulkan-drivers, vulkan-validationlayers,
# ../../build.sh games, and ../../../build.sh windows for the comparison.
set -uo pipefail
cd "$(dirname "$0")/../../.."
OUT=$(realpath -m "${1:-build/test/rust-layer}")
export WINEDEBUG=-all DISPLAY=:91
rm -rf "$OUT"
mkdir -p "$OUT/old" "$OUT/new"
x86_64-w64-mingw32-g++-posix -O2 -std=c++17 -Wall -Ibuild/gen/inc rust/layer/tests/vkgame.cpp -o "$OUT/vkgame.exe" -static -s || exit 1
cp build/win/phosphor_layer.dll "$OUT/old/"
cp build/rust/phosphor_rust_layer.dll "$OUT/new/"

look() {  # $1 name, then lines for its [default] section
    local name=$1; shift
    { printf '[default]\n'; printf '%s\n' "$@"; printf '[app]\ntest.filter_without_app = 1\n'; } > "$OUT/$name.ini"
}
look default 'source_lines = 120' 'mask_type = 1' 'mask_strength = 0.5'
look tube 'source_lines = 240' 'mask_type = 2' 'mask_strength = 0.6' 'screen_curve = 0.6' 'bezel = 2' 'bezel_fit = 1' 'glow = 0.3' 'cable = 3' 'composite = 1'
look auto 'source_lines = 120' 'picture_shape = 3'

Xvfb :91 -screen 0 1280x720x24 >/dev/null 2>&1 &
XPID=$!
trap 'kill $XPID 2>/dev/null' EXIT
sleep 1
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }

game() {  # $1 old, new or none, $2 name, $3 look, then the game's arguments
    local which=$1 name=$2 look=$3 layer=()
    shift 3
    case $which in
        old) layer=(--layer 'old\phosphor_layer.dll' --status PhosphorStatus) ;;
        new) layer=(--layer 'new\phosphor_rust_layer.dll' --status PhosphorRustStatus) ;;
    esac
    (cd "$OUT" && VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation PHOSPHOR_CONFIG="Z:${OUT//\//\\}\\$look.ini" \
        PHOSPHOR_RUST_CONFIG="Z:${OUT//\//\\}\\$look.ini" timeout 90 wine vkgame.exe --out "$which-$name.txt" "${layer[@]}" "$@" \
        > "$which-$name.log" 2>&1)
}
run() {  # the same, to the end
    game "$@"
    echo "$1-$2: $(tr '\n' ' ' < "$OUT/$1-$2.txt") validation messages: $(messages "$1-$2")"
}
shot() {  # the same, with a screenshot once the picture stands still
    local n=$1-$2 i
    rm -f "$OUT/$n.txt.go"
    game "$@" --hold-at 40 --frames 60 &
    for i in $(seq 1 100); do grep -q '^status' "$OUT/$n.txt" 2>/dev/null && break; sleep 0.2; done
    sleep 0.5
    import -window root "$OUT/$n.png" 2>/dev/null
    touch "$OUT/$n.txt.go"
    wait $!
    echo "$n: $(tr '\n' ' ' < "$OUT/$n.txt") validation messages: $(messages "$n")"
}
# The driver doesn't offer some of the formats tested here, but takes them.
messages() { grep 'Validation Error\|Validation Warning' "$OUT/$1.log" | grep -vc 'VUID-VkSwapchainCreateInfoKHR-imageFormat-01273'; }
# The largest difference between two pictures, in levels of 255.
apart() { convert "$OUT/$1.png" "$OUT/$2.png" -compose difference -composite -format '%[fx:round(maxima*255)]' info: 2>/dev/null || echo 999; }
said() { grep -q "$1" "$OUT/phosphor.log"; }
has() { grep -q "$2" "$OUT/$1.txt"; }

shot none plain default
for f in bgra srgb rgba rgb10; do
    shot old $f default --format $f
    shot new $f default --format $f
    check "$f: the picture is the C++ layer's ($(apart old-$f new-$f) levels apart), and not the game's own ($(apart none-plain new-$f))" \
        "[ $(apart old-$f new-$f) -le 1 ] && [ $(apart none-plain new-$f) -gt 40 ] && has new-$f 'enabled 1 output 1 api 1 hdr 0 lines 120 mask 1'"
done
check "no validation messages" "[ $(messages new-bgra) -eq 0 ] && [ $(messages new-srgb) -eq 0 ] && [ $(messages new-rgba) -eq 0 ] && [ $(messages new-rgb10) -eq 0 ]"
shot old tube tube
shot new tube tube
check "tube, bezel, slot mask and composite: the C++ layer's picture ($(apart old-tube new-tube) levels apart)" "[ $(apart old-tube new-tube) -le 1 ] && has new-tube 'lines 240 mask 2'"

# Black bars: the probes find them, 8 columns and rows of every 4th frame.
rm -f "$OUT/phosphor.log"
shot old auto auto --letterbox
shot new auto auto --letterbox
check "Auto picture shape finds the bars" "[ $(grep -c 'Picture area: 1280x540 inside 1280x720 (Auto shape)' "$OUT/phosphor.log") -eq 2 ] && said 'Vulkan: Auto picture shape, looking for black bars'"
check "Auto picture shape: the C++ layer's picture ($(apart old-auto new-auto) levels apart), no validation messages" \
    "[ $(apart old-auto new-auto) -le 1 ] && [ $(messages new-auto) -eq 0 ]"

rm -f "$OUT/phosphor.log"
run new resize default --frames 160 --resize-at 60
check "a resized game stays filtered, and leaves nothing behind" \
    "has new-resize 'resized to 800x600' && has new-resize 'enabled 1 output 1' && has new-resize 'present failures 0' && has new-resize ended && \
     said 'Swapchain 1280x720 ready' && said 'Swapchain 800x600 ready' && [ $(messages new-resize) -eq 0 ]"
check "the filter's cost is known" "has new-resize 'gpu known'"
rm -f "$OUT/phosphor.log"
run new two default --swapchains 2
check "two swap chains are both filtered" "has new-two 'enabled 1 output 1' && [ $(grep -c 'Swapchain 640x720 ready' "$OUT/phosphor.log") -eq 2 ] && [ $(messages new-two) -eq 0 ]"
run new together default --swapchains 2 --together
check "one present of two swap chains passes through" "has new-together 'enabled 0 output 0' && has new-together 'present failures 0'"

rm -f "$OUT/phosphor.log"
run new hdr default --hdr
check "an HDR10 swap chain passes through" "has new-hdr 'enabled 0 output 2' && has new-hdr 'present failures 0' && said 'Swapchain not filtered (format 44, color space 1000104008, present mode 2): this version handles SDR only.'"
run new fp16 default --format fp16
check "an unusual format passes through" "has new-fp16 'enabled 0 output 2' && has new-fp16 'present failures 0' && said 'Swapchain not filtered (format 97'"
check "the validation layer is on" "grep -q 'VUID-VkSwapchainCreateInfoKHR-imageFormat-01273' '$OUT/new-fp16.log'"
run new nocopy default --no-copy
check "images that can't be copied pass through" "has new-nocopy 'enabled 0 output 2' && has new-nocopy 'present failures 0'"

# A pass that fails tries again by itself after 240 presents, and what the failed one made is freed.
rm -f "$OUT/phosphor.log"
run new setup default --fail-setup --frames 300
check "a failed set-up is tried again" "said 'Vulkan: could not set up the filter for this swapchain; frames pass through for now' && said 'Trying the filter again (attempt 2)' && has new-setup 'enabled 1 output 1' && has new-setup 'present failures 0' && [ $(messages new-setup) -eq 0 ]"
rm -f "$OUT/phosphor.log"
run new submit default --fail-submit 5 --frames 300
check "a failed submit is tried again" "said 'Vulkan: submit failed; frames pass through for now' && said 'Trying the filter again (attempt 2)' && has new-submit 'enabled 1 output 1' && has new-submit 'present failures 0' && [ $(messages new-submit) -eq 0 ]"

rm -f "$OUT/phosphor.log"
run new aside default --also 'old\phosphor_layer.dll'
check "with the installed Phosphor in the game, the preview stands aside" "said 'the installed Phosphor is in this game too' && has new-aside 'also: ok' && has new-aside 'status: none' && has new-aside 'present failures 0'"
run new noswap default --no-swapchain
check "a device without swap chains has no functions for them" "has new-noswap 'vkCreateSwapchainKHR: missing' && has new-noswap 'vkQueuePresentKHR: missing' && has new-noswap 'vkGetDeviceQueue: there'"

[ $fail -eq 0 ] || { echo "--- phosphor.log"; tail -20 "$OUT/phosphor.log" 2>/dev/null; }
exit $fail
