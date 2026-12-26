//! The Games tab: the running game, and the list of games Phosphor is on for.

use appkit::canvas::{Canvas, CENTER, Font, LEFT, RIGHT, WRAP};
use appkit::geom::{Rect, rect};
use appkit::ui::{CONTROL_H, Kind, List, ListEvent, Ui};
use phosphor_core::card::{Card, NO_GAME, Tone};
use phosphor_core::game_filter;
use phosphor_core::text::file_name;
use phosphor_win::places::anti_cheat;

use crate::data::DEFAULTS;
use crate::editor::program_of;
use crate::engine::{now, section_for, stem};
use crate::widgets::{LEFT_X, WIDE, chevron, heading, right_link, tone_color};
use crate::{Phosphor, Tab, detect};

const TOGGLE: u32 = 20;
const OPEN_CRT: u32 = 21;
const NOT_GAME: u32 = 22;
const TRY_IT: u32 = 23;
const NOT_NOW: u32 = 24;
pub const LIST: u32 = 25;
const ADD: u32 = 26;
const REMOVE: u32 = 27;
const EDIT: u32 = 28;

const ROW_H: f32 = 48.0;
const ROWS: f32 = 7.0;

/// A line of the list; the first one is the default settings, without a path.
pub struct Row {
    pub path: String,
    pub name: String,
}

impl Phosphor {
    pub fn rows(&self) -> Vec<Row> {
        let mut rows = vec![Row { path: String::new(), name: "Default settings".into() }];
        rows.extend(self.data.games.distinct().iter().map(|e| Row {
            path: e.path.clone(),
            name: if e.name.is_empty() { stem(&e.path).to_string() } else { e.name.clone() },
        }));
        rows
    }
    /// The line whose settings are shown. Games are told apart by their full path.
    pub fn selected_row(&self, rows: &[Row]) -> Option<usize> {
        match self.editor.path.as_str() {
            "" => self.editor.is_defaults().then_some(0),
            path => rows.iter().position(|r| r.path.eq_ignore_ascii_case(path)),
        }
    }
    pub fn select_row(&mut self, row: &Row) {
        if row.path.is_empty() {
            self.select(DEFAULTS, "");
        } else {
            self.select(&section_for(&row.path), &row.path);
        }
    }

    fn summary(&mut self, row: &Row) -> String {
        if row.path.is_empty() {
            return "For games without their own settings".into();
        }
        if self.engine.guarded.iter().any(|g| g.eq_ignore_ascii_case(&row.path)) {
            return "Anti-cheat found, filter off".into();
        }
        let section = section_for(&row.path);
        if let Some(s) = self.editor.summaries.get(&section) {
            return s.clone();
        }
        let text = if self.data.has_profile(&section) {
            let s = self.data.load(&section);
            let model = phosphor_core::look::Model::from_index(s.model).name();
            format!("{model} · {} · filter {}", s.resolution_text(false), if s.enabled { "on" } else { "off" })
        } else {
            "Uses default settings".into()
        };
        self.editor.summaries.insert(section, text.clone());
        text
    }

