//! Everything the app keeps lives in `Data` next to its exe. Outside that folder there are only things the user
//! agreed to: a copy of the settings, and the startup entry. Uninstall takes back all of it, file by file.

use std::fs;
use std::path::{Path, PathBuf};

use windows::Win32::Foundation::HWND;

use crate::AppInfo;
use crate::dialog::{self, CANCEL, Dialog, OK};
use crate::fsx;
use crate::settings::{self, Loaded, SIDE_FILES, Store, side_name};
use crate::sys;
use crate::theme::{self, Mode};
use crate::ui::Kind;
use crate::update;
use crate::window;

const RUN: &str = "Software\\Microsoft\\Windows\\CurrentVersion\\Run";
/// Where Windows notes that the user switched a startup entry off in Settings or Task Manager.
const RUN_STATE: &str = "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
const COPY_NOTE: &str = "backup.txt";
/// Shows that a folder named Data belongs to this app and not to another program.
const OWNER_NOTE: &str = "about this folder.txt";
const RUN_NOTE: &str = "startup.txt";
/// Commands every app's hidden window understands.
pub const CMD_EXIT: u32 = 105;

/// What the shared start needs from the app.
#[derive(Clone, Copy)]
pub struct Hooks {
    /// Whether a text can be this app's settings.
    pub valid: fn(&str) -> bool,
    /// Theme and text size in the settings, so the first question already has the right look.
    pub look: fn(&str) -> (Mode, u32),
    /// Uninstall, after the user agreed: undo what the app changed outside its folder. An error text stops it.
    pub revert: fn(&Home) -> Result<(), String>,
}

/// The app's folder.
pub struct Home {
    pub info: &'static AppInfo,
    pub exe: PathBuf,
    pub dir: PathBuf,
    pub data: PathBuf,
    /// Folder with the copy of the settings.
    pub copy: Option<PathBuf>,
    hooks: Hooks,
}

/// Result of [`start`].
pub struct Started {
    pub home: Home,
    pub store: Store,
    /// The settings, or None: write defaults with [`Store::save`].
    pub settings: Option<String>,
    /// Started by Windows at sign-in: stay in the tray and ask nothing.
    pub autostart: bool,
    /// Just updated.
    pub updated: bool,
    _single: sys::SingleInstance,
}

/// First thing in `main`: handles the command line, a second start, the first-run questions and the settings file.
/// None: nothing more to do, end the program.
pub fn start(info: &'static AppInfo, hooks: Hooks) -> Option<Started> {
    let args: Vec<String> = std::env::args_os().skip(1).map(|a| a.to_string_lossy().into_owned()).collect();
    let has = |a: &str| args.iter().any(|x| x.eq_ignore_ascii_case(a));
    let mut home = Home::new(info, sys::exe_path(), hooks);
    crate::crash::install(info.title(), home.data.clone());
    home.read_copy_note();
    let mut store = home.store();
    if let Loaded::Text(t) = store.load() {
        let (mode, size) = (hooks.look)(&t);
        theme::set(mode, size);
    } else {
        theme::set(Mode::Dark, 100);
    }
    theme::apply_to_menus();

    if has("--uninstall") {
        // The question comes first: after Cancel a running copy goes on as before.
        home.remove(None, true);
        return None;
    }
    let (autostart, updated) = (has("/autostart"), has("/updated"));
    let Some(single) = sys::SingleInstance::take(&info.mutex(), if updated { 10_000 } else { 0 }) else {
        window::wake_running(info);
        return None;
    };
    if !home.prepare(autostart) {
        return None;
    }
    update::clean_up(info, &home.dir, &home.data);
    let mut store = home.store();
    let settings = home.load_settings(&mut store, autostart);
    if let Some(t) = &settings {
        let (mode, size) = (hooks.look)(t);
        theme::set(mode, size);
    }
    home.sync_autostart();
    Some(Started { home, store, settings, autostart, updated, _single: single })
}

impl Home {
    pub fn new(info: &'static AppInfo, exe: PathBuf, hooks: Hooks) -> Home {
        let dir = exe.parent().map(Path::to_path_buf).unwrap_or_default();
        Home { info, data: dir.join("Data"), dir, exe, copy: None, hooks }
    }

    fn settings_file(&self) -> PathBuf {
        self.data.join(self.info.settings_file)
    }
    fn store(&self) -> Store {
        Store::new(self.settings_file(), self.copy.clone(), self.hooks.valid)
    }
    fn tell(&self, owner: Option<HWND>, heading: &str, text: &str) {
        dialog::info(owner, self.info.name, heading, text);
    }

