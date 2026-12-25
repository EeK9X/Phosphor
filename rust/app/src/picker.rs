//! "Pick over the game": the window becomes a low panel at the bottom left of the game's screen, above the game, where
//! presets and CRT models can be tried live.

use appkit::canvas::{Canvas, Font, LEFT, WRAP};
use appkit::geom::rect;
use appkit::ui::{CONTROL_H, Kind, List, ListEvent, Ui};
use phosphor_core::preset::split_name;
use phosphor_core::settings::Settings;
use windows::Win32::Foundation::{HWND, RECT};
use windows::Win32::UI::WindowsAndMessaging::{
    GetWindowRect, HWND_NOTOPMOST, HWND_TOPMOST, IsZoomed, SW_RESTORE, SWP_NOACTIVATE, SetWindowPos, ShowWindow,
};

use crate::Phosphor;
use crate::filter::MODEL_ORDER;
use crate::widgets::{LEFT_X, WIDE, key_hints};

const GROUPS: u32 = 750;
const ITEMS: u32 = 751;
const UNDO: u32 = 752;
const KEEP: u32 = 753;

/// Height of the panel's page, in units.
const HEIGHT: f32 = 268.0;

pub struct Picker {
    before: Settings,
    /// Where the window was.
    place: RECT,
    /// 0: the CRT models, then the groups of presets.
    group: usize,
}

impl Phosphor {
    pub fn open_picker(&mut self) {
        let Some(window) = self.host.main_window() else { return };
        self.commit();
        self.presets_changed();
        let active = self.active_preset();
        let groups = self.preset_groups();
        let group = active.and_then(|a| groups.iter().position(|g| g.items.contains(&a))).map_or(0, |i| i + 1);
        let mut place = RECT::default();
        // SAFETY: our own window and structure.
        unsafe {
            if IsZoomed(window).as_bool() {
                _ = ShowWindow(window, SW_RESTORE);
            }
            _ = GetWindowRect(window, &mut place);
        }
        self.picker = Some(Picker { before: self.editor.now, place, group });
        let game = self.engine.current.as_ref().filter(|_| self.selected_runs()).map(|c| c.program.window).filter(|w| *w != 0);
        let game = game.map(|w| HWND(std::ptr::without_provenance_mut(w)));
        let area = appkit::sys::work_area(game.or(Some(window)));
        let width = (place.right - place.left).min(area.right - area.left);
        let title = place.bottom - place.top - client_height(window);
        let height = title + (HEIGHT * width as f32 / self.host_width()).round() as i32;
        let (x, y) = (area.left + 16, area.bottom - height - 16);
        // SAFETY: moves our own window.
        unsafe { _ = SetWindowPos(window, Some(HWND_TOPMOST), x, y, width, height, SWP_NOACTIVATE) };
        self.host.focus(ITEMS);
        self.host.repaint();
    }

    /// The page's width in units: it grows with the window.
    fn host_width(&self) -> f32 {
        crate::DESIGN.0
    }

    pub fn close_picker(&mut self) {
        let (Some(p), Some(window)) = (self.picker.take(), self.host.main_window()) else { return };
        let r = p.place;
        // SAFETY: as above.
        unsafe {
            _ = SetWindowPos(window, Some(HWND_NOTOPMOST), r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE);
        }
        self.host.repaint();
    }

    pub fn picker_frame(&mut self, ui: &mut Ui) {
        let Some(Picker { before, group, .. }) = self.picker else { return };
        let p = ui.colors();
        ui.text_cut(
            &format!("Pick over the game: {}", self.selected_name()),
            rect(LEFT_X, 12.0, 460.0, CONTROL_H),
            Font::Heading,
            p.text,
            LEFT,
        );
        let mut right = LEFT_X + WIDE;
        let mut button = |ui: &mut Ui, id, label: &str, kind, on| {
            let w = ui.button_w(label);
            right -= w;
            let hit = ui.enabled(on, |ui| ui.button(id, rect(right, 12.0, w, CONTROL_H), label, kind));
            right -= 12.0;
            hit
        };
        let keep = button(ui, KEEP, "Keep and close", Kind::Primary, true);
        ui.tip("Back to Phosphor's normal window. The look you picked stays.");
        let changed = self.editor.now != Settings { enabled: self.editor.now.enabled, ..before };
        let undo = button(ui, UNDO, "Undo", Kind::Normal, changed);
        ui.tip("Puts back the look from before this panel opened.");

        let groups = self.preset_groups();
        let mut names = vec!["CRT models".to_string()];
        names.extend(groups.iter().map(|g| g.name.clone()));
        let group = group.min(groups.len());
        let left = rect(LEFT_X, 54.0, 184.0, 160.0);
        let list = List { count: names.len(), row_h: 32.0, selected: Some(group), checks: false };
        let picked = ui.list(GROUPS, left, list, |ui, i, b, _| {
            ui.text_cut(&names[i], rect(b.x + 12.0, b.y, b.w - 20.0, b.h), Font::Body, p.text, LEFT);
        });
        if let Some(ListEvent::Select(i) | ListEvent::Open(i)) = picked {
            if let Some(p) = &mut self.picker {
                p.group = i;
            }
            ui.scroll_to(ITEMS, 0.0);
        }

        let models = &MODEL_ORDER[..MODEL_ORDER.len() - 1];
        let active = self.active_preset();
        let (labels, about, selected): (Vec<String>, Vec<String>, Option<usize>) = if group == 0 {
            let at = models.iter().position(|m| m.index() == self.editor.now.model);
            (models.iter().map(|m| m.name().into()).collect(), models.iter().map(|m| m.about().into()).collect(), at)
        } else {
            let g = &groups[group - 1];
            let list = self.presets();
            let label = |i: &usize| if g.yours { list[*i].preset.name.clone() } else { split_name(&list[*i].preset.name).1.into() };
            let about = g.items.iter().map(|i| list[*i].preset.description.clone()).collect();
            (g.items.iter().map(label).collect(), about, active.and_then(|a| g.items.iter().position(|i| *i == a)))
        };
        let middle = rect(left.right() + 16.0, left.y, 320.0, left.h);
        ui.c.stroke_round(middle.inset(-1.0), 8.0, p.border, 1.0);
        let list = List { count: labels.len(), row_h: 32.0, selected, checks: false };
        let hit = ui.list(ITEMS, middle, list, |ui, i, b, sel| {
            let font = if sel { Font::Bold } else { Font::Body };
            ui.text_cut(&labels[i], rect(b.x + 12.0, b.y, b.w - 24.0, b.h), font, p.text, LEFT);
        });
        let side = rect(middle.right() + 20.0, left.y, LEFT_X + WIDE - middle.right() - 20.0, left.h);
        match selected {
            Some(i) => ui.text(&about[i], side, Font::Body, p.text2, WRAP),
            None => ui.text("Pick a look: the game shows it at once.", side, Font::Body, p.text2, WRAP),
        }
        key_hints(ui, 222.0, self.editor.is_video(), &self.data.keys);

        if let Some(ListEvent::Select(i) | ListEvent::Open(i)) = hit {
            if group == 0 {
                self.pick_model(models[i]);
            } else {
                self.use_preset_at(groups[group - 1].items[i]);
            }
        }
        if undo {
            self.go_back_to(Settings { enabled: self.editor.now.enabled, ..before });
        }
        if keep {
            self.close_picker();
        }
    }
}

fn client_height(window: HWND) -> i32 {
    let mut r = RECT::default();
    // SAFETY: our own window and structure.
    unsafe { _ = windows::Win32::UI::WindowsAndMessaging::GetClientRect(window, &mut r) };
    r.bottom
}
