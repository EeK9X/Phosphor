# Golden paths

What "Phosphor works" means, one line each with the test that proves it. All of them always pass. A pull request that
adds a feature or fixes a bug adds or changes its line.

## The app

- Always: a first start asks how to keep the settings and writes nothing outside the app folder unless you say so. `firstrun_uninstall_test`
- Always: no text is cut off, on any tab or settings page, at 70, 100 and 150% text size on a 4K screen at 300%. `text_fit_test`
- Boxes keep 8 pixels between them, dialog text and choices share a left edge, tooltips stay within 20 words and dialogs within 35. `text_fit_test`
- Controls start in one column right after their names, a switch has no On or Off beside it, and buttons in a row are equally wide. `text_fit_test`, `linux_window_test`
- An open dialog has a clear border and dims the window behind it. `pc_monitor_test`, `linux_window_test`, `tests/windows/dialog_frame_test.ps1`
- A setting that does nothing right now is hidden: mask, bezel, curve and tray settings show only when they apply. `soft_stripes_test`, `text_fit_test`, `linux_window_test`
- If a settings copy keeps game profiles on another computer, they come back in Phosphor's own folder and Phosphor says so. `firstrun_uninstall_test`
- If files named like Windows' DLLs sit next to Phosphor, it still starts and uses Windows' own. `system_dll_test`, `tests/windows/system_dll_test.ps1`
- After uninstall: Cancel removes nothing, "keep" leaves only the settings, "delete" leaves nothing. `firstrun_uninstall_test`
- Files that aren't Phosphor's survive a start, the settings copy and both uninstall choices, wherever Phosphor was unzipped. `other_files_test`
- The settings copy keeps its game profiles when their drive isn't connected or another PC shares it. `other_files_test`, unit tests
- Any broken or out-of-range value in `phosphor.ini` loads as a safe one. Unit tests
- If a power cut leaves the settings files empty, Phosphor takes them from the settings copy, and the copy is never replaced by an empty file. `other_files_test`, unit tests
- "Don't restore" on the first start keeps the older settings copy, under another name. `firstrun_uninstall_test`
- Ignore takes a program off the top row, and unchecking it there brings it back. Ignored apps lists the person's own and the built-in ones; each can be checked, unchecked or added, and adding an app as a game takes it off. `ignored_apps_test`, unit tests
- The games list sorts by last played, name or date added and can show only the games with the filter on or off. Each row's switch is the game's Filter switch. `profiles_test`
- Removing a game takes the selected one. Its profiles stay if another listed game has the same file name. `games_list_test`

## The filter in a game

