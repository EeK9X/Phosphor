# Changes

The build script copies the section for the version it builds into latest.json, so the app can show it as the release
notes when it finds an update. Keep each section short and plain: three to five one-line points, the update
dialog lists them as bullets (six at most). A version for the Experimental channel alone has the line "Experimental only"
right under its heading.

## 0.58.0
- New tabs: Games puts the running game on top with its filter switch, Shortcuts gets its own tab, and About moved to Options.
- Three profiles per game. Save them at the bottom of the CRT filter tab; unsaved changes stay after you close Phosphor.
- All 44 presets come inside Phosphor, next to the CRT models. Yours are under Custom, and new ones arrive with updates.
- "Pick over the game" is now Filter Overlay. Ctrl+F12 opens it while you play, and Ctrl+F3 switches to the next profile.
- "Not a game" is now Ignore. Ignored apps lists them all, built-in ones too, and you choose which Phosphor skips.
- The games list can sort by Last played, A to Z or Date added, and show only the games that are on or off.

## 0.57.0
- New: Ctrl+= and Ctrl+- raise and lower the resolution line by line while you play. Hold them to go faster. The game shows the number, and you can change the keys in Options.
- New: "Save report" on the Games tab. If a game isn't filtered, it saves a text file and opens its folder. Phosphor sends nothing; you send it. The tab also stops saying "Filter on" when nothing has been drawn for 5 seconds.
- Fixed: with Flatline's motion clarity on, a game could look darker and blurrier in front than in the background. Phosphor filtered the picture twice if you opened it after the game.
- Pick over the game: Keep saves the look for that game, and Keep and Undo take you back to it. Opening Phosphor closes the panel, so two windows no longer get stuck. Clicking an open list now closes it.
- Find names the width too, such as 256 × 224, when the picture's shape doesn't already give it. It no longer names a wrong number on a black screen with a few lines of text.
- Experimental: Auto, first in the Resolution list on the Picture page, follows a game that changes its number of lines. Ctrl+= and Ctrl+- turn it off.

## 0.55.1
- Fixed: a game that was still starting up when it came to the front could go without the filter until you pressed Alt+Tab. Phosphor now keeps checking while the game stays in front.

## 0.55.0
- The filter now works in 32-bit Vulkan games. Restart the game once after you turn it on, as with other Vulkan games.
- Experimental: HDR on the Picture page also works in Vulkan games, 64-bit and 32-bit, so the mask no longer darkens them on an HDR screen.
- Experimental: DirectX 9, DirectX 10 and OpenGL games get HDR through a copy of the screen. Pick "On, screen copy" under HDR. The game must run borderless, it adds some lag, and G-SYNC or FreeSync may stop.
- CRT models and downloaded presets now pick the mask size for your screen. They were made for 4K, so the mask was too coarse on 1440p ultrawides. Pick your model or preset again to get the new size. Mask size also goes up to 8 px, for 5K and taller screens.
- 480p looks sharper across a 32:9 screen, and TV cables no longer blur more on a wider picture.
- Clicked "Not a game" by accident? The button now turns into Undo. The full list moved from Options to the Games tab, under Hidden programs.

## 0.54.2
- Fixed: with some other overlays or frame counters in a game, the filter showed for one picture and then never again. The game looked the same, Ctrl+F5 and the other shortcuts did nothing, and the Games tab still said "Filter on". This happened in DirectX 9 to 12 and OpenGL games.

## 0.54.1
- Fixed: some DirectX 12 games on Windows had no filter even though the Games tab said "Filter on". They draw on two queues at once and Phosphor could pick the wrong one. Chrono Trigger's PC port does this with its CRT beam on.

