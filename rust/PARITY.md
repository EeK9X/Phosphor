# What the Rust preview does, next to Phosphor 0.48.0 (C++)

Checked on 2026-12-26. "Same" means that both were run with the same input and gave the same result, or that a test of the C++ version passes on this one too. "Different" is on purpose. All of it ran under Wine; real games, graphics cards and HDR screens are still to be tried.

## The filter in a game

| Part | State | Notes and test |
|---|---|---|
| Direct3D 9, 10, 11, 12, OpenGL, Vulkan (64-bit) | Same | 27 pictures in Direct3D 10 to 12 equal the C++ version's: `dx_compare_test`. Direct3D 9 and OpenGL: `dx9_32bit_test`, `dx11_gl_test`. Vulkan: `layer_test` |
| 32-bit games in Direct3D and OpenGL | Same | `dx9_32bit_test`, `dx_compare_test` |
| 32-bit Vulkan games | Same: not supported | The Games tab says so |
| The look: models, mask, scanlines, signal, color, tube, bezel | Same | The shaders are the C++ version's own files. The numbers sent to them are compared with the C++ code for random settings: `oracle` |
| Soft stripes, corner softness, Stretch to 4:3, Auto picture shape | Same | `oracle`, `auto_shape_test` |
| Black bars | Different | Looked for once per window size, so a game with two windows gets both right. Also found in 16-bit and 10-bit pictures |
| 480i (experimental) | Same | `interlace_test` |
| HDR output, HDR games (experimental) | Same | `hdr_output_test`, `hdr_game_test`, `dx_compare_test` |
| Windows HDR on and off with a game, also after a crash | Same | `window_test hdr`, with a stand-in for the screen |
| Shortcuts in the game, hold to compare | Same | |
| A shortcut with the semicolon key | Different | Kept over a restart |
| Filter that can't start | Different | Tries again, with longer and longer waits |
| Quitting Phosphor gives the game its own picture back | Same | `window_test game` |
| A game that has both Phosphors in it | Different | The preview stands aside |
| `PHOSPHOR_TARGET` (only filter this exe) | Left out | It was for testing |

## The app

| Part | State | Notes and test |
|---|---|---|
| Games tab: finds the game in front, Your games, Not a game | Same | `window_test game` |
| A game that loads its graphics after its window shows | Different | Looked at again after 1, 3, 8 and 20 seconds |
| Anti-cheat | Different | Nothing is loaded into players with anti-cheat either, and the Vulkan layer looks for itself. When it comes up later in a running game, the filter goes off there |
| Folders named Common or Program Files | Different | Files of other games in them don't count as signs of anti-cheat |
| CRT filter tab: models, all six pages, sample picture, undo, reset a page, save | Same | `window_test settings` |
| Undo after coming back to the look you started with | Different | There is nothing to undo then |
| Presets: use, save, rename, delete, import, paste, share, browse | Same | `window_test presets` |
| Browse, Save, Import, Rename, Details | Different | Panels in the window instead of windows of their own |
| Pick over the game | Different | The main window becomes a strip at the bottom of the screen |
| Preset library and suggestions for a game | Same | Checksums, own presets never touched: `window_test library` |
| Videos tab: players, browsers and apps, the video look | Same | `window_test videos`, `screen_test` |
| Look for mpv | Same | The shader file equals the C++ version's: `oracle` |
| Screen copy for browsers and old games | Different | Starts again by itself when it stops, stays off next to the installed version's, and in games with anti-cheat. `screen_test`, on GitHub's Windows too (`rust.yml`) |
| Options: shortcuts, start with Windows, tray, theme, text size, profiles folder, settings copy, uninstall | Same | `window_test`. Five text sizes, 4K at 300% |
| Settings of the normal Phosphor | Added | Options, Copy from Phosphor. It only reads them |
| Updates | Different | One channel. Only the preview's own updates; it never offers or installs the normal version's. The update code is the one all of EeK's Rust apps share, with its own tests. With a game open: `window_test update` |
| First start: Portable or Standard | Different | Portable only: everything is in the Data folder |
| Stable and Experimental | Different | One build. Every experimental feature has its own switch, off by default |
| Text sizes, dark, light and Windows' theme | Same | |
| Linux version | Left out | |
| The picture mode for README screenshots | Left out | A sample Data folder does that |

## Files

| File | State | Notes |
|---|---|---|
| `phosphor.ini` | Same names and values | Comments in it survive a save. Values that are no numbers or out of range load as safe ones. Sections of single games in this file, from 0.6 and older, are ignored |
| Game profiles, presets, `games.txt`, `players.txt`, `screen_apps.txt` | Same formats | They are inside `Data` |
| `phosphor.log` | Same lines | Starts anew at 1 MB; the old one is kept as `phosphor.old.log` |
| Settings copy | Same content | In a folder of its own, `Phosphor-Rust Settings`. Empty files are brought back from it. Turned on in a folder that holds an older copy, Phosphor keeps that one as "Phosphor Settings (old)"; the preview keeps the files that differ as "name (previous)" |
| Profiles folder | Different | A folder `Phosphor Profiles` inside the one you pick. Back in Phosphor's own folder, older profiles there stay as "name (previous)" |
| Uninstall | Same | Deletes only Phosphor's own files. A profiles folder you picked stays: `window_test remove` |
| What Flatline reads about a game | Left out | Flatline reads the installed version's only |

## Names, so both can be installed

`Phosphor-Rust.exe`, `phosphor_rust_*`, its own Vulkan layer, window classes, shared memory and startup entry. While the installed Phosphor is open, the preview's filter waits and says so.
