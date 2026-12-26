//! Saved looks: one `<name>.phosphor` file each in the Presets folder, and the library's in `Downloaded` under it. The
//! folders are read when a list is shown or something changed; nothing watches them.

use std::path::{Path, PathBuf};
use std::{fs, io};

use appkit::dialog::{CANCEL, Dialog};
use appkit::fsx;
use appkit::ui::Kind;
use phosphor_core::library::{self, EXTENSION, FOLDER};
use phosphor_core::preset::{self, Preset, PresetError};
use phosphor_core::settings::Settings;
use phosphor_core::suggest;

use crate::library::{Check, Found, Item, keep, note_removed};
use crate::{Phosphor, Tab, panels::Panel};

const MOST: usize = 500;

pub struct Saved {
    pub path: PathBuf,
    pub preset: Preset,
    /// From the library: used and shared, not renamed.
    pub downloaded: bool,
}

pub struct Group {
    pub name: String,
    pub yours: bool,
    /// Places in the list.
    pub items: Vec<usize>,
}

#[derive(Default)]
pub struct Presets {
    list: Option<Vec<Saved>>,
    /// The saved preset that some settings match, kept while they stay the same.
    active: Option<(Settings, Option<usize>)>,
}

/// The preset suggested for the console the shown game runs.
pub struct Suggestion {
    pub text: String,
    section: String,
    /// None: not downloaded yet.
    pub preset: Option<usize>,
}

fn read_folder(dir: &Path, downloaded: bool, out: &mut Vec<Saved>) {
    for f in fs::read_dir(dir).into_iter().flatten().flatten() {
        let path = f.path();
        let is_preset = path.extension().is_some_and(|e| e.eq_ignore_ascii_case(&EXTENSION[1..]));
        if !is_preset || out.len() >= MOST {
            continue;
        }
        let stem = path.file_stem().unwrap_or_default().to_string_lossy();
        let Ok(bytes) = fsx::read_limited(&path, preset::MAX_BYTES * 2) else { continue };
        if let Ok(p) = preset::read(&bytes, &stem)
            && !(downloaded && p.needs_newer())
        {
            out.push(Saved { path, preset: p, downloaded });
        }
    }
}

fn same_name(a: &str, b: &str) -> bool {
    a.to_lowercase() == b.to_lowercase()
}

impl Phosphor {
    /// Reads the folders again when the list is asked for next.
    pub fn presets_changed(&mut self) {
        self.presets = Presets::default();
        self.host.repaint();
    }

    pub fn presets(&mut self) -> &[Saved] {
        self.presets.list.get_or_insert_with(|| {
            let mut list = Vec::new();
            read_folder(&self.data.folders.presets, false, &mut list);
            read_folder(&self.data.folders.presets.join(FOLDER), true, &mut list);
            list.sort_by_cached_key(|s| (s.downloaded, s.preset.name.to_lowercase()));
            list
        })
    }

    /// The person's own ones, then the library's by the group their name starts with ("TV: ..."), then the rest.
    pub fn preset_groups(&mut self) -> Vec<Group> {
        let mut out: Vec<Group> = Vec::new();
        for (i, s) in self.presets().iter().enumerate() {
            let name = if s.downloaded { preset::split_name(&s.preset.name).0 } else { "Yours" };
            let name = if name.is_empty() { "Other" } else { name };
            match out.iter_mut().find(|g| g.yours != s.downloaded && g.name == name) {
                Some(g) => g.items.push(i),
                None => out.push(Group { name: name.into(), yours: !s.downloaded, items: vec![i] }),
            }
        }
        // Stable: only "Other" moves, to the end.
        out.sort_by_key(|g| !g.yours && g.name == "Other");
        out
    }

    /// The saved preset the settings shown match, while they aren't a CRT model's.
    pub fn active_preset(&mut self) -> Option<usize> {
        let now = self.editor.now;
        if now.model != 0 {
            return None;
        }
        self.presets();
        if let Some((s, i)) = &self.presets.active
            && *s == now
        {
            return *i;
        }
        let i = self.presets().iter().position(|p| p.preset.matches(&now, now.model_shape));
        self.presets.active = Some((now, i));
        i
    }

