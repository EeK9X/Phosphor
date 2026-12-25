//! Panels over the page: save, rename, import, a preset's details, all presets, and the programs that aren't games.

use std::path::PathBuf;

use appkit::canvas::{Canvas, CENTER, Font, LEFT, WRAP};
use appkit::geom::{Rect, rect};
use appkit::ui::{CONTROL_H, Kind, List, ListEvent, TextBox, TextEvent, Ui};
use phosphor_core::library::{EXTENSION, FOLDER};
use phosphor_core::look::Model;
use phosphor_core::preset::{self, Preset, split_name};
use phosphor_core::settings::Settings;

use crate::library::{Check, last_check};
use crate::widgets::right_link;
use crate::{Phosphor, files};

const PANEL: u32 = 600;
const MAIN: u32 = 601;
const SECOND: u32 = 602;
const BACK: u32 = 603;
const NAME: u32 = 604;
const ABOUT: u32 = 605;
const AUTHOR: u32 = 606;
const LINKS: u32 = 607;
const SCROLL: u32 = 615;
const ITEMS: u32 = 620;
const GROUPS: u32 = 700;
const SEARCH: u32 = 701;
const PRESETS: u32 = 702;
const MORE: u32 = 703;
const FOLDER_LINK: u32 = 704;

pub enum Panel {
    Save(SaveForm),
    Rename { path: PathBuf, name: String, error: bool },
    Import(Box<Preset>),
    Details { path: PathBuf, note: &'static str },
    Browse(Browse),
    NotGames,
    /// Looking for new presets. Dropping it stops that.
    Checking(Check),
}

pub struct SaveForm {
    name: String,
    about: String,
    author: String,
    error: bool,
}

impl SaveForm {
    pub fn new(app: &mut Phosphor) -> SaveForm {
        let active = app.active_preset().and_then(|i| app.presets().get(i)).map(|s| s.preset.clone());
        let model = app.editor.model();
        SaveForm {
            name: match &active {
                Some(p) => p.name.clone(),
                None if model == Model::Custom => "My preset".into(),
                None => format!("My {}", model.name()),
            },
            about: active.map(|p| p.description).unwrap_or_default(),
            author: app.data.choices.author.clone(),
            error: false,
        }
    }
}

pub struct Browse {
    /// None: all of them.
    group: Option<String>,
    search: String,
    selected: Option<PathBuf>,
}

impl Browse {
    /// `yours`: opens at the person's own presets.
    pub fn new(app: &mut Phosphor, yours: bool) -> Browse {
        let active = app.active_preset();
        let own = yours && app.preset_groups().iter().any(|g| g.yours);
        let selected = active.and_then(|i| app.presets().get(i)).map(|s| s.path.clone());
        Browse { group: own.then(|| "Yours".to_string()), search: String::new(), selected }
    }
}

fn byline(p: &Preset) -> String {
    let mut parts = Vec::new();
    if !p.author.is_empty() {
        parts.push(format!("By {}", p.author));
    }
    if !p.made_with.is_empty() {
        parts.push(format!("{} with Phosphor {}", if parts.is_empty() { "Made" } else { "made" }, p.made_with));
    }
    parts.join(" · ")
}

fn is_name(text: &str) -> bool {
    !preset::clean(text, preset::NAME_MAX).is_empty()
}

/// What a panel's page part has at its foot: buttons from the right.
fn buttons(ui: &mut Ui, r: Rect, list: &[(u32, &str, Kind)]) -> u32 {
    let mut right = r.right() - 24.0;
    let mut hit = 0;
    for (id, label, kind) in list {
        let w = ui.button_w(label);
        right -= w;
        if ui.button(*id, rect(right, r.bottom() - 24.0 - CONTROL_H, w, CONTROL_H), label, *kind) {
            hit = *id;
        }
        right -= 12.0;
    }
    hit
}

fn title(ui: &mut Ui, r: Rect, text: &str) {
    let ink = ui.colors().text;
    ui.text_cut(text, rect(r.x + 24.0, r.y + 20.0, r.w - 48.0, 28.0), Font::Title, ink, LEFT);
}

fn field(ui: &mut Ui, id: u32, r: Rect, label: &str, text: &mut String, hint: &str, max: usize) -> Option<TextEvent> {
    let ink = ui.colors().text;
    ui.text(label, rect(r.x, r.y, r.w, 20.0), Font::Bold, ink, LEFT);
    ui.text_box(id, rect(r.x, r.y + 24.0, r.w, CONTROL_H), text, TextBox { hint, max, ..TextBox::default() })
}

impl Phosphor {
    pub fn open(&mut self, panel: Panel) {
        let focus = match &panel {
            Panel::Save(_) | Panel::Rename { .. } => NAME,
            Panel::Browse(_) => PRESETS,
            _ => MAIN,
        };
        self.panels.push(panel);
        self.host.focus(focus);
        self.host.repaint();
    }
    pub fn close_panel(&mut self) {
        self.panels.pop();
        self.try_after &= !self.panels.is_empty();
        self.host.repaint();
    }