    pub fn games_page(&mut self, ui: &mut Ui, y: f32) {
        self.game_card(ui, rect(LEFT_X, y, WIDE, 122.0));
        heading(ui, LEFT_X, y + 134.0, 400.0, "Your games");
        let p = ui.colors();
        let rows = self.rows();
        let selected = self.selected_row(&rows);
        let r = rect(LEFT_X, y + 164.0, WIDE, ROW_H * ROWS + 8.0);
        ui.card(r);
        let running = self.engine.current.as_ref().map(|c| (c.program.path.clone(), c.status.is_some(), c.program.by_layer()));
        if std::mem::take(&mut self.scroll_to_selected) {
            let end = selected.map_or(0.0, |i| (i + 1) as f32 * ROW_H);
            ui.scroll_to(LIST, end - ROWS * ROW_H);
        }
        let list = List { count: rows.len(), row_h: ROW_H, selected, checks: false };
        let hit = ui.list(LIST, r.inset(4.0), list, |ui, i, b, sel| {
            if !ui.painting() {
                return;
            }
            let row = &rows[i];
            if sel {
                ui.c.fill_round(rect(b.x + 2.0, b.y + 12.0, 4.0, b.h - 24.0), 2.0, p.accent);
            }
            ui.text_cut(&row.name, rect(b.x + 16.0, b.y, 290.0, b.h), if i == 0 { Font::Bold } else { Font::Body }, p.text, LEFT);
            let summary = self.summary(row);
            ui.text_cut(&summary, rect(b.x + 318.0, b.y, 300.0, b.h), Font::Body, p.text2, LEFT);
            if let Some((path, filtered, by_layer)) = &running
                && !row.path.is_empty()
                && row.path.eq_ignore_ascii_case(path)
            {
                let (text, ink) = match (filtered, by_layer) {
                    (true, _) => ("Running", p.success),
                    (false, true) => ("Restart", p.warning),
                    _ => ("Running", p.text2),
                };
                ui.text(text, rect(b.right() - 136.0, b.y, 104.0, b.h), Font::Body, ink, RIGHT);
            }
            chevron(ui, b.right() - 18.0, b.y + b.h / 2.0, false, p.text2);
            if i == 0 && rows.len() > 1 {
                ui.divider(b.x + 12.0, b.bottom() - 0.5, b.w - 24.0);
            }
        });
        if rows.len() == 1 {
            let empty = rect(r.x, r.y + ROW_H, r.w, r.h - ROW_H);
            ui.text("No games yet. Start a game, or click Add a game.", empty, Font::Body, p.text2, CENTER);
        }
        match hit {
            Some(ListEvent::Select(i)) => self.select_row(&rows[i]),
            Some(ListEvent::Open(i)) => {
                self.select_row(&rows[i]);
                self.set_tab(Tab::Filter);
            }
            _ => {}
        }
        let y = r.bottom() + 12.0;
        let mut x = LEFT_X;
        let mut button = |ui: &mut Ui, id, label: &str, kind| {
            let r = rect(x, y, ui.button_w(label), CONTROL_H);
            x = r.right() + 12.0;
            ui.button(id, r, label, kind)
        };
        if button(ui, ADD, "Add a game…", Kind::Primary) {
            self.add_game_dialog();
        }
        ui.tip("Pick a game's .exe file.");
        let can_remove = selected.is_some_and(|i| i > 0);
        if ui.enabled(can_remove, |ui| button(ui, REMOVE, "Remove", Kind::Normal)) {
            self.remove_selected();
        }
        ui.tip("Stops Phosphor loading in the selected game and deletes its settings.");
        if button(ui, EDIT, "Edit CRT settings", Kind::Normal) {
            self.set_tab(Tab::Filter);
        }
        ui.tip("Change the CRT settings of the selected game.");
    }

    fn game_card(&mut self, ui: &mut Ui, r: Rect) {
        let p = ui.colors();
        ui.card(r);
        let Some(current) = &self.engine.current else {
            let text = |ui: &mut Ui, s, y, font, ink| ui.text(s, rect(r.x + 16.0, y, r.w - 32.0, 26.0), font, ink, LEFT);
            text(ui, NO_GAME[0], r.y + 14.0, Font::Title, p.text);
            text(ui, NO_GAME[1], r.y + 42.0, Font::Body, p.text2);
            return;
        };
        let path = current.program.path.clone();
        let listed = self.data.games.has(&path);
        let Card { name, detail, status, tone, can_switch } = self.card().unwrap_or_default();
        let dot = tone != Tone::Plain;
        let ink = tone_color(ui, tone);
        if dot {
            ui.c.fill_circle(r.x + 21.0, r.y + 28.0, 5.0, ink);
        }
        let x = r.x + if dot { 34.0 } else { 16.0 };
        let w = r.right() - 320.0 - x;
        ui.text_cut(&name, rect(x, r.y + 14.0, w, 28.0), Font::Title, p.text, LEFT);
        ui.text_cut(&detail, rect(x, r.y + 42.0, w, 20.0), Font::Body, p.text2, LEFT);

        let toggle = rect(r.right() - 308.0, r.y + 8.0, 304.0, 40.0);
        let can = can_switch || listed;
        if ui.enabled(can, |ui| ui.toggle_row(TOGGLE, toggle, "Use Phosphor in this game", "", listed, None)) {
            self.toggle_current();
        }
        ui.tip("On: the filter loads every time this game starts. Off: the game runs untouched.");
        let b = rect(r.right() - 156.0, r.bottom() - 48.0, 140.0, CONTROL_H);
        if listed {
            if ui.button(OPEN_CRT, b, "CRT settings", Kind::Normal) {
                let section = self.engine.current.as_ref().map(|c| self.section_of(&c.program)).unwrap_or_default();
                self.select(&section, &path);
                self.set_tab(Tab::Filter);
            }
            ui.tip("Change how the filter looks in this game.");
        } else {
            if ui.button(NOT_GAME, b, "Not a game", Kind::Normal) {
                self.set_not_game(&path, true);
                self.clear_current();
                self.rescan();
            }
            ui.tip(
                "This program isn't a game: Phosphor won't show it here again. Programs that aren't games, on the Options tab, \
                 brings it back.",
            );
        }

        let (sx, right) = (r.x + 16.0, b.x - 16.0);
        let Some(s) = self.suggestion(tone == Tone::Good) else {
            ui.text(&status, rect(sx, r.y + 68.0, right - sx, 42.0), Font::Body, ink, WRAP);
            return;
        };
        ui.text_cut(&status, rect(sx, r.y + 64.0, right - sx, 20.0), Font::Body, ink, LEFT);
        let (no, left) = right_link(ui, NOT_NOW, right, r.y + 90.0, "Not now", Font::Body);
        ui.tip("No suggestion for this game again. Suggest presets for emulators, in the Presets menu, turns all suggestions off.");
        let label = if s.preset.is_some() { "Try it" } else { "Get it" };
        let (yes, left) = right_link(ui, TRY_IT, left - 16.0, r.y + 90.0, label, Font::Body);
        ui.tip(if s.preset.is_some() {
            "Uses the suggested preset in this game now. Undo on the CRT model card takes it back; Save for this game keeps it."
        } else {
            "This preset isn't on your PC yet. Phosphor downloads its preset library first, then tries the preset in this game."
        });
        ui.text_cut(&s.text, rect(sx, r.y + 90.0, left - 12.0 - sx, 20.0), Font::Body, p.text, LEFT);
        if no {
            self.dismiss_suggestion();
        }
        if yes {
            self.try_suggestion(true);
        }
    }