    pub fn use_preset_at(&mut self, i: usize) {
        if let Some(p) = self.presets().get(i).map(|s| s.preset.clone()) {
            self.use_preset(&p);
        }
    }

    /// The in-game shortcuts: the preset before or after the one in use, in the menu's order, on the game in front.
    pub fn step_preset(&mut self, next: bool) {
        self.presets_changed();
        let order: Vec<usize> = self.preset_groups().into_iter().flat_map(|g| g.items).collect();
        if order.is_empty() {
            return;
        }
        let at = self.active_preset().and_then(|a| order.iter().position(|i| *i == a));
        let to = match (at, next) {
            (Some(i), true) => (i + 1) % order.len(),
            (Some(i), false) => (i + order.len() - 1) % order.len(),
            (None, true) => 0,
            (None, false) => order.len() - 1,
        };
        self.use_preset_at(order[to]);
    }

    // ---- files ----

    fn preset_file(&self, name: &str) -> PathBuf {
        self.data.folders.presets.join(preset::file_stem(name) + EXTENSION)
    }
    /// One of the person's own presets with this name or file; `except`: not this file.
    fn preset_named(&mut self, name: &str, except: Option<&Path>) -> Option<PathBuf> {
        let file = self.preset_file(name);
        let same = |a: &Path, b: &Path| same_name(&a.to_string_lossy(), &b.to_string_lossy());
        let other = |p: &Path| except.is_none_or(|e| !same(p, e));
        let own = self.presets().iter().filter(|s| !s.downloaded && other(&s.path));
        let found = own.map(|s| (&s.path, &s.preset.name)).find(|(p, n)| same_name(n, name) || same(p, &file));
        found.map(|(p, _)| p.clone()).or_else(|| (file.exists() && other(&file)).then_some(file))
    }

    /// Asks what to do when a preset has this name already. The file to write, or None when canceled.
    fn settle_name(&mut self, p: &mut Preset, except: Option<&Path>) -> Option<PathBuf> {
        const REPLACE: i32 = 10;
        const KEEP: i32 = 11;
        let Some(old) = self.preset_named(&p.name, except) else { return Some(self.preset_file(&p.name)) };
        let heading = format!("A preset named “{}” already exists", p.name);
        let text = "Replace it, or keep both and save this one with a number after its name.";
        let answer = Dialog::new(self.host.info().name, &heading, text)
            .button(REPLACE, "Replace", Kind::Danger)
            .button(KEEP, "Keep both", Kind::Primary)
            .button(CANCEL, "Cancel", Kind::Normal)
            .show(self.host.main_window());
        match answer.id {
            REPLACE => Some(old),
            KEEP => {
                p.name = (2..1000)
                    .map(|n| preset::numbered_name(&p.name, n))
                    .find(|name| self.preset_named(name, except).is_none())?;
                Some(self.preset_file(&p.name))
            }
            _ => None,
        }
    }

    fn write_preset(&mut self, file: &Path, p: &Preset) -> bool {
        let r = fs::create_dir_all(&self.data.folders.presets).and_then(|()| fsx::write_replace(file, p.text().as_bytes()));
        self.data.copied(file);
        self.presets_changed();
        self.told("Couldn't save the preset", r)
    }
    /// Says what went wrong with the Presets folder, if something did.
    fn told(&self, heading: &str, r: io::Result<()>) -> bool {
        if r.is_err() {
            let folder = self.data.folders.presets.display();
            self.say(heading, &format!("Phosphor can't write to its presets folder:\n{folder}"));
        }
        r.is_ok()
    }

