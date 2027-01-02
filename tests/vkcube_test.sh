#!/usr/bin/env bash
# Runs vkcube on Mesa's software Vulkan driver (lavapipe) under a virtual X display, with the Phosphor layer
# and Khronos validation underneath it, and saves screenshots with the filter on and off.
# Needs: xvfb, vulkan-tools (vkcube), mesa-vulkan-drivers, vulkan-validationlayers, imagemagick.
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-build/test}
mkdir -p "$OUT"
LAYER_DIR=$(pwd)/build/linux
ICD=$(ls /usr/share/vulkan/icd.d/lvp_icd*.json | head -1)

# Explicit copy of the manifest so the layer can be ordered above validation (validation then checks our calls).
mkdir -p "$OUT/explicit"
python3 - "$LAYER_DIR" "$OUT/explicit/phosphor_layer.json" <<'PY'
import json, sys
d = json.load(open(sys.argv[1] + "/phosphor_layer.json"))
d["layer"].pop("enable_environment", None)
d["layer"].pop("disable_environment", None)
d["layer"]["library_path"] = sys.argv[1] + "/libphosphor_layer.so"
json.dump(d, open(sys.argv[2], "w"), indent=2)
PY

cat > "$OUT/phosphor.ini" <<INI
[default]
source_lines = 120
mask = 1
mask_strength = 0.5
INI

run() {  # $1 name, extra env in $2
    rm -f "$OUT/$1.log"
    Xvfb :97 -screen 0 1280x960x24 >/dev/null 2>&1 &
    local xpid=$!
    sleep 1
    env DISPLAY=:97 VK_ICD_FILENAMES="$ICD" VK_ADD_LAYER_PATH="$OUT/explicit" \
        VK_INSTANCE_LAYERS=VK_LAYER_PHOSPHOR_crt:VK_LAYER_KHRONOS_validation \
        PHOSPHOR_CONFIG="$OUT/phosphor.ini" $2 \
        timeout 20 vkcube --width 1280 --height 960 --c 100000 >"$OUT/$1.log" 2>&1 &
    local cpid=$!
    sleep 10
    import -display :97 -window root "$OUT/$1.png" 2>/dev/null
    wait $cpid; local rc=$?; [ $rc -eq 124 ] && rc=0
    kill $xpid 2>/dev/null; wait $xpid 2>/dev/null
    echo "$1: vkcube exit $rc, validation messages: $(grep -c 'Validation' "$OUT/$1.log")"
}
run filter_on ""
run filter_off "PHOSPHOR_TEST_OFF=1"
# 0.16: the Auto picture shape reads one-pixel columns and rows of every 4th frame back to the CPU; the validation
# layer must stay silent about those copies and barriers.
printf '[default]\nsource_lines = 120\npicture_shape = 3\n' > "$OUT/auto.ini"
run auto_shape "PHOSPHOR_CONFIG=$OUT/auto.ini"
echo "--- layer log"; cat "$OUT/phosphor.log" 2>/dev/null | tail -8
if ! grep -q 'Vulkan: Auto picture shape, looking for black bars' "$OUT/phosphor.log"; then
    echo "FAIL Vulkan: the Auto picture shape took no probes"; exit 1
fi
if [ "$(grep -c 'Validation' "$OUT/auto_shape.log")" -ne 0 ]; then
    echo "FAIL Vulkan: the Auto picture shape's probes cause validation messages"; grep -m5 'Validation' "$OUT/auto_shape.log"; exit 1
fi
echo "PASS Vulkan: Auto picture shape probes without validation messages"

# HDR output in Vulkan (0.55, Experimental), with a stand-in for an HDR screen: its swapchain, the game's stand-in images and
# the passes with the filter on and off, checked by the validation layer.
[ -f "$LAYER_DIR/exp/libphosphor_layer.so" ] || { echo "FAIL Vulkan HDR: build it first (./build.sh linux && ./build.sh experimental)"; exit 1; }
sed -i "s|libphosphor_layer|exp/libphosphor_layer|" "$OUT/explicit/phosphor_layer.json"
fail=0
for on in 1 0; do
    printf '[default]\nenabled_at_start = %s\nsource_lines = 120\nmask_type = 1\nhdr_output = 1\n' $on > "$OUT/hdr.ini"
    : > "$OUT/phosphor.log"
    run hdr_$on "PHOSPHOR_CONFIG=$OUT/hdr.ini PHOSPHOR_TEST_HDR_DISPLAY=1"
    if ! grep -q 'HDR output on' "$OUT/phosphor.log"; then echo "FAIL Vulkan HDR, filter $on: didn't turn on"; fail=1; fi
    if [ "$(grep -c 'Validation' "$OUT/hdr_$on.log")" -ne 0 ]; then
        echo "FAIL Vulkan HDR, filter $on: validation messages"; grep -m5 'Validation' "$OUT/hdr_$on.log"; fail=1
    fi
done
[ $fail = 0 ] && echo "PASS Vulkan HDR: no validation messages, filter on and off"
exit $fail