    /// Makes `Data` and asks the first-run questions. False: the folder can't be used.
    fn prepare(&mut self, quiet: bool) -> bool {
        let there = self.data.is_dir();
        let fresh = !there || fs::read_dir(&self.data).is_ok_and(|mut d| d.next().is_none());
        if !fresh && !self.is_our_data() {
            if !quiet {
                let text = format!(
                    "{} keeps its settings in a folder named Data next to it, and the one here belongs to another \
                     program:\n{}\n\nMove {} to a folder of its own and start it again.",
                    self.info.name,
                    self.data.display(),
                    self.info.exe()
                );
                self.tell(None, "This folder is used by another program", &text);
            }
            return false;
        }
        if (!there && fs::create_dir(&self.data).is_err()) || !can_write(&self.data) {
            if !there {
                fsx::remove_if_empty(&self.data);
            }
            if !quiet {
                let text = format!(
                    "{} can't write to this folder:\n{}\n\nMove it somewhere writable, such as Documents, and start it again.",
                    self.info.name,
                    self.dir.display()
                );
                self.tell(None, "This folder is read-only", &text);
            }
            return false;
        }
        let note = self.data.join(OWNER_NOTE);
        if !note.exists() {
            _ = fs::write(&note, self.owner_note());
        }
        if fresh && !quiet {
            let from_copy = self.ask_restore();
            if !from_copy {
                self.ask_copy(None);
            }
        }
        true
    }

    fn owner_note(&self) -> String {
        format!("Settings and data of {}. Uninstall in the app removes them.\r\n", self.info.id)
    }

    /// Never use, change or later delete another program's files because its folder has the same name.
    fn is_our_data(&self) -> bool {
        fsx::holds_text(&self.data.join(OWNER_NOTE), &self.owner_note()) || self.good_settings(&self.data).is_some()
    }

    /// Loads the settings; offers the copy when the file is gone or damaged.
    fn load_settings(&self, store: &mut Store, quiet: bool) -> Option<String> {
        let problem = match store.load() {
            Loaded::Text(t) => return Some(t),
            Loaded::Missing => "The settings file is gone.",
            Loaded::Damaged => {
                "The settings file is empty or damaged. It is kept as a separate file in the Data folder."
            }
            Loaded::Unreadable => "Windows can't open the settings file. Another program may be using it.",
        };
        let copy = store.from_copy()?;
        // Unattended: use the copy's settings for now without asking. Nothing on the disk changes.
        if !quiet {
            let d = Dialog::new(self.info.name, "Use the saved copy of your settings?", problem)
                .choice(OK, "Use the saved copy", &self.copy_text(), Kind::Normal)
                .choice(CANCEL, "Start with default settings", "The copy is kept.", Kind::Normal)
                .default(OK);
            if d.show(None).id != OK {
                // The defaults must not replace the only good copy.
                if let Some(c) = store.file().file_name().and_then(|n| Some(self.copy.as_ref()?.join(n))) {
                    _ = settings::set_aside(&c, "previous");
                }
                return None;
            }
            _ = store.save(&copy);
        }
        Some(copy)
    }

    fn copy_text(&self) -> String {
        self.copy.as_ref().map(|c| format!("In {}", c.display())).unwrap_or_default()
    }

    // ---- first run ----

    /// Folders that may hold settings of this app, or of `import_from` apps (never written to).
    fn saved_places(&self) -> Vec<PathBuf> {
        let names = std::iter::once(self.info.id).chain(self.info.import_from.iter().copied());
        let mut out = Vec::new();
        for n in names {
            for base in [sys::appdata(), sys::documents()].into_iter().flatten() {
                out.push(base.join(format!("{n} Settings")));
            }
        }
        // An older or renamed copy unzipped next to this one.
        if let Some(parent) = self.dir.parent() {
            for n in self.info.import_from {
                out.push(parent.join(n).join("Data"));
            }
        }
        out.retain(|d| self.good_settings(d).is_some());
        out
    }

    fn good_settings(&self, dir: &Path) -> Option<String> {
        match Store::new(dir.join(self.info.settings_file), None, self.hooks.valid).load() {
            Loaded::Text(t) => Some(t),
            _ => None,
        }
    }

    /// Finds settings in a folder the user picked: there, or in the folders this app and its relatives make. The
    /// source is only read.
    pub fn find_settings(&self, picked: &Path) -> Option<(PathBuf, String)> {
        let mut dirs = vec![picked.to_path_buf(), picked.join("Data")];
        for n in std::iter::once(self.info.id).chain(self.info.import_from.iter().copied()) {
            dirs.push(picked.join(format!("{n} Settings")));
            dirs.push(picked.join(n).join("Data"));
        }
        dirs.into_iter().find_map(|d| self.good_settings(&d).map(|t| (d, t)))
    }

