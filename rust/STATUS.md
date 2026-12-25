# Where the Rust version stands

Close to a first preview, nothing published yet. Paused on 2026-12-25.

**Works, under Wine**
- The filter in Direct3D 9 to 12, OpenGL and Vulkan, 64-bit, and Direct3D and OpenGL in 32-bit. Pictures match the C++ version's to the pixel in 26 of 27 comparisons (`dx/tests/dx_compare_test.sh`) and in the Direct3D 9 and OpenGL tests of `../tests`.
- The screen copy for browsers and old games, also on GitHub's Windows with Edge and Firefox (`rust.yml`).
- The app: all tabs, panels and the picker over the game. It found a test game, filtered it, and the game got its own picture back when Phosphor was stopped.
- `app/tests/window_test.sh`: first start, all pages at 5 text sizes and settings pass, except the points below. Its other parts are written but haven't passed yet.
- `build.sh` makes the zip and checks every file; Rust 1.100.1, because 1.101.0 makes files that crash on real Windows here.

**Known problems**
1. `window_test.sh game`: the test game isn't found on the 4K test screen, though it is on a small one. Everything after that in this part fails because of it.
2. The loader file of a preview copy that crashed in another folder is taken for Vulkan Configurator's. `app/src/loader.rs` should recognize its own.
3. `dx_compare_test.sh`: `d3d12-resized` differs, and the three `two-windows` parts fail. Not looked at yet; `wants_probe` changed since (every 5th picture).
4. `window_test.sh settings`: two checks expect the wrong thing (Undo without a saved model; a file changed from outside is read only when the window comes to the front).

**Left, in this order**
1. The points above, then the parts `game presets library videos import folders remove` of `window_test.sh`.
2. The tests of `../tests` that need a window: videos, old games, DLLs next to the exe, quitting. Their steps use the old window's numbers, so they move into `window_test.sh`.
3. An update while a game holds the module, with a second build.
4. `PARITY.md`, `THREAT_MODEL.md`, pictures side by side, speed and memory numbers.
5. A job in `rust.yml` that starts the app on GitHub's Windows.
6. The preview on the `rust-builds` branch.

**Different on purpose, for PARITY.md**: one build with a switch for each experimental feature instead of a Stable and an Experimental one; no Linux version; portable only; panels in the window instead of separate windows.