    // ---- actions ----

    pub fn toggle_current(&mut self) {
        let Some(c) = &self.engine.current else { return };
        let (path, title) = (c.program.path.clone(), c.program.title.clone());
        if self.data.games.has(&path) {
            self.data.games.remove(&path);
            self.apply_games();
            return;
        }
        if c.program.anti_cheat.is_some() || !c.program.readable {
            return;
        }
        let name = self.game_name(&path, &title);
        self.data.games.add(&path, &name, now());
        self.apply_games();
        self.select(&section_for(&path), &path);
        // Direct3D and OpenGL start right away.
        self.load_module();
    }

    /// Puts a program on the person's list of programs that aren't games, or takes it off.
    pub fn set_not_game(&mut self, path: &str, not_game: bool) {
        let list = game_filter::with_name(&self.data.choices.not_games, path, not_game);
        self.data.choose("not_games", &list);
    }

    fn add_game_dialog(&mut self) {
        let owner = self.host.main_window();
        if let Some(path) = appkit::sys::pick_file(owner, "Add a game to Phosphor", "Games", "*.exe") {
            self.add_game(&path.to_string_lossy());
        }
    }

    pub fn add_game(&mut self, path: &str) {
        if self.data.players.has(path) {
            if self.data.choices.videos {
                self.say(
                    "This is one of your video players",
                    "Remove it on the Videos tab first, then add it here as a game.",
                );
                return;
            }
            // The Videos tab is off: the games list wins.
            self.data.players.remove(path);
        }
        if let Some(what) = anti_cheat(std::path::Path::new(path)) {
            let text = "Anti-cheat can treat a filter as cheating, so Phosphor stays out of this game.";
            self.say("This game has anti-cheat", &format!("{what} is next to it. {text}"));
            return;
        }
        let name = detect::description(path).unwrap_or_else(|| stem(path).to_string());
        self.data.games.add(path, &name, now());
        // Added on purpose: it is a game.
        self.set_not_game(path, false);
        self.apply_games();
        self.select(&section_for(path), path);
        self.load_module();
        self.scroll_to_selected = true;
    }

    pub fn remove_selected(&mut self) {
        let mut rows = self.rows();
        let Some(i) = self.selected_row(&rows).filter(|i| *i > 0) else { return };
        let row = rows.swap_remove(i);
        let program = section_for(&row.path);
        // Another game with the same file name shares the settings.
        let shared = self.data.games.paths().any(|p| !p.eq_ignore_ascii_case(&row.path) && section_for(p) == program);
        let text = if shared {
            format!("Phosphor stops loading in this game. Its settings stay: another {} in your list uses them.", file_name(&row.path))
        } else {
            "Phosphor stops loading in this game and deletes its settings.".to_string()
        };
        if !self.confirm(&format!("Remove {}?", row.name), &text, "Remove") {
            return;
        }
        self.data.games.remove(&row.path);
        if !shared {
            self.data.delete_profiles(&program);
            self.drop_unsaved(&program);
        }
        if program_of(&self.editor.section) == program {
            self.editor.dirty = false;
            self.select(DEFAULTS, "");
        }
        self.apply_games();
    }
}
