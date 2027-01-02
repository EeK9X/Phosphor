# Phosphor guide

Phosphor's tabs, in the order you see them. The Guide link in the app opens the part for the tab you're on. Point at a setting's name in the app for a short hint.

## Games

Start a game and switch on **Use Phosphor**. DirectX and OpenGL games get the filter straight away; Vulkan games need one restart. The filter runs while Phosphor is open, in its window or in the tray.

- **Add a game** lists a game that isn't running.
- **CRT settings**, or a double-click on a game, opens its look.
- **Not a game** hides a program. The button turns into **Undo** right after. Later, **Hidden programs** above the list brings it back.
- **Check for updates** turns blue and says "Update to" when there is a new version. It shows what's new and asks before it downloads anything. Your settings are kept.
- **Browse presets** opens your presets with a picture of each. **Use** puts one on the game selected in the list. The button turns blue when the library has new ones, and asks before it adds them.

### If the filter doesn't start

- **DirectX 8 and older, DirectDraw, Glide:** these need a wrapper in the game's folder. README.txt in Phosphor's folder says which files to copy.
- **Games in their own HDR** stay unfiltered. Turn the game's HDR off, or see [HDR](#hdr).
- **Games run as administrator** can't be filtered.
- **Games with anti-cheat** are always left alone. Don't use Phosphor in online games, because anti-cheat can treat a filter as cheating.
- **The filter stopped showing:** press Ctrl+F9.
- **The filter never shows:** start the game, then click **Save report** above the list, also after you closed the game. It makes one text file, "Phosphor report.txt" in the Data folder, and opens that folder. Send the file to whoever helps you, for example in a [GitHub issue](https://github.com/EeK9X/Phosphor/issues). It has your Phosphor and Windows versions, graphics card, screens, the games you ran since opening Phosphor, their settings and the log. Names of folders, your account and your PC are left out, and Phosphor sends nothing by itself.
- **Two CRT looks at once:** the emulator's or ReShade's own CRT shader is on too. Switch one off.

## CRT filter

**Settings for** picks what you edit: the default settings, the video look or one game. Changes show in the running game at once. A game uses the default settings until you press **Save for this game**; after that, its changes save by themselves.

Start with a **CRT model**. It sets the whole look at once, and changing any value turns it into Custom. **Undo** goes back.

### Picture

- **Resolution** is the number of lines the console or computer drew. Use 144p for Game Boy games, 240p for most 2D consoles and 480p for later ones. The PC modes are VGA 320 x 200 for most DOS games, EGA 640 x 350, PC-98 640 x 400 and PC-88 640 x 200. **Custom** takes any height from 120 to 768 lines. Leave the width empty to follow the picture's shape, or type it (160 to 1280) if you know it. SNES 256 x 224, Mega Drive 320 x 224 and NES 256 x 240 have the console's exact width, which **Dither blending** needs. For pixel art, use the size the game draws in, such as 448 lines and 512 wide.
- **Find**, next to Resolution, appears while the game runs with the filter on. It reads the lines the game draws, for example 217, plus the width when the picture's shape doesn't give it, as in 256 × 224. Try a detailed scene, not a menu or a dark screen. If parts are finer, such as a score or map, it names both and uses the playfield's. It can't tell when the game smooths its picture or draws as finely as your screen; use Ctrl+= and Ctrl+- until the scanlines sit still. If the game pauses behind Phosphor, play a few seconds, then come back for the answer.
- **Game type:** 3D smooths edges, Pixel art keeps pixels crisp.
- **Shape:** Auto finds black bars by itself. Stretch to 4:3 is for DOS and console games that look too wide or too narrow. With it on, mouse clicks can land a little beside the pointer.
- **Integer scaling** gives every line the same number of screen pixels. The picture may shrink a little.
- **Vertical game** turns the scanlines for arcade games made for a monitor on its side.

### HDR

A CRT look makes the picture darker. On an HDR screen, HDR makes up for it. It works for DirectX 11 and 12 games, and for video players through the video look.

Phosphor turns Windows HDR on when the game or player starts and off again when it closes. If you had HDR on already, it stays on. With "Automatically manage color for apps" on in Windows 11, the screen may flicker once more after HDR goes off: Phosphor refreshes that setting so colors stay right. If the Games tab doesn't say "HDR on", press Alt+Enter twice in the game. It stays off when Flatline, RenoDX, Luma or Special K already make the game HDR.

In the Experimental build, HDR also works in Vulkan games. Restart the game if the picture doesn't follow when you switch it on or off.

DirectX 9, DirectX 10 and OpenGL can't show HDR from inside a game. For those games the Experimental build has **On, screen copy**: Phosphor copies the screen, filters the copy and shows it in HDR over the game. It has limits:

- The game must run borderless, in a window that fills the screen. Exclusive full screen doesn't work.
- It adds lag, because each picture reaches you after Windows has put it together and Phosphor has filtered it.
- G-SYNC and FreeSync may stop working while it's on.
- Games with anti-cheat are left alone, as always.

If the game was already running with the filter on, restart it once.

The Experimental build also filters DirectX 11 and 12 games in their own HDR. If the Games tab asks whether the game is in HDR, answer with **On, HDR game** or **On, SDR game**. Then set **HDR white** on the Color page to the game's own paper white or UI brightness.

### Auto resolution

In the Experimental build, **Auto**, first in the Resolution list, follows games that change their number of lines between play, menus and cutscenes. The box shows the current one, such as Auto (240p). The width stays as set, and found lines are never saved. Fades and nearly empty screens change nothing. Smoothed pictures, or ones as fine as your screen, keep the lines set before. Ctrl+= or Ctrl+- turns Auto off for that game, starting from the found lines. It isn't for video players or games filtered through a screen copy.

### 480i

In the Experimental build, 480i draws every other line in each frame, as an older TV did with PS2, GameCube and Dreamcast games. Fine lines shimmer and flicker. Pick 480p if that bothers you.

### Mask

The mask is the pattern of colored stripes or dots on the glass. Grille is the Trinitron look, Slot suits arcade monitors and many TVs, Dot most home TVs. CRT models and downloaded presets pick the **Mask size** for your screen's height when you choose them. If you set it yourself, 2 or 3 px look like a studio monitor on a 4K screen and 4 px like a TV. A 1440p screen, ultrawides included, needs about two thirds of that. Your own presets keep the size you saved. **Soft stripes** keeps the grille visible in bright areas.

### Signal

**Cable** is how the console was connected, from sharp RGB to soft RF. **Real composite** adds rainbows, crawling dots and dithering that blends into new colors, for the console you pick.

**Dither blending** is for 2D console games. They drew shadows, waterfalls and extra colors as a checkerboard or as thin stripes, and the TV cable blurred those into see-through or new colors. This blends the pattern with any cable and leaves text and other small details sharp. Set **Resolution** to the game's exact size first, or the pattern isn't found. A PlayStation game at 320 x 240 fits 240p with a 4:3 picture; for other sizes use Custom. Leave the emulator's own smoothing off. A fine pattern the artist meant to stay visible, such as a metal grate, can blend too.

### Color, Tube and Bezel

Leave **Video levels** on Full unless blacks look gray and whites look dull. CRT gamma 2.20 keeps the game's contrast; real tubes were about 2.40 to 2.50. White point 6500 K is the standard, and Japanese TVs were bluer at 9300 K. The Tube page curves the glass and softens the corners. The bezel is a frame that reflects the picture.

### Presets

The **Presets** menu saves a look under a name, so you can use it on other games or share it as a small `.phosphor` file or as text. To import one, drop the file on Phosphor's window or paste the text from the menu. A preset holds settings only, and Phosphor checks every value.

- **Browse presets** shows every preset with a sample picture.
- **Get new presets** adds looks from Phosphor's own library on GitHub. Your own presets are never changed.
- **Pick over the game** puts a small panel over the running game. Up and Down try presets in the game, Left and Right change the group, Keep keeps the look, and Undo or Esc brings the old one back. In exclusive full screen, use Ctrl+F7 and Ctrl+F8 instead.

## Videos

This tab shows up when you turn on **Videos tab** in Options.

**Video players** such as VLC, mpv, MPC-HC and PotPlayer: add the player's .exe file, or pick one Phosphor suggests. All players share one video look, apart from your games. With HDR on in the video look, Windows HDR comes on with the player and goes off when you close it.

**Browsers and Store apps** such as Edge, Chrome, Firefox and Media Player: Phosphor can't go into these, so it filters a copy of the screen while one of them is in front and in full screen. Windows 10 draws a thin yellow frame around the screen meanwhile.

**Copy-protected videos**, such as Netflix, aren't filtered. Windows hides them from other programs.

**Export look for mpv** saves the video look as a shader, so mpv draws it without Phosphor. Phosphor can add the line that loads it to mpv.conf. Use either the export or the filter for mpv, or the look is drawn twice. Export again after you change the look.

## Options

**Close to tray** keeps Phosphor running when you close its window, so the filter stays on. Off, closing the window quits Phosphor.

### In-game shortcuts

| Keys | What they do |
| --- | --- |
| Ctrl+F5 | Open Phosphor over the game, on its settings. Again: back to the game |
| Ctrl+F10 | Filter on or off |
| Ctrl+F6 | Hold to see the game without the filter |
| Ctrl+= and Ctrl+- | More or fewer lines, one at a time. Hold to go faster |
| Ctrl+F11 | Next mask |
| Ctrl+F7, Ctrl+F8 | Previous and next preset, while Phosphor is open |
| Ctrl+F9 | Read the settings again and restart the filter |

To change a shortcut, click its box in Options and press the new keys. Backspace or Delete clears it, so those keys do nothing, and Esc leaves it as it was. **Reset shortcuts** brings back the keys above. A change works at once, also in a game that is already running.

Ctrl+F5 needs Phosphor to be running, in the tray is enough. A game in exclusive full screen may minimize when Phosphor opens. On Linux, the window has to be open for it and for the preset keys. Pressing it again minimizes Phosphor's window, and some desktops show a notice instead of bringing the window up.

Ctrl+= and Ctrl+- (the + and - keys next to the numbers, or near Enter on some keyboards) change **Resolution** from whatever it is now, between 120 and 768 lines. The number shows at the top left of the game for two seconds. The new value belongs to that game, like any change on the CRT filter tab: a game without its own settings loses it when you quit Phosphor, unless you click **Save for this game**. They need Phosphor open, in the tray is enough (on Linux, its window), and the filter on.

### DirectX 8 and older (experimental)

Only in the Experimental build. It filters DirectDraw and DirectX 8 and older games without a wrapper, by copying the screen. Turn Phosphor on for the game, then run it in full screen. Nothing is loaded into the game. Glide games still need dgVoodoo2.

### Files

A portable Phosphor keeps everything in its own folder: settings in `Data`, game looks in `Profiles`, presets in `Presets`. **Profiles folder** can point somewhere else, for example a folder that two copies of Phosphor share.

Turn off **Start with Windows** before you delete a portable Phosphor folder yourself. **Uninstall** does it for you.

## About

**Update channel:** Stable is the default. Experimental gets new features early, and they may not work. Picking a channel looks for its newest build at once and asks before it installs. You can go back to Stable at any time and keep your settings.

**Check at startup** asks GitHub for a newer version once a day, so GitHub sees your IP address. Once you have added presets from the library, it looks for new ones too, and again when you open the presets list. Nothing is added or installed by itself. Turn it off and Phosphor only checks when you click.