    /// The top panel, over the page.
    pub fn panel_frame(&mut self, ui: &mut Ui) {
        let Some(mut panel) = self.panels.pop() else { return };
        let at = self.panels.len();
        let mut keep = true;
        let (w, h) = match &panel {
            Panel::Save(_) => (480.0, 380.0),
            Panel::Rename { .. } => (440.0, 200.0),
            Panel::Import(_) => (520.0, 400.0),
            Panel::Details { .. } => (520.0, 400.0),
            Panel::Browse(_) => (800.0, 640.0),
            Panel::NotGames => (520.0, 480.0),
            Panel::Checking(_) => (400.0, 170.0),
        };
        ui.panel(PANEL, w, h, |ui, r| {
            keep = match &mut panel {
                Panel::Save(form) => self.save_panel(ui, r, form),
                Panel::Rename { path, name, error } => self.rename_panel(ui, r, path, name, error),
                Panel::Import(p) => self.import_panel(ui, r, p),
                Panel::Details { path, note } => self.details_panel(ui, r, path, note),
                Panel::Browse(b) => self.browse_panel(ui, r, b),
                Panel::NotGames => self.not_games_panel(ui, r),
                Panel::Checking(_) => {
                    title(ui, r, "Looking for new presets…");
                    let ink = ui.colors().text2;
                    let t = rect(r.x + 24.0, r.y + 56.0, r.w - 48.0, 40.0);
                    ui.text("Phosphor asks its preset library on GitHub.", t, Font::Body, ink, WRAP);
                    buttons(ui, r, &[(MAIN, "Cancel", Kind::Normal)]) != MAIN
                }
            };
        });
        if keep {
            // Under one it opened just now.
            self.panels.insert(at.min(self.panels.len()), panel);
        } else {
            self.try_after = false;
            self.host.repaint();
        }
    }

    fn save_panel(&mut self, ui: &mut Ui, r: Rect, f: &mut SaveForm) -> bool {
        let p = ui.colors();
        title(ui, r, "Save preset");
        let (x, w) = (r.x + 24.0, r.w - 48.0);
        let text = "Saves the current look so you can use it on other games or share it. Resolution and Shape stay with each \
                    game and aren't saved.";
        ui.text(text, rect(x, r.y + 54.0, w, 60.0), Font::Body, p.text2, WRAP);
        let line = |i: f32| rect(x, r.y + 120.0 + i * 64.0, w, 56.0);
        let a = field(ui, NAME, line(0.0), "Name", &mut f.name, "", preset::NAME_MAX);
        let b = field(ui, ABOUT, line(1.0), "Description", &mut f.about, "Optional", preset::DESCRIPTION_MAX);
        let c = field(ui, AUTHOR, line(2.0), "Author", &mut f.author, "Optional", preset::AUTHOR_MAX);
        if a == Some(TextEvent::Changed) {
            f.error = false;
        }
        if f.error {
            ui.text("Type a name for the preset.", rect(x + 60.0, r.y + 120.0, w - 60.0, 20.0), Font::Small, p.danger, LEFT);
        }
        let hit = buttons(ui, r, &[(BACK, "Cancel", Kind::Normal), (MAIN, "Save", Kind::Primary)]);
        if hit == MAIN || [a, b, c].contains(&Some(TextEvent::Enter)) {
            if !is_name(&f.name) {
                f.error = true;
                return true;
            }
            return !self.save_preset(&f.name, &f.about, &f.author);
        }
        hit != BACK
    }

