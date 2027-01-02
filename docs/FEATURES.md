# Feature map

Every feature and the tests that guard it. "Unit" is `tests/unit/run.sh` (core_tests on Linux, app_tests under
Wine); the `.sh` files are Wine tests in `tests/` (a 4K screen at 300% for the app). The last column is what only a
real Windows PC can show. Add a row with every new feature.
`docs/golden-paths.md` says what "works" means for the main ones.

| Feature | Tests | Only on a real PC |
| --- | --- | --- |
| First start, Portable/Standard, themes, uninstall | firstrun_uninstall_test | Windows 11 look of the title bar |
| Only Phosphor's own files are copied, cleaned up and deleted | Unit, other_files_test | |
| Settings brought back from a copy: a profiles folder on another computer isn't kept | Unit, firstrun_uninstall_test | |
| Windows' DLLs come from the system folder | build.sh (checks each release program), system_dll_test, tests/windows/system_dll_test.ps1 | |
| Text size, window size, fits at 4K/300% | textsize_test, text_fit_test | Other DPI and monitor mixes |
| Games tab: finds the game in front, the top row with its Filter switch, Ignore and Ignored apps (built-in groups and your own) | ignored_apps_test, Unit (game evidence, ignored apps, FollowForeground) | Game Pass and launcher games |
| Filter in Vulkan games (layer), 64 and 32-bit | vkcube_test, vulkan_test; on Windows dither_test.ps1 | Real games, anti-cheat |
| Filter in Direct3D 9, 10, 11, 12 and OpenGL, 32 and 64-bit | dx11_gl_test, dx12_test, dx9_32bit_test; on Windows games_test.ps1 (the whole app with Direct3D 9 to 12 games) and dither_test.ps1 (every API, with a software driver for OpenGL and Vulkan) | Real games and drivers |
| Linux version: launcher, filter in native, Wine and OpenGL (Zink) games, shortcuts, anti-cheat | linux_test, Unit | Steam, Proton, gamescope, real graphics cards |
| Games list: each game's switch and look, sort by Last played, A to Z or Date added, show on or off; Remove | profiles_test, games_list_test | |
| Three profiles per game, Undo changes, Save profile, unsaved changes kept, Autosave | profiles_test, Unit | |
| Quit turns the filter off; games started before the app; Ctrl+F10 and hold to compare (Ctrl+F6) | quit_test | |
| Linux settings window: the same tabs (no Videos, no Filter Overlay): games, CRT settings, presets, shortcuts, themes, text sizes, update check, uninstall | linux_window_test, Unit | GNOME, KDE and Steam Deck desktops, the file pickers |
| CRT look: models, mask, scanlines, signal, color | Unit (golden model pictures in `tests/golden/`; soft stripes: light kept, never past white, grille only), truer_crt_test, model_preview_test, sm3check, soft_stripes_test | How it looks to the eye |
| Find beside Resolution, Shortcuts tab: Open settings (Ctrl+F5), Next profile (Ctrl+F3), more and fewer lines (Ctrl+=, Ctrl+-), clearing shortcuts | find_test, in_game_test, linux_test; on Windows dither_test.ps1 (Find and more lines in every API); Unit | Real games, games in exclusive fullscreen |
| PC monitor model and Resolution list | pc_monitor_test, Unit | |
| Tube and bezel: curve, bezel color, picture size | bezel_test (measured pixels), Unit | OLED black level |
| 44 built-in presets, your own (Custom): add, import, export, copy, rename, delete | presets_test, Unit | |
| Preset groups, Browse all, Filter Overlay (Ctrl+F12), preset shortcuts | preset_picker_test (a stand-in game for the shortcuts), in_game_test, Unit (categories, built-in presets) | Real games in exclusive fullscreen; how the panel feels over a game |
| Dragging a slider | slider_drag_test, Unit | How smooth it feels on a real PC |
| Reset on each settings page, Reset to defaults | page_reset_test, Unit | |
| Video players, Videos tab, Auto shape, Stretch to 4:3 | videos_test, auto_shape_test, Unit (bar finder) | Real players and videos |
| Export look for mpv | mpv_test | |
| Update check, channels | update_test | GitHub itself |
| Real composite | composite_test (Direct3D 11 and 9), dx9_32bit_test (the Direct3D 9 shaders agree with the others); on Windows, dither_test.ps1 in every graphics API | |
| Dither blending and the consoles' exact sizes | dither_test and, on Windows, dither_test.ps1 (measured pixels in stand-in games of every graphics API), Unit | Real games in an emulator |
| HDR output, Windows HDR switching | hdr_output_test, windows_hdr_test (a stand-in for the screen), Unit | An HDR screen; Windows' own HDR switch (Wine has no display settings) |
| HDR output in Vulkan games (Experimental), 64 and 32-bit | vulkan_test, vkcube_test (Khronos' validation); on Windows dither_test.ps1 (measured colors) | An HDR screen, graphics card drivers, real games, other overlays |
| HDR through a screen copy (Experimental): DirectX 9, 10 and OpenGL | screen_hdr_test (a test card), tests/windows/screen_hdr_test.ps1 (measured colors, nothing loaded into the game), Unit | An HDR screen, the lag on a real graphics card, G-SYNC and FreeSync, real games |
| HDR games (Experimental): HDR10 and scRGB in DirectX 11 and 12 | hdr_game_test (stand-in games, patches of known brightness), tests/windows/hdr_game_test.ps1 (a game that turns HDR10 on itself), Unit | An HDR screen, real HDR games |
| Auto resolution (Experimental) | auto_lines_test (stand-in games that change their lines, every API, the Resolution list); on Windows dither_test.ps1 (every API); Unit (fades, dark and smoothed pictures, blended rows) | Real games and emulators that change resolution |
| 480i (Experimental) | interlace_test (measured fields, a stand-in game, the Resolution list), dx9_32bit_test (both shader versions agree), Unit | How it looks in motion on a real screen; Vulkan games |
| Corner softness | dx9_32bit_test (both shader versions agree), Unit | |
| DirectX 8 and older games, and DirectDraw, through the screen copy (Experimental) | old_games_test, tests/windows/old_games_test.ps1 (a stand-in game) | Real old games; games in real full screen or a low resolution |
| Browser screen copy (rebuilt in 0.36) | videos_test, screen_test, tests/windows/screen_test.ps1, tests/windows/browser_test.ps1 (Edge, Firefox) | A real GPU (hardware video overlays), Windows HDR, copy-protected video, Chrome and Store apps, the yellow capture frame on Windows 11 (the runner keeps it) |

Golden pictures: `tests/golden/model-<n>.ppm` are each CRT model's sample picture. When a look change is meant, run
`PHOSPHOR_UPDATE_GOLDEN=1 tests/unit/run.sh`, look at the new pictures, and commit them with the change.