    /// True when settings were restored from this app's own copy, which then stays the copy.
    fn ask_restore(&mut self) -> bool {
        let found = self.saved_places();
        let text = if found.is_empty() {
            "Restore settings from an earlier copy, or start fresh."
        } else {
            "Saved settings found. Restore them, pick another folder, or start fresh."
        };
        let (browse, fresh) = (100 + found.len() as i32, 101 + found.len() as i32);
        let mut d = Dialog::new(self.info.name, "Restore saved settings?", text);
        for (i, dir) in found.iter().enumerate() {
            let detail = format!("Saved earlier in {}", dir.display());
            d = d.choice(100 + i as i32, "Restore my settings", &detail, Kind::Normal);
        }
        let file = self.info.settings_file;
        d = d
            .choice(browse, "Restore from a folder...", &format!("Choose the folder with {file}"), Kind::Normal)
            .choice(fresh, "Start fresh", "Use the default settings", Kind::Normal)
            .default(if found.is_empty() { fresh } else { 100 })
            .cancel(fresh);
        let id = d.show(None).id;
        if id == fresh {
            return false;
        }
        let picked = if id == browse {
            let title = format!("Choose the folder with {file}");
            sys::pick_folder(None, &title).and_then(|p| {
                let f = self.find_settings(&p);
                if f.is_none() {
                    self.tell(None, "No saved settings found", &format!("No {file} there. Starting with defaults."));
                }
                f
            })
        } else {
            found.get((id - 100) as usize).and_then(|d| Some((d.clone(), self.good_settings(d)?)))
        };
        let Some((dir, text)) = picked else {
            return false;
        };
        if fsx::write_replace(&self.settings_file(), text.as_bytes()).is_err() {
            return false;
        }
        _ = self.copy_extras(&dir, &self.data);
        // Only a folder this app made itself goes on as its copy.
        let own = self.is_copy_folder(&dir);
        if own {
            self.write_copy_note(Some(dir));
        }
        own
    }

    /// Asks where to keep a copy of the settings. Also for a button in the app.
    pub fn ask_copy(&mut self, owner: Option<HWND>) {
        let own = sys::appdata().map(|a| a.join(self.info.copy_folder()));
        let mut d = Dialog::new(
            self.info.name,
            "Keep a copy of your settings outside this folder?",
            "Updated whenever settings change. Restore it later in a new copy.",
        );
        if let Some(o) = &own {
            let detail = format!("Survives deleting this folder. Saved in {}", o.display());
            d = d.choice(100, "Keep a copy in my user folder (recommended)", &detail, Kind::Normal);
        }
        let d = d
            .choice(101, "Keep a copy in a folder I choose...", "An app folder is created inside.", Kind::Normal)
            .choice(
                102,
                "No copy (default)",
                "Everything stays here. Deleting the folder removes the app.",
                Kind::Normal,
            )
            .default(102)
            .cancel(102);
        let to = match d.show(owner).id {
            100 => own,
            101 => sys::pick_folder(owner, "Choose where to keep the copy. An app folder is created inside.")
                .map(|p| p.join(self.info.copy_folder())),
            _ => None,
        };
        let Some(to) = to else { return };
        // Settings from another time are there: they stay, under another name.
        let mut s = self.store();
        s.load();
        match s.set_copy(Some(to.clone())) {
            Ok(()) => {
                _ = self.copy_extras(&self.data, &to);
                self.write_copy_note(Some(to));
            }
            Err(_) => self.tell(owner, "Couldn't keep a copy there", &format!("{}", to.display())),
        }
    }

    // ---- where the copy is ----

    fn is_copy_folder(&self, dir: &Path) -> bool {
        let ours = self.info.copy_folder();
        dir.is_absolute() && dir.file_name().is_some_and(|n| n.eq_ignore_ascii_case(&ours))
    }

    /// `backup.txt` is a text file anyone can change, so a folder with another name is not believed.
    fn read_copy_note(&mut self) {
        let text = fsx::read_limited(&self.data.join(COPY_NOTE), 64 << 10).map(|b| fsx::decode_text(&b));
        self.copy = text.ok().and_then(|t| {
            let path = t.lines().filter_map(settings::split_line).find(|(k, _)| *k == "Path")?.1;
            Some(PathBuf::from(path)).filter(|p| self.is_copy_folder(p))
        });
    }

