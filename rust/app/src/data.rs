//! Everything the app keeps in its folder: the settings file, the lists of programs and the games' own settings.

use std::path::{Path, PathBuf};
use std::{fs, io};

use appkit::fsx;
use appkit::portable::Home;
use appkit::settings::{Loaded, Store, set_aside};
use appkit::theme::{Mode, text_stop};
use phosphor_core::game_filter;
use phosphor_core::games::{GameList, List};
use phosphor_core::hotkeys::Hotkeys;
use phosphor_core::ini;
use phosphor_core::profiles::{self, Folders, without_remote_profiles};
use phosphor_core::settings::{DEFAULT_FILE, Settings};
use phosphor_core::suggest;
use windows::Win32::Foundation::HWND;

/// Sections of the settings file that aren't a game's.
pub const DEFAULTS: &str = "default";
pub const VIDEO: &str = "video";

/// The Options tab's choices, `[app]` in the settings file.
#[derive(Clone, Debug, PartialEq)]
pub struct Choices {
    pub close_to_tray: bool,
    pub start_in_tray: bool,
    pub oled_care: bool,
    /// The Videos tab and everything on it.
    pub videos: bool,
    pub players: bool,
    pub screen: bool,
    pub old_games: bool,
    pub suggest: bool,
    /// Settings sections with a "Not now" for their suggestion.
    pub suggest_off: Vec<String>,
    pub not_games: String,
    /// `not_games`, one name each.
    pub not_game_names: Vec<String>,
    pub author: String,
}

impl Choices {
    pub fn read(text: &str) -> Choices {
        let get = |key| ini::value(text, "app", key);
        let not_games = get("not_games").to_string();
        Choices {
            close_to_tray: get("close_to_tray") != "0",
            start_in_tray: get("start_in_tray") != "0",
            oled_care: get("oled_care") != "0",
            videos: get("videos") == "1",
            players: get("video_players") != "0",
            screen: get("exp.screen_filter") == "1",
            old_games: get("exp.old_games") == "1",
            suggest: get("suggest_presets") != "0",
            suggest_off: suggest::parse_off_list(get("suggest_off")),
            not_game_names: game_filter::names(&not_games),
            not_games,
            author: get("preset_author").to_string(),
        }
    }
    /// Players get the filter.
    pub fn players_on(&self) -> bool {
        self.videos && self.players
    }
}

/// Theme and text size.
pub fn look(text: &str) -> (Mode, u32) {
    let get = |key| ini::value(text, "app", key).parse::<i64>().ok();
    let mode = match get("theme") {
        Some(1) => Mode::Light,
        Some(2) => Mode::Windows,
        _ => Mode::Dark,
    };
    (mode, get("text_size").and_then(text_stop).unwrap_or(100))
}

/// Whether a text can be Phosphor's settings file.
pub fn valid(text: &str) -> bool {
    text.lines()
        .filter_map(|l| ini::section_name(l.trim()))
        .any(|s| [DEFAULTS, VIDEO, "app", "hotkeys", "paths"].contains(&s.as_str()))
}

pub struct Data {
    pub home: Home,
    pub folders: Folders,
    pub games: GameList,
    pub players: GameList,
    pub screen_apps: GameList,
    pub choices: Choices,
    pub keys: Hotkeys,
    pub text: String,
    store: Store,
    /// Lists that couldn't be read at the start, because another program held them: read again before they are written.
    unread: Vec<List>,
    /// The last save failed: what the banner says until one works.
    pub trouble: Option<String>,
    /// The app is being removed: nothing is written any more.
    pub frozen: bool,
}

/// Nothing in it, or only zeros: what a power cut can leave.
fn is_blank(file: &Path) -> io::Result<bool> {
    Ok(fs::read(file)?.iter().all(|b| b.is_ascii_whitespace() || *b == 0))
}

