# Review instructions

Important here means a change that could load the filter into a program that isn't on the list or into a game with anti-cheat, crash or freeze a game, or change files, registry keys or other Vulkan layers outside what Phosphor added. Data loss, a broken update or uninstall, a crash, and personal data or secrets in code or builds are always Important.

- A claim about behavior needs a file and line as evidence, not a guess from names.
- If a bug is part of a pattern, say so and list every place.
- An existing test that was changed or deleted needs a reason in the PR description; flag it if there is none or the test got weaker.
- Check the `CLAUDE.md` rules a test can't:
  - Lean: no new dependency, network use, background process, timer, telemetry or "Start with Windows" without a stated reason. The layer's per-present work stays cheap.
  - Portable: nothing written outside the `Data` folder unless the person opted in (settings copy, Vulkan loader settings for chosen games); uninstall reverts every change.
  - Updates and "Get new presets" contact GitHub only as the README says, and nothing is downloaded or installed without a click.
  - Risky features (hooks, display changes, per-frame work) sit behind their own off-by-default Experimental setting.
  - Text: body 14 px Regular, Semibold at least 14 px, captions 12 px Regular, headings 16-20 px Semibold, at most 3 sizes per screen; Dark by default; fits at 4K / 300% at every text size.
  - Visible changes come with re-captured README screenshots; the `gate` CI job stays unconditional and the only required check.
- Skip what the tests and `tools/lint.sh` already check (US English, MessageBox/TaskDialog, forced ClearType, personal paths, preset checksums, skip markers), generated files and build output.
- Style and naming are Nits. Report at most five.
