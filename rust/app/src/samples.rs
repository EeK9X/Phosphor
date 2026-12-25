//! The sample pictures: a made-up test picture with a look, drawn once per look and size and then only copied.

use appkit::canvas::{CENTER, Canvas, Font, Picture};
use appkit::geom::{Rect, rect};
use appkit::theme::rgb;
use appkit::ui::Ui;
use phosphor_core::sample::{View, render};
use phosphor_core::settings::Settings;
use windows::Win32::Graphics::Gdi::{GetMonitorInfoW, MONITOR_DEFAULTTONEAREST, MONITORINFO, MonitorFromWindow};

use appkit::window::Host;

const KEEP: usize = 40;
const ZOOM: usize = 4;

struct Sample {
    look: Settings,
    view: View,
    inset: usize,
    main: Picture,
    /// The part of it at `at`, enlarged.
    detail: Option<Picture>,
    at: [usize; 4],
}

/// Drawn looks, the last one used at the end.
#[derive(Default)]
pub struct Samples(Vec<Sample>);

/// How large one of a game's lines is on the screen the window is on, and how wide the game's picture is in pixels.
fn scale(host: &Host, s: &Settings) -> (f64, f64) {
    let (mut w, mut h) = (3840.0, 2160.0);
    if let Some(win) = host.main_window() {
        let mut info = MONITORINFO { cbSize: size_of::<MONITORINFO>() as u32, ..Default::default() };
        // SAFETY: fills in our own structure.
        if unsafe { GetMonitorInfoW(MonitorFromWindow(win, MONITOR_DEFAULTTONEAREST), &mut info) }.as_bool() {
            let r = info.rcMonitor;
            (w, h) = (f64::from((r.right - r.left).max(1)), f64::from((r.bottom - r.top).max(1)));
        }
    }
    let lines = f64::from(s.source_lines.clamp(16, 2160));
    let per_line = h / lines;
    let per_line = if s.even_lines { per_line.floor().max(1.0) } else { per_line };
    let shape = match s.aspect {
        1 | 4 => 4.0 / 3.0,
        2 => 16.0 / 9.0,
        _ => w / h,
    };
    (per_line, if s.source_width > 0 { f64::from(s.source_width) } else { lines * shape })
}

fn picture(w: usize, h: usize, pixels: &[u32]) -> Option<Picture> {
    let bytes: Vec<u8> = pixels.iter().flat_map(|p| (p | 0xFF00_0000).to_le_bytes()).collect();
    Picture::new(w as u32, h as u32, &bytes)
}

impl Samples {
    pub fn clear(&mut self) {
        self.0 = Vec::new();
    }

    fn find(&mut self, host: &Host, s: &Settings, w: usize, h: usize, inset: usize, moving: bool) -> Option<&Sample> {
        let (pixels_per_line, game_columns) = scale(host, s);
        let view = View { width: w as u32, height: h as u32, pixels_per_line, game_columns };
        let same_size = |b: &Sample| (b.view.width, b.view.height, b.inset) == (view.width, view.height, inset);
        // The filter switch doesn't show in the picture.
        let look = Settings { enabled: true, ..*s };
        let found = self.0.iter().rposition(|b| b.look == look && b.view == view && b.inset == inset);
        // While a slider moves, the last picture stays; it is drawn again when the slider stops.
        let found = found.or_else(|| if moving { self.0.iter().rposition(same_size) } else { None });
        if let Some(i) = found {
            let b = self.0.remove(i);
            self.0.push(b);
            return self.0.last();
        }
        let px = render(s, view);
        if px.len() != w * h {
            return None;
        }
        // The middle of the color bars and gray steps, in whole pixels.
        let (cw, ch) = (inset.div_ceil(ZOOM).max(1).min(w), h.div_ceil(ZOOM).max(1));
        let (cx, cy) = ((w * 3 / 10).saturating_sub(cw / 2).min(w - cw), (h / 2).saturating_sub(ch / 2).min(h - ch));
        let detail = (inset > 0).then(|| {
            let zoomed: Vec<u32> = (0..h)
                .flat_map(|y| (0..inset).map(move |x| (x, y)))
                .map(|(x, y)| px[(cy + y / ZOOM).min(h - 1) * w + (cx + x / ZOOM).min(w - 1)])
                .collect();
            picture(inset, h, &zoomed)
        });
        if self.0.len() >= KEEP {
            self.0.remove(0);
        }
        self.0.push(Sample { look, view, inset, main: picture(w, h, &px)?, detail: detail.flatten(), at: [cx, cy, cw, ch] });
        self.0.last()
    }

    /// Draws a sample into `r`, with `inset` units at its right for the enlarged part (0: none). `moving`: a slider is
    /// being dragged.
    pub fn draw(&mut self, ui: &mut Ui, r: Rect, s: &Settings, inset: f32, moving: bool) {
        if !ui.painting() || !ui.is_visible(r) {
            return;
        }
        let k = ui.c.scale();
        let gap = if inset > 0.0 { 7.0 } else { 0.0 };
        let px = |v: f32| (v * k).round() as usize;
        let (w, h, iw) = (px(r.w - inset - gap), px(r.h), px(inset));
        if w < 8 || h < 8 {
            return;
        }
        let border = ui.colors().border_hi;
        let Some(b) = self.find(ui.host(), s, w, h, iw, moving) else { return };
        let one = 1.0 / k;
        let main = rect(r.x, r.y, w as f32 / k, h as f32 / k);
        ui.c.picture(&b.main, main.x, main.y);
        frame(ui, main, border, one);
        let Some(detail) = &b.detail else { return };
        let zoomed = rect(r.right() - iw as f32 / k, r.y, iw as f32 / k, main.h);
        ui.c.picture(detail, zoomed.x, zoomed.y);
        frame(ui, zoomed, border, one);
        // Where it comes from: a light frame with a dark one around it shows on any color.
        let [x, y, cw, ch] = b.at.map(|v| v as f32 / k);
        let part = rect(r.x + x, r.y + y, cw, ch);
        frame(ui, part, rgb(0xEBEEF2), one);
        frame(ui, part.inset(-one), rgb(0x14161A), one);
        let chip = rect(zoomed.right() - 26.0, zoomed.bottom() - 18.0, 24.0, 16.0);
        ui.c.fill_rect(chip, rgb(0x14161A));
        ui.text("4×", chip, Font::Small, rgb(0xDCE0E6), CENTER);
    }
}

/// A thin line around a box.
fn frame(ui: &mut Ui, r: Rect, c: appkit::theme::Color, one: f32) {
    let o = r.inset(-one);
    for edge in [
        rect(o.x, o.y, o.w, one),
        rect(o.x, r.bottom(), o.w, one),
        rect(o.x, o.y, one, o.h),
        rect(r.right(), o.y, one, o.h),
    ] {
        ui.c.fill_rect(edge, c);
    }
}