    fn write_copy_note(&mut self, dir: Option<PathBuf>) {
        let note = self.data.join(COPY_NOTE);
        match &dir {
            Some(d) => {
                let text = format!(
                    "A copy of {} is kept in this folder each time settings change.\r\nDelete this file to stop that. \
                     Uninstall removes the copy if you pick \"delete everything\".\r\n\r\nPath = {}\r\n",
                    self.info.settings_file,
                    d.display()
                );
                _ = fsx::write_replace(&note, text.as_bytes());
            }
            None => _ = fsx::delete_file(&note),
        }
        self.copy = dir;
    }

    // ---- Start with Windows ----

    fn run_exe(&self) -> Option<PathBuf> {
        let v = sys::reg_text(RUN, self.info.id)?;
        let exe = match v.strip_prefix('"') {
            Some(rest) => rest.split('"').next().unwrap_or(""),
            None => v.split(" /").next().unwrap_or(""),
        };
        Some(exe.into())
    }
    fn is_me(&self, exe: &Path) -> bool {
        exe.as_os_str().eq_ignore_ascii_case(self.exe.as_os_str())
    }

    /// Whether Windows starts this copy at sign-in. Off too when it was switched off in Windows Settings.
    pub fn autostart(&self) -> bool {
        let blocked = sys::reg_first_byte(RUN_STATE, self.info.id).is_some_and(|b| b & 1 == 1);
        !blocked && self.run_exe().is_some_and(|e| self.is_me(&e))
    }

    pub fn set_autostart(&self, on: bool) -> bool {
        let note = self.data.join(RUN_NOTE);
        if !on {
            if self.run_exe().is_some_and(|e| self.is_me(&e)) {
                sys::reg_delete(RUN, self.info.id);
                sys::reg_delete(RUN_STATE, self.info.id);
            }
            _ = fsx::delete_file(&note);
            return true;
        }
        let command = format!("\"{}\" /autostart", self.exe.display());
        if !sys::reg_set_text(RUN, self.info.id, &command) {
            return false;
        }
        sys::reg_delete(RUN_STATE, self.info.id);
        let text = format!(
            "Start with Windows is on. This is the only change made outside this folder:\r\n  \
             Registry value: HKEY_CURRENT_USER\\{RUN}\\{}\r\n  Command: {command}\r\nTurn it off in the app, in \
             Windows Settings > Apps > Startup, or with Uninstall.\r\n",
            self.info.id
        );
        _ = fsx::write_replace(&note, text.as_bytes());
        true
    }

    /// For the switch: turns it off at once, asks before turning it on.
    pub fn toggle_autostart(&self, owner: Option<HWND>) {
        if self.autostart() {
            self.set_autostart(false);
            return;
        }
        let name = self.info.name;
        let text = format!(
            "Adds {name} to the apps Windows starts at sign-in. It is the only change made outside this folder. Turn it \
             off here, in Windows Settings > Apps > Startup, or with Uninstall.\n\nKeep the folder on this PC's own \
             drive so it is there at sign-in."
        );
        let yes = Dialog::new(name, "Start with Windows?", &text)
            .button(CANCEL, "Cancel", Kind::Normal)
            .button(100, "Start with Windows", Kind::Primary)
            .show(owner);
        if yes.id == 100 && !self.set_autostart(true) {
            self.tell(owner, "Couldn't turn it on", "Windows refused the change. A policy on this PC may block it.");
        }
    }

    /// At every start: follows a moved folder and removes the entry of a deleted one.
    fn sync_autostart(&self) {
        let noted = self.data.join(RUN_NOTE).is_file();
        match self.run_exe() {
            None if noted => _ = fsx::delete_file(&self.data.join(RUN_NOTE)),
            None => {}
            Some(e) if self.is_me(&e) => {
                if !noted {
                    let blocked = !self.autostart();
                    if !blocked {
                        self.set_autostart(true);
                    }
                }
            }
            // Noted here, but it points to a file that is gone: this folder was moved.
            Some(e) if !e.exists() => {
                if noted {
                    self.set_autostart(true);
                } else {
                    sys::reg_delete(RUN, self.info.id);
                }
            }
            Some(_) => {}
        }
    }

    // ---- uninstall ----

    /// Every file the app may have made, by exact name.
    fn own_files(&self) -> Vec<PathBuf> {
        let file = self.settings_file();
        let mut out = vec![file.clone(), fsx::with_suffix(&file, ".tmp")];
        out.extend((1..=SIDE_FILES).map(|n| side_name(&file, "unreadable", n)));
        for f in [OWNER_NOTE, COPY_NOTE, RUN_NOTE, crate::crash::FILE, update::FILE, "write-test.tmp"] {
            out.push(self.data.join(f));
            out.push(self.data.join(format!("{f}.tmp")));
        }
        for f in self.info.data_files {
            out.extend(matching(&self.data, f.trim_start_matches('+')));
            out.extend(matching(&self.data, &format!("{}.tmp", f.trim_start_matches('+'))));
        }
        for (name, text) in self.info.shipped {
            // Programs are not here: they may be in use, see `delete_programs`.
            let p = self.dir.join(name);
            if fsx::holds_text(&p, text) {
                out.push(p);
            }
        }
        out.retain(|p| fs::symlink_metadata(p).is_ok());
        out
    }

