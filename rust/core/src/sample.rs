//! The CRT model sample picture: a close-up of a made-up test picture drawn with a model's look, on the processor, with
//! the same math as signal.frag and crt.frag, without the screen curve, misconvergence and bezel. The app draws each
//! look once and keeps it, so nothing is drawn while the pointer moves and games are never touched.

use crate::look::{Carrier, Stripe, cable_blur, composite_decode, tube_color_matrix};
use crate::settings::Settings;

#[derive(Clone, Copy, PartialEq, Debug)]
pub struct View {
    /// Size in screen pixels.
    pub width: u32,
    pub height: u32,
    /// Screen pixels per original line in a game: screen height / Resolution lines.
    pub pixels_per_line: f64,
    /// Pixels per line of the game's whole picture; sets how much the cable blurs.
    pub game_columns: f64,
}

type Rgb = [f32; 3];

fn add(a: Rgb, b: Rgb) -> Rgb {
    [a[0] + b[0], a[1] + b[1], a[2] + b[2]]
}
fn scale(a: Rgb, k: f32) -> Rgb {
    a.map(|v| v * k)
}
fn mix(a: Rgb, b: Rgb, t: f32) -> Rgb {
    [a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t]
}
fn brightest(c: Rgb) -> f32 {
    c[0].max(c[1]).max(c[2])
}

fn to_linear(c: f32) -> f32 {
    if c <= 0.04045 { c / 12.92 } else { ((c + 0.055) / 1.055).powf(2.4) }
}
fn to_srgb(c: f32) -> f32 {
    if c <= 0.0031308 { c * 12.92 } else { 1.055 * c.powf(1.0 / 2.4) - 0.055 }
}

/// Abramowitz & Stegun 7.1.26, as in crt.frag.
fn erf(x: f32) -> f32 {
    let s = if x < 0.0 { -1.0 } else { 1.0 };
    let a = x.abs();
    let t = 1.0 / (1.0 + 0.3275911 * a);
    let poly = (((1.061_405_4 * t - 1.453_152_1) * t + 1.421_413_8) * t - 0.284_496_72) * t + 0.254_829_6;
    s * (1.0 - poly * t * (-a * a).exp())
}
fn smoothstep(e0: f32, e1: f32, x: f32) -> f32 {
    let t = ((x - e0) / (e1 - e0)).clamp(0.0, 1.0);
    t * t * (3.0 - 2.0 * t)
}
/// signal.frag's hash.
fn hash(x: f32, y: f32) -> f32 {
    let fract = |v: f32| v - v.floor();
    let (qx, qy, qz) = (fract(x * 0.1031), fract(y * 0.1031), fract(x * 0.1031));
    let d = qx * (qy + 33.33) + qy * (qz + 33.33) + qz * (qx + 33.33);
    fract((qx + d + qy + d) * (qz + d))
}

/// One color per cell of the original grid.
struct Grid {
    w: i32,
    h: i32,
    cells: Vec<Rgb>,
}

impl Grid {
    fn fill(w: i32, h: i32, mut cell: impl FnMut(i32, i32) -> Rgb) -> Grid {
        let cells = (0..h).flat_map(|y| (0..w).map(move |x| (x, y))).map(|(x, y)| cell(x, y)).collect();
        Grid { w, h, cells }
    }
    /// The nearest cell inside the grid.
    fn at(&self, x: i32, y: i32) -> Rgb {
        self.cells[(y.clamp(0, self.h - 1) * self.w + x.clamp(0, self.w - 1)) as usize]
    }
    /// Read between cells, like a texture with linear filtering (centers at .5).
    fn smooth(&self, x: f32, y: f32) -> Rgb {
        let (x, y) = (x - 0.5, y - 0.5);
        let (x0, y0) = (x.floor() as i32, y.floor() as i32);
        let (fx, fy) = (x - x0 as f32, y - y0 as f32);
        mix(mix(self.at(x0, y0), self.at(x0 + 1, y0), fx), mix(self.at(x0, y0 + 1), self.at(x0 + 1, y0 + 1), fx), fy)
    }
}

const SPRITE: [&[u8; 8]; 11] = [
    b"..HHHH..",
    b".HHHHHH.",
    b".HSSSSH.",
    b".SESSES.",
    b".SSSSSS.",
    b"..SWWS..",
    b".RRRRRR.",
    b"SRRRRRRS",
    b"S.RRRR.S",
    b"..BBBB..",
    b"..B..B..",
];

