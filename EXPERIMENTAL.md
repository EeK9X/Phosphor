# Experimental features

Features that are only in the Experimental build (`-DPHOSPHOR_EXPERIMENTAL`, `./build.sh experimental`). App rules,
"Update channels": at most 3 at once; EeK is asked after 14 days (move to Stable, keep testing, or remove) and after 45
days (Stable or remove). A feature moves to Stable only with EeK's go.

| Feature | Added | Criteria | 14-day check | 45-day check |
| --- | --- | --- | --- | --- |
| Real composite (`signal.frag` `compositeYiq`, Signal page, `exp.composite` per look; runs only while the control block says the Experimental app is open) | 2026-12-06 (0.26.0) | 4 (needs real games and a real eye to judge), 9 (work on every frame of the signal pass) | 2026-12-20 | 2027-01-20 |
| Filter browsers and Store apps (screen copy: `phosphor_screen.exe`, Videos tab, `[app] exp.screen_filter`, `screen_apps.txt`) | 2026-12-06 (0.22.0) | 8 (a new process), 4 (real browsers and DRM video can't be tested on CI), 9 (work on every copied frame) | 2026-12-20 | 2027-01-20 |
| HDR output for SDR DirectX 11 and 12 games (Tube page switch, per game `hdr_output`, `src/dx/hdr_output.cpp`) | 2026-12-06 (0.25.0; DirectX 12 in 0.27.0) | 2 (new swap chain, device and texture hooks in games), 4 (needs a real HDR display; CI has none), 9 (a pass on every frame even with the filter off) | 2026-12-20 | 2027-01-20 |

Real composite revert: nothing outside Phosphor's folder; the Stable app writes `experimental = 0` into the control
block, so games drop it at once, and keeps `exp.composite` for a later return to Experimental.

Revert: the feature changes nothing outside Phosphor's folder. Going back to Stable, updating and uninstalling stop
`phosphor_screen.exe` first; the Stable build ignores `exp.screen_filter` and `screen_apps.txt` and keeps them.
HDR output changes nothing outside the game's own swap chain while it runs: turning it off brings the game's own
format back at its next resize, and the Stable build ignores `hdr_output`.
