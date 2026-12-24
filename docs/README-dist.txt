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
Switch on "Use Phosphor in this game".
- Vulkan games: restart the game once. From then on the game loads the filter by itself, however you
  start it (Steam, a shortcut, a frontend), while Phosphor is open.
- Quitting Phosphor switches the filter off in games that are running, straight away. Open Phosphor
  again and it comes back. (Closing the window while it is set to keep running in the tray is not
  quitting: use Quit Phosphor in the tray icon's menu.)
- DirectX 9, 10, 11, 12 and OpenGL games (64-bit and 32-bit): the filter starts straight away, no restart. Keep Phosphor open
  while you play (minimized is fine). If you open Phosphor after the game, it starts the filter as soon as
  it sees the game.
You can also add a game that isn't running with "Add a game...".

THE FOUR TABS
- Games: the running game, your games and Add a game. Double-click a game (or press "Edit CRT settings")
  to change its look.
- CRT filter: every look setting for one game, or for the default settings. Pick which one under
  "Settings for" at the top.
- Options: closing to the tray, Start with Windows, shortcuts, theme, profiles folder, Uninstall.
- About: version, license, credits, updates.
- Videos (only when "Videos and other apps" is on in Options): video players that get the filter.

CHANGE THE LOOK
On the CRT filter tab, pick the game under "Settings for" (the running game is picked for you). Changes
show in the running game straight away. Hover over a setting's name to see what it does.
- A game starts on "Default settings". Changes show in the game at once but are not saved until you
  press "Save for this game". That creates the game's profile; after that, changes save by themselves.
- Discard (next to "Save for this game") undoes the changes you haven't saved.
- "Reset <page>" (bottom right of each settings page) puts only that page's settings back to the defaults.
- "Reset to defaults" drops a game's profile, so it uses the default settings again.
- "Default settings" (top of the list) is the starting point for every game without a profile. Its
  changes save by themselves; "Reset to factory settings" puts it back to how Phosphor came.
Drag the window's edge or the dots in its bottom-right corner to make it smaller or larger.

PRESETS: SAVE, SHARE AND IMPORT
"Presets" at the top right of the CRT model card keeps looks you like and shares them with others.
- Save these settings as a preset: gives the CRT settings shown now a name (and, if you like, a description
  and your name as author). Line count, picture shape and on/off stay with each game, so a preset works on
  any game.
- Click a saved preset in the menu to use it on the game picked under "Settings for". Its name then shows
  in place of "Custom", and "Undo" goes back. A preset's screen curve and bezel are used only while "Use the
  model's tube and bezel" is on.
- Import preset from file, Paste preset from clipboard, or drop .phosphor files on Phosphor's window: you
  see the preset's name, author and a sample picture first, then choose "Add and use" or "Add only".
- Downloaded presets sit in one submenu per kind (Arcade, Console, Game, Look, Monitor, PC, TV), with how
  many each holds.
- Browse presets: every preset with a small picture, by group or by search, and a large picture of the one
  you select. Nothing changes until you press Use. More... exports (a .phosphor file to send), copies as
  text (to paste in a chat or forum), renames, or deletes or removes the selected preset.
- Pick over the game, the button at the top of the CRT filter tab: Phosphor steps aside and a small panel
  opens at the bottom left of the game's screen. Up and Down try presets (or CRT models) live in the game,
  Left and Right change the group. Keep keeps the look, Undo (or Esc) puts back the one you had. Works over
  windowed and borderless games; in exclusive fullscreen use the in-game shortcuts Ctrl+F7 and Ctrl+F8
  (previous and next preset) instead.
- Get new presets: adds presets from Phosphor's own preset library on GitHub, only when you choose it. You see the new
  presets first, then "Add". They show under "Downloaded" in the Presets menu and can be used, exported
  or removed; your own presets are never changed. A removed preset isn't added again unless you choose
  "Bring back". Presets hold settings only, and each download is checked against its published checksum.
A preset is a small text file that holds only numbers for Phosphor's own settings (never programs, paths or
shader code); Phosphor checks every value before using it.