    fn rename_panel(&mut self, ui: &mut Ui, r: Rect, path: &PathBuf, name: &mut String, error: &mut bool) -> bool {
        title(ui, r, "Rename preset");
        let line = rect(r.x + 24.0, r.y + 60.0, r.w - 48.0, 56.0);
        let typed = field(ui, NAME, line, "Name", name, "", preset::NAME_MAX);
        if typed == Some(TextEvent::Changed) {
            *error = false;
        }
        if *error {
            let ink = ui.colors().danger;
            let t = rect(line.x + 60.0, line.y, line.w - 60.0, 20.0);
            ui.text("Type a name for the preset.", t, Font::Small, ink, LEFT);
        }
        let hit = buttons(ui, r, &[(BACK, "Cancel", Kind::Normal), (MAIN, "Rename", Kind::Primary)]);
        if hit == MAIN || typed == Some(TextEvent::Enter) {
            if !is_name(name) {
                *error = true;
                return true;
            }
            if let Some(new) = self.rename_preset(path, name) {
                for below in &mut self.panels {
                    match below {
                        Panel::Details { path: p, .. } if p == path => p.clone_from(&new),
                        Panel::Browse(b) if b.selected.as_ref() == Some(path) => b.selected = Some(new.clone()),
                        _ => {}
                    }
                }
            }
            return false;
        }
        hit != BACK
    }

    /// A sample and what a preset says about itself. Returns where the text ends.
    fn preset_view(&mut self, ui: &mut Ui, r: Rect, p: &Preset, about: &str, notes: &[&str]) -> f32 {
        let ink = ui.colors();
        let (x, w) = (r.x + 24.0, r.w - 48.0);
        let mut y = r.y + 56.0;
        if !about.is_empty() {
            y += ui.paragraph(about, rect(x, y, w, 60.0), Font::Body, ink.text) + 12.0;
        }
        self.sample_of(ui, rect(x, y, 340.0, 100.0), &p.look, 100.0);
        y += 112.0;
        for note in notes.iter().filter(|n| !n.is_empty()) {
            y += ui.paragraph(note, rect(x, y, w, 60.0), Font::Small, ink.text2) + 6.0;
        }
        y
    }
    /// How a preset would look with the lines of the settings shown.
    fn sample_of(&mut self, ui: &mut Ui, r: Rect, look: &Settings, inset: f32) {
        let mut s = *look;
        let now = &self.editor.now;
        (s.source_lines, s.source_width, s.aspect, s.even_lines) = (now.source_lines, now.source_width, now.aspect, now.even_lines);
        self.samples.draw(ui, r, &s, inset, false);
    }

    fn import_panel(&mut self, ui: &mut Ui, r: Rect, p: &Preset) -> bool {
        title(ui, r, &format!("Import “{}”?", p.name));
        let about = if p.description.is_empty() { "A preset of CRT settings." } else { &p.description };
        let target = format!("“Add and use” uses it on: {}.", self.selected_name());
        let newer = if p.newer_format() { "Made with a newer Phosphor: settings this version doesn't have are skipped." } else { "" };
        let shape = if p.carries_shape() && !self.editor.now.model_shape {
            "Includes its own tube and bezel. They show when “Tube and bezel too” is on."
        } else {
            ""
        };
        self.preset_view(ui, r, p, about, &[&byline(p), &target, newer, shape]);
        let list = [(BACK, "Cancel", Kind::Normal), (SECOND, "Add to presets", Kind::Normal), (MAIN, "Add and use", Kind::Primary)];
        match buttons(ui, r, &list) {
            BACK => false,
            0 => true,
            hit => !self.add_imported(p.clone(), hit == MAIN),
        }
    }