/// The test picture at one art pixel: color bars and gray steps on the left; on the right a small made-up character, a
/// one-pixel diagonal and a few stars. sRGB, 0 to 1.
pub fn art(x: i32, y: i32, cols: i32, rows: i32) -> Rgb {
    const BARS: [Rgb; 7] =
        [[1.0, 1.0, 1.0], [1.0, 1.0, 0.0], [0.0, 1.0, 1.0], [0.0, 1.0, 0.0], [1.0, 0.0, 1.0], [1.0, 0.0, 0.0], [0.0, 0.0, 1.0]];
    let split = (cols * 62 / 100).max(1);
    if x < split {
        return if y < rows / 2 { BARS[(x * 7 / split).clamp(0, 6) as usize] } else { [(x * 8 / split).min(7) as f32 / 7.0; 3] };
    }
    let (w, h) = (SPRITE[0].len() as i32, SPRITE.len() as i32);
    let area = cols - split;
    let k = (rows / (h + 3)).min(area / (w + 4)).max(1);
    let (left, top) = (split + (area - w * k) / 2, (rows - h * k) / 2);
    if x >= left && y >= top && x < left + w * k && y < top + h * k {
        match SPRITE[((y - top) / k) as usize][((x - left) / k) as usize] {
            b'H' => return [0.45, 0.22, 0.08],
            b'S' => return [0.96, 0.76, 0.58],
            b'E' => return [0.05, 0.05, 0.10],
            b'W' => return [1.0, 1.0, 1.0],
            b'R' => return [0.85, 0.14, 0.14],
            b'B' => return [0.16, 0.28, 0.78],
            _ => {}
        }
    }
    if x - split == rows - 1 - y && x < left - 1 {
        return [1.0, 1.0, 1.0];
    }
    if ((x - split) * 7 + y * 13) % 29 == 0 && (x < left - 1 || x > left + w * k) {
        return [0.9, 0.9, 0.7];
    }
    [0.06, 0.08, 0.22]
}

/// The signal pass: the cable and the tube. Linear light in each cell.
fn signal(s: &Settings, w: i32, h: i32, columns: f64) -> Grid {
    // Cells per art pixel: 480-line looks draw the art twice as large.
    let art_size = ((f64::from(s.source_lines.max(16)) / 240.0).round() as i32).max(1);
    let (cols, rows) = ((w + art_size - 1) / art_size, (h + art_size - 1) / art_size);
    let yiq = Grid::fill(w, h, |x, y| {
        // The game's light, encoded with gamma 2.2 as the console sent it.
        let [r, g, b] = art(x / art_size, y / art_size, cols, rows).map(|c| to_linear(c).powf(1.0 / 2.2));
        [0.299 * r + 0.587 * g + 0.114 * b, 0.5959 * r - 0.2746 * g - 0.3213 * b, 0.2115 * r - 0.5227 * g + 0.3112 * b]
    });
    let cable = s.cable.clamp(0, 4);
    let columns = columns.max(16.0);
    let [sy, sc] = cable_blur(cable, columns).map(|b| b as f32);
    let rf = cable == 4;
    let echo = if rf { (0.015 * columns + 0.5).floor().max(2.0) as i32 } else { 0 };
    let composite = if cable >= 3 { s.composite.clamp(0, 3) } else { 0 };
    let (ring, gamma, black) = (s.ringing.clamp(0.0, 1.0), s.gamma.clamp(1.8, 2.8), s.black_level.clamp(0.0, 0.1));
    let m = tube_color_matrix(s);
    let weight = |k: f32, sigma: f32| {
        if sigma < 0.01 { f32::from(k == 0.0) } else { (-k * k / (2.0 * sigma * sigma)).exp() }
    };
    let sr = if ring > 0.0 { (sy * 1.5).max(1.0) } else { 0.0 };
    let reach = ((2.5 * sy.max(sc).max(sr)).ceil() as i32).min(6);
    let weights: Vec<[f32; 3]> =
        (-reach..=reach).map(|k| [weight(k as f32, sy), weight(k as f32, sc), weight(k as f32, sr)]).collect();
    Grid::fill(w, h, |x, y| {
        let (mut sums, mut total) = ([0.0f32; 4], [0.0f32; 3]);
        for (k, [wy, wc, wr]) in (-reach..).zip(&weights) {
            let v = yiq.at(x + k, y);
            sums = [sums[0] + v[0] * wy, sums[1] + v[1] * wc, sums[2] + v[2] * wc, sums[3] + v[0] * wr];
            total = [total[0] + wy, total[1] + wc, total[2] + wr];
        }
        let [mut luma, mut i, mut q] = [sums[0] / total[0], sums[1] / total[1], sums[2] / total[1]];
        if composite != 0 {
            // Real composite: the TV's decoding replaces the cable's blur.
            [luma, i, q] = composite_decode(|k| yiq.at(k, y), Carrier { x, line: y, frame: 0, timing: composite, columns });
        }
        if ring > 0.0 {
            luma += ring * (luma - sums[3] / total[2]);
        }
        if rf {
            luma += (yiq.at(x - echo, y)[0] - luma) * 0.12;
            luma += 0.03 * (hash(x as f32, y as f32) - 0.5);
        }
        let rgb = [luma + 0.956 * i + 0.619 * q, luma - 0.272 * i - 0.647 * q, luma - 1.106 * i + 1.703 * q];
        let light = rgb.map(|e| f64::from((black + (1.0 - black) * e.max(0.0)).powf(gamma)));
        m.map(|row| ((row[0] * light[0] + row[1] * light[1] + row[2] * light[2]) as f32).max(0.0))
    })
}

