Phosphor for Linux: a CRT filter for games

This is an early version. It has no settings window yet.

STEAM
Unpack this folder somewhere in your home folder. In Steam, open the game's Properties, General, and put this in
Launch options, with your own path:

    "/path/to/this/folder/phosphor" %command%

Works with native Vulkan games and with Windows games in Proton that use Direct3D 8 to 12. The Flatpak version of
Steam can't see this folder and isn't supported yet.

OTHER GAMES AND EMULATORS
    ./phosphor <game>
    ./phosphor --opengl <game>     for OpenGL games (needs Mesa's Zink driver)
In an emulator, picking its Vulkan renderer is the better choice.

IN THE GAME
    Ctrl+F10   filter on or off
    Ctrl+F11   next mask
    Ctrl+F9    read the settings again

SETTINGS
Data/phosphor.ini, made at the first start. A game's own settings go in Data/Profiles/<file name of the game>.ini
under a [profile] line, in lower case, for example Data/Profiles/game.exe.ini. Save the file and press Ctrl+F9.

ANTI-CHEAT
A game with known anti-cheat files starts without the filter. No list is complete, so don't use Phosphor in online
games.

REMOVE IT
Take the line out of the launch options and delete this folder. Phosphor keeps nothing anywhere else.

Source code and help: https://github.com/EeK9X/Phosphor
License: GPL-3.0 (LICENSE.txt)