    fn details_panel(&mut self, ui: &mut Ui, r: Rect, path: &PathBuf, note: &mut &'static str) -> bool {
        let Some(i) = self.presets().iter().position(|s| s.path == *path) else { return false };
        let saved = &self.presets()[i];
        let (p, downloaded) = (saved.preset.clone(), saved.downloaded);
        title(ui, r, &p.name);
        let from = if downloaded {
            "Downloaded from Phosphor's preset library. To change it, use it, adjust the settings, then save them as your own \
             preset."
        } else {
            ""
        };
        let y = self.preset_view(ui, r, &p, &p.description, &[&byline(&p), from, note]);
        let mut x = r.x + 24.0;
        let mut link = |ui: &mut Ui, id, text| {
            let (hit, b) = ui.link(id, x, y + 4.0, text, Font::Body);
            x = b.right() + 20.0;
            hit
        };
        if link(ui, LINKS, "Copy as text") {
            if let Some(owner) = self.host.main_window() {
                appkit::sys::copy_to_clipboard(owner, &p.text().replace("\r\n", "\n").replace('\n', "\r\n"));
            }
            *note = "Copied. Paste it in a message or post to share it. Others add it with Presets, Paste preset from clipboard.";
        }
        if !downloaded && link(ui, LINKS + 1, "Rename…") {
            self.open(Panel::Rename { path: path.clone(), name: p.name.clone(), error: false });
        }
        if link(ui, LINKS + 2, if downloaded { "Remove…" } else { "Delete…" }) {
            self.delete_preset(i);
            return self.presets().iter().any(|s| s.path == *path);
        }
        let list = [(BACK, "Back", Kind::Normal), (SECOND, "Export…", Kind::Normal), (MAIN, "Use", Kind::Primary)];
        match buttons(ui, r, &list) {
            BACK => false,
            SECOND => {
                self.export_preset(&p);
                true
            }
            MAIN => {
                self.use_preset(&p);
                // The list under it is done too.
                self.panels.clear();
                false
            }
            _ => true,
        }
    }

    fn export_preset(&mut self, p: &Preset) {
        let name = preset::file_stem(&p.name) + EXTENSION;
        let owner = self.host.main_window();
        let Some(file) = files::save_as(owner, "Export the preset", "Phosphor preset", &EXTENSION[1..], &name, None) else {
            return;
        };
        if appkit::fsx::write_replace(&file, p.text().as_bytes()).is_err() {
            self.say("Couldn't save the preset", &format!("Phosphor can't write to that folder:\n{}", file.display()));
        }
    }