/// Brings back lists that are gone or empty, and empty profiles, from the settings copy, before anything reads or copies
/// them. `phosphor.ini` itself is the shared code's to bring back.
fn mend(data: &Path, profiles: &Path, copy: &Path) {
    let good = |file: &Path| is_blank(file).is_ok_and(|blank| !blank);
    let bring = |from: PathBuf, to: &Path| {
        if good(&from) && let Ok(bytes) = fs::read(&from) {
            _ = fsx::write_replace(to, &bytes);
        }
    };
    for list in [List::Games, List::Players, List::ScreenApps] {
        let file = data.join(list.file());
        if !file.exists() || is_blank(&file).unwrap_or(false) {
            bring(copy.join(list.file()), &file);
        }
    }
    for entry in fs::read_dir(profiles).into_iter().flatten().flatten() {
        let ini = entry.path().extension().is_some_and(|e| e.eq_ignore_ascii_case("ini"));
        if ini && is_blank(&entry.path()).unwrap_or(false) {
            bring(copy.join("Profiles").join(entry.file_name()), &entry.path());
        }
    }
}

/// None: it is there, but Windows can't open it.
fn read_list(data: &Path, l: List) -> Option<GameList> {
    match fsx::read_limited(&data.join(l.file()), 4 << 20) {
        Ok(bytes) => Some(GameList::parse(l, &bytes)),
        Err(fsx::ReadError::Missing) => Some(GameList::new(l)),
        Err(_) => None,
    }
}

/// A profile Phosphor wrote, not another program's file with the same ending.
fn is_profile(file: &Path) -> bool {
    file.extension().is_some_and(|e| e.eq_ignore_ascii_case("ini"))
        && fsx::read_limited(file, 1 << 20).is_ok_and(|b| {
            let text = fsx::decode_text(&b);
            text.starts_with("; Phosphor profile for ")
                || text.lines().any(|l| ini::section_name(l.trim_start_matches('\u{feff}')).is_some_and(|s| s == "profile"))
        })
}

/// Profiles in a folder the person picked, copied to a `Profiles` folder that goes with the settings.
fn gather_profiles(from: &Path, to: &Path) -> io::Result<()> {
    for f in fs::read_dir(from).into_iter().flatten().flatten().filter(|f| is_profile(&f.path())) {
        let (to_file, text) = (to.join(f.file_name()), fs::read(f.path())?);
        if fs::read(&to_file).ok().as_ref() != Some(&text) {
            fs::create_dir_all(to)?;
            fsx::write_replace(&to_file, &text)?;
        }
    }
    Ok(())
}

/// Before the app is removed: profiles in a folder of the person's own go along when the settings are kept. That folder
/// itself is theirs and stays.
pub fn gather_for_uninstall(home: &Home) -> Result<(), String> {
    let folders = Folders::in_data(&home.data);
    let from = folders.profiles(&folders.read_settings());
    if same_path(&from, &folders.default_profiles) {
        return Ok(());
    }
    gather_profiles(&from, &folders.default_profiles)
        .map_err(|e| format!("Phosphor couldn't read your game profiles in {}: {}", from.display(), reason(&e)))
}

impl Data {
    pub fn new(home: Home, store: Store, settings: Option<String>) -> Data {
        let folders = Folders::in_data(&home.data);
        let profiles = folders.profiles(settings.as_deref().unwrap_or_default());
        if let Some(copy) = home.copy.clone().filter(|c| c.is_dir()) {
            mend(&home.data, &profiles, &copy);
            if !same_path(&profiles, &folders.default_profiles) {
                // Changes the copy missed, for example because its drive wasn't there. That folder may be a slow one.
                std::thread::spawn(move || gather_profiles(&profiles, &copy.join("Profiles")));
            }
        }
        let mut unread = Vec::new();
        let mut list = |l: List| {
            read_list(&folders.data, l).unwrap_or_else(|| {
                unread.push(l);
                GameList::new(l)
            })
        };
        let mut data = Data {
            games: list(List::Games),
            players: list(List::Players),
            screen_apps: list(List::ScreenApps),
            home,
            store,
            choices: Choices::read(""),
            keys: Hotkeys::default(),
            text: String::new(),
            unread: Vec::new(),
            trouble: None,
            frozen: false,
            folders,
        };
        data.unread = unread;
        match settings {
            Some(t) => data.adopt(t),
            None => {
                let text = DEFAULT_FILE.replace("\r\n", "\n").replace('\n', "\r\n");
                data.save(text);
            }
        }
        data
    }