CRT MODEL AND THE FOUR PAGES
The CRT model list on the left sets every look value at once from a real kind of tube: Sony PVM (sharp studio
monitor), Sony BVM (sharpest broadcast monitor), Trinitron TV, Home TV (shadow mask), Arcade, PC monitor (DOS and Japanese computers). Point at a model to
read about it and see its sample picture, without changing anything: a made-up test picture with that look at its
real size on your screen (left) and enlarged 4 times (right). Click a model to use it; "Undo" beside its name goes
back to what you had before. Change any value afterward and the model becomes "Custom"; picking Custom after trying
a model brings your own values back. The values are split over four pages:
- Picture: Resolution (the console's line count, or a PC mode: VGA 320 x 200 for most DOS games, EGA 640 x 350,
  PC-98 640 x 400, PC-88 640 x 200; picking PC monitor for a game on a TV line count switches it to VGA and pixel art), Game type (3D or pixel art), Shape (fill the screen, a 4:3
  or 16:9 picture with black bars, or Auto: Phosphor finds the black bars itself in DirectX 9 and 11, OpenGL and
  Vulkan. Stretch to 4:3 finds them too, then makes the picture 4:3, for DOS and console games that an emulator
  draws too wide or too narrow; in a game with a mouse pointer, clicks can land a little beside it), Integer scaling (every line gets the same number of screen pixels: sharper
  lines, slightly smaller picture), Scanlines. Vertical game (on its own per game): for arcade games made for a
  monitor on its side, the scanlines run top to bottom.
- Mask: the pattern of colored stripes or dots on the glass. Grille (Trinitron-style stripes), Slot (most
  TVs), Dot (shadow mask, PC monitors and many TVs). Mask size: pixels per color group; 3 px suits 4K screens,
  2 px is finer, 4 and 6 px are coarse arcade-like masks. Mask strength, Mask in highlights (keep the mask in bright
  areas instead of fading it out), Soft stripes (Grille only: a bright color's extra light fades out softly from its
  stripe instead of lighting the next stripes evenly), Glow (light spreading inside the glass).
- Signal: Cable (RGB is cleanest; component, S-Video, composite and RF get softer and blurrier color, like the
  real cables), Real composite (for Composite and RF: Off; PlayStation, Saturn, N64; NES and SNES; Mega Drive /
  Genesis), Edge ringing (light and dark edges next to sharp edges), Blur. Video levels: Full suits almost every
  game; pick Limited only if blacks look gray and whites look dull.
  Real composite sends the color on a carrier wave like a composite cable and decodes it like a TV: rainbows, crawling
  dots at color edges, and dithering that blends into see-through or new colors. Direct3D 9 games keep the plain
  composite look.
- Color: CRT gamma (2.2 neutral; higher is darker and richer), White point (6500 K neutral; lower is warmer,
  9300 K is the bluish white of Japanese TVs), Saturation, Phosphors (modern sRGB, US TVs, Japanese TVs with their 9300 K white, European TVs),
  Brightness. Black level (Tube page): the TV's brightness knob, lifts the blacks a little; CRT models don't
  change it.