## 0.54.0
- New: Ctrl+F5 opens Phosphor over your game, on that game's settings. Press it again to go back. To switch a shortcut off, click its box in Options and press Backspace.
- New: Find, next to Resolution, counts the lines a running game draws. It can't tell when the game smooths its picture.
- New: Dither blending, on the Signal page. Shadows, waterfalls and colors that old games drew as dots or thin stripes blend together, as they did over a TV cable. It's off until you turn it on.
- Resolution has 144 lines for Game Boy games, and the exact sizes dither blending needs: SNES 256 × 224, Mega Drive 320 × 224 and NES 256 × 240.
- Real composite now works in DirectX 9 games, and Shape: Auto finds black bars in DirectX 10 and 12 games.
- Video levels moved to the Tube page. A TV model now gives the game its own resolution back after you try the PC monitor model.

## 0.52.1
- Fixed: the filter didn't show in any DirectX 9 or DirectX 10 game on Windows. The game just looked the same.
- The filter also reaches games that load Vulkan but draw with DirectX or OpenGL, games in very small windows, and a second game you start while the first is still open.
- The Games tab now says when the filter isn't showing in a game, and what to do. Before, it could say "Filter on" or keep saying "Starting the filter".

## 0.52.0
- The filter now works in games that come with their own DirectX 12 file (D3D12Core.dll) and in games that try Vulkan first, then run with OpenGL or DirectX 11. Godot games can be either.
- Resolution has a Custom choice: type any height from 120 to 768 lines, and a width if you like.
- The Games tab has one row of buttons. The new one, Browse presets, opens your presets with a picture of each and turns blue when there are new ones to add.
- The daily check looks for new presets too, once you have added some from the library. Nothing is added until you click.
- Switches sit right next to their names, settings that do nothing right now are hidden, and dialogs stand out from the window behind them. In Options, "Close to tray" replaces the To tray and Quit buttons.
- Fixed: after Phosphor turned Windows HDR off, colors could look dull on screens with Windows 11's "Automatically manage color for apps" on.

## 0.51.0
- Check for updates is now on the Games tab. It turns blue and says "Update to" when a new version is out.
- Windows HDR now turns on and off by itself for video players too, when HDR is on in the video look.
- The About tab is simpler, with a button for Ko-fi.
- Shorter texts and hints. The new Guide link at the top right has the longer explanations.
- Experimental: "Old games (test)" is now called "DirectX 8 and older (experimental)".

## 0.50.0
- Sliders follow the mouse more smoothly on the default settings, most of all on a 4K screen.
- The preview picture for each CRT model is ready sooner.
- If Windows shuts down while you drag a slider, the change is saved.

## 0.49.0
- When a second game comes up while Pick over the game or a dialog is open, your picks, Undo and Reset stay with the first game. Before, they could overwrite or delete the second game's settings.
- After you reset two pages in a row, Undo brings both back. Before, only the second one came back.
- Undo stays after you reset a page, try another CRT model and go back to the first one.
- Turning the filter off with Ctrl+F10, or changing the mask with Ctrl+F11, is no longer undone by your next change in Phosphor.
- Fixed two possible crashes in DirectX 12 games: after the graphics card hung for two seconds, and on a resize or exit with HDR on.

## 0.48.0
- If a power cut empties your settings files, Phosphor brings them back from the settings copy. Before, the empty files could replace the copy.
- Choosing "Don't restore" on the first start no longer replaces an older settings copy. It stays next to the new one, as Phosphor Settings (old).
- After an update with a game still open, other games get the filter again, and clicks in the open game no longer switch presets. Restart the open game to use the new filter.
- Two games with the same file name share a look. Removing one no longer deletes it for the other.
- Phosphor checks your listed games for anti-cheat at every start and stays out of a Vulkan game that has added it.

## 0.47.0
- Phosphor now deletes and changes only its own files, also when its folder or the folder of the settings copy holds other files.
- The settings copy has its own folder, Phosphor Settings, inside the folder you pick. An existing copy moves there by itself.
- If the drive with your game profiles isn't connected, the settings copy keeps them. Two PCs can share one copy.
- Pick a folder with an older settings copy on the first start, and Phosphor offers to bring those settings back.

## 0.46.0
- Pick over the game now has its own button at the top of the CRT filter tab, blue while the game runs. It used to be in the Presets menu.