/// Which colors are lit in stripe `i` of a mask group `w` pixels wide.
fn stripe(w: i32, i: i32) -> Rgb {
    let on = |b: bool| f32::from(b);
    match (w, i) {
        (2, 0) => [1.0, 0.0, 1.0],
        (2, _) => [0.0, 1.0, 0.0],
        (3, _) => [on(i == 0), on(i == 1), on(i == 2)],
        (4, 0) => [1.0, 0.0, 0.0],
        (4, 1) => [1.0, 1.0, 0.0],
        (4, 2) => [0.0, 1.0, 1.0],
        (4, _) => [0.0, 0.0, 1.0],
        _ => [on(i < 2), on((2..4).contains(&i)), on(i >= 4)],
    }
}

/// The mask at one screen pixel: sharp, and blurred across for soft stripes.
struct Mask {
    kind: i32,
    width: i32,
    bgr: bool,
    soft: bool,
    /// Rows a slot takes, slot mask only.
    slot: i32,
    light: Stripe,
}

impl Mask {
    fn new(s: &Settings) -> Option<Mask> {
        let kind = s.mask.clamp(0, 3);
        if kind == 0 || s.mask_strength <= 0.0 {
            return None;
        }
        let width = if matches!(s.mask_size, 2 | 3 | 4 | 6) { s.mask_size } else { 3 };
        let soft = s.mask_soft && kind == 1;
        let slot = (width + 1).max(4);
        let mut avg = if width == 2 || width == 4 { 0.5 } else { 1.0 / 3.0 };
        if kind == 2 {
            avg *= (slot - 1) as f32 / slot as f32;
        }
        let soft_peak = match (soft, width) {
            (false, _) => 1.0,
            (true, 4..) => 0.75,
            (true, _) => 0.5,
        };
        let light = Stripe { strength: s.mask_strength, highlights: s.mask_highlights, soft_peak, avg };
        Some(Mask { kind, width, bgr: s.mask_bgr, soft, slot, light })
    }

    fn apply(&self, c: Rgb, px: i32, py: i32) -> Rgb {
        let w = self.width;
        // 5040 is a multiple of every pattern's size, so nothing goes negative.
        let (mut mx, my) = (px + 5040, py + 5040);
        if self.kind == 3 {
            mx += ((my / if w <= 3 { 1 } else { 2 }) & 1) * (w / 2);
        }
        let i = if self.bgr { w - 1 - mx % w } else { mx % w };
        let mut m = stripe(w, i);
        let soft =
            if self.soft { add(scale(m, 0.5), scale(add(stripe(w, (i + w - 1) % w), stripe(w, (i + 1) % w)), 0.25)) } else { m };
        if self.kind == 2 && (my + ((mx / w) & 1) * (self.slot / 2)) % self.slot == self.slot - 1 {
            m = [0.0; 3];
        }
        std::array::from_fn(|k| self.light.light(c[k], m[k], soft[k]))
    }

    /// How much brighter than white a picture gets with the mask kept in highlights.
    fn gain(&self) -> f32 {
        let s = self.light.strength * self.light.highlights;
        1.0 / (1.0 - s + s * self.light.avg)
    }
}

/// Light of a line of each level (0 to 1 in 256 steps) at one screen row: a table, so the beam's math runs once per row.
struct Beam([f32; Beam::STEPS + 1]);
impl Beam {
    const STEPS: usize = 256;
    fn new(s: &Settings, distance: f32, half_pixel: f32) -> Beam {
        let beam_max = s.beam_max.max(s.beam_min);
        Beam(std::array::from_fn(|i| {
            let c = i as f32 / Beam::STEPS as f32;
            let k = 1.0 / ((s.beam_min + (beam_max - s.beam_min) * c) * std::f32::consts::SQRT_2);
            c * (erf((distance + half_pixel) * k) - erf((distance - half_pixel) * k)) / (4.0 * half_pixel)
        }))
    }
    fn light(&self, c: f32) -> f32 {
        if c >= 1.0 {
            return self.0[Beam::STEPS] * c; // above white the beam stops widening
        }
        let x = c.max(0.0) * Beam::STEPS as f32;
        let i = (x as usize).min(Beam::STEPS - 1);
        self.0[i] + (self.0[i + 1] - self.0[i]) * (x - i as f32)
    }
}