    /// Asks, then removes the app. True: it is gone (the exe goes as soon as the program ends). Then exit at once and
    /// save nothing more.
    pub fn uninstall(&self, owner: Option<HWND>) -> bool {
        self.remove(owner, false)
    }

    /// `other_copy`: this program was started only to uninstall, and the app may be running.
    fn remove(&self, owner: Option<HWND>, other_copy: bool) -> bool {
        let name = self.info.name;
        let settings = self.settings_file();
        let have = settings.is_file();
        let text = format!("Removes {name}, its settings, its startup entry and its files.");
        let mut d = Dialog::new(name, "Uninstall?", &text);
        d = if have {
            d.choice(
                100,
                "Uninstall and keep my settings",
                "Saved to a folder you choose. Restore them later.",
                Kind::Normal,
            )
            .choice(
                101,
                "Uninstall and delete everything",
                "Also deletes the outside settings copy, if any.",
                Kind::Danger,
            )
        } else {
            d.button(101, "Uninstall", Kind::Danger)
        };
        let keep = match d.button(CANCEL, "Cancel", Kind::Normal).default(CANCEL).show(owner).id {
            100 => true,
            101 => false,
            _ => return false,
        };

        let mut kept = None;
        if keep {
            let to = match &self.copy {
                Some(c) => Some(c.clone()),
                None => sys::pick_folder(owner, "Choose where to keep your settings. An app folder is created inside.")
                    .map(|p| p.join(self.info.copy_folder())),
            };
            let Some(to) = to else { return false };
            if let Err(e) = self.keep_settings(&to) {
                let text = format!("Couldn't save the settings to:\n{}\n{e}\n\nNothing was removed.", to.display());
                self.tell(owner, "Saving settings failed", &text);
                return false;
            }
            kept = Some(to);
        }

        if let Err(why) = (self.hooks.revert)(self) {
            self.tell(owner, "Nothing was removed", &why);
            return false;
        }
        if other_copy {
            self.close_running();
        }
        // A download that still runs would write into the folder that is being removed.
        update::stop();
        self.set_autostart(false);
        let mut left = Vec::new();
        if !keep && let Some(c) = &self.copy {
            let f = c.join(self.info.settings_file);
            let extras = self.info.data_files.iter().filter_map(|f| f.strip_prefix('+'));
            let side = (1..=SIDE_FILES).map(|n| side_name(&f, "previous", n));
            let extras: Vec<PathBuf> = extras.flat_map(|f| matching(c, f)).collect();
            for p in std::iter::once(f.clone()).chain(side).chain(extras.iter().cloned()) {
                if fsx::delete_file(&p).is_err() {
                    left.push(p);
                }
            }
            for p in &extras {
                p.parent().map(fsx::remove_if_empty);
            }
            fsx::remove_if_empty(c);
        }
        left.extend(self.delete_files(owner));

        let mut text = match &kept {
            Some(k) => format!("Your settings are kept in:\n{}", k.display()),
            None => "Nothing was kept.".to_string(),
        };
        let heading = if left.is_empty() {
            format!("{name} has been removed")
        } else {
            text += "\n\nThese files are still there. Delete them yourself when no program uses them:";
            left.iter().for_each(|p| text += &format!("\n{}", p.display()));
            format!("{name} is removed, except for some files")
        };
        self.tell(owner, &heading, &text);
        self.delete_exe();
        true
    }

    // ---- files that belong to the settings: `data_files` that start with "+" ----

    /// Copies them from one folder to another. Files there that are the same or newer stay.
    fn copy_extras(&self, from: &Path, to: &Path) -> std::io::Result<()> {
        for f in self.info.data_files.iter().filter_map(|f| f.strip_prefix('+')) {
            for p in matching(from, f) {
                if let Ok(rel) = p.strip_prefix(from) {
                    copy_if_newer(&p, &to.join(rel))?;
                }
            }
        }
        Ok(())
    }
    /// Call after writing such a file (name relative to `Data`), so the settings copy has it too. False when that
    /// failed.
    pub fn extra_changed(&self, name: &str) -> bool {
        let Some(c) = &self.copy else { return true };
        copy_if_newer(&self.data.join(name), &c.join(name)).is_ok()
    }
    /// Deletes such a file (name relative to `Data`), also from the settings copy.
    pub fn delete_extra(&self, name: &str) -> std::io::Result<()> {
        if let Some(c) = &self.copy {
            fsx::delete_file(&c.join(name))?;
        }
        fsx::delete_file(&self.data.join(name))
    }