    fn browse_panel(&mut self, ui: &mut Ui, r: Rect, b: &mut Browse) -> bool {
        const ROW_H: f32 = 56.0;
        let p = ui.colors();
        title(ui, r, "Presets");
        let search = rect(r.right() - 24.0 - 240.0, r.y + 18.0, 240.0, CONTROL_H);
        ui.text_box(SEARCH, search, &mut b.search, TextBox { hint: "Search", max: 60, ..TextBox::default() });

        let groups = self.preset_groups();
        let total: usize = groups.iter().map(|g| g.items.len()).sum();
        let mut names = vec![("All".to_string(), total)];
        names.extend(groups.iter().map(|g| (g.name.clone(), g.items.len())));
        let at = b.group.as_ref().and_then(|g| names.iter().position(|n| n.0 == *g)).unwrap_or(0);
        let top = r.y + 64.0;
        let h = r.h - 64.0 - 128.0;
        let left = rect(r.x + 24.0, top, 168.0, h);
        let list = List { count: names.len(), row_h: 32.0, selected: Some(at), checks: false };
        if let Some(ListEvent::Select(i) | ListEvent::Open(i)) = ui.list(GROUPS, left, list, |ui, i, row, _| {
            let (name, n) = &names[i];
            ui.text_cut(name, rect(row.x + 12.0, row.y, row.w - 56.0, row.h), Font::Body, p.text, LEFT);
            ui.text(&n.to_string(), rect(row.right() - 40.0, row.y, 28.0, row.h), Font::Small, p.text2, appkit::canvas::RIGHT);
        }) {
            b.group = (i > 0).then(|| names[i].0.clone());
            ui.scroll_to(PRESETS, 0.0);
        }

        let active = self.active_preset();
        let words: Vec<String> = b.search.to_lowercase().split_whitespace().map(str::to_string).collect();
        let shown: Vec<usize> = groups
            .iter()
            .enumerate()
            .filter(|(i, _)| at == 0 || at == i + 1)
            .flat_map(|(_, g)| g.items.iter().copied())
            .filter(|i| {
                let s = &self.presets()[*i].preset;
                let text = format!("{} {} {}", s.name, s.description, s.author).to_lowercase();
                words.iter().all(|w| text.contains(w))
            })
            .collect();
        let selected = b.selected.as_ref().and_then(|f| shown.iter().position(|i| self.presets()[*i].path == *f));
        let middle = rect(left.right() + 16.0, top, 304.0, h);
        ui.c.stroke_round(middle.inset(-1.0), 8.0, p.border, 1.0);
        let list = List { count: shown.len(), row_h: ROW_H, selected, checks: false };
        let hit = ui.list(PRESETS, middle, list, |ui, i, row, _| {
            let Some(s) = self.presets().get(shown[i]) else { return };
            let (name, look) = (s.preset.name.clone(), s.preset.look);
            let name = if s.downloaded && at > 0 { split_name(&name).1.to_string() } else { name };
            self.sample_of(ui, rect(row.x + 8.0, row.y + 8.0, 64.0, ROW_H - 16.0), &look, 0.0);
            let in_use = active == Some(shown[i]);
            let w = row.w - 96.0;
            let t = rect(row.x + 84.0, row.y, w, row.h);
            if in_use {
                ui.text_cut(&name, rect(t.x, t.y + 8.0, w, 20.0), Font::Body, p.text, LEFT);
                ui.text("In use", rect(t.x, t.y + 28.0, w, 18.0), Font::Small, p.accent_hi, LEFT);
            } else {
                ui.text_cut(&name, t, Font::Body, p.text, LEFT);
            }
        });
        if shown.is_empty() {
            ui.text("No presets match.", middle, Font::Body, p.text2, CENTER);
        }
        let mut used = false;
        match hit {
            Some(ListEvent::Select(i)) => b.selected = shown.get(i).map(|i| self.presets()[*i].path.clone()),
            Some(ListEvent::Open(i)) => {
                b.selected = shown.get(i).map(|i| self.presets()[*i].path.clone());
                used = true;
            }
            _ => {}
        }

        let right = rect(middle.right() + 16.0, top, r.right() - 24.0 - middle.right() - 16.0, h);
        let chosen = b.selected.as_ref().and_then(|f| self.presets().iter().find(|s| s.path == *f));
        let chosen = chosen.map(|s| (s.path.clone(), s.preset.clone(), s.downloaded));
        if let Some((path, preset, downloaded)) = &chosen {
            self.sample_of(ui, rect(right.x + 1.0, right.y, right.w - 2.0, 150.0), &preset.look, 0.0);
            let mut y = right.y + 162.0;
            y += ui.paragraph(&preset.name, rect(right.x, y, right.w, 44.0), Font::Bold, p.text) + 4.0;
            y += ui.paragraph(&preset.description, rect(right.x, y, right.w, 120.0), Font::Body, p.text2) + 8.0;
            let from = if *downloaded { "Downloaded" } else { "Your preset" };
            let by = if preset.author.is_empty() { from.to_string() } else { format!("{from} · by {}", preset.author) };
            ui.text_cut(&by, rect(right.x, y, right.w, 20.0), Font::Small, p.text2, LEFT);
            if ui.link(MORE, right.x, y + 26.0, "Export, copy, rename or delete…", Font::Small).0 {
                self.open(Panel::Details { path: path.clone(), note: "" });
            }
        } else {
            ui.text("Pick a preset to see it here.", right, Font::Body, p.text2, WRAP);
        }

        let y = top + h + 16.0;
        ui.divider(r.x + 24.0, y, r.w - 48.0);
        let checked = last_check(&self.data.folders.presets.join(FOLDER));
        let mut text = format!("Use applies the preset to {}.", self.selected_name());
        if let Some(date) = checked {
            text += &format!(" Preset library last checked {date}.");
        }
        ui.text_cut(&text, rect(r.x + 24.0, y + 10.0, r.w - 180.0, 20.0), Font::Small, p.text2, LEFT);
        let (open, _) = right_link(ui, FOLDER_LINK, r.right() - 24.0, y + 10.0, "Open folder", Font::Small);
        if open {
            let folder = &self.data.folders.presets;
            _ = std::fs::create_dir_all(folder);
            appkit::sys::open(&folder.to_string_lossy());
        }
        let hit = {
            let mut right = r.right() - 24.0;
            let mut hit = 0;
            for (id, label, kind) in [(BACK, "Close", Kind::Normal), (MAIN, "Use", Kind::Primary)] {
                let w = ui.button_w(label);
                right -= w;
                let on = id != MAIN || chosen.is_some();
                if ui.enabled(on, |ui| ui.button(id, rect(right, r.bottom() - 24.0 - CONTROL_H, w, CONTROL_H), label, kind)) {
                    hit = id;
                }
                right -= 12.0;
            }
            hit
        };
        if hit == MAIN || used {
            if let Some((_, preset, _)) = &chosen
                && !used
            {
                self.use_preset(preset);
            } else if let Some(i) = b.selected.as_ref().and_then(|f| self.presets().iter().position(|s| s.path == *f)) {
                self.use_preset_at(i);
            }
            return false;
        }
        hit != BACK
    }

