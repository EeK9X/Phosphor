# Threat model of the Rust preview

What it protects, from whom, and what it doesn't try to. Change this page with any change to updates, file actions or what loads into a game.

## What it protects

- **Your files.** It creates, copies and deletes only files with its own names, next to the exe, in `Data`, and in its own folder of a place you picked. Files someone else put there stay.
- **Your settings.** Every file is written in full next to the old one, then takes its place. An empty or damaged file never replaces the settings copy.
- **The normal Phosphor.** The preview reads its settings only when you ask, and changes none of its files.
- **Windows.** Outside its folder it writes the Vulkan loader's setting while it is open, and Start with Windows if you turn that on. Both go when it ends or is removed. What a crash left behind goes at the next start.
- **Your game accounts.** It loads only into games and players you turned it on for, and into none where it finds anti-cheat: before loading, at every start, inside Vulkan games, and while the game runs.

## Where input comes in

| Input | What happens with it |
|---|---|
| Updates from GitHub | HTTPS only, installed when you ask, and only if the SHA-256 fits the published one. The unpacker takes only known file names. A failed update puts the old version back |
| Presets from the library, a file or the clipboard | Read as text up to a size limit, values are clamped, nothing in them is run. Downloads have to fit their checksum |
| Settings, profiles, lists, a restored copy | Values are clamped. A profiles folder on another computer is left out of restored settings, so Windows never signs in there |
| Shared memory between the app and a game | Each side checks every number it reads. A block of another version is ignored |
| Files in Phosphor's folder | Windows' DLLs come from the system folder, never from here |
| Pictures from games and windows | Drawn, never saved |

Code that has to trust a pointer is marked `unsafe` in Rust. Here that is only calls to Windows, Vulkan and the graphics drivers, each with the reason why it holds. A mistake inside Phosphor's part in a game is caught there: the filter goes off and the game goes on.

## What it trusts

Windows, the graphics driver, this repository on GitHub, Microsoft's `windows` package for Rust, MinHook, and programs that already run with your rights.

## What it does not defend against

- **Another program running with your rights.** It can change Phosphor's files, as it can any of yours. Phosphor has no administrator rights to pass on.
- **A takeover of the GitHub account.** The update and its checksum come from the same place, and Phosphor isn't code-signed yet.
- **Bans.** Phosphor knows many anti-cheat programs, but can miss one. Don't use it in online multiplayer games.
- **A game, or another tool in it, that attacks Phosphor's part there.** They share one process.