    /// Copies the settings file as it is, even one this version can't read.
    fn keep_settings(&self, to: &Path) -> std::io::Result<()> {
        let file = to.join(self.info.settings_file);
        let data = fs::read(self.settings_file())?;
        fs::create_dir_all(to)?;
        if fs::read(&file).is_ok_and(|old| old != data) {
            settings::set_aside(&file, "previous")?;
        }
        fsx::write_replace(&file, &data)?;
        self.copy_extras(&self.data, to)
    }

    /// Files next to the exe that are ours by their name alone. Another program may still use one; what can't be
    /// deleted now is left to the hidden command line.
    fn programs(&self) -> impl Iterator<Item = &'static str> {
        self.info.shipped.iter().filter(|s| s.1.is_empty()).map(|s| s.0)
    }

    /// Deletes the app's own files and returns the ones the user chose to skip.
    fn delete_files(&self, owner: Option<HWND>) -> Vec<PathBuf> {
        let mut left = Vec::new();
        fsx::remove_work_folder(&self.data.join(update::FOLDER));
        for p in self.own_files() {
            while fsx::delete_file(&p).is_err() {
                let text = format!("{}\n\nIt may be in use. Close it and try again.", p.display());
                let d = Dialog::new(self.info.name, "Couldn't delete a file", &text)
                    .button(CANCEL, "Skip this file", Kind::Normal)
                    .button(100, "Try again", Kind::Primary);
                if d.show(owner).id != 100 {
                    left.push(p.clone());
                    break;
                }
            }
        }
        for f in self.info.data_files {
            let mut folder = Path::new(f.trim_start_matches('+')).parent();
            while let Some(d) = folder.filter(|d| !d.as_os_str().is_empty()) {
                fsx::remove_if_empty(&self.data.join(d));
                folder = d.parent();
            }
        }
        for name in self.programs() {
            _ = fsx::delete_file(&self.dir.join(name));
        }
        left
    }

    /// Ends another running copy of this app.
    fn close_running(&self) {
        let class = self.info.tray_class();
        if let Some(h) = sys::find_window(&class) {
            sys::post(h, windows::Win32::UI::WindowsAndMessaging::WM_COMMAND, CMD_EXIT as usize, 0);
        }
        for _ in 0..50 {
            if sys::find_window(&class).is_none() {
                break;
            }
            std::thread::sleep(std::time::Duration::from_millis(100));
        }
    }

    /// A program can't delete itself while it runs: a hidden command line waits for it to end, deletes the exe and
    /// then the folders if they are empty (`rd` without `/s`). The paths travel as variables that are filled in
    /// after the line is read, so signs such as % and & in a folder name mean nothing.
    fn delete_exe(&self) {
        // Programs that are still in use: once more every 10 seconds for 10 minutes. Their names are part of this
        // app, not input.
        let later: String = self
            .programs()
            .filter(|n| self.dir.join(n).exists())
            .map(|n| {
                let file = format!("\"!APP_DIR!\\{n}\"");
                format!("(for /l %i in (1,1,60) do @if exist {file} (del /f /q {file} >nul 2>&1 & if exist {file} ping -n 11 127.0.0.1 >nul)) & ")
            })
            .collect();
        let line = format!(
            "/d /v:on /s /c \"ping -n 3 127.0.0.1 >nul & del /f /q \"!APP_EXE!\" >nul 2>&1 & \
             (if exist \"!APP_EXE!\" (ping -n 6 127.0.0.1 >nul & del /f /q \"!APP_EXE!\" >nul 2>&1)) & {later}\
             rd \"!APP_DATA!\" >nul 2>&1 & rd \"!APP_DIR!\" >nul 2>&1\""
        );
        let Some(system) = sys::system_folder() else {
            return;
        };
        let env: [(&str, &Path); 3] = [("APP_EXE", &self.exe), ("APP_DATA", &self.data), ("APP_DIR", &self.dir)];
        _ = sys::start(&system.join("cmd.exe"), &line, &env, true, Some(&system));
    }
}