## 0.45.0
Experimental only
- Experimental: 480i, for PS2, GameCube and Dreamcast games. It draws every other line and then the lines between them, 60 times a second, as an older TV did. Pick it under Resolution on the Picture page.
- 480i shimmers and flickers on fine lines, like the real thing. When a game runs slower than about 40 fps, you get 480p until it speeds up again.

## 0.44.0
- When HDR is on for a game, Windows HDR now also goes back off if Phosphor crashes or is ended while the game runs. If Windows refuses at first, Phosphor tries again.
- New slider, Corner softness (Tube page): softens the picture toward the corners, as on an old wide-angle tube. Off by default.
- Experimental: the CRT filter for games that run in their own HDR, in DirectX 11 and 12. Set HDR on the Picture page to On. If Phosphor can't tell whether the game is in HDR, it asks you to choose.
- Experimental: HDR game white (Color page) sets how bright normal white is in that game, so the filter knows what counts as a highlight.

## 0.43.0
- Hold Ctrl+F6 in a game to see it without the filter; let go and the filter is back. Options has the shortcut.
- New shape, Stretch to 4:3 (Picture page): shows DOS, SNES and NES games as wide as on an old monitor or TV when an emulator draws them with square pixels. Works in DirectX 9 and 11, OpenGL and Vulkan.
- Browsers and Store apps: Phosphor now asks Windows 11 (24H2 and newer) for every frame of the video. Windows could hold some back.
- Experimental: a CRT filter for old games that use DirectDraw or DirectX 8 and older. Phosphor copies the screen and goes into no game. The game has to fill the screen.
- The text size slider is now a plain line with the circle, without a dot at each step. The five sizes are the same.
- A preview of Phosphor for Linux, with its own download. It hasn't been tried with real games yet.

## 0.42.0
- When you bring settings back from a copy that kept game profiles on another computer, the profiles now go in Phosphor's own folder. Phosphor tells you, and Options can point back to the other computer.
- Phosphor loads Windows components only from the Windows folder.
- The option Phosphor's own tests use for updates is no longer in the released app.

## 0.41.0
- Updates and Get new presets keep working when GitHub's hourly limit is reached. GitHub counts everyone who shares your internet address, for example on a VPN.
- If a newer version replaces the one you were offered, Phosphor now tells you to check again in 5 minutes.
- An update without a published checksum is refused.

## 0.40.0
- Three features move from Experimental to Stable. All are off until you turn them on, and what you set in the Experimental build is kept.
- Real composite (Signal page, with the Composite or RF cable): color rainbows, dot crawl and blended dithering, like the waterfalls in Sonic. Pick the game's console.
- HDR (Picture page): shows DirectX 11 and 12 SDR games in HDR, so the mask and scanlines don't darken them. Windows HDR goes on with the game and back off after it.
- Filter browsers and Store apps (Videos tab): the CRT look on full-screen video in Edge, Chrome, Firefox, Photos and Media Player. Copy-protected video such as Netflix stays unfiltered.
- There are no experimental features right now, so the Experimental channel gives you this Stable build.

## 0.39.2
- Headings and bold labels ask Windows for Segoe UI Semibold by name, so they no longer come out in full Bold.
- About: the note under Updates is no longer cut off at the third line.

## 0.39.1
- The little character in the sample pictures wears a red shirt and blue pants again.

## 0.39.0
- Phosphor looks for a newer version when it starts, at most once a day. If one exists, the About tab says so and gets a small dot; nothing is downloaded or installed until you click Check for updates.
- About > Check at startup turns it off. Off means Phosphor only checks when you click.
- It reads one small file from GitHub on your own channel (Stable or Experimental), waits about 10 seconds after start, and stays silent when you are offline.

