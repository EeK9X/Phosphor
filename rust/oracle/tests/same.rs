//! Old and new get the same inputs and must give the same answers. Differences meant on purpose are named where they are
//! left out, and in `rust/PARITY.md`.

use std::sync::Mutex;

use phosphor_core::anticheat;
use phosphor_core::edit::{self, Memory};
use phosphor_core::game_filter::{self, Evidence, Facts as Program};
use phosphor_core::hotkeys::{Hotkey, Hotkeys};
use phosphor_core::library::{Index, LibraryError, State};
use phosphor_core::look::{Model, bezel_name};
use phosphor_core::params::{BarFinder, FieldClock, Frame, Live, PROBE_LINES, Params, level_float, level8, level10};
use phosphor_core::preset::{self, Preset, PresetError};
use phosphor_core::profiles::{Folders, without_remote_profiles};
use phosphor_core::sample::{View, render};
use phosphor_core::settings::{DEFAULT_FILE, FIELDS, Kind, PAGES, Settings, resolutions};
use phosphor_core::suggest::{self, Facts, SuggestError, SuggestList};
use phosphor_core::{ini, mpv};
use phosphor_oracle::*;

/// The C++ side keeps some state for the whole process (its settings path, what it remembers), so tests take turns.
static TURN: Mutex<()> = Mutex::new(());
fn turn() -> std::sync::MutexGuard<'static, ()> {
    TURN.lock().unwrap_or_else(|e| e.into_inner())
}

fn random_settings(r: &mut Rng) -> Settings {
    let mut s = if r.below(3) == 0 { Settings::factory() } else { Settings::default() };
    for f in FIELDS {
        if r.below(3) == 0 {
            continue;
        }
        let bits = match f.kind {
            Kind::Bool | Kind::Switch => r.below(2) as u32,
            Kind::Int(lo, hi) => (lo + r.below((hi - lo + 1) as usize) as i32) as u32,
            Kind::Float(lo, hi, _) | Kind::Whole(lo, hi) => (lo + (hi - lo) * r.unit()).to_bits(),
        };
        f.set_bits(&mut s, bits);
    }
    if r.below(2) == 0 {
        let list = resolutions(false);
        s.set_resolution(&list[r.below(list.len())]);
    }
    if s.mask_size == 5 {
        s.mask_size = 4;
    }
    s
}

/// A file as people and crashes leave them: lines lost, doubled, cut, values swapped, odd bytes.
fn damage(text: &[u8], r: &mut Rng) -> Vec<u8> {
    const VALUES: [&[u8]; 26] = [
        b"nan",
        b"inf",
        b"-inf",
        b"0x10",
        b"1e999",
        b"-1e999",
        b"1e-999",
        b"99999999999999999999",
        b"-99999999999999999999",
        b"",
        b" ",
        b"1,5",
        b"1.5.2",
        b"+3",
        b"-2",
        b"true",
        b"OFF",
        b"yes ; note",
        b"0.005",
        b"0.125",
        b"0.995",
        b"2#3",
        b"\"4\"",
        b"1.",
        b".5",
        b"\xff\xfe",
    ];
    let mut lines: Vec<Vec<u8>> = text.split(|b| *b == b'\n').map(<[u8]>::to_vec).collect();
    for _ in 0..1 + r.below(12) {
        let i = r.below(lines.len());
        match r.below(9) {
            0 => {
                lines.remove(i);
            }
            1 => {
                let l = lines[i].clone();
                let to = r.below(lines.len());
                lines.insert(to, l);
            }
            2 => {
                let cut = r.below(lines[i].len() + 1);
                lines[i].truncate(cut);
            }
            3..=5 => {
                if let Some(eq) = lines[i].iter().position(|b| *b == b'=') {
                    lines[i].truncate(eq + 1);
                    lines[i].extend_from_slice(r.pick(&VALUES));
                }
            }
            6 => {
                let at = r.below(lines[i].len() + 1);
                lines[i].insert(at, *r.pick(&[&b'\t', &b' ', &b'=', &b'[', &b']', &b';', &b'\r', &b'|', &b'A', &0xC3]));
            }
            7 => lines[i].push(b'\r'),
            _ => lines[i].make_ascii_uppercase(),
        }
        if lines.is_empty() {
            lines.push(Vec::new());
        }
    }
    lines.join(&b'\n')
}

