//! What the settings pages do to the values.

use crate::look::{Model, NTSC_J_KELVIN, PHOSPHORS_NTSC_J};
use crate::settings::{FIELDS, Field, Page, Part, Settings, resolutions};

fn all_same(a: &Settings, b: &Settings, pick: impl Fn(&Field) -> bool) -> bool {
    FIELDS.iter().filter(|f| pick(f)).all(|f| f.same(a, b))
}

/// The values a CRT model sets.
pub fn same_look(a: &Settings, b: &Settings) -> bool {
    a.model == b.model && all_same(a, b, |f| f.part == Part::Look)
}

/// The same, with the tube and bezel when `shape`.
pub fn same_settings(a: &Settings, b: &Settings, shape: bool) -> bool {
    same_look(a, b) && (!shape || all_same(a, b, |f| f.part == Part::Shape))
}

/// Every value the pages show. A pick or reset that changes none of them does nothing. `line_average` isn't shown: it is
/// the other side of `decimate_x`.
pub fn same_page_values(a: &Settings, b: &Settings) -> bool {
    a.model == b.model && all_same(a, b, |f| f.page.is_some() && f.key != "line_average")
}

pub fn copy_look(from: &Settings, to: &mut Settings) {
    FIELDS.iter().filter(|f| f.part == Part::Look).for_each(|f| f.copy(from, to));
}

/// What comes back when a pick is undone by another one. Kept while the app runs.
#[derive(Clone, Copy, Default, Debug)]
pub struct Memory {
    /// Game type before the PC monitor: pixel art or not.
    pixel_art: Option<bool>,
    /// White point before the Japanese phosphors.
    white: Option<f32>,
}

/// A PC monitor shows a PC mode: picking it for a game on a TV line count moves the game to VGA, drawn as pixel art.
/// Picking a TV model for a game on a PC mode moves it back to 240p and to the game type it had. Not for videos.
pub fn model_resolution(s: &mut Settings, model: Model, memory: &mut Memory) {
    if model == Model::Custom {
        return;
    }
    let list = resolutions(false);
    let pc_now = s.resolution(false).is_some_and(|i| list[i].pc);
    if model == Model::Pc && !pc_now {
        if let Some(vga) = list.iter().find(|r| r.pc) {
            s.set_resolution(vga);
        }
        memory.pixel_art = Some(s.decimate_x);
        s.decimate_x = true;
        s.line_average = false;
    } else if model != Model::Pc && pc_now {
        if let Some(tv) = list.iter().find(|r| !r.pc && r.lines == 240) {
            s.set_resolution(tv);
        }
        if let Some(pixel_art) = memory.pixel_art {
            s.decimate_x = pixel_art;
            s.line_average = !pixel_art;
        }
    }
}

/// Japanese TVs came with a bluish 9300 K white: picking their phosphors moves the white point there, and leaving them
/// brings the old one back, unless it was changed meanwhile.
pub fn set_phosphors(s: &mut Settings, phosphors: i32, memory: &mut Memory) {
    let was = std::mem::replace(&mut s.phosphors, phosphors);
    if phosphors == PHOSPHORS_NTSC_J {
        if was != PHOSPHORS_NTSC_J {
            memory.white = (s.temperature != NTSC_J_KELVIN).then_some(s.temperature);
        }
        s.temperature = NTSC_J_KELVIN;
    } else if was == PHOSPHORS_NTSC_J && s.temperature == NTSC_J_KELVIN {
        s.temperature = memory.white.unwrap_or(6500.0);
    }
}

/// "Reset <page>": the page's values from `base`. The model comes back when the whole look is `base`'s again.
pub fn reset_page(s: &mut Settings, page: Page, base: &Settings) {
    let before = *s;
    s.copy_page(page, base);
    if !same_look(&before, s) {
        s.model = if same_look(s, base) { base.model } else { Model::Custom.index() };
    }
}