/// Draws the sample: rows from the top, 0x00RRGGBB.
pub fn render(s: &Settings, view: View) -> Vec<u32> {
    let (w, h) = (view.width.max(1) as i32, view.height.max(1) as i32);
    let per_line = view.pixels_per_line.max(0.5);
    let (src_w, src_h) = ((f64::from(w) / per_line) as f32, (f64::from(h) / per_line) as f32);
    let (cells_w, cells_h) = (src_w.ceil() as i32, src_h.ceil() as i32);
    let picture = signal(s, cells_w, cells_h, view.game_columns);

    // Every line's color at every screen column: 4 source pixels, each a round spot as wide as the beam.
    let beam_max = s.beam_max.max(s.beam_min);
    let spot = |c: Rgb| {
        let g = (s.beam_min + (beam_max - s.beam_min) * brightest(c).clamp(0.0, 1.0)) * if s.decimate_x { 0.6 } else { 1.0 };
        0.4472136 / (g * g + 0.5 * s.blur).sqrt().clamp(0.04, 0.6)
    };
    let lines = Grid::fill(w, cells_h, |px, line| {
        let x = (px as f32 + 0.5) / w as f32 * src_w;
        let first = (x - 0.5).floor() - 1.0;
        (0..4).fold([0.0; 3], |sum, k| {
            let j = first + k as f32;
            let c = picture.at((j + 0.5).clamp(0.5, src_w - 0.5).floor() as i32, line);
            let k = spot(c);
            add(sum, scale(c, smoothstep(-1.0, 1.0, (j + 1.0 - x) * k) - smoothstep(-1.0, 1.0, (j - x) * k)))
        })
    });
    let glow = s.glow.clamp(0.0, 0.5);
    let halo = (glow > 0.0).then(|| {
        Grid::fill(cells_w, cells_h, |x, y| {
            let (mut sum, mut total) = ([0.0; 3], 0.0);
            for (oy, ox) in (0..4).flat_map(|j| (0..4).map(move |i| ((j * 2 - 3) as f32, (i * 2 - 3) as f32))) {
                let weight = (-(ox * ox + oy * oy) / 12.0).exp();
                let c =
                    picture.smooth((x as f32 + 0.5 + ox).clamp(0.5, src_w - 0.5), (y as f32 + 0.5 + oy).clamp(0.5, src_h - 0.5));
                sum = add(sum, scale(c, weight));
                total += weight;
            }
            scale(sum, 1.0 / total)
        })
    });
    let mask = Mask::new(s);
    let top = s.brightness * mask.as_ref().map_or(1.0, Mask::gain);

    let mut out = Vec::with_capacity((w * h) as usize);
    for py in 0..h {
        let y = (py as f32 + 0.5) / h as f32 * src_h;
        let line = y.floor() as i32;
        let beams = [-1, 0, 1].map(|k| (line + k, Beam::new(s, y - line as f32 - 0.5 - k as f32, 0.5 * src_h / h as f32)));
        for px in 0..w {
            let scan = beams
                .iter()
                .filter(|(l, _)| *l >= 0 && *l as f32 <= src_h - 1.0)
                .fold([0.0; 3], |sum, (l, beam)| add(sum, lines.at(px, *l).map(|c| beam.light(c))));
            let mut col = mix(lines.at(px, line), scan, s.scan_strength);
            if let Some(mask) = &mask {
                col = mask.apply(col, px, py);
            }
            if let Some(halo) = &halo {
                col = mix(col, halo.smooth((px as f32 + 0.5) / w as f32 * src_w, y), glow);
            }
            col = scale(col, s.brightness);
            let peak = brightest(col);
            if top > 1.0001 && peak > 0.7 {
                // Highlights ease into white instead of being cut off.
                let (n, t) = ((top - 0.7) / 0.3, ((peak - 0.7) / (top - 0.7)).clamp(0.0, 1.0));
                col = scale(col, (0.7 + 0.3 * (1.0 - (1.0 - t).powf(n))) / peak);
            }
            let [r, g, b] = col.map(|c| (to_srgb(c.clamp(0.0, 1.0)) * 255.0).round() as u32);
            out.push(r << 16 | g << 8 | b);
        }
    }
    out
}
