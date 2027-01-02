# Threat model

What Phosphor protects, from whom, and what it doesn't try to. Update this page with any change to updates, file actions or what loads into a game.

## What it protects

- **Your files.** Phosphor can share a folder with other files and keep its settings copy in a folder you picked. It copies and deletes only its own files (`src/app/install.cpp`).
- **Windows.** Outside its folder, Phosphor writes only the Vulkan loader setting while the app is open, and what you turn on yourself, such as the settings copy or Start with Windows. Uninstall puts these back.
- **Your game accounts.** Phosphor refuses games with known anti-cheat and loads only into games you turned it on for. Listed games are checked again at every start, since the Vulkan loader starts the filter by itself.

## Where input comes in

| Input | What Phosphor does with it |
|---|---|
| Updates from GitHub | HTTPS only. Installed when you ask, and only if the SHA-256 matches the published one. The unpacker accepts no folders in the zip. A failed update puts the old version back |
| Presets, from a file or the clipboard | Read as text with a size limit. Values are clamped and nothing in them is run. Phosphor downloads none: its own come inside the program |
| Settings, game profiles, a restored copy | Values are clamped. A profiles folder on another computer is left out of restored settings |
| Files in Phosphor's own folder | Windows' DLLs are loaded from the system folder, never from here |
| Pictures from games and other windows | Drawn, never saved |
| The log and your settings, for Save report | Copied into one text file in the Data folder, without folder, account and PC names. Sent only by you |

## What it trusts

Windows, the graphics driver, this repository and its releases on GitHub, and programs that already run with your rights.

## What it does not defend against

- **Another program running with your rights.** It can change Phosphor's files and settings, as it can any of yours. Phosphor has no administrator rights to pass on.
- **A takeover of the GitHub account.** The update and its checksum come from the same place, and Phosphor isn't code-signed yet.
- **Bans.** Phosphor looks for known anti-cheat, but can miss one. Don't use it in online multiplayer games.
- **A game or another tool in the game that attacks Phosphor's part there.** They share the same process.