    pub fn delete_preset(&mut self, i: usize) {
        let Some(s) = self.presets().get(i) else { return };
        let (path, downloaded, name) = (s.path.clone(), s.downloaded, s.preset.name.clone());
        let (heading, text, action) = if downloaded {
            let text = "Get new presets won't add it again unless you ask. Your own presets are not changed.";
            (format!("Remove “{name}”?"), text, "Remove")
        } else {
            (format!("Delete “{name}”?"), "This can't be undone. Export it first to keep a copy.", "Delete")
        };
        if !self.confirm(&heading, text, action) {
            return;
        }
        let mut r = self.data.delete(&path);
        if downloaded && r.is_ok() {
            let folder = self.data.folders.presets.join(FOLDER);
            r = note_removed(&folder, &path.file_name().unwrap_or_default().to_string_lossy());
            self.data.copied(&folder.join(library::STATE_FILE));
        }
        self.presets_changed();
        self.told("Couldn't remove the preset", r);
    }

    // ---- save, rename, import, export ----

    /// Saves the look shown. False: canceled at the question about a used name.
    pub fn save_preset(&mut self, name: &str, about: &str, author: &str) -> bool {
        let mut p = Preset::new(&self.editor.now, name, author, about);
        if self.editor.is_video() {
            // Made from the video look: it leaves a game's type alone.
            p.pixel_art = None;
        }
        self.data.choose("preset_author", &p.author);
        self.settle_name(&mut p, None).is_some_and(|file| self.write_preset(&file, &p))
    }

    /// The renamed preset's file, or None when nothing changed.
    pub fn rename_preset(&mut self, path: &Path, name: &str) -> Option<PathBuf> {
        let mut p = self.presets().iter().find(|s| s.path == path)?.preset.clone();
        let old = std::mem::replace(&mut p.name, preset::clean(name, preset::NAME_MAX));
        if old == p.name {
            return None;
        }
        let file = self.settle_name(&mut p, Some(path))?;
        if !self.write_preset(&file, &p) {
            return None;
        }
        if !same_name(&file.to_string_lossy(), &path.to_string_lossy()) {
            let r = self.data.delete(path);
            self.told("Couldn't delete the old name's file", r);
            self.presets_changed();
        }
        Some(file)
    }

    /// Shows what a file or pasted text holds, to add it.
    pub fn import_preset(&mut self, bytes: &[u8], file: Option<&Path>) {
        let stem = file.and_then(Path::file_stem).unwrap_or_default().to_string_lossy();
        let shown = file.map(|f| format!("\n{}", f.display())).unwrap_or_default();
        match preset::read(bytes, &stem) {
            Ok(p) if p.needs_newer() => self.say(
                "This preset needs a newer Phosphor",
                &format!(
                    "“{}” needs Phosphor {} or newer. Check for updates on the About tab, then import it again.",
                    p.name, p.min_version
                ),
            ),
            Ok(p) => self.open(Panel::Import(Box::new(p))),
            Err(_) if file.is_none() => self.say(
                "The clipboard doesn't have a Phosphor preset",
                "Copy the whole preset text, from its first line to its last, then try again.",
            ),
            Err(PresetError::TooBig) => self.too_big(&shown),
            Err(_) => self.say(
                "This isn't a Phosphor preset",
                &format!("The file isn't a Phosphor preset, or it's damaged.{shown}"),
            ),
        }
    }
    fn too_big(&self, shown: &str) {
        self.say(
            "This file is too big to be a preset",
            &format!("A Phosphor preset is a small text file, a few hundred bytes.{shown}"),
        );
    }
    pub fn import_preset_file(&mut self, file: &Path) {
        match fsx::read_limited(file, preset::MAX_BYTES * 2) {
            Ok(bytes) => self.import_preset(&bytes, Some(file)),
            Err(fsx::ReadError::TooLarge) => self.too_big(&format!("\n{}", file.display())),
            Err(_) => self.say("Couldn't open the file", &format!("Phosphor can't read this file:\n{}", file.display())),
        }
    }