    fn not_games_panel(&mut self, ui: &mut Ui, r: Rect) -> bool {
        let p = ui.colors();
        title(ui, r, "Programs that aren't games");
        let names = self.data.choices.not_game_names.clone();
        let (x, w) = (r.x + 24.0, r.w - 48.0);
        let text = if names.is_empty() {
            "None yet. When the Games tab shows a program that isn't a game, click “Not a game” on its card and Phosphor won't \
             show it again."
        } else {
            "Phosphor never shows these as the game."
        };
        let y = r.y + 56.0;
        let h = ui.paragraph(text, rect(x, y, w, 60.0), Font::Body, p.text);
        let mut back = None;
        let view = rect(x, y + h + 8.0, w, r.h - 56.0 - h - 8.0 - 128.0);
        ui.scroll(SCROLL, view, |ui, b| {
            for (i, name) in names.iter().enumerate() {
                let row = rect(b.x, b.y + i as f32 * 40.0, b.w, 40.0);
                ui.text_cut(name, rect(row.x, row.y, row.w - 130.0, row.h), Font::Body, p.text, LEFT);
                let bw = ui.button_w("Show again");
                let button = rect(row.right() - bw - 12.0, row.y + 4.0, bw, CONTROL_H);
                if ui.button(ITEMS + i as u32, button, "Show again", Kind::Normal) {
                    back = Some(i);
                }
            }
            names.len() as f32 * 40.0
        });
        let note = "Browsers, game launchers, chat apps, Windows' own apps and other common programs are never games already.";
        ui.text(note, rect(x, r.bottom() - 112.0, w, 40.0), Font::Small, p.text2, WRAP);
        if let Some(i) = back {
            self.set_not_game(&names[i], false);
            self.rescan();
        }
        buttons(ui, r, &[(MAIN, "Close", Kind::Primary)]) != MAIN
    }
}
