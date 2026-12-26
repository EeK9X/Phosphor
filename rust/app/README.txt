Phosphor (Rust preview)

A CRT look for games, drawn inside the game: DirectX 9 to 12, OpenGL and Vulkan.

This is an unfinished preview of Phosphor, written anew in Rust. It runs next to your normal Phosphor and
changes none of its files. While the normal Phosphor is open, the preview's filter waits.

START
Unzip the folder anywhere and open Phosphor-Rust.exe. Everything it saves goes into the Data folder beside it.
Windows may warn about an unknown app, because it isn't code-signed yet: "More info", then "Run anyway".
With Smart App Control on, Windows blocks it and has no exception for single programs.

NETWORK
It asks GitHub once a day whether there is a newer preview ("Check for updates once a day" on the About tab turns
that off), and fetches presets when you choose "Get new presets". It sends nothing else.

ONLINE GAMES
Don't use it in games with anti-cheat. It leaves games alone where it finds one, but it can't know them all.

REMOVE
Options tab, Uninstall. Or quit it from the tray and delete the folder; if you turned on "Start with Windows",
turn that off first.

License: GPL-3.0, see LICENSE.txt. Other people's work in it: THIRD-PARTY.txt.
Source: https://github.com/EeK9X/Phosphor/tree/rust