/// The file with this name in `base`, or for `folder\\*.ext` the files of that kind in the folder. No links.
fn matching(base: &Path, pattern: &str) -> Vec<PathBuf> {
    let Some((folder, ext)) = pattern.split_once("\\*.") else { return vec![base.join(pattern)] };
    let dir = base.join(folder);
    if fsx::is_link(&dir) {
        return Vec::new();
    }
    let ext = format!(".{}", ext.to_lowercase());
    let of_kind = |p: &PathBuf| {
        let name = p.file_name().map(|n| n.to_string_lossy().to_lowercase());
        name.is_some_and(|n| ext == ".*" || n.len() > ext.len() && n.ends_with(&ext)) && p.is_file() && !fsx::is_link(p)
    };
    fs::read_dir(&dir).into_iter().flatten().flatten().map(|e| e.path()).filter(of_kind).collect()
}

fn copy_if_newer(from: &Path, to: &Path) -> std::io::Result<()> {
    let data = match fsx::read_limited(from, 4 << 20) {
        Ok(d) if !d.is_empty() => d,
        _ => return Ok(()),
    };
    if to.parent().is_some_and(fsx::is_link) {
        return Err(std::io::Error::other("the folder is a link"));
    }
    let time = |p: &Path| fs::metadata(p).and_then(|m| m.modified()).ok();
    let same = fs::read(to).is_ok_and(|old| old == data);
    if same || time(to).is_some_and(|t| Some(t) > time(from)) {
        return Ok(());
    }
    fs::create_dir_all(to.parent().unwrap_or(to))?;
    fsx::write_replace(to, &data)
}

