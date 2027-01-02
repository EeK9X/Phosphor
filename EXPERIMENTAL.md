# Experimental features

Features that are only in the Experimental build (`-DPHOSPHOR_EXPERIMENTAL`, `./build.sh experimental`). App rules,
"Update channels": at most 3 at once; EeK is asked after 14 days (move to Stable, keep testing, or remove) and after 45
days (Stable or remove). A feature moves to Stable only with EeK's go.

| Feature | Added | Criteria | 14-day check | 45-day check |
| --- | --- | --- | --- | --- |
| DirectX 8 and older: the CRT filter through the screen copy, also for DirectDraw (Options, General, `[app] exp.old_games`) | 0.43.0 | Changes how the screen is copied and drawn over; only a stand-in game is tested, on Windows without a graphics card | 2027-01-06 | 2027-02-06 |
| HDR in more games: the CRT filter for DirectX 11 and 12 games in their own HDR, HDR10 and scRGB (HDR switch, Picture page, HDR mode; Color page, HDR white; `hdr_output`, `hdr_game`, `hdr_white`), and since 0.55.0 HDR output for SDR Vulkan games (HDR switch; `hdr_output`) and, through a copy of the screen, for DirectX 9, DirectX 10 and OpenGL games (HDR mode, "Screen copy"; `hdr_game` 3) | 0.44.0 | Works on the game's HDR picture, or changes its swapchain, every frame; Wine has no HDR screen, so only stand-in games and measured patches are tested | 2027-01-06 | 2027-02-06 |
| 480i: every other line each frame, like an older TV (Picture page, Resolution; `interlaced`) | 0.45.0 | Changes the picture every frame and flickers by design; how it looks in motion can't be tested on CI | 2027-01-06 | 2027-02-06 |
| Auto resolution: the lines follow a game that changes them while it runs (Picture page, Resolution; `auto_lines`). The fourth feature, over the limit of three on EeK's go (2027-01-02) | 0.57.0 | Changes the picture by itself during play, from what it reads in it; only stand-in games are tested | 2027-01-16 | 2027-02-16 |

Publishing: an Experimental build is published only while this table has shipped features. Then every Stable release also gets an Experimental build (Stable plus the test features, same version);
`build.sh` writes its notes: "Same as Stable x.y, no new experimental changes" (unless a `docs/CHANGES.md` line starts with
"Experimental:") and the list in `EXP_FEATURES`, which says where each feature is turned on. When the table is empty,
set `EXP_FEATURES` to "": publishing then makes no Experimental build and takes the old one off `builds`, and the app
then gives the Experimental channel Stable and says "No experimental features right now" (0.32).

## Moved to Stable

| Feature | Added | Moved |
| --- | --- | --- |
| Real composite (Signal page, `exp.composite` per look) | 0.26.0 | 0.40.0, on EeK's go (2026-12-23) |
| HDR output for SDR DirectX 11 and 12 games and video players (HDR switch, `hdr_output`) | 0.25.0 | 0.40.0, on EeK's go (2026-12-23) |
| Filter browsers and Store apps (Videos tab, `[app] exp.screen_filter`, `screen_apps.txt`) | 0.22.0 | 0.40.0, on EeK's go (2026-12-23) |

All three stay off by default and keep their `exp.` setting names, so what people set in the Experimental build carries
over. EeK tests them on a real PC after the move; what only a real PC can show is in the last column of
[docs/FEATURES.md](docs/FEATURES.md).