fn presets() -> Vec<Vec<u8>> {
    let mut files: Vec<_> = std::fs::read_dir("../../presets")
        .unwrap()
        .map(|f| f.unwrap().path())
        .filter(|p| p.extension().is_some_and(|e| e == "phosphor"))
        .collect();
    files.sort();
    files.iter().map(|p| std::fs::read(p).unwrap()).collect()
}

#[test]
fn names_and_the_new_settings_file() {
    let mut t = String::new();
    for m in Model::all() {
        t += &format!("{}|{}\n", m.name(), m.about());
    }
    for b in 0..5 {
        t += &format!("{}\n", bezel_name(b));
    }
    for video in [false, true] {
        for c in resolutions(video) {
            t += &format!("{}|{}|{}|{}|{}{}\n", c.lines, c.width, c.label, c.hint, u8::from(c.pc), u8::from(c.interlaced));
        }
    }
    assert_eq!(t + DEFAULT_FILE, text(|o, c| unsafe { o_names(o, c) }));
}

#[test]
fn values_as_a_file_holds_them() {
    let mut r = Rng::new(1);
    for _ in 0..20_000 {
        let s = random_settings(&mut r);
        let mine: String = s.values().into_iter().filter_map(|(k, v)| Some(format!("{k}={}\n", v?))).collect();
        assert_eq!(mine, text(|o, c| unsafe { o_values(bits(&s).as_ptr(), o, c) }));
    }
}

#[test]
fn one_value_from_a_file() {
    let mut r = Rng::new(2);
    let odd = [
        "nan",
        "inf",
        "0x1p3",
        "0.5abc",
        "1e999",
        "-1e999",
        "1e",
        "1e+",
        "1e+5",
        "e5",
        ".",
        ".5",
        "5.",
        "+1",
        "-0",
        "--1",
        "",
        "yes",
        "TRUE",
        "Off",
        "no",
        "99999999999999999999",
        "-99999999999999999999",
        "1.5",
        "3",
        "5",
        "6",
        "2160",
        "0.005",
        "0.1",
        "9300",
        "4999.9",
        "1 2",
    ];
    for f in FIELDS.iter().map(|f| f.key).chain(["mask", "nothing", ""]) {
        for i in 0..400 {
            let mut s = random_settings(&mut r);
            let value = match odd.get(i) {
                Some(v) => (*v).to_string(),
                None if r.below(2) == 0 => (r.below(400) as i32 - 100).to_string(),
                None => format!("{}", (r.unit() - 0.2) * 10f32.powi(r.below(5) as i32)),
            };
            let mut theirs = bits(&s);
            unsafe { o_apply(theirs.as_mut_ptr(), Str::new(f), Str::new(&value)) };
            s.apply(f, &value);
            assert_eq!(bits(&s), theirs, "{f} = {value:?}");
        }
    }
}

#[test]
fn models_pages_and_picks() {
    let _turn = turn();
    let mut r = Rng::new(3);
    let mut theirs = [0; 47];
    unsafe { o_factory(theirs.as_mut_ptr(), false) };
    assert_eq!(bits(&Settings::factory()), theirs);
    unsafe { o_factory(theirs.as_mut_ptr(), true) };
    assert_eq!(bits(&Settings::video_factory()), theirs);
    for _ in 0..500 {
        unsafe { o_forget() };
        let mut memory = Memory::default();
        let mut s = random_settings(&mut r);
        let mut theirs = bits(&s);
        for step in 0..40 {
            let other = if r.below(4) == 0 { s } else { random_settings(&mut r) };
            let model = r.below(9) as i32 - 1;
            let page = r.below(6);
            let t = theirs.as_mut_ptr();
            match r.below(6) {
                0 => {
                    s.apply_model(Model::from_index(model));
                    unsafe { o_model(t, model, false) };
                }
                1 => {
                    s.apply_model_shape(Model::from_index(model));
                    unsafe { o_model(t, model, true) };
                }
                2 => {
                    s.copy_page(PAGES[page], &other);
                    unsafe { o_copy_page(t, page as i32, bits(&other).as_ptr()) };
                }
                3 => {
                    edit::reset_page(&mut s, PAGES[page], &other);
                    unsafe { o_reset_page(t, page as i32, bits(&other).as_ptr()) };
                }
                4 => {
                    let model = Model::from_index(model);
                    edit::model_resolution(&mut s, model, &mut memory);
                    unsafe { o_model_resolution(t, model.index()) };
                }
                _ => {
                    let v = r.below(4) as i32;
                    edit::set_phosphors(&mut s, v, &mut memory);
                    unsafe { o_set_phosphors(t, v) };
                }
            }
            assert_eq!(bits(&s), theirs, "step {step}");
            let same = |a: &Settings, b: &Settings| {
                i32::from(edit::same_look(a, b))
                    | i32::from(edit::same_settings(a, b, true)) << 1
                    | i32::from(edit::same_page_values(a, b)) << 2
            };
            // One value changed: does it count?
            let mut near = s;
            FIELDS[r.below(FIELDS.len())].copy(&other, &mut near);
            for o in [near, other] {
                assert_eq!(same(&s, &o), unsafe { o_same(theirs.as_ptr(), bits(&o).as_ptr()) });
            }
            assert_eq!(s.shape_model().index(), unsafe { o_shape_model(theirs.as_ptr()) });
            for video in [false, true] {
                let mine = format!("{} {}", s.resolution(video).map_or(-1, |i| i as i32), s.resolution_text(video));
                assert_eq!(mine, text(|o, c| unsafe { o_resolution(theirs.as_ptr(), video, o, c) }));
            }
        }
    }
}

