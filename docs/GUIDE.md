# Phosphor guide

One section per tab, in the window's order. Point at a setting's name in the app for a short hint.

## Games

Start a game and turn on the switch beside its name in the top row. DirectX and OpenGL games get the filter straight away; Vulkan games need one restart. The filter runs while Phosphor is open, in its window or in the tray.

If a program in that row isn't a game, check **Ignore**. Uncheck it there to bring it back.

Each game in the list has its switch and its look, such as "Sony PVM · 240p". With more than one saved profile, click 1, 2 or 3 to pick one. **Sort by** also filters the list to games that are on or off.

- **Add a game** is for a game that isn't running.
- **Remove** takes the selected game off the list and deletes its profiles. Profiles stay if another listed game has the same file name.
- **CRT settings**, or a double-click on a game, opens its look.
- **Ignored apps** lists programs Phosphor never shows or filters: your own and built-in groups. Uncheck one to let it through, or use **Add app**.
- **Check for updates** turns blue and says "Update to" when there is a new version. It shows what's new and asks before it downloads. Your settings are kept.

For some emulators and retro collections the top row suggests a preset. **Try it** puts it on the game, not saved yet, and **Not now** hides it.

### If the filter doesn't start

- **DirectX 8 and older, DirectDraw, Glide:** these need a wrapper in the game's folder. README.txt in Phosphor's folder says which files to copy.
- **Games in their own HDR** stay unfiltered. Turn the game's HDR off, or see [HDR](#hdr).
- **Games run as administrator** can't be filtered.
- **Games with anti-cheat** are always left alone. Don't use Phosphor in online games, because anti-cheat can treat a filter as cheating.
- **The filter stopped showing:** press Ctrl+F9.
- **The filter never shows:** start the game, then click **Save report** beside its name on the Games tab. After you close the game, the button is still in Options. It makes one text file, "Phosphor report.txt" in the Data folder, and opens that folder. Send the file to whoever helps you, for example in a [GitHub issue](https://github.com/EeK9X/Phosphor/issues). It has your Phosphor and Windows versions, graphics card, screens, the games you ran since opening Phosphor, their settings and the log. Names of folders, your account and your PC are left out, and Phosphor sends nothing by itself.
- **Two CRT looks at once:** the emulator's or ReShade's own CRT shader is on too. Switch one off.

## CRT filter

**Settings for** picks what you edit: one game, the default settings, or the video players when the Videos tab is on. Beside it are the game's filter switch and **Filter Overlay**. Changes show in the running game at once.

Start on the left with **CRT models** or **Presets**. A CRT model stands for a real tube; change a value it set and it becomes Manual. Below the list, **HDR** brightens the picture on an HDR screen, and **Tube and bezel** brings in the model's curve and bezel. On the right are the pages Picture, Screen, Signal, Color, Tube and Bezel, each with its own **Reset** button.

### Profiles and saving

A game uses the default settings (**Default**) or one of its own three profiles. **Add** starts a new profile from the look you see. A change stays "Not saved yet", even after you close Phosphor, until you press **Save profile** or **Undo changes**. A blue dot marks another profile with unsaved changes. With **Autosave** on (Options), changes to a saved profile and to the default settings save themselves, and **Undo changes** still goes back. Changes on Default, or to a new profile, wait for Save.

When you edit the default settings, **Reset to defaults** brings back Phosphor's original look. Games set to Default follow them.

### Filter Overlay

A small panel over the running game for trying presets and CRT models. Open it with **Filter Overlay** or Ctrl+F12. Up and Down try one in the game, Left and Right change the preset group. Enter or **Save** saves it to the profile; Esc or **Undo** brings the old look back. Ctrl+F12 again closes the panel and keeps the look, not saved yet. A game in exclusive full screen can't show it, so use Ctrl+F7 and Ctrl+F8 there. It isn't in the Linux window.

### Presets

The presets come with Phosphor, sorted into groups, and new ones arrive with app updates. Your own are under **Custom**. **Browse all** shows each with a sample picture, and you can search it. **Use** puts one on the game.

There, **Add current look** saves your own. **Export file** and **Copy as text** share a preset; **Import file**, **Paste text** or a dropped `.phosphor` file bring one in. A preset holds settings only, and Phosphor checks every value.

### Picture page

- **Resolution** is the number of lines the console or computer drew. Use 144p for Game Boy, 240p for most 2D consoles and 480p for later ones; VGA 320 x 200 suits most DOS games. **Custom** takes any height from 120 to 768 lines. Leave the width empty to follow the picture's shape, or type it (160 to 1280). SNES 256 x 224, Mega Drive 320 x 224 and NES 256 x 240 have the console's exact width, which **Dither blending** needs. For pixel art, use the size the game draws in, such as 448 lines and 512 wide.
- **Find**, next to Resolution, appears while the game runs with the filter on. It reads the lines the game draws, for example 217, plus the width when the picture's shape doesn't give it, as in 256 × 224. Try a detailed scene, not a menu or a dark screen. If parts are finer, such as a score or map, it names both and uses the playfield's. It can't tell when the game smooths its picture or draws as finely as your screen; use Ctrl+= and Ctrl+- until the scanlines sit still. If the game pauses behind Phosphor, play a few seconds, then come back for the answer.
- **Game type:** 3D smooths edges, Pixel art keeps pixels crisp.
- **Shape:** Auto finds black bars by itself. Stretch to 4:3 is for DOS and console games that look too wide or too narrow. With it on, mouse clicks can land a little beside the pointer.
- **Integer scaling** gives every line the same number of screen pixels. The picture may shrink a little.

### HDR

A CRT look makes the picture darker; on an HDR screen, the **HDR** switch makes up for it. It works for DirectX 11 and 12 games, and for video players through the video look. Phosphor turns Windows HDR on when the game or player starts and off again when it closes. If you had HDR on already, it stays on. With "Automatically manage color for apps" on in Windows 11, the screen may flicker once more after HDR goes off: Phosphor refreshes that setting so colors stay right. If the Games tab doesn't say "HDR on", press Alt+Enter twice in the game. It stays off when Flatline, RenoDX, Luma or Special K already make the game HDR.

In the Experimental build, HDR also works in Vulkan games. Restart the game if the picture doesn't follow when you switch it on or off.

DirectX 9, DirectX 10 and OpenGL can't show HDR from inside a game. For those games pick **Screen copy** under **HDR mode** on the Picture page (Experimental build). Phosphor copies the screen, filters the copy and shows it in HDR over the game. It has limits:

- The game must run borderless, in a window that fills the screen. Exclusive full screen doesn't work.
- It adds lag, because each picture reaches you after Windows has put it together and Phosphor has filtered it.
- G-SYNC and FreeSync may stop working while it's on.
- Games with anti-cheat are left alone, as always.

If the game was already running with the filter on, restart it once.

The Experimental build also filters DirectX 11 and 12 games in their own HDR. If the Games tab asks whether the game is in HDR, set **HDR mode** to **Game has its own HDR** or **Game is SDR**. For an HDR game, then set **HDR white** on the Color page to the game's own paper white or UI brightness.

### Auto resolution

In the Experimental build, **Auto**, first in the Resolution list, follows games that change their number of lines between play, menus and cutscenes. The box shows the current one, such as Auto (240p). The width stays as set, and found lines are never saved. Fades and nearly empty screens change nothing. Smoothed pictures, or ones as fine as your screen, keep the lines set before. Ctrl+= or Ctrl+- turns Auto off for that game, starting from the found lines. It isn't for video players or games filtered through a screen copy.

### 480i

In the Experimental build, 480i draws every other line in each frame, as an older TV did with PS2, GameCube and Dreamcast games. Fine lines shimmer and flicker. Pick 480p if that bothers you.

### Screen page: the mask

The mask is the pattern of colored stripes or dots on the glass. Grille is the Trinitron look, Slot suits arcade monitors and many TVs, Dot most home TVs. CRT models and the built-in presets pick the **Mask size** for your screen's height when you choose them. If you set it yourself, 2 or 3 px look like a studio monitor on a 4K screen and 4 px like a TV. A 1440p screen, ultrawides included, needs about two thirds of that. Your own presets keep the size you saved. **Soft stripes** keeps the grille visible in bright areas. **Vertical game** turns the scanlines for arcade games made for a monitor on its side.

### Signal page

**Cable** is how the console was connected, from sharp RGB to soft RF. **Real composite** adds rainbows, crawling dots and dithering that blends into new colors, for the console you pick.

### Dither blending

**Dither blending** is for 2D console games. They drew shadows, waterfalls and extra colors as a checkerboard or as thin stripes, and the TV cable blurred those into see-through or new colors. This blends the pattern with any cable and leaves text and other small details sharp. Set **Resolution** to the game's exact size first, or the pattern isn't found. A PlayStation game at 320 x 240 fits 240p with a 4:3 picture; for other sizes use Custom. Leave the emulator's own smoothing off. A fine pattern the artist meant to stay visible, such as a metal grate, can blend too.

### Color, Tube and Bezel pages

CRT gamma 2.20 keeps the game's contrast; real tubes were about 2.40 to 2.50. White point 6500 K is the standard, and Japanese TVs were bluer at 9300 K. The Tube page curves the glass and softens the corners; leave its **Video levels** on Full unless blacks look gray and whites look dull. The bezel is a frame that reflects the picture.

## Shortcuts

| Keys | What they do |
| --- | --- |
| Ctrl+F5 | **Open settings**: Phosphor over the game. Again: back to the game |
| Ctrl+F12 | **Filter Overlay**. Again: closes it |
| Ctrl+F10 | Filter on or off |
| Ctrl+F6 | Hold to see the game without the filter |
| Ctrl+F9 | Read the settings again and restart the filter |
| Ctrl+F3 | The game's next saved profile. With only one, switches between it and Default |
| Ctrl+F7, Ctrl+F8 | Previous and next preset |
| Ctrl+F11 | Next mask |
| Ctrl+= and Ctrl+- | More or fewer lines, one at a time. Hold to go faster |

To change a shortcut, click its box and press the new keys. Backspace or Delete clears it, so those keys do nothing, and Esc leaves it as it was. **Reset shortcuts** brings back the keys above. A change works at once, also in a game that is already running.

Ctrl+F5, Ctrl+F12, Ctrl+F3 and the preset and line keys need Phosphor running; in the tray is enough (on Linux, its window). A game in exclusive full screen may minimize when Phosphor opens. On Linux, Ctrl+F5 again minimizes the window, and some desktops show a notice instead of bringing it up.

Ctrl+= and Ctrl+- (the + and - keys next to the numbers, or near Enter on some keyboards) change **Resolution** between 120 and 768 lines. The number shows at the top left of the game for two seconds. Save or undo it on the CRT filter tab.

## Options

- **Close to tray** keeps Phosphor running when you close its window, so the filter stays on. Off, closing the window quits Phosphor.
- **OLED pixel shift** moves the picture slightly against burn-in.
- **Videos tab** adds the Videos tab.
- **Autosave** is described under [CRT filter](#profiles-and-saving). It is off at first.
- **Start with Windows** and **Start in the tray** are off until you turn them on.
- **Theme**, **Text size** and **Reset size** change the window.

### DirectX 8 and older (experimental)

Only in the Experimental build. It filters DirectDraw and DirectX 8 and older games without a wrapper, by copying the screen. Turn on the game's filter, then run it in full screen. Nothing is loaded into the game. Glide games still need dgVoodoo2.

### Updates

**Channel:** Stable is the default. Experimental gets new features early, and they may not work. Picking a channel looks for its newest build at once and asks before it installs. You can go back to Stable at any time and keep your settings.

**Check at startup** asks GitHub for a newer version once a day, so GitHub sees your IP address. Nothing is installed by itself. Turn it off and Phosphor only checks when you click.

### Files

A portable Phosphor keeps everything in its own folder: settings in `Data`, game profiles in `Profiles`, your presets in `Presets`. **Change** moves the profiles, for example to a folder two copies of Phosphor share.

Turn off **Start with Windows** before you delete a portable Phosphor folder yourself. **Uninstall** does it for you.

## Videos

This tab shows up when you turn on **Videos tab** in Options. It is only in the Windows app. **Players** and **Browsers and apps** each have their own switch, and **CRT settings** opens the look the players share.

**Video players** such as VLC, mpv, MPC-HC and PotPlayer: use **Add a player** to pick the player's .exe file, or **Add** beside a suggested one. All players share one video look, apart from your games. With HDR on in the video look, Windows HDR comes on with the player and goes off when you close it.

**Browsers and Store apps** such as Edge, Chrome, Firefox and Media Player: Phosphor can't go into these, so it filters a copy of the screen while one of them is in front and in full screen. Windows 10 draws a thin yellow frame around the screen meanwhile.

**Copy-protected videos**, such as Netflix, aren't filtered. Windows hides them from other programs.

**Export look for mpv** saves the video look as a shader, so mpv draws it without Phosphor. Phosphor can add the line that loads it to mpv.conf. Use either the export or the filter for mpv, or the look is drawn twice. Export again after you change the look.
