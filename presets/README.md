# Preset library

The presets "Get new presets..." offers (src/common/library.h). Publishing copies this folder's `.phosphor` files and
`library.txt` to `presets/` on the `builds` branch. After any change: raise `version` in library.txt and update the
file's SHA-256 there (`sha256sum *.phosphor`).
