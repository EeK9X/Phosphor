# <img src="docs/icon.png" width="48" height="48" align="absmiddle" alt=""> Phosphor

Phosphor makes PC games and emulators look like they're on a CRT, with scanlines, a phosphor mask, tube glow and even
the signal of the cable. You switch it on for each game, and the filter runs inside the game. It's for Windows, and there's
a Linux preview.

## Screenshots

Phosphor at 4K, Dark theme, with made-up games. Click a picture for full size.

<table>
<tr>
<td width="50%" valign="top"><a href="docs/screenshots/filter.png"><img src="docs/screenshots/filter.png" width="400" alt="CRT filter tab: the Sony PVM model picked for a running game, a sample picture of the filter, and the Picture page with resolution, game type, shape and scanlines"></a><br><b>CRT filter</b>: pick a real tube model, see it on a sample picture, then fine-tune picture, screen, signal, color, tube and bezel.</td>
<td width="50%" valign="top"><a href="docs/screenshots/games.png"><img src="docs/screenshots/games.png" width="400" alt="Games tab: a running game with the filter on in DirectX 11, and a list of five games, each with its CRT model and resolution"></a><br><b>Games</b>: the game in front, whether the filter runs in it, and your games, each with its own look.</td>
</tr>
<tr>
<td width="50%" valign="top"><a href="docs/screenshots/videos.png"><img src="docs/screenshots/videos.png" width="400" alt="Videos tab: the Video players switch on, the Browsers and apps switch off, with mpv and MPC-HC listed"></a><br><b>Videos</b>: the same CRT look in video players such as mpv and MPC-HC, and in full-screen browser video (Options, Videos tab).</td>
<td width="50%" valign="top"><a href="docs/screenshots/options.png"><img src="docs/screenshots/options.png" width="400" alt="Options tab: general settings, in-game shortcuts, theme and text size, and the game profiles folder"></a><br><b>Options</b>: in-game shortcuts, OLED pixel shift, theme, text size and where game profiles are kept.</td>
</tr>
<tr>
<td width="50%" valign="top"><a href="docs/screenshots/about.png"><img src="docs/screenshots/about.png" width="400" alt="About tab: version, links to the source code and license, the Ko-fi button, credits and the update channel"></a><br><b>About</b>: version, license, credits and the update channel.</td>
<td width="50%"></td>
</tr>
</table>

## What it does

- Pick a real tube (Sony PVM or BVM, Trinitron TV, home TV, arcade or PC monitor) and every setting follows. Change
  any of them to make your own look.
- Scanlines drawn on the game's own line grid (240, 480, 720 lines, or PC modes like VGA and PC-98), aperture grille,
  slot and dot masks, cable looks (RGB, component, S-Video, composite, RF), optional real composite artifacts
  (rainbows, dot crawl, blended dithering), dither blending that leaves text sharp, tube gamma, white point and phosphor
  colors, including Japanese TVs (NTSC-J, 9300 K).
- Optional HDR output for DirectX 11 and 12 SDR games and video players on an HDR screen, so the mask and scanlines don't
  darken the picture. Windows HDR turns on and off by itself.
- Optional screen curve, color fringing and bezels that reflect the picture.
- Each game keeps its own settings. You can save presets, share them as small `.phosphor` files, or get more from the
  library.
- Pick over the game: a small panel over the running game to try presets and CRT models live, then keep one or undo.
- Preset suggestions for emulators and retro collections (the console is recognized on your PC; nothing is sent anywhere), and a saved look per console inside RetroArch.
- Optional filter for video players (VLC, mpv, MPC and others), and an export of the look as an mpv shader.
- Optional filter for full-screen video in browsers and Store apps (Edge, Chrome, Firefox, Photos, Media Player). Video
  with copy protection, such as Netflix, stays unfiltered.
- Find: reads the number of lines a running game draws, and the width when needed, and sets the resolution for you.
- Hotkeys in game: Ctrl+F5 opens the settings over the game. Ctrl+F10 turns the filter on or off. Hold Ctrl+F6 to see the game without it. Ctrl+= and Ctrl+- change the resolution line by line. All of them can be changed.
- Stretch to 4:3, for emulators that draw DOS and console games with square pixels.

The [guide](docs/GUIDE.md) explains every tab.

## Requirements

- Windows 10 or 11, 64-bit.
- A graphics card with up-to-date drivers.
- 64-bit or 32-bit games using Direct3D 9, 10, 11 or 12, OpenGL or Vulkan. Older DirectX, DirectDraw and Glide games
  work through a wrapper such as DXVK or dgVoodoo2; the included README.txt explains how.
  The Experimental build can also filter DirectDraw and DirectX 8 and older games by copying the screen, without a
  wrapper.