    /// "Add to presets", or "Add and use".
    pub fn add_imported(&mut self, mut p: Preset, use_it: bool) -> bool {
        let same = self.presets().iter().any(|s| !s.downloaded && s.preset.text() == p.text());
        if !same {
            let Some(file) = self.settle_name(&mut p, None) else { return false };
            if !self.write_preset(&file, &p) {
                return false;
            }
        }
        if use_it {
            self.use_preset(&p);
        }
        true
    }

    /// Files dropped on the window.
    pub fn drop_files(&mut self, files: &[PathBuf]) {
        let is_preset = |f: &&PathBuf| f.extension().is_some_and(|e| e.eq_ignore_ascii_case(&EXTENSION[1..]));
        let presets: Vec<_> = files.iter().filter(is_preset).collect();
        if !presets.is_empty() {
            self.set_tab(Tab::Filter);
        }
        // The first one comes up first.
        for f in presets.iter().rev() {
            self.import_preset_file(f);
        }
        if presets.len() < files.len() {
            self.say(
                "Only presets can be dropped here",
                "Drop Phosphor preset files (.phosphor) on the window to import them. To add a game, use Add a game on the \
                 Games tab.",
            );
        }
    }

    // ---- the library ----

    pub fn get_new_presets(&mut self) {
        let agent = format!("{}/{}", self.host.info().id, self.host.info().version);
        let check = Check::start(agent, self.data.folders.presets.clone());
        self.open(Panel::Checking(check));
    }

    /// The library answered.
    pub fn on_library(&mut self) {
        // Closed in the meantime: the answer isn't wanted any more.
        let Some(Panel::Checking(check)) = self.panels.last() else { return };
        let Some(answer) = check.answer() else { return };
        let then = std::mem::take(&mut self.try_after);
        self.close_panel();
        match answer {
            Err(why) => self.say("Couldn't get new presets", &format!("{why}\n\nNothing was changed.")),
            Ok(found) => self.offer(&found, then),
        }
        if then {
            self.try_suggestion(false);
        }
    }

    /// `then`: the one suggested for a game is tried next, which says enough.
    fn offer(&mut self, found: &Found, then: bool) {
        const ADD: i32 = 10;
        let count = |n: usize, what: &str| format!("{n} {what}{}", if n == 1 { "" } else { "s" });
        let have = |n: usize| if n == 1 { "has" } else { "have" };
        let title = self.host.info().name;
        let (new, updated, removed) = (found.new.len(), found.updated.len(), found.removed.len());
        let own = "Presets hold settings only and come from Phosphor's own library. Your own presets are never changed.";
        let too_new = match found.too_new {
            0 => String::new(),
            n => format!("{} {} a newer Phosphor. Update it on the About tab.", count(n, "more preset"), if n == 1 { "needs" } else { "need" }),
        };
        let mut chosen: Vec<&Item> = Vec::new();
        let paragraphs = |parts: &[&str]| parts.iter().filter(|p| !p.is_empty()).copied().collect::<Vec<_>>().join("\n\n");
        if new + updated == 0 {
            let text = paragraphs(&["You have every preset in Phosphor's library.", &too_new, own]);
            let d = Dialog::new(title, "No new presets right now", &text);
            if removed > 0 {
                let back = format!("Bring back {} you removed", count(removed, "preset"));
                let d = d.button(CANCEL, "OK", Kind::Primary).button(ADD, &back, Kind::Normal);
                if d.show(self.host.main_window()).id == ADD {
                    chosen.extend(&found.removed);
                }
            } else {
                d.show(self.host.main_window());
            }
        } else {
            let shown = if new > 0 { &found.new } else { &found.updated };
            let mut names: Vec<String> = shown.iter().take(5).map(|i| format!("•  {}", i.preset.name)).collect();
            if shown.len() > 5 {
                names.push(format!("and {} more", shown.len() - 5));
            }
            let also = if new > 0 && updated > 0 {
                format!("{} {} a newer version too.", count(updated, "downloaded preset"), have(updated))
            } else {
                String::new()
            };
            let (heading, intro, action) = if new > 0 {
                let heading = format!("{} available", count(new, "new preset"));
                (heading, "From Phosphor's preset library:", format!("Add {}", count(new, "preset")))
            } else {
                let action = if updated == 1 { "Update it" } else { "Update them" };
                ("Updated presets available".into(), "Newer versions of presets you downloaded:", action.into())
            };
            let text = paragraphs(&[&format!("{intro}\n{}", names.join("\n")), &also, &too_new, own]);
            let mut d = Dialog::new(title, &heading, &text)
                .button(ADD, &action, Kind::Primary)
                .button(CANCEL, "Not now", Kind::Normal);
            if removed > 0 {
                d = d.check(&format!("Also bring back {} you removed", count(removed, "preset")), false);
            }
            let answer = d.show(self.host.main_window());
            if answer.id == ADD {
                chosen.extend(found.new.iter().chain(&found.updated));
                if answer.checked {
                    chosen.extend(&found.removed);
                }
            }
        }
        let r = keep(&self.data.folders.presets.join(FOLDER), found, &chosen);
        for f in r.iter().flatten() {
            self.data.copied(f);
        }
        self.engine.forget_suggestions();
        self.presets_changed();
        let ok = self.told("Couldn't save the presets", r.map(|_| ()));
        if ok && !chosen.is_empty() && !then {
            let heading = if chosen.len() == 1 { "Preset added" } else { "Presets added" };
            self.say(heading, "Open Presets on the CRT filter tab: downloaded presets are under “Downloaded”.");
        }
    }

