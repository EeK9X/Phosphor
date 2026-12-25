# The preview's own names, for the existing test scripts and stand-in games (test.sh).
s/PhosphorStatus-/PhosphorRustStatus-/g
s/PhosphorControl/PhosphorRustControl-1/g
s/PHOSPHOR_CONFIG/PHOSPHOR_RUST_CONFIG/g
s/phosphor_\(dx32\|dx\|load32\|screen\)\.\(dll\|exe\)/phosphor_rust_\1.\2/g
s/phosphor_layer\.\(dll\|json\)/phosphor_rust_layer.\1/g
s/VK_LAYER_PHOSPHOR_crt/VK_LAYER_PHOSPHOR_rust_crt/g
s/\bPhosphor\.exe/Phosphor-Rust.exe/g
s/PhosphorScreen\(Copy\|Overlay\|Notice\)/PhosphorRustScreen\1/g