## 0.38.0
- Preset suggestions for emulators: when Phosphor runs in RetroArch, Dolphin, DuckStation, PCSX2, MAME and about 45 other emulators, or in a retro collection on Steam, the game card names the console and suggests a preset for it. Try it uses it at once, Undo takes it back, Not now hides it. Nothing changes until you click.
- RetroArch keeps a look for each console: save a look while a Genesis game runs and it comes back whenever RetroArch runs a Genesis game, while SNES games keep theirs.
- Get new presets also brings an updated list of emulators, so new ones don't need a Phosphor update.
- Presets > Suggest presets for emulators turns the suggestions off (and back on).

## 0.37.0
- 44 presets in the preset library (Get new presets): real TVs, monitors, arcade cabinets, consoles, PCs and a few games. The Presets menu groups them in submenus: Arcade, Console, Game, Look, Monitor, PC, TV.
- Browse presets: every preset with a small picture, by group or search, and a large picture. Nothing changes until Use.
- Pick over the game: a small panel at the bottom left of the game's screen. Try presets or CRT models live with the arrow keys; Keep or Undo.
- New in-game shortcuts: Ctrl+F7 and Ctrl+F8 step to the previous and next preset, also in fullscreen games.
- The little character in the sample pictures wears a blue shirt now.

## 0.36.0
- Experimental: "Filter browsers and Store apps" is back (Videos tab, off by default). Rebuilt on Windows Graphics Capture and tested with a real video in Edge and Firefox: the filter keeps up with the video without moving the mouse, the picture holds still, a paused video costs nothing, and the filter only shows while the listed app is in front in full screen. Ctrl+F10 now works over the app (it never did). On Windows 10, and where Windows doesn't allow it to be turned off, Windows shows a thin yellow frame around the screen while the filter copies it.
- Experimental: copy-protected video (and any all-black picture) makes the filter step aside, so the video plays as it is.
- Tested on Windows with a real video in full-screen Edge and Firefox.

## 0.35.0
- New on the Screen page: Soft stripes (off by default). With the grille mask, a bright color's extra light fades out softly from its stripe instead of lighting the next stripes evenly, so bright areas keep more of the tube's pattern. After the RetroTINK 4K's new Spatial Soft mask.
- Easiest to see at mask size 4 px or 6 px, with Mask in highlights low.

## 0.34.0
- Text size now has five stops: 70%, 85%, 100% (the default, always in the middle), 125% and 150%, each marked by a dot on the track.
- A larger size saved earlier (175% or 200%) opens as 150%.

## 0.33.0
- Text size is now a slider with seven stops: 70%, 85%, 100% (the default), 125%, 150%, 175% and 200%.
- Arrow keys step the slider; the window resizes when you let go.

## 0.32.0
- Updates: with no experimental features to test, Experimental is not published, and Check for updates on the Experimental channel gives you Stable and says so.

## 0.31.2
- Larger, easier-to-read text: 14 px body text and 12 px captions at 100%, in Segoe UI Variable where installed.
- The window and dialogs grow to match; Text size still goes from 100% to 175%.

## 0.31.1
- Black bezel: the corners of the screen are pure black now, for OLED screens; only a thin reflection shows at the glass's edge.
- The bezel's reflection of the picture is smooth instead of blocky (bright text no longer shows as blocks).

## 0.31.0
- Games: Game Pass games are found; Notepad, browsers and other apps are never taken for games, and "Not a game" hides any program.
- Presets use the model's tube and bezel, set Game type (Pixel art, clean), and PC monitor gives Game type back.
- Bezel: black by default (Dark gray option), and the picture keeps its full size unless you pick "Fit bezel".
- Discard sits next to Save, and every settings page has its own Reset. "Filter after Phosphor quits" is gone.
- Videos: the picture size no longer jumps in dark scenes or with subtitles. Experimental: HDR has its own switch and turns Windows HDR on; browser filtering is paused.

## 0.30.1
- Switching from Stable to Experimental now says it installs the Experimental build of the version you have, instead of only "You have 0.30.0".

## 0.30.0
- Phosphor is open source under the GNU GPL-3.0: shared copies and changed versions must stay open source under GPL-3.0 with their source code.
- About shows the license.