    fn adopt(&mut self, text: String) {
        self.choices = Choices::read(&text);
        self.keys = Hotkeys::from_ini(&text);
        self.text = text;
    }

    fn save(&mut self, text: String) {
        if !self.frozen {
            let r = self.store.save(&text);
            self.note(r, "its settings file");
        }
        // Kept in memory also when the disk refuses it, so the app goes on as the person chose.
        self.adopt(text);
    }

    fn note(&mut self, r: io::Result<()>, what: &str) -> bool {
        self.trouble = r.as_ref().err().map(|e| trouble(what, e));
        r.is_ok()
    }

    /// Takes in changes made outside the app, in Notepad for example. True when there were some.
    pub fn refresh(&mut self) -> bool {
        let Some(Loaded::Text(t)) = self.store.changed() else { return false };
        self.adopt(t);
        true
    }

    pub fn write(&mut self, section: &str, values: &[(&str, Option<&str>)]) {
        self.refresh();
        let text = ini::set(&self.text, section, values);
        if text != self.text {
            self.save(text);
        }
    }
    /// Asks where to keep the settings copy.
    pub fn change_copy(&mut self, owner: Option<HWND>) {
        self.refresh();
        self.home.change_copy(owner, &mut self.store);
        let r = self.copy_outside_profiles();
        self.note(r, "the copy of its settings");
    }
    /// Profiles in a folder the person picked go into the settings copy too.
    fn copy_outside_profiles(&self) -> io::Result<()> {
        let from = self.profiles_folder();
        match &self.home.copy {
            Some(copy) if !same_path(&from, &self.folders.default_profiles) => gather_profiles(&from, &copy.join("Profiles")),
            _ => Ok(()),
        }
    }
    /// Settings came back from a folder on the first start. A profiles folder that isn't on a drive of this PC, or isn't
    /// there, is left out: the profiles came along and are in Phosphor's own folder now. Gives a folder on another
    /// computer, to tell the person.
    pub fn came_back(&mut self) -> Option<String> {
        let (text, remote) = without_remote_profiles(&self.text);
        if remote.is_some() {
            self.save(text);
        } else if !self.profiles_folder().is_dir() {
            self.write("paths", &[("profiles", None)]);
        }
        remote
    }
    /// The whole file, from another copy.
    pub fn replace(&mut self, text: String) {
        self.save(text);
    }
    /// A choice in `[app]`; an empty value takes the key out.
    pub fn choose(&mut self, key: &str, value: &str) {
        self.write("app", &[(key, Some(value).filter(|v| !v.is_empty()))]);
    }
    pub fn switch(&mut self, key: &str, on: bool) {
        self.choose(key, if on { "1" } else { "0" });
    }
    pub fn save_keys(&mut self, keys: Hotkeys) {
        let names = keys.all().map(|k| k.file_name());
        let values: Vec<_> = Hotkeys::KEYS.iter().zip(&names).map(|(k, n)| (*k, Some(n.as_str()))).collect();
        self.write("hotkeys", &values);
    }

    // ---- lists ----

    pub fn save_lists(&mut self) {
        for l in std::mem::take(&mut self.unread) {
            let Some(mut old) = read_list(&self.folders.data, l) else {
                self.unread.push(l);
                continue;
            };
            let list = match l {
                List::Games => &mut self.games,
                List::Players => &mut self.players,
                List::ScreenApps => &mut self.screen_apps,
            };
            for e in list.distinct() {
                if !old.has(&e.path) {
                    old.add(&e.path, &e.name, e.added);
                }
            }
            *list = old;
        }
        for list in [&self.games, &self.players, &self.screen_apps] {
            if self.unread.contains(&list.list) {
                self.trouble = Some(format!("Phosphor can't open {}. Another program may be using it.", list.list.file()));
                return;
            }
            let name = list.list.file();
            let file = self.folders.data.join(name);
            let text = list.text();
            if fs::read(&file).is_ok_and(|old| old == text.as_bytes()) || (list.is_empty() && !file.exists()) {
                continue;
            }
            if let Err(e) = fsx::write_replace(&file, text.as_bytes()) {
                self.trouble = Some(trouble(name, &e));
                return;
            }
            self.home.extra_changed(name);
        }
    }

