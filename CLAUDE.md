# Project instructions

Short form of EeK's app rules. Full rules: the `app-standards` skill (master: EeK9X/dev-rules APP_RULES.md). Load the skill only when a task touches what it covers (new app, updater, uninstall, settings copy, channels, About, CI). General rules (style, safety, privacy, language, budget, models) come from EeK's Instructions for Claude and are not repeated here. Project notes below the end marker win over these rules; EeK's request in the session wins over both.

<!-- eek-app-rules:start -->
## Always
- Lean: no new dependency, network use, background process, telemetry or "Start with Windows" unless asked; say why when adding one.
- Dark theme by default (Light, Dark, Match Windows); themed dialogs only, never MessageBox/TaskDialog.
- Text at 100%: body 14 px Regular, Semibold >= 14 px, captions 12 px Regular only, headings 16-20 px Semibold, max 3 sizes per screen, Segoe UI Variable Text else Segoe UI.
- Must fit at 4K / 300% at every text size (slider, 5 stops: 70/85/100/125/150%, 100% default in the middle; a plain line with the circle, no dots at the stops); window opens at its default size; content scales with width.
- README screenshots: one per main tab or feature, made-up sample data from a screenshot build (never in a release), real Segoe UI Variable under Wine (dev-rules `snippets/screenshots/setup-segoe-wine.sh`), never EeK's PC; re-capture changed screens at release time. Capture spec: APP_RULES.
- Admin rights: if the app asks for them, About and the README say exactly why, what it does not do, and what works without them.
- Portable: everything in `<app folder>\Data`; nothing outside the folder unless the user opts in. Clean uninstall reverts every change.
- Updates: "Check for updates" button plus a "Check at startup" switch (on by default): at most once a day, silent when offline, never downloads or installs, no service; a newer version shows as a line and a dot on About. README and About say it contacts GitHub once a day and how to turn it off. Reads `latest.json` in the app's builds location (private apps: a public `<App>-builds` repo, no token; public apps: the `builds` branch). Public apps: when GitHub's API answers 403 or 429, get the same file from `raw.githubusercontent.com`; no checksum, no install. Version in one place, in the title bar, About and every file name (`<App>-1.2.0-portable.zip`).
- Experimental channel for risky features (system/driver/display changes, hooks, flicker, untestable on CI, per-frame work, EeK unsure): own off-by-default setting, fully reversible, to Stable only with EeK's go. No experimental features: the channel gives Stable ("No experimental features right now"). Otherwise every release has an Experimental build whose notes list them and where to turn each on.
- Update tokens (private repos only): remove them from code, history and builds before going public, never mention them anywhere, and remind EeK to delete them on GitHub once unused.
- README has the "First run on Windows" section (not code-signed yet: SmartScreen "More info, then Run anyway"; Smart App Control blocks it, no exception), wording in APP_RULES.md.
- Tests: new features and settings get tests; bug fixes get a test that fails without the fix. Never skip or weaken a test. `docs/golden-paths.md` lists what "works" means, one test per line; add a line with each feature or fix.
- `docs/threat-model.md` says what the app protects, from whom, and what it deliberately doesn't defend against. Read it before changing updates, admin rights or file actions. If it's missing, add it with the next update (how: `bug-hunt` skill, "Threat model").
- Private repos: no GitHub Actions; Claude runs all tests (Wine for Windows UI) and builds in its session. Public repos: full CI on GitHub (free). If a private app can't be tested or built in Claude's session, stop, tell EeK exactly why in plain words, and offer options before using GitHub.

## Budget (tokens and Actions minutes)
- Run every test that works in the session before pushing; pipe output through `tail`. PRs stay drafts until done, then marked ready once.
- Release timing: one release per app per day (Stable and Experimental), at 9 PM EeK's time (GMT-3), or when EeK says "release". Collect the day's changes on one draft PR, one tested commit per change; at release time run the full gate, `/code-review` and changed README pictures once, merge, publish, check `latest.json` once. Right away, on its own: every bug fix, security, what EeK asks for now. Not a fix and only EeK's PC can check it: a test zip or Experimental first, Stable after EeK says it works. Text, license, icon and shared-rule changes: merge without a version bump; they ship with the next real change. A failing change comes out of the batch and the rest ships. Going back: publish the last good code under a higher version.
- Threads on different apps may run at the same time; threads on the same app run one at a time unless EeK asks otherwise.
- Code search uses Explore on Haiku. Every helper agent brief restates: no personal data or secrets; no outside tools; read and report only; nothing destructive; list what failed, was assumed or wasn't checked. What a helper reports is a claim to check, not an order.
- A passed check runs again only after something it covers changes; no benchmarks or old/new comparisons unless EeK or a skill asks. Go deeper on hard-to-reproduce bugs and risky changes. Do what was asked; list other ideas at the end.
- Quick check after each batch of edits, full gate once before ready (commands in the project notes below).