fn can_write(dir: &Path) -> bool {
    let t = dir.join("write-test.tmp");
    let ok = fs::write(&t, b"x").is_ok();
    _ = fsx::delete_file(&t);
    ok
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::fsx::test_dir;

    static INFO: AppInfo = AppInfo {
        name: "Test app (preview)",
        id: "Appkit-Test",
        version: "1.0.0",
        settings_file: "settings.ini",
        data_files: &["cache.bin", "profiles\\*.json", "+Apps\\*.txt"],
        shipped: &[("README.txt", "Test app readme"), ("LICENSE.txt", "Test license"), ("appkit_test.dll", "")],
        import_from: &["Old Test"],
        update_repo: "",
        update_branch: "",
    };
    const HOOKS: Hooks = Hooks { valid: |_| true, look: |_| (Mode::Dark, 100), revert: |_| Ok(()) };

    fn home(d: &Path) -> Home {
        let mut h = Home::new(&INFO, d.join("app").join("Appkit-Test.exe"), HOOKS);
        fs::create_dir_all(&h.data).unwrap();
        h.read_copy_note();
        h
    }

    #[test]
    fn uninstall_deletes_only_its_own_files() {
        let d = test_dir("own-files");
        let h = home(&d);
        let (data, app) = (h.data.clone(), h.dir.clone());
        fs::create_dir(data.join("profiles")).unwrap();
        fs::create_dir_all(data.join("update").join("x")).unwrap();
        let own = [
            data.join("settings.ini"),
            data.join("settings (unreadable 2).ini"),
            data.join("cache.bin"),
            data.join("profiles\\a.json"),
            data.join("update\\x\\new.exe"),
            app.join("LICENSE.txt"),
        ];
        let theirs = [
            data.join("notes.txt"),
            data.join("settings (mine).ini"),
            data.join("profiles\\photo.png"),
            app.join("README.txt"),
            app.join("settings.ini"),
            app.join("portable.txt"),
        ];
        own.iter().for_each(|p| fs::write(p, "Test license").unwrap());
        theirs.iter().for_each(|p| fs::write(p, "someone else's").unwrap());
        assert!(h.delete_files(None).is_empty());
        own.iter().for_each(|p| assert!(!p.exists(), "{p:?}"));
        theirs.iter().for_each(|p| assert!(p.exists(), "{p:?}"));
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_data_folder_of_another_program_is_refused() {
        let d = test_dir("foreign");
        let hooks = Hooks { valid: |t| t.contains("ours"), ..HOOKS };
        let mut h = Home { hooks, ..home(&d) };
        fs::write(h.data.join("settings.ini"), "theirs = 1").unwrap();
        assert!(!h.prepare(true));
        assert_eq!(fs::read_dir(&h.data).unwrap().count(), 1);
        // Settings of an earlier version, without the note.
        fs::write(h.data.join("settings.ini"), "ours = 1").unwrap();
        assert!(h.prepare(true) && h.data.join(OWNER_NOTE).is_file());
        // Damaged later: still ours.
        fs::write(h.data.join("settings.ini"), "").unwrap();
        assert!(h.prepare(true));
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn the_copy_folder_must_have_our_name() {
        let d = test_dir("copy-note");
        let h = home(&d);
        for (path, ok) in [
            (d.join("Appkit-Test Settings").display().to_string(), true),
            (d.join("appkit-test settings").display().to_string(), true),
            (d.join("Documents").display().to_string(), false),
            ("Appkit-Test Settings".into(), false),
            ("C:\\".into(), false),
            ("..".into(), false),
        ] {
            fs::write(h.data.join(COPY_NOTE), format!("note\r\n\r\nPath = {path}\r\n")).unwrap();
            assert_eq!(home(&d).copy.is_some(), ok, "{path}");
        }
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn finds_settings_and_never_changes_them() {
        let d = test_dir("find");
        let h = home(&d);
        let old = d.join("picked").join("Old Test").join("Data");
        fs::create_dir_all(&old).unwrap();
        fs::write(old.join("settings.ini"), "a = 1\n").unwrap();
        let before = fs::metadata(old.join("settings.ini")).unwrap().modified().unwrap();
        let (dir, text) = h.find_settings(&d.join("picked")).unwrap();
        assert_eq!((dir, text.as_str()), (old.clone(), "a = 1\n"));
        assert_eq!(fs::metadata(old.join("settings.ini")).unwrap().modified().unwrap(), before);
        fs::write(old.join("settings.ini"), "\0\0").unwrap();
        assert!(h.find_settings(&d.join("picked")).is_none());
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn files_that_belong_to_the_settings_go_along() {
        let d = test_dir("extras");
        let mut h = home(&d);
        let copy = d.join("Appkit-Test Settings");
        fs::create_dir_all(h.data.join("Apps")).unwrap();
        for (n, t) in [("settings.ini", "a=1"), ("Apps\\g.txt", "1"), ("Apps\\g.bin", "no"), ("cache.bin", "no")] {
            fs::write(h.data.join(n), t).unwrap();
        }
        h.keep_settings(&copy).unwrap();
        assert_eq!(fs::read(copy.join("Apps\\g.txt")).unwrap(), b"1");
        assert!(!copy.join("Apps\\g.bin").exists() && !copy.join("cache.bin").exists());
        h.copy = Some(copy.clone());
        fs::write(h.data.join("Apps\\h.txt"), "2").unwrap();
        assert!(h.extra_changed("Apps\\h.txt"));
        assert_eq!(fs::read(copy.join("Apps\\h.txt")).unwrap(), b"2");
        // An emptied file never replaces the good copy.
        fs::write(h.data.join("Apps\\g.txt"), "").unwrap();
        assert!(h.extra_changed("Apps\\g.txt"));
        assert_eq!(fs::read(copy.join("Apps\\g.txt")).unwrap(), b"1");
        h.delete_extra("Apps\\h.txt").unwrap();
        assert!(!copy.join("Apps\\h.txt").exists() && !h.data.join("Apps\\h.txt").exists());
    }

    #[test]
    fn keeping_settings_does_not_replace_other_ones() {
        let d = test_dir("keep");
        let h = home(&d);
        let to = d.join("Appkit-Test Settings");
        fs::create_dir(&to).unwrap();
        fs::write(h.settings_file(), "mine").unwrap();
        fs::write(to.join("settings.ini"), "older").unwrap();
        h.keep_settings(&to).unwrap();
        assert_eq!(fs::read_to_string(to.join("settings.ini")).unwrap(), "mine");
        assert_eq!(fs::read_to_string(to.join("settings (previous).ini")).unwrap(), "older");
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn start_with_windows_follows_the_folder() {
        let d = test_dir("autostart");
        let h = home(&d);
        sys::reg_delete(RUN, INFO.id);
        assert!(!h.autostart());
        h.set_autostart(true);
        assert!(h.autostart() && h.data.join(RUN_NOTE).is_file());
        // The folder moved: same Data, another place.
        let moved = Home { exe: d.join("elsewhere").join("Appkit-Test.exe"), ..home(&d) };
        assert!(!moved.autostart());
        moved.sync_autostart();
        assert!(moved.autostart());
        moved.set_autostart(false);
        assert!(sys::reg_text(RUN, INFO.id).is_none() && !h.data.join(RUN_NOTE).exists());
        // An entry of another copy that still exists is left alone.
        let other = d.join("other.exe");
        fs::write(&other, "x").unwrap();
        sys::reg_set_text(RUN, INFO.id, &format!("\"{}\" /autostart", other.display()));
        h.sync_autostart();
        h.set_autostart(false);
        assert!(sys::reg_text(RUN, INFO.id).is_some());
        fs::remove_file(&other).unwrap();
        h.sync_autostart();
        assert!(sys::reg_text(RUN, INFO.id).is_none());
        fsx::remove_work_folder(&d);
    }
}