    // ---- settings of a section: the defaults, the video look, a game ----

    pub fn load(&self, section: &str) -> Settings {
        match section {
            DEFAULTS => self.folders.load(""),
            VIDEO => profiles::video_look(&self.text),
            game => self.folders.load(game),
        }
    }
    /// What Phosphor came with, for the shared sections.
    pub fn factory(section: &str) -> Settings {
        if section == VIDEO { Settings::video_factory() } else { Settings::factory() }
    }
    pub fn save_shared(&mut self, section: &str, s: &Settings) {
        let values = s.values();
        let values: Vec<_> = values.iter().map(|(k, v)| (*k, v.as_deref())).collect();
        self.write(section, &values);
    }

    pub fn profiles_folder(&self) -> PathBuf {
        self.folders.profiles(&self.text)
    }
    fn profile(&self, section: &str) -> PathBuf {
        self.folders.profile(&self.text, section)
    }
    pub fn has_profile(&self, section: &str) -> bool {
        self.profile(section).is_file()
    }
    pub fn save_profile(&mut self, section: &str, s: &Settings) -> bool {
        let file = self.profile(section);
        let old = profiles::read(&file);
        let old = if old.is_empty() {
            format!("; Phosphor profile for {section}. Missing values come from [default] in phosphor.ini.\r\n")
        } else {
            old
        };
        let values = s.values();
        let values: Vec<_> = values.iter().map(|(k, v)| (*k, v.as_deref())).collect();
        let text = ini::set(&old, "profile", &values);
        let r = fs::create_dir_all(self.profiles_folder()).and_then(|()| fsx::write_replace(&file, text.as_bytes()));
        self.copied(&file);
        self.note(r, "this game's settings")
    }
    /// A file that goes with the settings copy changed.
    pub fn copied(&self, file: &Path) {
        if let Some(name) = file.strip_prefix(&self.folders.data).ok().and_then(Path::to_str) {
            self.home.extra_changed(name);
        } else if let Some(to) = self.outside_copy(file) {
            _ = fs::create_dir_all(to.with_file_name(""));
            _ = fs::read(file).and_then(|text| fsx::write_replace(&to, &text));
        }
    }
    /// Where the settings copy has a profile from a folder the person picked.
    fn outside_copy(&self, file: &Path) -> Option<PathBuf> {
        Some(self.home.copy.as_ref()?.join("Profiles").join(file.file_name()?))
    }
    /// Deletes a file of ours, in the settings copy too.
    pub fn delete(&self, file: &Path) -> io::Result<()> {
        match file.strip_prefix(&self.folders.data).ok().and_then(Path::to_str) {
            Some(name) => self.home.delete_extra(name),
            None => {
                if let Some(copy) = self.outside_copy(file) {
                    fsx::delete_file(&copy)?;
                }
                fsx::delete_file(file)
            }
        }
    }
    pub fn delete_profile(&mut self, section: &str) {
        let r = self.delete(&self.profile(section));
        self.note(r, "to its profiles folder");
    }
    /// A game's settings, and those of each console for an emulator.
    pub fn delete_profiles(&mut self, program: &str) {
        self.delete_profile(program);
        let head = format!("{program}@");
        for f in fs::read_dir(self.profiles_folder()).into_iter().flatten().flatten() {
            let name = f.file_name().to_string_lossy().to_ascii_lowercase();
            if name.starts_with(&head) && name.ends_with(".ini") {
                _ = self.delete(&f.path());
            }
        }
    }
    /// Copies the profiles to a folder the person picked, then uses it. The old ones stay where they are, and a
    /// profile that is there already stays as it is. In Phosphor's own folder those are from before the profiles moved
    /// out, so there the ones in use win.
    pub fn move_profiles(&mut self, to: &Path) -> io::Result<()> {
        let from = self.profiles_folder();
        let own = same_path(to, &self.folders.default_profiles);
        fs::create_dir_all(to)?;
        let probe = to.join(".phosphor-test.tmp");
        fsx::write_replace(&probe, b"")?;
        fsx::delete_file(&probe)?;
        for f in fs::read_dir(&from).into_iter().flatten().flatten() {
            let target = to.join(f.file_name());
            if !f.path().extension().is_some_and(|e| e.eq_ignore_ascii_case("ini")) || (target.exists() && !own) {
                continue;
            }
            let text = fs::read(f.path())?;
            if fs::read(&target).ok().as_ref() != Some(&text) {
                set_aside(&target, "previous")?;
                fsx::write_replace(&target, &text)?;
            }
        }
        let to = to.to_string_lossy();
        self.write("paths", &[("profiles", (!own).then_some(&*to))]);
        self.copy_outside_profiles()
    }
}

