# Experimental features

Features that are only in the Experimental build (`-DPHOSPHOR_EXPERIMENTAL`, `./build.sh experimental`). App rules,
"Update channels": at most 3 at once; EeK is asked after 14 days (move to Stable, keep testing, or remove) and after 45
days (Stable or remove). A feature moves to Stable only with EeK's go.

| Feature | Added | Criteria | 14-day check | 45-day check |
| --- | --- | --- | --- | --- |

None right now.

Publishing: an Experimental build is published only while this table has shipped features. Then every Stable release also gets an Experimental build (Stable plus the test features, same version);
`build.sh` writes its notes: "Same as Stable x.y, no new experimental changes" (unless a `docs/CHANGES.md` line starts with
"Experimental:") and the list in `EXP_FEATURES`, which says where each feature is turned on. When the table is empty,
publish no Experimental build and delete `latest-experimental.json` and the old Experimental zip from `builds`: the app
then gives the Experimental channel Stable and says "No experimental features right now" (0.32).

## Moved to Stable

| Feature | Added | Moved |
| --- | --- | --- |
| Real composite (Signal page, `exp.composite` per look) | 0.26.0 | 0.40.0, on EeK's go (2026-12-23) |
| HDR output for SDR DirectX 11 and 12 games and video players (Picture page, `hdr_output`) | 0.25.0 | 0.40.0, on EeK's go (2026-12-23) |
| Filter browsers and Store apps (Videos tab, `[app] exp.screen_filter`, `screen_apps.txt`) | 0.22.0 | 0.40.0, on EeK's go (2026-12-23) |

All three stay off by default and keep their `exp.` setting names, so what people set in the Experimental build carries
over. EeK tests them on a real PC after the move; what only a real PC can show is in the last column of
[docs/FEATURES.md](docs/FEATURES.md).
