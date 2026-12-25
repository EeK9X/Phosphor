# Where the Rust version stands

Paused on December 25, 2026. It can't be used yet and nothing has been published.

**Works**
- `core`: settings, presets, profiles, shaders' numbers, sample picture, game detection rules, card texts. Its 15 tests pass; `oracle` (17 tests, last run before the pause) compares it with the C++ code.
- `layer`: the filter in Vulkan games. `rust/test.sh` ran its 21 checks before some later clean-up in `win/src/places.rs`; run them again first.
- `win`, `load32`, `d3d`: compile without lint errors. `d3d` (the shared Direct3D 11 pass) hasn't drawn anything yet.
- `appkit` 0.3.0: copied, never edited here (`sh rust/appkit/kit.sh check`).

**Doesn't compile yet**
- `dx` (Direct3D 10 to 12): `d3d10`, `dxgi`, `hdr` and `present` are missing. `d3d9` and `opengl` are empty places.
- `app`: `presets.rs`, `library.rs`, `menu.rs` and `samples.rs` are written and not connected. `main.rs` still needs `Tab`, the open panels, and the pages. The last commit where `app` compiles is c403cfe; its window is empty.

**Left, in this order**
1. `app`: panels, the five tabs, the picker over the game, tray menu, reading the installed version's settings.
2. `dx`: the four missing files, then Direct3D 9, OpenGL and the 32-bit build.
3. `screen`: the screen copy for old games and browsers.
4. `PARITY.md`, `THREAT_MODEL.md`, the window tests under Wine for both versions, speed numbers.
5. The preview on the `rust-builds` branch.