pub fn same_path(a: &Path, b: &Path) -> bool {
    a.as_os_str().eq_ignore_ascii_case(b.as_os_str())
}

fn trouble(what: &str, e: &io::Error) -> String {
    format!("Phosphor couldn't write {what}: {}", reason(e))
}

/// Why Windows refused, in words.
fn reason(e: &io::Error) -> &'static str {
    match e.kind() {
        io::ErrorKind::PermissionDenied => "Windows doesn't allow it there, or another program is using it.",
        io::ErrorKind::StorageFull => "the disk is full.",
        io::ErrorKind::NotFound => "the folder is gone.",
        io::ErrorKind::ReadOnlyFilesystem => "the disk is read-only.",
        _ => "Windows refused.",
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn choices_and_look() {
        let c = Choices::read("[app]\nvideos = 1\nclose_to_tray=0\nnot_games=a.exe; b.exe\n");
        assert!(c.videos && !c.close_to_tray && c.start_in_tray && c.players_on() && !c.old_games);
        assert_eq!(c.not_game_names, ["a.exe", "b.exe"]);
        assert_eq!(look("[app]\ntheme=2\ntext_size=125\n"), (Mode::Windows, 125));
        assert_eq!(look("[app]\ntheme=9\ntext_size=1\n"), (Mode::Dark, look("").1));
    }

    #[test]
    fn only_phosphors_own_file_is_valid() {
        assert!(valid(DEFAULT_FILE) && valid("[app]\nvideos=1") && valid("; x\n[Default]\n"));
        assert!(!valid("") && !valid("hello") && !valid("[boot loader]\ntimeout=30"));
    }

    #[test]
    fn a_list_that_cannot_be_read_is_not_an_empty_one() {
        let dir = std::env::temp_dir().join(format!("phosphor-lists-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        assert!(read_list(&dir, List::Games).unwrap().is_empty());
        // Stands in for a file another program holds: Windows can't open a folder as a file either.
        fs::create_dir_all(dir.join("games.txt")).unwrap();
        assert!(read_list(&dir, List::Games).is_none());
        fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn empty_files_come_back_from_the_copy() {
        let root = std::env::temp_dir().join(format!("phosphor-mend-{}", std::process::id()));
        let (data, copy) = (root.join("Data"), root.join("Copy"));
        for d in [&data, &copy] {
            fs::create_dir_all(d.join("Profiles")).unwrap();
        }
        let write = |dir: &Path, name: &str, text: &str| fs::write(dir.join(name), text).unwrap();
        let read = |dir: &Path, name: &str| fs::read_to_string(dir.join(name)).unwrap();
        write(&copy, "games.txt", "1\tC:\\a.exe\tA\n");
        write(&copy, "players.txt", "older");
        write(&copy, "Profiles/a.exe.ini", "[profile]\nglow=0.1\n");
        write(&copy, "Profiles/removed.exe.ini", "[profile]\n");
        write(&data, "games.txt", "\0\0\0\0");
        write(&data, "players.txt", "newer");
        write(&data, "Profiles/a.exe.ini", "");
        mend(&data, &data.join("Profiles"), &copy);
        assert_eq!(read(&data, "games.txt"), read(&copy, "games.txt"));
        assert_eq!(read(&data, "players.txt"), "newer");
        assert_eq!(read(&data, "Profiles/a.exe.ini"), read(&copy, "Profiles/a.exe.ini"));
        // A profile that is gone was deleted on purpose.
        assert!(!data.join("Profiles/removed.exe.ini").exists());
        fs::remove_dir_all(root).unwrap();
    }
}