IN GAME (change them on the Options tab)
    Ctrl+F10   filter on/off
    Ctrl+F11   next mask: off, aperture grille, slot mask, dot (shadow) mask
    Ctrl+F9    reload settings and restart the filter (use it if the filter ever stops showing)
    Ctrl+F6    hold it to see the game without the filter
    Ctrl+F7    previous preset, Ctrl+F8 next preset (in the Presets menu's order; Phosphor must be open)

VIDEO PLAYERS (optional, off by default)
Phosphor is made for games. To also filter videos, switch on Options > General > "Videos and other apps". A
Videos tab appears:
- Add a player... : pick the player's .exe file (VLC, mpv, MPC-HC, MPC-BE, PotPlayer, Kodi and others).
  Players installed in the usual place, or seen open, are suggested with an Add button.
- Filter video players: switches the filter on or off in every listed player at once.
- Edit video look: one look for all players, kept apart from your game settings (Trinitron TV, 480 lines and
  the Auto shape to start with). It is also under "Settings for: Video players" on the CRT filter tab.
- Phosphor goes into a listed player when its window comes up, the same way as into a game. Players never
  show as "the game" on the Games tab.
- Export look for mpv... : saves the video look as a shader file that mpv runs itself (no Phosphor needed while
  watching). Save it in mpv's shaders folder (%APPDATA%\mpv\shaders, the suggested place when mpv is set up);
  Phosphor then offers to add the line that loads it to mpv.conf, and copies that line to the clipboard either
  way. Export again after changing the video look. Use either the export or the filter for mpv, not both, or the
  look is drawn twice. On videos with non-square pixels (some DVDs) the mask looks a little softer.
- Browsers and Store apps (Edge, Chrome, Firefox, Photos, Media Player), off by default: switch on
  "Filter browsers and Store apps" on the Videos tab and Add the app. While a listed app is in front and fills
  the screen (a video in full screen, F11), Phosphor copies the screen, filters the copy and shows it on top;
  clicks go through to the app, and Ctrl+F10 turns the filter off and on. A window, the taskbar or any other app
  is left alone. Phosphor can't go into these apps, so this is the only way it can filter them. Windows may draw
  a thin yellow frame around the screen while it's being copied (always on Windows 10; Phosphor asks Windows 11
  to leave it off).
- Not filtered: videos with copy protection (DRM, for example Netflix, Disney+ or paid YouTube movies). Windows
  hides them from other programs on purpose (the copy is black), so the browser filter steps aside and the video
  plays as it is; Phosphor never tries to get around it.
Switching "Videos and other apps" off hides the tab and turns the filter off in players; your list is kept.

OPTIONS TAB
- When I close the window: keep Phosphor running in the tray (default), or quit (the filter goes off in running games).
- Start with Windows, and start minimized to the tray.
- Programs that aren't games: the list of programs you marked "Not a game" on the Games tab.
- Videos and other apps (see above).
- In-game shortcuts: click a box, then press the new keys.
- Appearance: Dark (default), Light, or Match Windows (follows Windows' app color setting).
- Profiles folder: where game profiles are kept. "Change..." lets you pick a folder of your own, for
  example one that several Phosphor versions share while you try new builds.

FILES
In the data folder: Data next to Phosphor.exe (portable), or %LOCALAPPDATA%\Phosphor (standard).
phosphor.ini               default settings, shortcuts and app options
Profiles\<game>.ini        one profile per saved game: next to Phosphor.exe (portable), or in
                           AppData\Roaming\Phosphor\Profiles (standard), or the folder you chose
Presets\<name>.phosphor    your presets: next to Phosphor.exe (portable), or in
                           AppData\Roaming\Phosphor\Presets (standard)
update.ini                 your update channel (only when Experimental is picked)
phosphor.log               the filter's GPU cost every 10 seconds, and any problems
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
- DirectX 9, 10, 11, 12 and OpenGL games, 64-bit and 32-bit. Vulkan games, 64-bit only.
- DirectX 8 and older, DirectDraw and Glide games aren't filtered directly. Put a wrapper in the game's
  folder that turns them into an API Phosphor filters:
    DXVK 2.4 or newer (DirectX 8 to 11 -> Vulkan): copy d3d8.dll and d3d9.dll from its x32 folder next
      to the game's exe (x64 folder for a 64-bit game).
    dgVoodoo2 (DirectX 1 to 8, DirectDraw, Glide -> DirectX 11): copy D3D8.dll, DDraw.dll and D3DImm.dll from
      its MS\x86 folder (or Glide*.dll from its 3Dfx\x86 folder) next to the game's exe.
    d3d8to9 (DirectX 8 -> DirectX 9): copy its d3d8.dll next to the game's exe.
  DirectDraw and Glide games need dgVoodoo2; DXVK doesn't cover them. Then add the game in Phosphor as usual.
  The Experimental build can also filter DirectDraw and DirectX 8 games without a wrapper: Options, Old games (test).
- SDR only. If a game runs in its own HDR mode, the filter stays off for it and the app says so.
  The Experimental build can filter DirectX 11 and 12 games in their own HDR: CRT filter tab, Picture page, HDR. Some
  games offer their HDR option only while Windows HDR is on; Phosphor turns it on when the game starts. If the Games tab
  asks whether the game is in HDR, choose "On, HDR game" or "On, SDR game" there. HDR game white on the Color page
  should match the game's own paper white or UI brightness setting.
- 480i (Experimental build; CRT filter tab, Picture page, Resolution): every frame draws every other line, as an older TV
  showed PS2, GameCube and Dreamcast games. It shimmers and flickers on fine lines. If that bothers you, pick 480p.
- HDR output ("HDR" on the Picture page, off by default; for video players too): shows a DirectX 11 or 12 SDR game
  in HDR so the mask and scanlines don't darken it. It turns Windows HDR on for that screen while the game runs (if
  the screen supports HDR) and back off when the game or Phosphor closes, also after a crash. It starts the next time the game changes resolution or
  window mode; press Alt+Enter twice if it doesn't. The Games tab says "HDR on." when it works. It stays off when
  Flatline's SDR to HDR, RenoDX, Luma or Special K already make the game HDR. DirectX 10, 9, OpenGL and Vulkan games
  stay SDR for now.