    // ---- the suggestion on the game card ----

    /// The library's preset for the console the shown game runs: while suggestions are on, the filter runs well, and the
    /// game has no look of its own yet and no "Not now".
    pub fn suggestion(&mut self, good: bool) -> Option<Suggestion> {
        let c = self.engine.current.as_ref().filter(|_| good && self.data.choices.suggest)?;
        if !self.data.games.has(&c.program.path) {
            return None;
        }
        let console = self.console_of(&c.program).0?;
        let (file, console_name) = (console.preset.clone()?, console.name.clone());
        let section = self.section_of(&c.program);
        if self.data.has_profile(&section) || self.editor.unsaved(&section) || self.data.choices.suggest_off.contains(&section) {
            return None;
        }
        let found = self.presets().iter().enumerate().find(|(_, s)| {
            s.downloaded && s.path.file_name().is_some_and(|n| n.eq_ignore_ascii_case(&file))
        });
        let (preset, name) = match found {
            Some((i, s)) => (Some(i), preset::split_name(&s.preset.name).1.to_string()),
            None => (None, file.trim_end_matches(EXTENSION).replace('-', " ")),
        };
        Some(Suggestion { text: format!("Suggested for {console_name}: {name}"), section, preset })
    }

    fn card_is_good(&self) -> bool {
        self.card().is_some_and(|c| c.tone == phosphor_core::card::Tone::Good)
    }

    /// "Try it"; `get`: first downloads the library when the preset isn't here yet.
    pub fn try_suggestion(&mut self, get: bool) {
        let good = self.card_is_good();
        let Some(s) = self.suggestion(good) else { return };
        let Some(i) = s.preset else {
            if get {
                self.get_new_presets();
                self.try_after = true;
            }
            return;
        };
        let path = self.engine.current.as_ref().map(|c| c.program.path.clone()).unwrap_or_default();
        self.select(&s.section, &path);
        self.set_tab(Tab::Filter);
        self.use_preset_at(i);
    }

    pub fn dismiss_suggestion(&mut self) {
        let good = self.card_is_good();
        if let Some(s) = self.suggestion(good) {
            let mut off = self.data.choices.suggest_off.clone();
            off.push(s.section);
            self.data.choose("suggest_off", &suggest::off_list_text(&off));
        }
    }

    /// "Suggest presets for emulators"; on also brings back the ones with a "Not now".
    pub fn switch_suggestions(&mut self) {
        let on = !self.data.choices.suggest;
        self.data.switch("suggest_presets", on);
        if on {
            self.data.choose("suggest_off", "");
        }
    }
}