- SDR games. Games running in their own HDR mode are left unfiltered. The Experimental build can filter them in
  DirectX 11 and 12, and has HDR output for Vulkan, DirectX 9, DirectX 10 and OpenGL games. It also has 480i for PS2-era games, with the line shimmer of an older TV, and Auto resolution for games that change their number of lines.

Phosphor refuses games with anti-cheat. Don't use it with online multiplayer games.

## Download

Get `Phosphor-<version>-portable.zip` from [Releases](https://github.com/EeK9X/Phosphor/releases/latest).
Check it against `SHA256SUMS.txt` in the same release if you want to verify the download.

## First run on Windows

Phosphor isn't code-signed yet, so Windows may warn you the first time you run it.

- **"Windows protected your PC"** (Microsoft Defender SmartScreen): click **More info**, then **Run anyway**.
- **Smart App Control** (Windows 11): when it's on, Windows blocks apps that aren't signed. There's no Run anyway button and no way to allow a single app, so Phosphor can't run on a PC with Smart App Control on.

## Linux (preview)

From version 0.43.0, [Releases](https://github.com/EeK9X/Phosphor/releases/latest) also has
`Phosphor-<version>-linux.tar.xz`. It passes its automated tests but hasn't been tried with real games yet, so please
[report](https://github.com/EeK9X/Phosphor/issues) what goes wrong.

1. Unpack it in your home folder and run `phosphor` in it. No root rights are needed, and nothing is installed.
2. Copy the line its window shows into the game's Launch options in Steam (Properties, General).
3. Start the game. It appears in the window, where you pick its look.

It works with Vulkan games and, through Proton or Wine, with Direct3D games. OpenGL games need Mesa's Zink driver. It
needs glibc 2.35 or newer (Ubuntu 22.04, SteamOS 3.5) and doesn't support the Flatpak version of Steam. The Videos
tab and HDR output are only on Windows for now. Like the Windows app, it asks GitHub for a newer version at most once
a day, and for new presets if you use the library; turn that off with **Check at startup** on the About tab.

## Install on Windows

1. Unzip the folder anywhere you can write to (for example `Documents\Phosphor`, not `Program Files`). Keep the files
   together.
2. Run `Phosphor.exe`. No admin rights are needed.
3. Start a game, then switch on "Use Phosphor". DirectX and OpenGL games get the filter straight away;
   Vulkan games after one restart.

Phosphor is portable by default: its settings stay in the `Data` folder next to `Phosphor.exe`, and nothing is
written elsewhere unless you choose the standard setup on the first start. The filter runs only while Phosphor is open
(in the tray or its window).

## Settings copy

On the first start you can choose to keep a copy of your settings outside the app folder
(`%APPDATA%\Phosphor Settings`, or a `Phosphor Settings` folder inside one you pick), so they survive deleting the app. A new copy of Phosphor
offers to restore them.

## Updates

**Check for updates** on the Games tab turns blue when a newer version is out. It shows what's new and asks before it
downloads. Your settings are kept.

Phosphor also looks for a newer version when it starts, at most once a day. That contacts GitHub, so GitHub sees your
IP address. Once you have added presets from the library, it looks for new ones too, and again when you open the presets
list. Nothing is added or installed by itself. Turn all of this off with **Check at startup** on the About tab.

The About tab also has the Experimental channel, for features that are still being tested. Right now those are the
filter for DirectX 8 and older games, for games in their own HDR, 480i and Auto resolution. All are off until you turn them on.

## Uninstall

Click **Uninstall** on the Options tab (or run `Phosphor.exe --uninstall`). Choose to keep your settings or delete
everything; Phosphor removes everything it added. Deleting a portable Phosphor folder also removes it.

## Build from source

Phosphor is cross-compiled on Linux (Ubuntu 24.04) with MinGW-w64:

1. Install the packages listed in [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md#build).
2. Run `./build.sh windows`. The portable zip is written to `dist/`.

[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) explains how Phosphor works and how the automated tests run.

## License

Copyright © 2026 EeK9X. Licensed under the GNU General Public License v3.0 (GPL-3.0). See [LICENSE.txt](LICENSE.txt).

You may use, change and share Phosphor. Any copy or changed version you share must stay under GPL-3.0, with its full
source code available and this copyright notice kept. If Phosphor helped or inspired your own work, please credit
EeK9X and link here as well.

## Credits

Developed by EeK9X. If you like Phosphor, you can [support me on Ko-fi](https://ko-fi.com/eek9x).

- [MinHook](https://github.com/TsudaKageyu/minhook) by Tsuda Kageyu, with the Hacker Disassembler Engine by Vyacheslav
  Patkov (BSD 2-Clause).
- [Qt](https://www.qt.io) 6.12.1 (LGPL-3.0), in the Linux window.

The license texts are in [docs/THIRD-PARTY-NOTICES.txt](docs/THIRD-PARTY-NOTICES.txt) and, for Qt, in the Linux download.