- Phosphor refuses games with anti-cheat. Don't use it with online games.
- Games run as administrator can't be filtered.

DXVK
- Games already running on DXVK (DirectX 8 to 11 turned into Vulkan) work too, including through Steam
  or Lutris-style setups on Windows.
- 64-bit games on DXVK get the Vulkan filter: restart the game once after switching Phosphor on.
- 32-bit games on DXVK get the DirectX filter (the Vulkan filter is 64-bit only): it starts straight away,
  and Phosphor must stay open.
- Only one filter ever runs in a game: if the Vulkan filter is there, the DirectX one stands aside.

DIRECTX AND OPENGL NOTES
- Phosphor starts its DirectX and OpenGL filter (phosphor_dx.dll, or phosphor_dx32.dll for 32-bit games)
  inside the game, the way overlays do. It only does this for games on your list, and never for games with
  anti-cheat. For 32-bit games a small helper, phosphor_load32.exe, does the starting; keep it with the rest.
- Emulators: most can use Vulkan, DirectX 9 to 12 or OpenGL. Any of them works. If an emulator has its own
  CRT shader on, switch one of them off.
- Overlays (Steam, RTSS, Flatline) usually draw on top of the filtered picture, unfiltered.
- ReShade and other mods keep working. If ReShade also draws a CRT effect, switch one of them off.

ABOUT AND UPDATES
The About tab shows the version, the license (GPL-3.0), credits and a link to Phosphor's GitHub page.
When Phosphor starts it waits a few seconds and looks once for a newer version, at most once a day (one small file from
GitHub, so GitHub sees your IP address; nothing runs between starts). It only announces a newer version on the About
tab and never installs by itself. Turn it off with "Check at startup" on the About tab. To update, press "Check for
updates" (no GitHub account needed). If there is a newer version, Phosphor shows what's new;
"Install update" downloads it, checks it, backs up your settings (Data\settings.pre-update.ini), swaps the files and
restarts. If anything goes wrong it puts the old files back and says what happened.
Restart running games afterward so they use the new filter.
Update channel (About tab): Stable, the default, or Experimental. Experimental builds get new features before they
are widely tested, and something may not work. They say "Experimental" after the version in the title bar. Pick
Experimental, then press "Check for updates" to install that build. To go back, pick Stable and press "Check for
updates": Phosphor offers the Stable build even if its version is the same or lower, and keeps your settings.
Experimental features now: old games, games in their own HDR, and 480i. All are off until you turn them on.

UNINSTALL
Click "Uninstall..." at the bottom right of Phosphor (standard: or use Windows' Apps list). Close your
games first. Choose "Uninstall and keep my settings" (they go to your settings copy, AppData\Roaming\Phosphor
Settings, or a folder you choose) or "Uninstall and delete everything". Phosphor then removes its files, its data folder and everything it added to
Windows. It deletes only its own files: anything else you put in this folder stays.
Portable without the button: close Phosphor and delete this folder. Nothing else is left.
