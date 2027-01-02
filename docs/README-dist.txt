PHOSPHOR @VERSION@
CRT scanlines and phosphor mask for Vulkan, DirectX 9, 10, 11, 12 and OpenGL games.

SETUP
1. Unzip this folder somewhere permanent, for example C:\Tools\Phosphor. Keep all the files together.
2. Open Phosphor.exe. No admin rights are needed.
3. On the first start Phosphor asks how to keep its settings:
   - Portable (recommended): everything stays in this folder, in a "Data" folder next to Phosphor.exe.
     Nothing is installed. Deleting the folder removes Phosphor completely.
   - Standard: settings go in %LOCALAPPDATA%\Phosphor and Phosphor shows in Windows' Apps list.
   Either way, the filter runs only while Phosphor is open (in the tray or its window).
   Then it asks whether to keep a copy of your settings outside this folder: no copy (everything stays
   here), AppData\Roaming\Phosphor Settings, or a folder you choose. Phosphor updates the copy whenever you
   change a setting, and a later Phosphor offers it back on its first start. Settings from Phosphor 0.5 or older come along by themselves.

TURN IT ON FOR A GAME
Start the game, then open Phosphor (or open Phosphor first; it finds the game when it starts).
On the Games tab, turn on the switch beside the game's name.
- Vulkan games: restart the game once. From then on the game loads the filter by itself, however you
  start it (Steam, a shortcut, a frontend), while Phosphor is open.
