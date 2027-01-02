---
name: verify
description: Use before each commit in Phosphor, and when asked to check that Phosphor still works. Runs the quick check, then the golden-path tests the change touches, in the real app under Wine.
---

# Verify Phosphor

Proves the golden paths in `docs/golden-paths.md` still hold. It adds to the tests and never replaces them.

1. Quick check (always): `set -o pipefail; bash tools/lint.sh && ./build.sh && bash tests/unit/run.sh 2>&1 | tail -5`. Put
   `set -o pipefail;` before every command that ends in `| tail`, or a failed run looks passed.
2. Walk in the real app (when the change touches `src/` or anything a user sees). Each golden path names its test. Run
   the ones for what changed, for example `bash tests/page_reset_test.sh`. They start the built app and test games under
   Wine and print PASS or FAIL lines; exit code 0 means all passed. `docs/FEATURES.md` lists the test for each feature.
   - The pictures are in `build/test/<name>/`. For a visible change, look at the ones it touches.
   - Any change to the window: also `text_fit_test` and `textsize_test`. To the filter's shaders or in-game code: also
     `dx9_32bit_test`, `dx11_gl_test`, `dx12_test` and `vkcube_test`.
3. Before the pull request is marked ready: every `tests/*.sh`, once. Tests that share a Wine prefix run one at a time.
   To run several at once, give each its own `WINEPREFIX`, `/tmp` and network (`unshare`).
4. Report: which tests ran, the pass and fail counts, and anything skipped with the reason.
5. Ask: does this change need a new line in `docs/golden-paths.md`? A feature or bug fix does; add it with the test that
   proves it.

Wine notes: the packages are in `.github/workflows/ci.yml` ("Install" steps). Wine stops with "free(): invalid pointer"
without `/run/user/0`. A `wine` in `/usr/local/bin` that drops environment variables must let `PHOSPHOR_*` through, or
the filter tests find no settings. `screen_test`, `interlace_test` and `linux_test` time things and can fail on a busy machine: run
the failed one again alone before believing it. `linux_window_test` needs Qt; CI covers it. Real games, graphics
cards and HDR screens can't be tried here.