- After starting a game: it's filtered in Direct3D 9 to 12, OpenGL and Vulkan, 32- and 64-bit. `dx9_32bit_test`, `dx11_gl_test`, `dx12_test`, `vkcube_test`, `vulkan_test`, `dither_test.ps1` (Windows CI)
- A game that brings its own Direct3D 12 files (D3D12Core.dll) is filtered too. `dx12_test`
- A Direct3D 12 game that draws on two queues at once is filtered on the one that shows its picture, and keeps running. `dx12_test`, `games_test.ps1` (Windows CI)
- A game that has Vulkan's file loaded but draws with OpenGL or Direct3D 11 is filtered. `games_list_test`
- On real Windows, Phosphor finds and filters Direct3D 9 to 12 games, 32- and 64-bit, Direct3D 9 also in full screen. `games_test.ps1` (Windows CI)
- A game that is still starting when its window comes up gets the filter without Alt+Tab: its picture not shown yet, its graphics API not loaded yet, or its DLLs changing. `games_list_test`, `games_test.ps1` (Windows CI)
- Next to an overlay or frame tool that keeps writing its own code over the function that shows the picture, the filter stays on and the overlay keeps working. Direct3D 9 to 12 and OpenGL, 32- and 64-bit. `dx11_gl_test`, `dx12_test`, `dx9_32bit_test`, `games_test.ps1` and `dither_test.ps1` (Windows CI)
- With Flatline's motion clarity window over the game, the filter is drawn once in what you see, whichever of the two was in the game first. Direct3D 9 to 12 and OpenGL, 32- and 64-bit. `flatline_window_test`, `flatline_test.ps1` (Windows CI)
- With Flatline's steady motion, Flatline gets the picture without the filter (Direct3D 11 and 12) and the filter is drawn once on its window, so the scanlines stay still. An older Flatline works as before. `flatline_window_test`, `flatline_test.ps1` (Windows CI)
- In a Vulkan game with Flatline's motion clarity, Flatline's window shows the filter, as bright as in the game alone, and the filter shortcut turns it off and on. 32- and 64-bit. `flatline_window_test`, `dither_test.ps1` (Windows CI)
- A listed game in a very small window is filtered, and so is a second listed game while the first is still open. `games_test.ps1` (Windows CI)
- A game that sets Vulkan up but draws with Direct3D is filtered after a few seconds; one that runs on DXVK is never filtered twice. `dx9_32bit_test`
- While the filter hasn't shown in a game, the game's row never says it is on: after 5 seconds it says so and points to Save report. `games_list_test`, `linux_window_test`
- A Direct3D game that lost its graphics device isn't called filtered. `games_test.ps1` (Windows CI)
- Save report writes one text file, also after the game has closed: versions, graphics card, screens, recent games, settings and the log, without folder, user or PC names. Nothing is sent. `games_list_test`, `linux_window_test`, unit tests
- The game's row says when no picture comes from a game, or when the filter can't draw in it. unit tests
- If a game asks whether the screen can do HDR10 but doesn't use it, the filter stays on. `dx12_test`
- If a game is minimized while HDR output switches on, Phosphor doesn't resize it. `hdr_output_test`
- Windows HDR goes on with a game that has HDR on, and off when the game closes, Phosphor closes or Phosphor crashes. HDR the user turned on stays on. `windows_hdr_test`
- After HDR goes off, colors stay right with "Automatically manage color for apps" on: Phosphor refreshes that setting, never leaves it off, and never touches it where it was off. `windows_hdr_test`
- The same for a listed video player with HDR on in the video look. A game that needs HDR comes first. `windows_hdr_test`
- HDR output in Vulkan games (Experimental), 64- and 32-bit: the game's colors stay the same with the filter off, the game isn't told of HDR, and switching HDR off brings the SDR picture back. A game that started without HDR says to restart it. Stable leaves Vulkan games SDR. `vulkan_test`, `vkcube_test`, `dither_test.ps1` (Windows CI)
- With "On, screen copy" (Experimental), DirectX 9, 10 and OpenGL games are filtered in HDR with the same colors, nothing is loaded into the game, and the copy ends with the game. Any other HDR choice filters inside the game. `screen_hdr_test`, `screen_hdr_test.ps1` (Windows CI)
- If a game runs in its own HDR, the filter keeps its brightness and colors; if Phosphor can't tell, it leaves the picture alone and asks. Stable leaves it unfiltered. `hdr_game_test`
- With 480i (Experimental), the lines take turns 60 times a second and the picture keeps its brightness. Slow games get all lines. `interlace_test`
- After quitting Phosphor, or if it crashes, the game goes back to its own picture. After reopening, the filter is back. `quit_test`
- After an update with a game still open, a game started later gets the filter, and Phosphor doesn't touch the open one's older filter. `games_list_test`
- A listed Vulkan game that has anti-cheat now is left off the Vulkan loader's list, and the layer does nothing in it. `games_list_test`, unit tests
- Ctrl+F10 in a game is the same as its Filter switch: saved, and either one turns the filter on again. `quit_test`, `in_game_test`
- Ctrl+F3 in a game goes to its next saved profile, and Ctrl+F12 opens the Filter Overlay over it and closes it again. `in_game_test`
- While Ctrl+F6 is held in a game, it shows without the filter; after letting go, the filter is back and still on. `quit_test`
- Ctrl+F5 in a filtered game brings Phosphor up on that game's settings, from the tray too; again goes back to the game. `in_game_test`
- Find names the lines a game draws, and its width when the picture's shape doesn't give it, in Direct3D 9 to 12, OpenGL and Vulkan, or says it can't tell. "Use" saves them for that game. `find_test`, `in_game_test`, `linux_test`, `dither_test.ps1` (Windows CI), unit tests
- Auto (Experimental) goes to a game's new lines within a second or so when they change, in Direct3D 9 to 12, OpenGL and Vulkan. It stays put in fades, dark scenes and smoothed pictures, saves nothing it finds, and Ctrl+= or Ctrl+- ends it. `auto_lines_test`, `dither_test.ps1` (Windows CI), unit tests
- Ctrl+= and Ctrl+- change the running game's lines one by one, faster while held, from 120 to 768, saved for that game. The game shows the number for two seconds, in Direct3D 9 to 12, OpenGL and Vulkan. `in_game_test`, `find_test`, `linux_test`, `dither_test.ps1` (Windows CI), unit tests
- A cleared or changed shortcut takes effect in a running game at once. `in_game_test`
- With Stretch to 4:3, a DOS-shaped picture between side bars shows 4:3 at the same height; widescreen and vertical games keep their shape. `auto_shape_test`, unit tests
- With Dither blending on and the exact resolution, checkerboards and dotted columns turn flat with the same light, also while scrolling. Letters and pictures without dithering don't change by a single pixel. Direct3D 9 to 12, OpenGL and Vulkan. `dither_test`, `dither_test.ps1` (Windows CI), unit tests
- With the bezel on, its reflection is smooth and the corners stay dark. `bezel_test`

## Linux

