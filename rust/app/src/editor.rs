//! The settings being changed: the defaults, the video look, or a game's. Shared settings and saved games save by
//! themselves. Changes to a game without saved settings show in it at once and wait for "Save for this game".

use std::collections::HashMap;

use appkit::ui::Kind;
use phosphor_core::control::Target;
use phosphor_core::edit::{Memory, copy_look, model_resolution, reset_page, same_page_values, same_settings, set_phosphors};
use phosphor_core::look::Model;
use phosphor_core::preset::Preset;
use phosphor_core::settings::{Page, Settings};
use phosphor_core::suggest;

use crate::Phosphor;
use crate::data::{DEFAULTS, Data, VIDEO};

/// Runs out a moment after the last step of a slider.
pub const SAVE_TIMER: u32 = 1;

#[derive(Default)]
pub struct Editor {
    /// `default`, `video`, a file name in lower case, or `retroarch.exe@nes` for one console of an emulator.
    pub section: String,
    /// The game's full path, when it is known.
    pub path: String,
    pub now: Settings,
    /// The game has saved settings of its own.
    pub saved: bool,
    /// A slider still moves: written when it stops.
    pub dirty: bool,
    /// Unsaved changes of games, until the game or the app closes.
    pending: HashMap<String, Settings>,
    /// The section and what it was before one or more picks in a row.
    undo: Option<(String, Settings)>,
    /// The person's own values of each section, from before a model was picked.
    custom: HashMap<String, Settings>,
    memory: HashMap<String, Memory>,
    /// Lines of the games list.
    pub summaries: HashMap<String, String>,
}

impl Editor {
    pub fn new(section: &str) -> Editor {
        Editor { section: section.into(), ..Editor::default() }
    }
    pub fn is_defaults(&self) -> bool {
        self.section == DEFAULTS
    }
    pub fn is_video(&self) -> bool {
        self.section == VIDEO
    }
    /// Kept in the settings file and saved at once.
    pub fn is_shared(&self) -> bool {
        self.is_defaults() || self.is_video()
    }
    pub fn unsaved(&self, section: &str) -> bool {
        self.pending.contains_key(section)
    }
    /// What Undo goes back to.
    pub fn undo(&self) -> Option<&Settings> {
        self.undo.as_ref().filter(|(s, _)| *s == self.section).map(|(_, s)| s)
    }
    pub fn model(&self) -> Model {
        Model::from_index(self.now.model)
    }
    fn memory(&mut self) -> &mut Memory {
        self.memory.entry(self.section.clone()).or_default()
    }
    /// What the settings would be with this model: for its sample picture, or to use it.
    pub fn with_model(&self, model: Model) -> Settings {
        let mut s = self.now;
        if model == Model::Custom {
            if let Some(own) = self.custom.get(&self.section).filter(|_| self.model() != Model::Custom) {
                copy_look(own, &mut s);
            }
            s.model = Model::Custom.index();
            return s;
        }
        s.apply_model(model);
        if !self.is_video() {
            // A copy: looking changes nothing.
            let mut memory = self.memory.get(&self.section).copied().unwrap_or_default();
            model_resolution(&mut s, model, &mut memory);
        }
        s
    }
}

/// The program of a section name.
pub fn program_of(section: &str) -> &str {
    suggest::split_section(section).map_or(section, |(program, _)| program)
}

impl Phosphor {
    pub fn select(&mut self, section: &str, path: &str) {
        self.commit();
        self.editor.section = section.to_string();
        self.editor.path = path.to_string();
        self.load_edit();
        self.follow_game_switch();
        self.host.repaint();
    }

    /// The on/off state follows the shortcut in the game.
    fn follow_game_switch(&mut self) {
        if let Some(s) = self.live_status() {
            self.editor.now.enabled = s.filter_on;
        }
    }

    pub fn load_edit(&mut self) {
        let e = &mut self.editor;
        e.undo = None;
        e.dirty = false;
        e.saved = !e.is_shared() && self.data.has_profile(&e.section);
        e.now = match e.pending.get(&e.section) {
            Some(p) if !e.saved && !e.is_shared() => *p,
            _ => self.data.load(&e.section),
        };
    }

