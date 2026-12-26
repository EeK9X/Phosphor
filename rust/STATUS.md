# Where the Rust version stands

A preview, 0.48.0-rust.3. It does what Phosphor 0.48.0 does except for the lines marked otherwise in [PARITY.md](PARITY.md). It has run under Wine and on GitHub's Windows machines, not yet on a PC with a real graphics card.

**How it is tested**
- `cargo test -p phosphor-core -p phosphor-oracle`: the logic, and the same inputs through the C++ code.
- `cargo test --target x86_64-pc-windows-gnu -p phosphor-app -p phosphor-dx` with `CARGO_TARGET_X86_64_PC_WINDOWS_GNU_RUNNER=wine` and a screen (`xvfb-run`): the app's own settings and lists, its window on two screens, and waiting for Direct3D 12. Run it too before every preview.
- `./build.sh && ./build.sh tests`, then `./test.sh window_test`: the window with test games, all pages, Windows HDR, uninstall. With `NEXT=<zip of a newer version>` and `update`: an update while a game has the filter.
- `./test.sh dx_compare_test` and `./test.sh layer_test`: pictures of the filter next to the C++ version's, and Vulkan.
- `.github/workflows/rust.yml`: the app and the screen copy on GitHub's Windows, on every push that changes them.

**To know before changing something**
- Rust stays at 1.100.1: with 1.101.0 and this linker the files crash on Windows, and Wine doesn't show it. `build.sh` checks every file for that.
- `appkit/` is a copy of code that all the Rust apps share. Changes go into the shared one first; `sh appkit/kit.sh check` says whether the copy was touched.
- A change to the settings' block in shared memory (`core/src/control.rs`) needs a new number there, so that games still running from before the update aren't misread.
- Under Wine a Direct3D game is an OpenGL program too, which is why the tests set `PHOSPHOR_TEST_NO_GL`.

**Left**
1. A try on a real PC: HDR, a display with variable refresh rate, NVIDIA and AMD drivers, real games.
2. Then a decision whether this version takes over. Until then it stays on this branch, and Phosphor on `main` goes on as before. Changes made there after 0.48.0 have to be brought over.
