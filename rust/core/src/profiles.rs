//! Where the settings files are, and which of them make up one game's settings.

use std::path::{Path, PathBuf};

use crate::ini;
use crate::settings::Settings;
use crate::text::{file_name, from_bytes, lower, trim};

/// The program that filters a copy of the screen. It uses the video look.
pub const SCREEN_EXE: &str = "phosphor_rust_screen.exe";

/// The folders of one copy of Phosphor. Found once at start (Windows code), given to everything that reads a file.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Folders {
    /// Settings, lists and the log.
    pub data: PathBuf,
    pub settings: PathBuf,
    /// Used unless `[paths] profiles` names another folder.
    pub default_profiles: PathBuf,
    pub presets: PathBuf,
}

impl Folders {
    /// Portable: everything in `<app folder>\Data`, with Profiles and Presets inside it.
    pub fn in_data(data: &Path) -> Folders {
        Folders {
            settings: data.join("phosphor.ini"),
            default_profiles: data.join("Profiles"),
            presets: data.join("Presets"),
            data: data.to_path_buf(),
        }
    }
    pub fn games(&self) -> PathBuf {
        self.data.join("games.txt")
    }
    pub fn players(&self) -> PathBuf {
        self.data.join("players.txt")
    }
    pub fn screen_apps(&self) -> PathBuf {
        self.data.join("screen_apps.txt")
    }
    pub fn log(&self) -> PathBuf {
        self.data.join("phosphor.log")
    }
    /// `phosphor.ini`, or empty text when it isn't there.
    pub fn read_settings(&self) -> String {
        read(&self.settings)
    }
    pub fn profiles(&self, settings: &str) -> PathBuf {
        match ini::value(settings, "paths", "profiles") {
            "" => self.default_profiles.clone(),
            dir => PathBuf::from(dir),
        }
    }
    pub fn profile(&self, settings: &str, exe: &str) -> PathBuf {
        self.profiles(settings).join(format!("{}.ini", lower(exe)))
    }
}

pub fn read(path: &Path) -> String {
    std::fs::read(path).map(|b| from_bytes(&b)).unwrap_or_default()
}

/// Whether a list in the app's format (date, tab, path or file name, tab, name) has this program.
pub fn list_has(list: &str, exe: &str) -> bool {
    !exe.is_empty()
        && list
            .lines()
            .filter(|l| !l.starts_with('#'))
            .any(|line| line.split('\t').nth(1).is_some_and(|path| file_name(path).eq_ignore_ascii_case(exe)))
}

/// The Videos tab's switches in `phosphor.ini`.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct VideoSwitches {
    /// Players on the list get the filter.
    pub players: bool,
    /// The screen copy for browsers and apps.
    pub screen: bool,
}

impl VideoSwitches {
    pub fn read(settings: &str) -> Self {
        let value = |key| ini::value(settings, "app", key);
        let videos = value("videos") == "1";
        VideoSwitches { players: videos && value("video_players") != "0", screen: videos && value("exp.screen_filter") == "1" }
    }
}

pub fn is_screen_copy(exe: &str) -> bool {
    exe.eq_ignore_ascii_case(SCREEN_EXE)
}

impl Folders {
    pub fn is_video_player(&self, exe: &str) -> bool {
        is_screen_copy(exe) || list_has(&read(&self.players()), exe)
    }

    /// The settings a program gets: a video player the shared video look, any other the defaults with its own profile
    /// over them.
    pub fn load(&self, exe: &str) -> Settings {
        let text = self.read_settings();
        if self.is_video_player(exe) {
            let on = VideoSwitches::read(&text);
            let mut s = video_look(&text);
            s.enabled &= if is_screen_copy(exe) { on.screen } else { on.players };
            return s;
        }
        let mut s = section(&text, "default", Settings::default());
        let exe = lower(exe);
        // A console in an emulator for many ("retroarch.exe@nes") without its own look uses the emulator's.
        let mut names = vec![exe.as_str()];
        if let Some((program, console)) = crate::suggest::split_section(&exe) {
            debug_assert!(!console.is_empty());
            names.push(program);
        }
        for name in names.into_iter().filter(|n| !n.is_empty()) {
            let profile = read(&self.profile(&text, name));
            if !profile.is_empty() {
                s = section(&profile, "profile", s);
                break;
            }
        }
        s.tidy()
    }
}

/// The look every video player shares, `[video]`.
pub fn video_look(settings: &str) -> Settings {
    section(settings, "video", Settings::video_factory()).tidy()
}

/// One section's values over `s`.
pub fn section(text: &str, name: &str, mut s: Settings) -> Settings {
    for (key, value) in ini::entries(text, name) {
        s.apply(&key, value);
    }
    s
}

/// Settings text brought back from a copy, without a profiles folder that isn't on a drive of this PC: a network address
/// there would have Phosphor contact that computer. Also gives the folder left out.
pub fn without_remote_profiles(text: &str) -> (String, Option<String>) {
    let mut section = String::new();
    let mut dropped = None;
    let mut out = String::new();
    for raw in text.split_inclusive('\n') {
        let line = trim(raw);
        if let Some(name) = ini::section_name(line) {
            section = name;
        } else if section == "paths"
            && let Some((key, dir)) = line.split_once('=')
            && lower(trim(key)) == "profiles"
        {
            let dir = trim(dir);
            if !dir.is_empty() && !on_drive(dir) {
                dropped = Some(dir.to_string());
                continue;
            }
        }
        out += raw;
    }
    (out, dropped)
}

/// `X:\...`
pub fn on_drive(dir: &str) -> bool {
    matches!(dir.as_bytes(), [letter, b':', b'\\' | b'/', ..] if letter.is_ascii_alphabetic())
}