    /// A section's settings now: unsaved changes first, else its file.
    pub fn settings_of(&self, section: &str) -> Settings {
        self.editor.pending.get(section).copied().unwrap_or_else(|| self.data.load(section))
    }

    /// Settings of its own, saved or not.
    pub fn has_own(&self, section: &str) -> bool {
        self.data.has_profile(section)
            || self.editor.unsaved(section)
            || (self.editor.dirty && self.editor.section == section)
    }

    /// Writes what a slider left unwritten.
    pub fn commit(&mut self) {
        self.host.timer(SAVE_TIMER, 0, 0);
        if self.editor.dirty {
            self.write_edit();
        }
    }
    pub fn write_edit(&mut self) {
        let e = &mut self.editor;
        e.dirty = false;
        if e.is_shared() {
            self.data.save_shared(&e.section, &e.now);
        } else if e.saved {
            self.data.save_profile(&e.section, &e.now);
        } else {
            e.pending.insert(e.section.clone(), e.now);
        }
    }

    /// `f` changes a value by hand, which ends Undo. `look`: a value of the CRT model's look, so the model becomes
    /// Custom. `moving`: a slider that may still move.
    pub fn set(&mut self, look: bool, moving: bool, f: impl FnOnce(&mut Settings)) {
        let mut s = self.editor.now;
        f(&mut s);
        if s == self.editor.now {
            return;
        }
        if look {
            s.model = Model::Custom.index();
        }
        self.editor.undo = None;
        self.editor.now = s;
        self.changed(moving);
    }
    pub fn change(&mut self, f: impl FnOnce(&mut Settings)) {
        self.set(false, false, f);
    }
    /// Running games see it at once. `moving`: a slider, so the file waits until it stops.
    pub fn changed(&mut self, moving: bool) {
        self.editor.summaries.clear();
        if moving {
            self.editor.dirty = true;
            self.host.timer(SAVE_TIMER, 300, 100);
        } else {
            self.write_edit();
        }
        self.push_live();
        self.host.repaint();
    }
    pub fn push_live(&mut self) {
        let target = match self.editor.section.as_str() {
            DEFAULTS => Target::Defaults,
            VIDEO => Target::Video,
            section => Target::Game { exe: program_of(section).to_string(), own: self.has_own(section) },
        };
        let now = self.editor.now;
        self.push(&target, &now);
    }

    /// "Save for this game".
    pub fn save_for_game(&mut self) {
        let e = &mut self.editor;
        if e.is_shared() {
            return;
        }
        e.summaries.clear();
        e.dirty = false;
        if self.data.save_profile(&e.section, &e.now) {
            e.pending.remove(&e.section);
            e.saved = true;
        } else {
            let text = format!(
                "Phosphor can't write to its profiles folder:\n{}\n\nChoose another one in Options.",
                self.data.profiles_folder().display()
            );
            self.say("Couldn't save this game's settings", &text);
        }
        self.host.repaint();
    }

    /// The game's unsaved changes end with it, also those for single consoles of an emulator.
    pub fn drop_unsaved(&mut self, program: &str) {
        self.editor.pending.retain(|s, _| program_of(s) != program);
        if program_of(&self.editor.section) == program && !self.editor.saved {
            self.load_edit();
        }
    }

    // ---- models and presets, which Undo takes back ----

    fn pick(&mut self, new: Settings) {
        let e = &mut self.editor;
        let before = e.now;
        if same_page_values(&before, &new) {
            return;
        }
        match e.undo.take() {
            // Back where the picks started: nothing left to undo.
            Some((section, first)) if section == e.section => {
                e.undo =
                    (!same_settings(&first, &new, true) || first.source_lines != new.source_lines).then_some((section, first));
            }
            _ => e.undo = Some((e.section.clone(), before)),
        }
        e.now = new;
        self.changed(false);
    }

    fn keep_custom(&mut self) {
        let e = &mut self.editor;
        if e.model() == Model::Custom {
            e.custom.insert(e.section.clone(), e.now);
        }
    }