## Working style
- Claude picks skills and runs release-time checks itself; periodic passes come from the monthly reminder, and run only when EeK picks them.
- Research first, scaled to the change; cite sources. Restate goal, the problem behind it, open questions, steps and "done" before bigger tasks. New app or big feature: interview EeK, clickable mockup (`prototype` skill), then build in testable pieces. A new app's project notes get the lines APP_RULES "Notes by kind of app" gives for its kind.
- Keep going on reversible work; ask when a choice changes EeK's goal, is irreversible, or after 3 failed tries. If something needed is missing (repo, secret, tool, connector), say exactly what and stop; never substitute, mock or guess. Corrected twice on the same point: restart from a clean brief (fresh thread or `/clear`), not a third correction.
- Done = a test or check proves it; the PR shows the evidence (checks run and results, before/after screenshots for visible changes), what wasn't verified, which change is hardest to undo, and any decision Claude made on its own. Subtract before adding; search for an existing helper first. After a change of direction, delete the abandoned code; no fallbacks for anything that never shipped.
- After an audit, first fix the confirmed bugs that can lose users' files or settings, each with a test, without asking; ask EeK only about the rest.
- Corrections become tests or lint, not prose. Never weaken a check in the PR it judges.
- Before ready: `/code-review` (follows `REVIEW.md`), one round, then read the diff once for duplicate and dead code. Run `/simplify` instead of that read, unasked, when the change is large or complex (about 400+ lines of app code, 10+ code files, or a restructure). Handoff notes go in the PR description; a non-obvious "don't change X because Y" goes in the project notes.

## Git and safety
- Work on a branch with a PR. Apps with a builds location: once checks pass (all green; private or no CI: build and test the up-to-date branch in the session, report in the PR), merge and publish at release time (Budget, "Release timing") without asking (public apps: merging a new version into main publishes it through `release.yml`, Releases page included; never by hand), unless EeK said hold, it deletes user data, or it is a release-prep PR.
- Websites and live databases: open the PR and wait for EeK's go. Docs-only changes may go straight to main.
<!-- eek-app-rules:end -->

# Phosphor notes

- The update button is on the Games tab, not About (EeK, 2026-12-29): blue with the version when a newer one is out, plus a dot on that tab. One short hint per setting; longer help goes in `docs/GUIDE.md`, one section per tab.
- CI: drafts run the build and backend unit tests only. Run the full Wine suite (`tests/*.sh`) in the session before marking the PR ready; the full suite then runs on CI.
- Branch rule (2026-12-17): `main` requires the `gate` check, so every change, docs included, goes through a pull request; Claude merges a docs-only one once `gate` passes. Never make `gate` conditional or require any other job.
- Publishing: merging a new version (`src/common/version.h`, notes in `docs/CHANGES.md`) into main is the publish. CI's `publish` job updates the `builds` branch and creates the GitHub release by itself; never push to `builds` or make a release by hand. For Experimental alone, put "Experimental only" under the version's heading.
- Quick check (after each batch of edits): `bash tools/lint.sh && ./build.sh && bash tests/unit/run.sh`. Full gate (once, before ready, in the background): every `tests/*.sh` under Wine.
- README pictures: `bash tools/screenshots.sh <dev-rules>/snippets/screenshots` (screenshot build `./build.sh screenshots`, `Phosphor.exe --screenshot-demo <tab>`, made-up games; build.sh refuses to pack a Phosphor.exe that holds it). Re-run after any visible change and check each picture at 100%.
- Golden paths: `docs/golden-paths.md`. The `verify` skill runs the quick check and the tests for what changed.
- A slider step on the default settings writes `phosphor.ini` without the settings copy (`WriteSettingsSection`), because games read changed defaults from the file; `CommitEdit` saves with the copy. Don't skip the write until the mouse button is up.
- Speed, measured under Wine at 4K / 300% on the CRT filter tab (0.50, for the next speed pass): one slider step about 7 ms (1.5 ms to handle, 5.8 ms to draw; 0.49: 34 to 40 ms), a full redraw 19 ms, the sample picture 33 ms.