- Quitting Phosphor switches the filter off in games that are running, straight away. Open Phosphor
  again and it comes back. (Closing the window while it is set to keep running in the tray is not
  quitting: use Quit Phosphor in the tray icon's menu.)
- DirectX 9, 10, 11, 12 and OpenGL games (64-bit and 32-bit): the filter starts straight away, no restart. Keep Phosphor open
  while you play (minimized is fine). If you open Phosphor after the game, it starts the filter as soon as
  it sees the game.
You can also add a game that isn't running with "Add a game".

CHANGE THE LOOK
On the CRT filter tab, pick the game under "Settings for", then a CRT model or preset. Changes show in the
running game straight away. Press "Save profile 1" to keep them; each game has room for three profiles.
Unsaved changes are still there next time. "Filter Overlay" tries presets over the running game. Point at a
setting's name for a hint. The Guide link on the Options tab opens the full guide:
https://github.com/EeK9X/Phosphor/blob/main/docs/GUIDE.md

IN GAME (change them on the Shortcuts tab)
    Ctrl+F5    open Phosphor over the game
    Ctrl+F12   Filter Overlay; again closes it
    Ctrl+F3    next profile
    Ctrl+F10   filter on/off
    Ctrl+= and Ctrl+-   more or fewer lines, one at a time (hold to go faster; Phosphor must be open)
    Ctrl+F11   next mask: off, aperture grille, slot mask, dot (shadow) mask
    Ctrl+F9    reload settings and restart the filter (use it if the filter ever stops showing)
    Ctrl+F6    hold it to see the game without the filter
    Ctrl+F7    previous preset, Ctrl+F8 next preset (in the order of the preset list; Phosphor must be open)
Ctrl+F5, Ctrl+F12 and Ctrl+F3 also need Phosphor open, in its window or the tray.

VIDEO PLAYERS (optional, off by default)
Switch on Options > General > "Videos tab", then add your player on the Videos tab. Browsers and Store
apps are filtered in full screen only. Copy-protected videos, such as Netflix, aren't filtered.

FILES
In the data folder: Data next to Phosphor.exe (portable), or %LOCALAPPDATA%\Phosphor (standard).
phosphor.ini               default settings, shortcuts, app options and ignored apps
Profiles\<game>.ini        up to three profiles per game: next to Phosphor.exe (portable), or in
                           AppData\Roaming\Phosphor\Profiles (standard), or the folder you chose
Presets\<name>.phosphor    your presets: next to Phosphor.exe (portable), or in
                           AppData\Roaming\Phosphor\Presets (standard)
update.ini                 your update channel (only when Experimental is picked)
phosphor.log               the filter's GPU cost every 10 seconds, and any problems
Phosphor report.txt        the last report you saved (Save report on the Games tab)
games.txt                  the games Phosphor is on for
players.txt                the video players Phosphor is on for (Videos tab)
screen_apps.txt            the browsers and apps for the screen copy (Videos tab)
install.ini                portable or standard, and where the backup copy goes
vk_loader_settings.json    tells Windows' Vulkan loader which games get the filter

Outside the folder, Phosphor writes only:
- HKCU\SOFTWARE\Khronos\Vulkan\LoaderSettings: one value pointing at vk_loader_settings.json (portable:
  only while Phosphor is open; standard: kept).
- Standard only: Phosphor's entry in Windows' Apps list (HKCU\...\CurrentVersion\Uninstall\Phosphor).
- Only if you ask for it: the backup copy of phosphor.ini, games.txt, players.txt, screen_apps.txt, the profiles and presets.
- Only if you switch on Start with Windows: HKCU\...\CurrentVersion\Run\Phosphor. Switch it off before
  deleting a portable Phosphor folder (Uninstall removes it for you).

LIMITS OF THIS VERSION
- DirectX 9, 10, 11, 12, OpenGL and Vulkan games, 64-bit and 32-bit.
- DirectX 8 and older, DirectDraw and Glide games aren't filtered directly. Put a wrapper in the game's
  folder that turns them into an API Phosphor filters:
    DXVK 2.4 or newer (DirectX 8 to 11 -> Vulkan): copy d3d8.dll and d3d9.dll from its x32 folder next
      to the game's exe (x64 folder for a 64-bit game).
    dgVoodoo2 (DirectX 1 to 8, DirectDraw, Glide -> DirectX 11): copy D3D8.dll, DDraw.dll and D3DImm.dll from
      its MS\x86 folder (or Glide*.dll from its 3Dfx\x86 folder) next to the game's exe.
    d3d8to9 (DirectX 8 -> DirectX 9): copy its d3d8.dll next to the game's exe.
  DirectDraw and Glide games need dgVoodoo2; DXVK doesn't cover them. Then add the game in Phosphor as usual.
  The Experimental build can also filter DirectDraw and DirectX 8 games without a wrapper: Options, General,
  "DirectX 8 and older (experimental)".
- Games in their own HDR stay unfiltered. The Experimental build can filter them in DirectX 11 and 12.
- The "HDR" switch on the CRT filter tab (off by default) keeps the picture bright under the mask and scanlines, for DirectX 11
  and 12 games and for video players. Phosphor turns Windows HDR on for that screen when the game or player starts,
  and off again when it or Phosphor closes, also after a crash. In the Experimental build it also works in
  Vulkan games.
- Phosphor refuses games with anti-cheat. Don't use it with online games.
- Games run as administrator can't be filtered.

DXVK
- Games already running on DXVK (DirectX 8 to 11 turned into Vulkan) work too, including through Steam
  or Lutris-style setups on Windows.
- They get the Vulkan filter: restart the game once after switching Phosphor on. 32-bit games start with the
  DirectX filter straight away, and get the Vulkan one from the next start.
- Only one filter ever runs in a game: if the Vulkan filter is there, the DirectX one stands aside.

DIRECTX AND OPENGL NOTES
- Phosphor starts its DirectX and OpenGL filter (phosphor_dx.dll, or phosphor_dx32.dll for 32-bit games)
  inside the game, the way overlays do. It only does this for games on your list, and never for games with
  anti-cheat. For 32-bit games a small helper, phosphor_load32.exe, does the starting; keep it with the rest.
- Emulators: most can use Vulkan, DirectX 9 to 12 or OpenGL. Any of them works. If an emulator has its own
  CRT shader on, switch one of them off.
- Overlays (Steam, RTSS, Flatline) usually draw on top of the filtered picture, unfiltered.
- ReShade and other mods keep working. If ReShade also draws a CRT effect, switch one of them off.

UPDATES
"Check for updates" on the Games tab looks for a newer version. It shows what's new, and downloads and installs only
if you say so. The download is checked, your settings are kept, and if anything goes wrong the old files are put
back. Restart running games afterward.
New presets come with new versions.
Phosphor also looks by itself when it starts, at most once a day. That asks GitHub, so GitHub sees your IP address.
Turn this off with "Check at startup" on the Options tab.
The Options tab also has the update channel. Experimental gets new features early, and they may not work. Its features
now: DirectX 8 and older games, games in their own HDR, 480i, and HDR in Vulkan, DirectX 9, 10 and OpenGL games. All are off until you turn them on.

UNINSTALL
Click "Uninstall" at the bottom right of the Options tab (standard: or use Windows' Apps list). Close your
games first. Choose "Uninstall and keep my settings" (they go to your settings copy, AppData\Roaming\Phosphor
Settings, or a folder you choose) or "Uninstall and delete everything". Phosphor then removes its files, its data folder and everything it added to
Windows. It deletes only its own files: anything else you put in this folder stays.
Portable without the button: close Phosphor and delete this folder. Nothing else is left.
