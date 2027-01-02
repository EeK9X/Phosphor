# Preset library

The presets "Get new presets..." offers (src/common/library.h). Publishing copies this folder's `.phosphor` files,
`suggest.txt` and `library.txt` to `presets/` on the `builds` branch with the next Phosphor version. After any
change: raise `version` in library.txt and update the file's SHA-256 there (`sha256sum *.phosphor`). `tools/lint.sh` checks the SHA-256 values, and a unit test checks that
every file reads cleanly, is in canonical form (as Phosphor writes it) and is listed once.

- Names start with a category so the list sorts into groups: `Arcade:`, `Console:`, `Game:`, `Look:`, `Monitor:`,
  `PC:`, `TV:`. File names start with the same word (`tv-`, `console-`...), lower case with dashes.
- Presets hold look values only. The Resolution (line count) and picture shape stay per game, so a description says
  which Resolution to pick when it matters.
- Stable features only. A preset that uses a newer key carries `min_version` (soft stripes: `min_version=0.35.0`).
- Mask sizes are in screen pixels and chosen for a 4K screen: 2 px is about 900 TV lines, 3 px about 600, 4 px about
  450, 6 px about 300. Write them for 4K: from 0.55
  Phosphor sizes a library preset's mask for the screen it is used on.
- Changing a file keeps its file name, so people who downloaded it get the new version as an update.

## Suggestions list (0.38)

`suggest.txt` says which console an emulator, a RetroArch core or a retro collection's folder runs, and which preset
to suggest for it (format: src/common/suggest.h). Phosphor.exe has a copy built in; the library lists it under `[data]`
so "Get new presets" brings a newer one. After a change: raise `version` in suggest.txt, then `version` and the SHA-256
in library.txt. Every console's preset must be a file in this folder (a unit test checks it).
