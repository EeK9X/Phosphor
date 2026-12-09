# Changes

The build script copies the section for the version it builds into latest.json, so the app can show it as the release
notes when it finds an update. Keep each section short and plain: three to five one-line points, the update
dialog lists them as bullets (six at most).

## 0.30.0
- Phosphor's license is now the GNU GPL-3.0: shared copies and changed versions must stay open source under GPL-3.0 with their source code. Versions up to 0.29 stay under the MIT License.
- About shows the new license.

## 0.29.0
- Experimental build only: with HDR output on, dim gradients (corner dimming, a curved tube's edges, glow) no longer show steps. Phosphor now adds its fine, still noise there in the 10-bit steps the display receives, as the RetroTINK-4K's latest firmware does.

## 0.28.0
- Phosphor is now open source under the MIT License. Copies and reused code keep the notice with a link to the project.
- Updates and the preset library no longer need a GitHub access token. A token saved by an older Phosphor is removed.
- About shows a link to Phosphor's page on GitHub, and the credits now name Timothy Lottes and Blur Busters.
- Phosphor's text follows your Windows text smoothing (grayscale for OLED screens), and the Games tab says when OLEDTextFix softens the CRT mask in a windowed game.

## 0.27.0
- Experimental build only: HDR output now works in DirectX 12 games too (CRT filter tab > Tube > "HDR (experimental)").
- As with DirectX 11, it starts the next time the game changes resolution or window mode, or press Alt+Enter twice.

## 0.26.0
- Experimental build only: Real composite (CRT filter tab, Signal page, Composite and RF cables). The color travels on a carrier wave and a TV decodes it, so you get rainbows, crawling dots at color edges, and dithering that blends like on a real TV.
- Pick the console the game ran on (PlayStation, Saturn, N64; NES and SNES; Mega Drive / Genesis): each moved its patterns differently. Off by default.
- The sample picture under the CRT models shows it too. Direct3D 9 games keep the plain composite look.

## 0.25.0
- Experimental build only: HDR output, the new "HDR (experimental)" switch (CRT filter tab > Tube, off by default). With Windows HDR on, a DirectX 11 game is shown in HDR, so the mask and scanlines no longer darken the picture.
- It starts the next time the game changes resolution or window mode, or press Alt+Enter twice. It never stacks with Flatline's SDR to HDR, RenoDX, Luma or Special K.
- SDR games in HDR use gamma 2.2 and Windows' SDR content brightness, as Filippo Tarpini recommends.
- Fixed: a game asking Windows whether HDR works no longer counts as a game in HDR.

## 0.24.0
- Phosphors has a new choice: Japanese TVs (NTSC-J). Their slightly different reds and greens, and picking them sets White point to the bluish 9300 K those TVs used.
- US TVs are now their own choice (they used to share it with Japanese TVs). Your saved settings look the same as before.
- Picking another Phosphors choice after Japanese TVs brings White point back to where it was, if you hadn't changed it.

## 0.23.0
- New PC monitor model (CRT filter tab): a computer monitor's fine dot mask, faint lines and cool white.
- Resolution is now a list with PC modes: VGA 320 × 200 (most DOS games), EGA 640 × 350, PC-98 640 × 400 and PC-88 640 × 200.
- Picking PC monitor for a game on a TV resolution switches it to VGA 320 × 200 and pixel art; Undo puts it back.

## 0.22.0
- New Update channel in About: Stable (the default) or Experimental. Experimental builds get new features before they are widely tested. You can go back to Stable at any time.
- Experimental build only: Filter browsers and Store apps (Videos tab, off by default). It gives Edge, Chrome, Firefox, Brave, Opera, Vivaldi, Photos and Media Player the CRT look in full screen, by copying the screen. Phosphor goes into none of these apps.
- Copy-protected videos (DRM) and Windows HDR stay unfiltered, and Phosphor says so on screen.
- Installed browsers, Photos and Media Player are suggested with an Add button. Nothing switches on by itself.

## 0.21.0
- New Presets > Get new presets: adds presets from Phosphor's own preset library, only when you choose it. You see what's new first.
- Downloaded presets show under "Downloaded" in the Presets menu. Your own presets are never changed.
- Remove a downloaded preset in Manage presets; it isn't added again unless you bring it back.
- Presets hold settings only (no programs or shaders), and every download is checked against its published checksum.

## 0.20.0
- New Presets menu on the CRT model card: save the look you made under a name and use it on any game, with Undo.
- Share presets: export a small .phosphor file or copy it as text; import a file, paste one, or drop files on the window. You see a sample picture first.
- Manage presets: use, export, copy, rename or delete. Presets are kept in the settings copy and when you uninstall and keep your settings.
- Fix: a damaged setting such as "nan" in a settings file could turn the game's picture black; such values are now ignored.

## 0.19.0
- Truer mask: in bright colors the mask now fades only in the color that would clip, so bright reds, greens and blues keep their stripes.
- Smoother dark gradients: a fine, fixed dither breaks up banding in dark areas.
- New Black level slider (Tube page): the TV's brightness knob. New Video levels choice (Signal page) for games that output limited range.
- New Vertical game switch (Screen page) for arcade games made for a monitor on its side: the scanlines run top to bottom.

## 0.18.0
- CRT filter tab: a sample picture under the model list shows what the model looks like, at its real size on your screen and enlarged 4 times.
- Point at another model to see its sample without changing anything. The tag beside its name now reads "Not selected".
- Undo after picking a model goes back to the model and values you had before.
- Picking Custom after trying a model brings back your own values.

## 0.17.0
- New Export look for mpv... button (Videos tab): saves the video look as an mpv shader, so mpv draws the CRT look itself. Phosphor can add the line that loads it to mpv.conf.
- Players that were already open when Phosphor started are now suggested on the Videos tab too.

## 0.16.0
- New option, off by default: Options > General > Videos and other apps. It adds a Videos tab for video players (VLC, mpv, MPC-HC, MPC-BE, PotPlayer, Kodi).
- Players share one video look, kept apart from your game settings. Players are never switched on by themselves: you add them.
- New Auto picture shape: finds the black bars around a video and fits the scanlines to the picture.
- Videos with copy protection (DRM) stay unfiltered.

## 0.15.0
- About tab: a link to support Phosphor's development on Ko-fi (ko-fi.com/eek9x). It opens in your browser only when you click it.

## 0.14.0
- New Tube page: Screen curve (moved from Screen), Curve shape (Round, or Flat top like Trinitron, PVM and BVM tubes) and Color fringing toward the corners.
- New Bezel page: a frame around the picture (Home TV, PVM, Slim or Rounded) that reflects it, with width, reflection, edge glow and Fill side bars.
- All of it is off until you switch it on. CRT models set it only when "Use the model's tube and bezel" (CRT model card) is on.
- Curved screens draw their squeezed edge lines without shimmer.

## 0.13.0
- The filter now runs only while Phosphor is open (in the tray or its window). Games started with Phosphor closed stay unfiltered, even after a crash or a Windows restart.
- Vulkan games already running start the filter as soon as you open Phosphor.
- New option, off by default: Options > General > Filter after Phosphor quits (Vulkan games are filtered without Phosphor, as Standard mode used to do).
- Shutting down or restarting Windows with Phosphor open no longer leaves the Vulkan filter switched on for the next start.

## 0.12.1
- All texts now use US English: the readme, the app's own text and the notes that come with it.

## 0.12.0
- New Reset window size link (Options > Appearance, beside Text size): puts the window back to its default size after you resized it.

## 0.11.0
- New Text size setting (Options > Appearance): 100%, 125%, 150% or 175%. 100% matches Flatline.
- Phosphor always opens at its text size, whatever size you dragged the window to last time.
- Large text on a small screen: the page scrolls under the tabs (wheel, scroll bar, Page Up and Page Down).
- The version number now shows in the title bar.

## 0.10.0
- Pixels are drawn as a round beam spot instead of being stretched: crisp edges, never blocky.
- Bright pixels spread a little wider than dark ones, as on a real tube. Pixel art uses a smaller spot.
- New Screen curve setting (Screen page): curved glass with rounded corners. Home TV, Arcade and Trinitron use some.
- New OLED pixel shift option (Options, on by default): the picture moves one pixel a minute so OLED screens wear evenly.

## 0.9.4
- Quitting Phosphor (tray menu Quit, or closing the window when it is set to quit) now switches the filter off in running games straight away.
- Opening Phosphor again while the game runs brings the filter back, unless you turned it off with the shortcut.
- If Phosphor closes unexpectedly, running games drop the filter within a second.
- Settings changes reach games again after Phosphor is reopened (they used to stop until the game restarted).

## 0.9.3
- About shows "License: All rights reserved · © 2026 EeK9X" and "Developed by EeK9X".
- US spelling throughout (Color, License).

## 0.9.2
- Vulkan and OpenGL games on NVIDIA cards are no longer named DirectX 12.
- NVIDIA's driver shows them through a DirectX swap chain; Phosphor now checks which graphics driver is in use.
- A Vulkan game that started before you added it now says to restart it, as other Vulkan games do.

## 0.9.1
- Pop-up windows now match the app theme, dark by default.
- Shorter messages, laid out as a heading, a line or two and a list.
- Choices are large buttons with a one-line explanation.

## 0.9.0
- New layout: Games, CRT filter, Options and About tabs. The CRT filter tab gives the settings the whole window.
- CRT models are a list with a description of each tube. Cable and Phosphors open a list with a hint per choice.
- Options and About are grouped in cards, and every switch sits next to its name. Click a name to flip its switch.
- Tooltips wrap cleanly and stay clear of the control you point at.
- First start: choose no settings copy, AppData\Roaming\Phosphor Settings, or a folder of your own.
- Clearer names: Game type, Integer scaling, Mask in highlights, Edge ringing, CRT gamma.

## 0.8.1
- Theme setting on the Options tab: Dark (default), Light or Match Windows.
- New About tab: version, credits and "Check for updates". Updates install only when you press "Install update".
- The update check needs a read-only GitHub token while the repository is private; Phosphor stores it encrypted.
- A new settings copy goes in AppData\Roaming\Phosphor Settings. A copy you already have stays where it is.
- The zip is now named Phosphor-<version>-portable.zip.

## 0.8.0
- Two-pass CRT filter: the game is read on its console's own pixel and line grid, shaped like the chosen cable and
  shown with the tube's colors.
- CRT models: Sony PVM (default), Sony BVM, Trinitron TV, Home TV, Arcade.
- Grille, slot and dot masks in 2 to 6 px; glow; 4:3 and 16:9 picture shapes; even lines.