- After starting a Linux or Windows game through `phosphor`: it's filtered with its own profile, 32- and 64-bit. `linux_test`
- Find and Open settings work with a running game in the Linux window too. `linux_test`, `linux_window_test`
- Shortcuts work on X11 and Wayland, and only while the game has the focus. `linux_test`
- A game with known anti-cheat files starts without the filter. `linux_test`
- A settings change reaches a running Linux or Windows game, and a game that ended is seen as ended. `linux_test`
- `phosphor` without a game opens its window, and a started game shows up there by itself. `linux_window_test`
- In the window, every setting works by mouse and keyboard, is saved, and no text is cut off at any text size. `linux_window_test`
- In the window, a game's profiles can be added, saved, undone and switched, and unsaved changes are still there after closing it. `linux_window_test`
- Uninstall deletes only Phosphor's own files, wherever it was unpacked. `linux_window_test`
- Saving a game's look keeps the rest of its file; games are listed once, by the name Steam has. `core_tests`

## Looks and presets

- Resolution > Custom takes any size within its limits, saves it and refuses the rest. `pc_monitor_test`, `linux_window_test`, unit tests
- After picking PC monitor and then a TV model, or pressing Undo, Game type and Resolution are what they were before. `pc_monitor_test`
- After Reset on a settings page, only that page changes. `page_reset_test`, unit tests
- A game has up to three profiles. Nothing changes a saved one but Save, or Autosave when it's on, and Undo changes goes back to it. `profiles_test`, unit tests
- Changes that aren't saved are still there after switching profiles or restarting Phosphor. `profiles_test`, unit tests
- Profiles and settings from 0.57 and older load with the same look. Unit tests
- While a slider is dragged, running games get each step and the window shows it at once. Letting go saves it, and so does Windows shutting down. `slider_drag_test`, unit tests
- A CRT model and a built-in preset get the mask size that fits the screen's height, whatever its width. Your own presets and looks already in use keep theirs. `core_tests`
- 480 lines stay sharp across a 32:9 screen, and a cable blurs no more there than at 16:9. `core_tests`
- Using a preset applies everything in it, even if only the Black level differs from the current look. `presets_test`
- Filter Overlay on the CRT filter tab opens the panel over the game; Save keeps the look as the game's profile, Undo puts the old one back. `preset_picker_test`
- When that panel closes, the game is in front and Phosphor's window behind it, or back in the tray if it came from there. Save saves the look for the game. `lists_and_panel_test`, `in_game_test`
- Opening Phosphor while that panel is up closes the panel and keeps the pick; the two are never open together. `lists_and_panel_test`
- A press on the button of an open list closes the list. `lists_and_panel_test`
- One Undo changes brings back every page reset in a row, also after another CRT model was tried. `page_reset_test`
- When a shortcut is pressed in a game, the app reads the new filter state at once, also over a still picture. `screen_test`, `quit_test`
- A second game that comes up while the Filter Overlay or a dialog is open doesn't change what a pick, Undo or Remove is for. It is selected once the panel or dialog closes. `preset_picker_test`
- A preset used in the video look leaves Game type alone. `presets_test`
- If a pasted or imported preset is damaged, it's refused and nothing is added. `presets_test`
- All presets are there without a download, and the person's own come first, under Custom. `presets_test`, `preset_picker_test`, unit tests
- A preset suggested for a running emulator goes to that console's look at once and is kept only with Save. `suggest_test`

## Videos and browsers

- Video players and browsers are left alone until you turn them on. `videos_test`
- If the picture goes black, the screen copy steps aside, then comes back with the picture. `screen_test`

## DirectX 8 and older (Experimental)

- Off until you turn it on. Then an old DirectDraw or Direct3D 8 game you listed gets the filter with its own settings when it fills the screen, with nothing loaded into it, and the filter goes when the game ends. `old_games_test`, `tests/windows/old_games_test.ps1`
- An old game keeps the filter after it changes the resolution or was minimized. `tests/windows/old_games_test.ps1`
- An old game with anti-cheat, or one Phosphor isn't on for, is left alone. `old_games_test`

## Updates

- If the download doesn't match its checksum, or none is published, nothing is replaced and the old version keeps working. `update_test`
- After an update: the new version starts, your settings are kept and the old files are gone. `update_test`
- At GitHub's hourly limit, updates still arrive from GitHub's plain file address. `update_test`
- When the daily check finds a newer version, the button on the Games tab turns blue and names it, with a dot on the tab until you open it. `update_test`
- Picking the other channel checks it at once and asks before it installs. `update_test`
- Offline, the daily check says nothing. It never downloads or installs by itself. `update_test`

## Publishing

- Merging a new version into main puts its zip on the `builds` branch and makes the GitHub release with the same zip and its checksum. An "Experimental only" version leaves Stable alone. `publish_test`, `release_files_test`