#[test]
fn shortcuts() {
    for code in (0..0x100).flat_map(|k| (0..8).map(move |m| k | m << 16)) {
        let name = Hotkey(code).name();
        assert_eq!(name, text(|o, c| unsafe { o_hotkey_name(code, o, c) }));
        assert_eq!(Hotkey::parse(&name).unwrap_or_default().0, unsafe { o_parse_hotkey(Str::new(&name)) }, "{name}");
    }
    let mut r = Rng::new(4);
    let parts = [
        "Ctrl", "control", "ALT", "shift", "+", "+", "+", " ", "F10", "f25", "F0", "a", "9", "Num5", "num+", "Key200", "key",
        "Key999", "é", "Space", "\t", ";",
    ];
    for _ in 0..20_000 {
        let t: String = (0..r.below(7)).map(|_| r.pick(&parts)).collect();
        assert_eq!(Hotkey::parse(&t).unwrap_or_default().0, unsafe { o_parse_hotkey(Str::new(&t)) }, "{t:?}");
    }
}

#[test]
fn whole_settings_files_broken_ones_too() {
    let _turn = turn();
    let dir = std::env::temp_dir().join(format!("phosphor-same-{}", std::process::id()));
    std::fs::create_dir_all(dir.join("Profiles")).unwrap();
    let folders = Folders::in_data(&dir);
    unsafe { o_config(Str::new(folders.settings.to_str().unwrap())) };
    let lists = "# Games\r\n133000\tC:\\Games\\Player.exe\tPlayer\r\n5\tvlc.exe\r\nnothing\r\n\t\r\n1\tD:/x/MPV.exe";
    std::fs::write(folders.players(), lists).unwrap();
    let base = format!(
        "{DEFAULT_FILE}[app]\nvideos=1\nvideo_players=1\nexp.screen_filter=1\nsuggest_off=a.exe\n[video]\nsource_lines=576\nglow=0.1\n[Default]\ngamma=2.1\n"
    );
    let mut r = Rng::new(5);
    for i in 0..1500 {
        let mut ini = damage(base.as_bytes(), &mut r);
        if i == 0 {
            ini = base.clone().into_bytes();
        }
        std::fs::write(&folders.settings, &ini).unwrap();
        let profile = format!(
            "; Phosphor profile\r\n[profile]\r\nsource_lines=240\r\ninterlaced=1\r\nbeam_min=0.6\r\nbeam_max=0.1\r\nblur=0.{}\r\n",
            r.below(9)
        );
        std::fs::write(dir.join("Profiles/game.exe.ini"), damage(profile.as_bytes(), &mut r)).unwrap();
        std::fs::write(dir.join("Profiles/retroarch.exe.ini"), damage(profile.as_bytes(), &mut r)).unwrap();
        std::fs::write(dir.join("Profiles/retroarch.exe@nes.ini"), if r.below(2) == 0 { "" } else { "[profile]\ncable=3" })
            .unwrap();
        for exe in [
            "",
            "Game.exe",
            "other.exe",
            "RetroArch.exe@nes",
            "retroarch.exe@snes",
            "a@b c.exe",
            "VLC.exe",
            "player.exe",
            "mpv.exe",
        ] {
            let mut theirs = [0; 47];
            unsafe { o_load(theirs.as_mut_ptr(), Str::new(exe)) };
            assert_eq!(bits(&folders.load(exe)), theirs, "{exe} from {}", String::from_utf8_lossy(&ini));
        }
        let ini = folders.read_settings();
        let mut keys = [0; 6];
        unsafe { o_hotkeys(keys.as_mut_ptr()) };
        assert_eq!(Hotkeys::from_ini(&ini).all().map(|k| k.0), keys);
        // Not suggest_off: the C++ app reads its lists of names whole, with Windows' own function (core's test covers it).
        for (section, key) in [("app", "videos"), ("app", "video_players"), ("paths", "profiles"), ("video", "glow")] {
            assert_eq!(
                ini::value(&ini, section, key),
                text(|o, c| unsafe { o_ini_value(Str::new(section), Str::new(key), o, c) })
            );
        }
    }
    std::fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn a_profiles_folder_on_another_computer() {
    let mut r = Rng::new(6);
    let base = b"[app]\nx=1\n[paths]\nprofiles = \\\\server\\share\n[default]\nprofiles=\\\\x\\y\n[Paths]\nProfiles=D:\\Games;1#2\nprofiles=//a/b\r\n";
    for _ in 0..5000 {
        let t = damage(base, &mut r);
        let t = String::from_utf8_lossy(&t).into_owned();
        let (kept, dropped) = without_remote_profiles(&t);
        assert_eq!(
            format!("{kept}\n<{}>", dropped.unwrap_or_default()),
            text(|o, c| unsafe { o_without_remote(Str::new(&t), o, c) })
        );
    }
}

fn dump(p: &Result<Preset, PresetError>) -> String {
    match p {
        Err(e) => format!("error {}", *e as i32 + 1),
        Ok(p) => format!(
            "{}\n{}\n{}\n{}\n{}\n{} {} {}{}{}",
            p.name,
            p.author,
            p.description,
            p.made_with,
            p.min_version,
            p.format,
            p.pixel_art.map_or(-1, i32::from),
            u8::from(p.newer_format()),
            u8::from(p.needs_newer()),
            u8::from(p.carries_shape())
        ),
    }
}

#[test]
fn preset_files_broken_ones_too() {
    let mut r = Rng::new(7);
    let files = presets();
    assert!(files.len() > 30);
    for f in &files {
        assert_eq!(preset::read(f, "x").unwrap().text().as_bytes(), f, "a published preset keeps its checksum");
    }
    for i in 0..15_000 {
        let mut f = files[r.below(files.len())].clone();
        if i % 7 != 0 {
            f = damage(&f, &mut r);
        }
        match r.below(12) {
            0 => f = [&b"\xEF\xBB\xBF"[..], &f].concat(),
            1 => {
                let little = r.below(2) == 0;
                let units = std::iter::once(0xFEFF).chain(String::from_utf8_lossy(&f).encode_utf16().collect::<Vec<_>>());
                f = units.flat_map(|u: u16| if little { u.to_le_bytes() } else { u.to_be_bytes() }).collect();
            }
            2 => f = f.repeat(r.below(20)),
            _ => {}
        }
        let mut look = [0; 47];
        let theirs = text(|o, c| unsafe { o_preset_read(Str::new(&f), Str::new("From: file"), look.as_mut_ptr(), o, c) });
        let mine = preset::read(&f, "From: file");
        assert_eq!(dump(&mine), theirs, "{}", String::from_utf8_lossy(&f));
        let Ok(p) = mine else { continue };
        assert_eq!(bits(&p.look), look);
        assert!(!p.name.is_empty());
        let again = preset::read(&f, "").unwrap();
        assert_eq!(again.text(), text(|o, c| unsafe { o_preset_text(Str::new(&f), o, c) }));
        for shape in [false, true] {
            let mut s = random_settings(&mut r);
            if r.below(2) == 0 {
                p.use_on(&mut s, true);
            }
            let mut theirs = bits(&s);
            let equal = unsafe { o_preset_use(theirs.as_mut_ptr(), Str::new(&f), shape) };
            let before = i32::from(p.matches(&s, shape));
            p.use_on(&mut s, shape);
            assert_eq!(bits(&s), theirs);
            assert_eq!(before | i32::from(p.matches(&s, shape)) << 1, equal);
        }
    }
}

#[test]
fn making_presets_and_their_names() {
    let mut r = Rng::new(8);
    let parts = [
        "TV",
        ": ",
        ":",
        " ",
        "Trinitron",
        ".",
        "..",
        "con",
        "COM1",
        "lpt²",
        "nul",
        "/",
        "\\",
        "é",
        "日本",
        "\u{202E}",
        "\u{200B}",
        "\t",
        "\n",
        "\u{3000}",
        "a",
        "*",
        "aux.txt",
        "\u{FFFD}",
        "x".repeat(30).leak(),
        "\u{A0}",
        "(2)",
        "|",
    ];
    for i in 0..20_000 {
        let name: String = (0..r.below(8)).map(|_| r.pick(&parts)).collect();
        let n = 2 + r.below(200);
        let (group, title) = preset::split_name(&name);
        let mine = format!(
            "{}\n{}\n{}\n{group}\n{title}",
            preset::clean(&name, 40),
            preset::file_stem(&name),
            preset::numbered_name(&name, n)
        );
        assert_eq!(mine, text(|o, c| unsafe { o_preset_names(Str::new(&name), n as i32, o, c) }), "{name:?}");
        if i % 10 == 0 {
            let s = random_settings(&mut r);
            let mine = Preset::new(&s, &name, "me", &name).text();
            assert_eq!(
                mine,
                text(|o, c| unsafe { o_preset_make(bits(&s).as_ptr(), Str::new(&name), Str::new("me"), Str::new(&name), o, c,) })
            );
        }
    }
    let versions = ["0.1", "0.10.0", "0.9.2", "1", "", "0.46.0", "0.46.1", "abc", "1.x.2", "0.46.0-rust.1", "1..2"];
    for a in versions {
        for b in versions {
            assert_eq!(preset::compare_versions(a, b) as i32, unsafe { o_compare_versions(Str::new(a), Str::new(b)) }, "{a} {b}");
        }
    }
}

#[test]
fn the_preset_library() {
    let mut r = Rng::new(9);
    let base = std::fs::read("../../presets/library.txt").unwrap();
    let state = b"; x\n[library]\nversion=3\nchecked=2026-12-06\nremoved=tv-hd-crt-480p.phosphor\nremoved=arcade-shmup.phosphor\nremoved=../x.phosphor\nremoved=con.phosphor\n";
    for i in 0..5000 {
        let (index, have, state) = match i {
            0 => (base.clone(), base.clone(), state.to_vec()),
            _ => (damage(&base, &mut r), damage(&base, &mut r), damage(state, &mut r)),
        };
        let state_text = String::from_utf8_lossy(&state).into_owned();
        let state = State::parse(&state_text);
        assert_eq!(state.text(), text(|o, c| unsafe { o_library_state(Str::new(&state_text), o, c) }));
        let list =
            |l: &[phosphor_core::library::Entry]| l.iter().map(|e| format!("{}={}\n", e.file, e.sha256)).collect::<String>();
        let mine = match Index::parse(&index) {
            Err(e) => format!(
                "error {}",
                match e {
                    LibraryError::Empty => 1,
                    LibraryError::TooBig => 2,
                    LibraryError::NotLibrary => 3,
                    LibraryError::NewerFormat => 4,
                    LibraryError::BadEntry => 5,
                }
            ),
            Ok(x) => {
                // On an unreadable list the C++ version keeps what it had read so far; this only builds the test's input.
                let have = Index::parse(&have).map(|h| h.presets).unwrap_or_default();
                let have = have.into_iter().map(|e| (e.file, e.sha256)).collect();
                let p = x.plan(&have, &state);
                format!(
                    "{}\n{}-{}-{}-{}-{}",
                    x.version,
                    list(&x.presets),
                    list(&x.data),
                    list(&p.add),
                    list(&p.update),
                    list(&p.removed)
                )
            }
        };
        let have = if Index::parse(&have).is_ok() { have } else { Vec::new() };
        assert_eq!(
            mine,
            text(|o, c| unsafe { o_library(Str::new(&index), Str::new(&state_text), Str::new(&have), o, c,) }),
            "{}",
            String::from_utf8_lossy(&index)
        );
    }
}

#[test]
fn suggestions() {
    let _turn = turn();
    let mut r = Rng::new(10);
    let list = String::from_utf8(suggest::BUILT_IN.to_vec()).unwrap();
    let names: Vec<&str> =
        list.lines().filter(|l| !l.starts_with([';', '['])).filter_map(|l| l.split_once('=')).map(|(k, _)| k).collect();
    for i in 0..1500 {
        let bytes = if i == 0 { suggest::BUILT_IN.to_vec() } else { damage(suggest::BUILT_IN, &mut r) };
        let mine = SuggestList::parse(&bytes);
        let error = match &mine {
            Ok(_) => 0,
            Err(SuggestError::Empty) => 1,
            Err(SuggestError::TooBig) => 2,
            Err(SuggestError::NotList) => 3,
            Err(SuggestError::NewerFormat) => 4,
            Err(SuggestError::BadEntry) => 5,
        };
        assert_eq!(error, unsafe { o_suggest_parse(Str::new(&bytes)) }, "{}", String::from_utf8_lossy(&bytes));
        let Ok(mine) = mine else { continue };
        for _ in 0..60 {
            let part = |r: &mut Rng| {
                let n = r.pick(&names).trim_end_matches('*').to_string();
                if r.below(3) == 0 { n + "x" } else { n }
            };
            let slash = r.pick(&["\\", "/"]);
            let path = ["C:", &part(&mut r), &part(&mut r).to_uppercase(), &part(&mut r)][r.below(4)..].join(slash);
            let core = part(&mut r);
            let core = if r.below(3) == 0 { "" } else { &core };
            let legacy = r.below(2) == 0;
            let m = mine.find(&Facts { path: &path, core: Some(core).filter(|c| !c.is_empty()), legacy_api: legacy });
            let console =
                m.console.map_or("none".into(), |c| format!("{}|{}|{}", c.id, c.name, c.preset.as_deref().unwrap_or("")));
            let text_mine = format!("{} {}{console}", mine.version, if m.per_console { "each " } else { "" });
            assert_eq!(
                text_mine,
                text(|o, c| unsafe { o_suggest_match(Str::new(&path), Str::new(core), legacy, o, c) }),
                "{path} {core}"
            );
        }
    }
    let parts = ["a.exe", "@", "nes", "_Libretro.dll", ",", " ", "Mega_Drive", "x y", "-", "é"];
    for _ in 0..10_000 {
        let t: String = (0..r.below(7)).map(|_| r.pick(&parts)).collect();
        let (program, console) = suggest::split_section(&t).unwrap_or((&t, ""));
        let mine = format!(
            "{}\n{program}\n{console}\n{}",
            suggest::libretro_core(&t).unwrap_or_default(),
            suggest::off_list_text(&suggest::parse_off_list(&t))
        );
        assert_eq!(mine, text(|o, c| unsafe { o_suggest_names(Str::new(&t), o, c) }), "{t:?}");
    }
}

#[test]
fn the_mpv_shader() {
    let mut r = Rng::new(11);
    for _ in 0..300 {
        let s = random_settings(&mut r);
        assert_eq!(mpv::shader(&s, "0.0"), text(|o, c| unsafe { o_mpv(bits(&s).as_ptr(), o, c) }));
    }
}

#[test]
fn the_sample_picture() {
    let mut r = Rng::new(12);
    let mut worst = 0;
    for i in 0..60 {
        let mut s = random_settings(&mut r);
        if i < 7 {
            s = Settings::default();
            s.apply_model(Model::from_index(i));
        }
        let view = View {
            width: 40 + r.below(300) as u32,
            height: 30 + r.below(120) as u32,
            pixels_per_line: 1.0 + 8.0 * f64::from(r.unit()),
            game_columns: 200.0 + r.below(800) as f64,
        };
        let mine = render(&s, view);
        let mut theirs = vec![0; mine.len()];
        unsafe {
            o_sample(
                bits(&s).as_ptr(),
                view.width as i32,
                view.height as i32,
                view.pixels_per_line,
                view.game_columns,
                theirs.as_mut_ptr(),
            );
        }
        for (a, b) in mine.iter().zip(&theirs) {
            for shift in [0, 8, 16] {
                worst = worst.max((a >> shift & 255).abs_diff(b >> shift & 255));
            }
        }
    }
    // The last rounding may fall on the other side of a half.
    assert!(worst <= 1, "a color differs by {worst}");
}

fn near(a: &[u32], b: &[u32]) -> bool {
    a.iter().zip(b).all(|(a, b)| {
        let (x, y) = (f32::from_bits(*a), f32::from_bits(*b));
        a == b || (x - y).abs() <= 1e-6 * x.abs().max(1.0)
    })
}

#[test]
fn the_filters_numbers() {
    let _turn = turn();
    let mut r = Rng::new(13);
    let sizes = [
        (3840, 2160),
        (1920, 1080),
        (640, 480),
        (320, 240),
        (2560, 1440),
        (1080, 1920),
        (1, 1),
        (0, 0),
        (5120, 1440),
        (1280, 1024),
        (719, 401),
    ];
    let mut bars = BarFinder::default();
    for _ in 0..20_000 {
        let s = random_settings(&mut r);
        let (width, height) = sizes[r.below(sizes.len())];
        if r.below(20) == 0 && width >= 16 {
            // Bars of a random size, seen often enough to count.
            let (cols, rows) = probe(width, height, r.below(width as usize / 3), r.below(height as usize / 3));
            for _ in 0..50 {
                bars.feed(width, height, &cols, &rows);
                unsafe { o_probe(width, height, cols.as_ptr(), rows.as_ptr()) };
            }
        }
        let flags = r.below(8);
        let field = r.below(3) as i32;
        let hdr = r.below(4) as i32;
        let (white, peak) = (r.unit() * 600.0 - 20.0, r.unit() * 2000.0 - 20.0);
        let frame = Frame {
            width,
            height,
            encode_srgb: flags & 1 != 0,
            decode_srgb: flags & 2 != 0,
            bits: if flags & 4 != 0 { 10 } else { 8 },
        };
        let mut p = Params::new(&s, frame, Live { oled_minutes: Some(0), bars: Some(&bars), field, ..Live::default() });
        match hdr {
            1 => p.hdr_output(white, peak),
            2 | 3 => p.game_hdr(hdr == 2, white, peak),
            _ => {}
        }
        let mine = [&p.signal.words()[..], &p.crt.words(), &p.grid].concat();
        let mut theirs = vec![0; 66];
        unsafe { o_params(bits(&s).as_ptr(), width, height, flags as i32, field, hdr, white, peak, theirs.as_mut_ptr()) };
        assert!(near(&mine, &theirs), "{s:?} {frame:?}\n{mine:?}\n{theirs:?}");
    }
}

/// Levels of a frame with black bars this wide.
fn probe(w: u32, h: u32, bar_x: usize, bar_y: usize) -> (Vec<u8>, Vec<u8>) {
    let line = |n: u32, bar: usize| {
        (0..n as usize).map(|i| if i < bar || i >= n as usize - bar { 5 } else { 200 }).collect::<Vec<u8>>().repeat(PROBE_LINES)
    };
    (line(h, bar_y), line(w, bar_x))
}

#[test]
fn black_bars_fields_and_levels() {
    let _turn = turn();
    let mut r = Rng::new(14);
    let mut mine = BarFinder::default();
    let mut fresh = true;
    let mut size = (640, 480);
    let mut shape = (0, 0);
    for _ in 0..30_000 {
        if r.below(400) == 0 {
            size = [(640, 480), (100, 60), (15, 200), (333, 77)][r.below(4)];
        }
        if r.below(30) == 0 {
            shape = (r.below(size.0 as usize / 2), r.below(size.1 as usize / 2));
        }
        let (mut cols, mut rows) = probe(size.0, size.1, shape.0, shape.1);
        // Dark scenes, and subtitles in the bars.
        for _ in 0..r.below(12) {
            for v in [&mut cols, &mut rows] {
                let line = v.len() / PROBE_LINES * r.below(PROBE_LINES);
                match r.below(3) {
                    0 => v[line..line + size.0.min(size.1) as usize].fill(3),
                    1 => {
                        let at = r.below(v.len());
                        v[at] = 255;
                    }
                    _ => {}
                }
            }
        }
        mine.feed(size.0, size.1, &cols, &rows);
        let mut theirs = [0; 2];
        unsafe { o_bars(fresh, size.0, size.1, cols.as_ptr(), rows.as_ptr(), theirs.as_mut_ptr()) };
        fresh = false;
        assert_eq!(mine.bars(), theirs);
    }
    let mut clock = FieldClock::default();
    let mut rate = 60.0;
    for i in 0..200_000 {
        if i % 500 == 0 {
            rate = 20.0 + 300.0 * f64::from(r.unit());
        }
        let since = f64::from(r.unit() * 0.2 + 0.9) / rate + if r.below(300) == 0 { 0.5 } else { 0.0 };
        assert_eq!(clock.next(since), unsafe { o_field(i == 0, since) });
        let (a, b) = (r.number() as u32, r.number() as u32);
        let mine = i32::from(level8(a.to_le_bytes()))
            | i32::from(level10(a)) << 8
            | i32::from(level_float([a as u16, (a >> 16) as u16, b as u16, (b >> 16) as u16])) << 16;
        assert_eq!(mine, unsafe { o_levels(a, b) });
    }
}

/// Every name either version knows: taken from the C++ sources, so one missing here shows.
fn known_names() -> Vec<String> {
    let mut out = Vec::new();
    for file in ["game_filter.cpp", "anticheat.cpp"] {
        let source = std::fs::read_to_string(format!("{}/../../src/app/{file}", env!("CARGO_MANIFEST_DIR"))).unwrap();
        out.extend(source.split("L\"").skip(1).filter_map(|s| s.split('"').next()).map(|s| s.replace("\\\\", "\\")));
    }
    assert!(out.len() > 350);
    out
}

#[test]
fn programs_are_judged_the_same() {
    let _turn = turn();
    let mut r = Rng::new(21);
    let known = known_names();
    let odd = |r: &mut Rng, s: &str| match r.below(6) {
        0 => s.to_uppercase(),
        1 => format!(" {s}"),
        2 => format!("x{s}"),
        3 => format!("{s}x"),
        _ => s.to_string(),
    };
    let mut all = known.clone();
    for _ in 0..4000 {
        let name = r.below(known.len());
        all.push(odd(&mut r, &known[name]));
    }
    let folders = [
        "",
        "C:\\Games\\",
        "c:/windows/",
        "C:\\Windows\\System32\\",
        "C:\\Windowsx\\",
        "D:\\SteamApps\\common\\A\\",
        "D:\\XboxGames\\B/",
    ];
    for name in &all {
        let path = format!("{}{name}", r.pick(&folders));
        let mut list = |n: usize| -> Vec<String> {
            (0..r.below(n))
                .map(|_| {
                    let i = r.below(known.len());
                    odd(&mut r, &known[i])
                })
                .collect()
        };
        let (modules, nearby, own) = (list(6), list(4), list(3).join(";"));
        let windows = *r.pick(&[&"C:\\Windows", &"", &"c:/windows/"]);
        let old = text(|out, ctx| unsafe {
            let (m, n) = (modules.join("\n"), nearby.join("\n"));
            o_program(Str::new(&path), Str::new(&m), Str::new(&n), Str::new(windows), Str::new(&own), out, ctx)
        });
        let evidence = match game_filter::evidence(&path, &modules) {
            Evidence::None => 0,
            Evidence::Weak => 1,
            Evidence::Strong => 2,
        };
        let new = format!(
            "{}|{}|{}|{evidence}|{}|{}",
            game_filter::not_game_group(&path).unwrap_or_default(),
            u8::from(game_filter::never_a_player(&path)),
            u8::from(game_filter::is_emulator(&path)),
            u8::from(game_filter::is_not_game(&path, windows, &game_filter::names(&own))),
            anticheat::find(&path, &modules, &nearby).unwrap_or_default(),
        );
        assert_eq!(new, old, "{path} {modules:?} {nearby:?} {own}");
        let present = r.below(2) == 0;
        let old = text(|out, ctx| unsafe { o_name_list(Str::new(&own), Str::new(&path), present, out, ctx) });
        assert_eq!(game_filter::with_name(&own, &path, present), old);
    }
    // Every emulator with a suggestion counts as a game.
    let suggest = String::from_utf8_lossy(suggest::BUILT_IN);
    let mut emulators = 0;
    for exe in suggest.split([' ', ',', '=', '|', '\t', '\r', '\n']).filter(|w| w.ends_with(".exe")) {
        assert_eq!(game_filter::is_emulator(exe), unsafe {
            text(|out, ctx| o_program(Str::new(exe), Str::new(""), Str::new(""), Str::new(""), Str::new(""), out, ctx))
                .split('|')
                .nth(2)
                == Some("1")
        });
        emulators += 1;
    }
    assert!(emulators > 20, "{emulators}");
}

#[test]
fn the_likeliest_game_is_the_same() {
    for flags in 0..3 << 7 {
        let on = |bit: i32| flags >> bit & 1 == 1;
        let f = Program {
            filtered: on(0),
            listed: on(1),
            not_game: on(2),
            vulkan_or_d3d12: on(3),
            other_api: on(4),
            fullscreen: on(5),
            emulator: on(6),
            evidence: [Evidence::None, Evidence::Weak, Evidence::Strong][(flags >> 7) as usize],
        };
        assert_eq!(game_filter::score(&f) as i32, unsafe { o_score(flags) }, "{f:?}");
    }
    for (shown, now) in (0..5).flat_map(|a| (0..5).map(move |b| (a, b))) {
        assert_eq!(game_filter::follow(shown, now), unsafe { o_follow(shown as i32, now as i32) });
    }
}
