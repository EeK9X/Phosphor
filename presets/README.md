# Presets

The `.phosphor` files in this folder are built into Phosphor (build.sh embeds them, with `suggest.txt`). New and changed
presets reach people with the next app update. The `presets/` folder on the `builds` branch stays as it is, only for
0.57 and older, which download presets from it. A unit test checks that every file reads cleanly and is in canonical
form (as Phosphor writes it).

- Names start with a category so the list sorts into groups: `Arcade:`, `Console:`, `Game:`, `Look:`, `Monitor:`,
  `PC:`, `TV:`. File names start with the same word (`tv-`, `console-`...), lower case with dashes.
- Presets hold look values only. The Resolution (line count) and picture shape stay per game, so a description says
  which Resolution to pick when it matters.
- Stable features only.
- Mask sizes are in screen pixels and chosen for a 4K screen: 2 px is about 900 TV lines, 3 px about 600, 4 px about
  450, 6 px about 300. Write them for 4K: Phosphor sizes a built-in preset's mask for the screen it is used on.
- Keep a file's name when you change it: `suggest.txt` and people's saved choices refer to it.

## Suggestions list

`suggest.txt` says which console an emulator, a RetroArch core or a retro collection's folder runs, and which preset
to suggest for it (format: src/common/suggest.h). Every console's preset must be a file in this folder (a unit test
checks it).
