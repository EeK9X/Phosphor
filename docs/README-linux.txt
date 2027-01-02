Phosphor for Linux: a CRT filter for games

This is a preview. It hasn't been tried with real games yet, so expect problems, and please report them on GitHub.

START
Unpack this folder somewhere in your home folder and run "phosphor" in it. Its window shows the line that adds the
filter to a game in Steam: copy it, open the game's Properties, General, and paste it in Launch options. It looks like
this, with your own path:

    "/path/to/this/folder/phosphor" %command%

The game shows up in the window once it runs. The filter works with the window closed too. The window has the
tabs Games, CRT filter, Shortcuts and Options. There is no Filter Overlay panel over the game on Linux.

Works with native Vulkan games and with Windows games in Proton that use Direct3D 8 to 12. The Flatpak version of
Steam can't see this folder and isn't supported yet.

OTHER GAMES AND EMULATORS
    ./phosphor <game>
    ./phosphor --opengl <game>     for OpenGL games (needs Mesa's Zink driver)
In an emulator, picking its Vulkan renderer is the better choice.

IN THE GAME
    Ctrl+F5             open Phosphor's settings (with the window open)
    Ctrl+F3             next profile (with the window open)
    Ctrl+F10            filter on or off
    Ctrl+F6             hold to see the game without the filter
    Ctrl+= and Ctrl+-   more or fewer lines, hold to go faster (with the window open)
    Ctrl+F11            next mask
    Ctrl+F9             read the settings again
    Ctrl+F7, Ctrl+F8    previous and next preset (with the window open)
You can change them on the Shortcuts tab.

INTERNET
When the window opens, Phosphor asks GitHub at most once a day whether there is a newer version. Turn this off
with "Check at startup" on the Options tab. It never installs anything by itself. New presets come with new versions.

ANTI-CHEAT
A game with known anti-cheat files starts without the filter. No list is complete, so don't use Phosphor in online
games.

REMOVE IT
Take the line out of the launch options first, or those games won't start. Then use Options, Uninstall, or delete this
folder. Phosphor keeps nothing anywhere else.

NEEDS
A 64-bit system from 2022 or newer (glibc 2.35, like Ubuntu 22.04 or SteamOS 3.5) and a graphics driver with Vulkan.

Guide: https://github.com/EeK9X/Phosphor/blob/main/docs/GUIDE.md
Source code and help: https://github.com/EeK9X/Phosphor
License: GPL-3.0 (LICENSE.txt). The window uses Qt (LGPL-3.0, window/licenses).
