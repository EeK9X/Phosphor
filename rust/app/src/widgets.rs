//! Small controls the shared parts don't have, and the places and numbers the pages share.

use appkit::canvas::{Canvas, CENTER, Font, LEFT};
use appkit::geom::{Rect, rect};
use appkit::theme::Color;
use appkit::ui::{CONTROL_H, Id, Ui};
use phosphor_core::card::Tone;
use phosphor_core::hotkeys::Hotkeys;

/// The page's left edge and the width of what is on it.
pub const LEFT_X: f32 = 24.0;
pub const WIDE: f32 = 792.0;
/// Two cards side by side.
pub const HALF: f32 = 388.0;
pub const RIGHT_X: f32 = LEFT_X + HALF + 16.0;
/// From a page's first card to its last line.
pub const FOOTER: f32 = 582.0;

pub fn tone_color(ui: &Ui, tone: Tone) -> Color {
    let p = ui.colors();
    match tone {
        Tone::Plain => p.text2,
        Tone::Good => p.success,
        Tone::Warn => p.warning,
        Tone::Bad => p.danger,
    }
}

pub fn chevron(ui: &mut Ui, x: f32, y: f32, down: bool, c: Color) {
    let points = if down { [(-4.0, -2.0), (0.0, 2.0), (4.0, -2.0)] } else { [(-2.0, -4.0), (2.0, 0.0), (-2.0, 4.0)] };
    let [a, b, d] = points.map(|(dx, dy)| (x + dx, y + dy));
    ui.c.line(a, b, c, 1.5);
    ui.c.line(b, d, c, 1.5);
}

/// Opens a menu with a hint for every choice. True when it was clicked.
pub fn choice_box(ui: &mut Ui, id: Id, r: Rect, text: &str) -> bool {
    let hit = ui.click(id, r);
    if ui.painting() {
        let p = ui.colors();
        ui.c.fill_round(r, 8.0, if ui.hovered(id) { p.surface3 } else { p.surface2 });
        ui.c.stroke_round(r, 8.0, p.control, 1.0);
        ui.text_cut(text, rect(r.x + 12.0, r.y, r.w - 40.0, r.h), Font::Body, p.text, LEFT);
        chevron(ui, r.right() - 18.0, r.y + r.h / 2.0, true, p.text2);
        ui.ring(id, r, 8.0);
    }
    hit
}

/// A link that ends at `right`. Returns whether it was clicked and where it starts.
pub fn right_link(ui: &mut Ui, id: Id, right: f32, y: f32, text: &str, font: Font) -> (bool, f32) {
    let x = right - ui.c.text_width(text, font).ceil() - 1.0;
    (ui.link(id, x, y, text, font).0, x)
}

pub fn heading(ui: &mut Ui, x: f32, y: f32, w: f32, text: &str) {
    let ink = ui.colors().text;
    ui.text(text, rect(x, y, w, 24.0), Font::Heading, ink, LEFT);
}

/// The shortcuts that work in the game, at the foot of the page.
pub fn key_hints(ui: &mut Ui, y: f32, player: bool, keys: &Hotkeys) {
    if !ui.painting() {
        return;
    }
    let p = ui.colors();
    ui.divider(LEFT_X, y, WIDE);
    let y = y + 10.0;
    let place = if player { "In a player" } else { "In game" };
    let mut x = LEFT_X;
    ui.text(place, rect(x, y, 90.0, CONTROL_H), Font::Body, p.text2, LEFT);
    x += ui.c.text_width(place, Font::Body) + 16.0;
    for (key, what) in [(keys.toggle, "Filter on/off"), (keys.mask, "Next mask"), (keys.reload, "Reload settings")] {
        let name = key.name();
        if name.is_empty() {
            continue;
        }
        let cap = rect(x, y + 5.0, ui.c.text_width(&name, Font::Small) + 16.0, 22.0);
        ui.c.fill_round(cap, 4.0, p.surface);
        ui.c.stroke_round(cap, 4.0, p.control, 1.0);
        ui.text(&name, cap, Font::Small, p.text, CENTER);
        x = cap.right() + 8.0;
        let w = ui.c.text_width(what, Font::Body) + 2.0;
        ui.text(what, rect(x, y, w, CONTROL_H), Font::Body, p.text2, LEFT);
        x += w + 20.0;
    }
}