    pub fn pick_model(&mut self, model: Model) {
        if self.active_preset().is_none() && model != Model::Custom {
            self.keep_custom();
        }
        let new = self.editor.with_model(model);
        if model != Model::Custom && !self.editor.is_video() {
            let mut s = self.editor.now;
            model_resolution(&mut s, model, self.editor.memory());
        }
        self.pick(new);
    }

    pub fn use_preset(&mut self, preset: &Preset) {
        if self.active_preset().is_none() {
            self.keep_custom();
        }
        let mut p = preset.clone();
        if self.editor.is_video() {
            // Videos have no game type.
            p.pixel_art = None;
        }
        let mut new = self.editor.now;
        let with_shape = new.model_shape;
        p.use_on(&mut new, with_shape);
        self.pick(new);
    }

    pub fn undo_pick(&mut self) {
        let Some(mut before) = self.editor.undo().copied() else { return };
        // The filter switch isn't part of a pick.
        before.enabled = self.editor.now.enabled;
        self.go_back_to(before);
    }
    pub fn go_back_to(&mut self, before: Settings) {
        self.editor.undo = None;
        self.editor.now = before;
        self.changed(false);
        let e = &mut self.editor;
        if !e.is_shared() && !e.saved && self.data.load(&e.section) == before {
            // Nothing is left to save.
            e.pending.remove(&e.section);
            self.push_live();
        }
    }

    pub fn pick_phosphors(&mut self, phosphors: i32) {
        let mut s = self.editor.now;
        set_phosphors(&mut s, phosphors, self.editor.memory());
        self.set(true, false, |now| *now = s);
    }

    /// "Use the model's tube and bezel". A look changed by hand brings the tube of the model it came from.
    pub fn use_model_shape(&mut self, on: bool) {
        self.change(|s| {
            s.model_shape = on;
            let model = if on { s.shape_model() } else { Model::Custom };
            s.apply_model_shape(model);
        });
    }

    // ---- resets ----

    /// "Reset <page>".
    pub fn reset_page(&mut self, page: Page) {
        let e = &self.editor;
        let base = if e.is_shared() { Data::factory(&e.section) } else { self.data.load(DEFAULTS) };
        let mut new = e.now;
        reset_page(&mut new, page, &base);
        self.pick(new);
    }

    /// "Factory reset", "Use defaults" or "Discard".
    pub fn reset(&mut self) {
        if self.editor.is_shared() {
            let (title, text) = if self.editor.is_video() {
                ("Reset the video look?", "Video players go back to how Phosphor came. Games are not affected.")
            } else {
                ("Reset default settings?", "Games with their own settings are not affected.")
            };
            if self.confirm(title, text, "Reset") {
                self.go_back_to(Data::factory(&self.editor.section));
            }
            return;
        }
        if self.editor.saved {
            let title = format!("Use default settings for {}?", self.selected_name());
            if !self.confirm(&title, "This game's own settings will be deleted.", "Reset") {
                return;
            }
            self.data.delete_profile(&self.editor.section);
        }
        self.host.timer(SAVE_TIMER, 0, 0);
        self.editor.summaries.clear();
        self.editor.pending.remove(&self.editor.section);
        self.load_edit();
        self.follow_game_switch();
        self.push_live();
        self.host.repaint();
    }

    /// A question whose button deletes something.
    pub fn confirm(&self, heading: &str, text: &str, action: &str) -> bool {
        appkit::dialog::confirm(self.host.main_window(), self.host.info().name, heading, text, action, Kind::Danger)
    }
    pub fn say(&self, heading: &str, text: &str) {
        appkit::dialog::info(self.host.main_window(), self.host.info().name, heading, text);
    }

    /// Whose settings are shown.
    pub fn selected_name(&self) -> String {
        match self.editor.section.as_str() {
            DEFAULTS => "Default settings".into(),
            VIDEO => "Video players".into(),
            section => {
                let name = if self.editor.path.is_empty() {
                    program_of(section).to_string()
                } else {
                    self.game_name(&self.editor.path, "")
                };
                let console = suggest::split_section(section).and_then(|(_, id)| self.suggestions().console(id));
                console.map_or_else(|| name.clone(), |c| format!("{name}: {}", c.name))
            }
        }
    }
}
