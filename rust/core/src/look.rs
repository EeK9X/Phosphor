//! CRT models and the color and light math that more than one part needs: the filter, the sample picture and the mpv
//! export.

use crate::settings::{FIELDS, Page, Settings};

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Model {
    Custom,
    Pvm,
    Bvm,
    Trinitron,
    HomeTv,
    Arcade,
    Pc,
}
pub const MODELS: usize = 7;
const ALL: [Model; MODELS] = [Model::Custom, Model::Pvm, Model::Bvm, Model::Trinitron, Model::HomeTv, Model::Arcade, Model::Pc];

/// What a model sets. Values follow the tubes they are named after, on a 4K screen: the mask from the tube's TV lines,
/// the beam from how sharp its lines look, and the cable it was usually fed with.
struct Tube {
    name: &'static str,
    about: &'static str,
    mask: i32,
    size: i32,
    strength: f32,
    highlights: f32,
    beam: (f32, f32),
    blur: f32,
    glow: f32,
    cable: i32,
    ringing: f32,
    gamma: f32,
    kelvin: f32,
    saturation: f32,
    phosphors: i32,
    brightness: f32,
    curve: f32,
    curve_type: i32,
    convergence: f32,
    bezel: i32,
}

static TUBES: [Tube; MODELS] = [
    Tube {
        name: "Custom",
        about: "Your own values.",
        mask: 0,
        size: 0,
        strength: 0.0,
        highlights: 0.0,
        beam: (0.0, 0.0),
        blur: 0.0,
        glow: 0.0,
        cable: 0,
        ringing: 0.0,
        gamma: 0.0,
        kelvin: 0.0,
        saturation: 0.0,
        phosphors: 0,
        brightness: 0.0,
        curve: 0.0,
        curve_type: 0,
        convergence: 0.0,
        bezel: 0,
    },
    Tube {
        // about 600 TV lines
        name: "Sony PVM",
        about: "Studio monitor: sharp thin lines, fine aperture grille, RGB.",
        mask: 1,
        size: 3,
        strength: 0.45,
        highlights: 0.5,
        beam: (0.12, 0.32),
        blur: 0.05,
        glow: 0.05,
        cable: 0,
        ringing: 0.0,
        gamma: 2.4,
        kelvin: 6500.0,
        saturation: 1.0,
        phosphors: 1,
        brightness: 1.15,
        curve: 0.20,
        curve_type: 1,
        convergence: 0.10,
        bezel: 2,
    },
    Tube {
        // about 900 TV lines
        name: "Sony BVM",
        about: "Broadcast monitor: the sharpest lines and finest grille, RGB.",
        mask: 1,
        size: 2,
        strength: 0.50,
        highlights: 0.5,
        beam: (0.10, 0.28),
        blur: 0.0,
        glow: 0.03,
        cable: 0,
        ringing: 0.0,
        gamma: 2.4,
        kelvin: 6500.0,
        saturation: 1.0,
        phosphors: 1,
        brightness: 1.20,
        curve: 0.15,
        curve_type: 1,
        convergence: 0.05,
        bezel: 2,
    },
    Tube {
        name: "Trinitron TV",
        about: "Sony home TV: coarser grille, S-Video, slightly cool white.",
        mask: 1,
        size: 4,
        strength: 0.40,
        highlights: 0.4,
        beam: (0.16, 0.42),
        blur: 0.15,
        glow: 0.12,
        cable: 2,
        ringing: 0.15,
        gamma: 2.4,
        kelvin: 8000.0,
        saturation: 1.05,
        phosphors: 1,
        brightness: 1.15,
        curve: 0.30,
        curve_type: 1,
        convergence: 0.25,
        bezel: 1,
    },
    Tube {
        // about 300 TV lines
        name: "Home TV",
        about: "Ordinary home TV: shadow mask, composite cable, soft lines and glow.",
        mask: 3,
        size: 6,
        strength: 0.35,
        highlights: 0.3,
        beam: (0.20, 0.50),
        blur: 0.25,
        glow: 0.18,
        cable: 3,
        ringing: 0.30,
        gamma: 2.4,
        kelvin: 6500.0,
        saturation: 1.0,
        phosphors: 1,
        brightness: 1.20,
        curve: 0.40,
        curve_type: 0,
        convergence: 0.40,
        bezel: 4,
    },
    Tube {
        name: "Arcade",
        about: "Arcade cabinet monitor: coarse slot mask, RGB, strong glow and color.",
        mask: 2,
        size: 6,
        strength: 0.40,
        highlights: 0.4,
        beam: (0.18, 0.48),
        blur: 0.10,
        glow: 0.20,
        cable: 0,
        ringing: 0.05,
        gamma: 2.5,
        kelvin: 6500.0,
        saturation: 1.10,
        phosphors: 1,
        brightness: 1.20,
        curve: 0.30,
        curve_type: 0,
        convergence: 0.30,
        bezel: 3,
    },
    Tube {
        // a 31 kHz VGA monitor: 0.28 mm dots, faint lines, the 9300 K white most of them shipped with
        name: "PC monitor",
        about: "Computer monitor: fine dot mask, faint lines, sharp color, cool white.",
        mask: 3,
        size: 3,
        strength: 0.40,
        highlights: 0.5,
        beam: (0.28, 0.45),
        blur: 0.0,
        glow: 0.04,
        cable: 0,
        ringing: 0.0,
        gamma: 2.4,
        kelvin: 9300.0,
        saturation: 1.0,
        phosphors: 0,
        brightness: 1.15,
        curve: 0.20,
        curve_type: 0,
        convergence: 0.15,
        bezel: 3,
    },
];

impl Model {
    /// Unknown numbers are Custom.
    pub fn from_index(i: i32) -> Model {
        usize::try_from(i).ok().and_then(|i| ALL.get(i).copied()).unwrap_or(Model::Custom)
    }
    pub fn index(self) -> i32 {
        self as i32
    }
    pub fn name(self) -> &'static str {
        TUBES[self as usize].name
    }
    pub fn about(self) -> &'static str {
        TUBES[self as usize].about
    }
    pub fn all() -> [Model; MODELS] {
        ALL
    }
}

pub fn bezel_name(bezel: i32) -> &'static str {
    ["Off", "Home TV", "PVM", "Slim", "Rounded"].get(bezel as usize).unwrap_or(&"Off")
}

impl Settings {
    /// Sets every look value from a model. Custom keeps the values.
    pub fn apply_model(&mut self, model: Model) {
        self.model = model.index();
        if model == Model::Custom {
            return;
        }
        let t = &TUBES[model as usize];
        self.base_model = self.model;
        self.mask = t.mask;
        self.mask_size = t.size;
        self.mask_bgr = false;
        self.mask_soft = false;
        self.mask_strength = t.strength;
        self.mask_highlights = t.highlights;
        self.scan_strength = 1.0;
        (self.beam_min, self.beam_max) = t.beam;
        self.blur = t.blur;
        self.glow = t.glow;
        self.cable = t.cable;
        self.ringing = t.ringing;
        self.gamma = t.gamma;
        self.temperature = t.kelvin;
        self.saturation = t.saturation;
        self.phosphors = t.phosphors;
        self.brightness = t.brightness;
        if self.model_shape {
            self.apply_model_shape(model);
        }
    }

    /// The model's curve, misconvergence and bezel. Sony's tubes are cylinders, flat top to bottom; the others are
    /// spheres. Custom: flat, no bezel.
    pub fn apply_model_shape(&mut self, model: Model) {
        let t = &TUBES[model as usize];
        self.curve = t.curve;
        self.curve_type = t.curve_type;
        self.convergence = t.convergence;
        self.bezel = t.bezel;
        self.corner_focus = 0.0;
    }

    /// The model whose tube "Use the model's tube and bezel" brings: this one, else the last one picked, else the
    /// factory one.
    pub fn shape_model(&self) -> Model {
        [self.model, self.base_model].into_iter().map(Model::from_index).find(|m| *m != Model::Custom).unwrap_or(Model::Pvm)
    }

    /// Takes over what one settings page shows.
    pub fn copy_page(&mut self, page: Page, from: &Settings) {
        FIELDS.iter().filter(|f| f.page == Some(page)).for_each(|f| f.copy(from, self));
    }
}

pub const PHOSPHORS_NTSC_J: i32 = 3;
pub const NTSC_J_KELVIN: f32 = 9300.0;

/// 3x3 matrix, by rows.
pub type M3 = [[f64; 3]; 3];

pub fn mul(a: &M3, b: &M3) -> M3 {
    let mut r = M3::default();
    for i in 0..3 {
        for j in 0..3 {
            for k in 0..3 {
                r[i][j] += a[i][k] * b[k][j];
            }
        }
    }
    r
}

fn inverse(m: &M3) -> M3 {
    let det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
        + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    let cof = |a: usize, b: usize, c: usize, d: usize, e: usize, f: usize, g: usize, h: usize| {
        (m[a][b] * m[c][d] - m[e][f] * m[g][h]) / det
    };
    [
        [cof(1, 1, 2, 2, 1, 2, 2, 1), cof(0, 2, 2, 1, 0, 1, 2, 2), cof(0, 1, 1, 2, 0, 2, 1, 1)],
        [cof(1, 2, 2, 0, 1, 0, 2, 2), cof(0, 0, 2, 2, 0, 2, 2, 0), cof(0, 2, 1, 0, 0, 0, 1, 2)],
        [cof(1, 0, 2, 1, 1, 1, 2, 0), cof(0, 1, 2, 0, 0, 0, 2, 1), cof(0, 0, 1, 1, 0, 1, 1, 0)],
    ]
}

/// x and y of red, green and blue.
type Primaries = [[f64; 2]; 3];
const PRIMARIES: [Primaries; 4] = [
    [[0.64, 0.33], [0.30, 0.60], [0.15, 0.06]],       // Rec.709 / sRGB
    [[0.630, 0.340], [0.310, 0.595], [0.155, 0.070]], // SMPTE-C
    [[0.64, 0.33], [0.29, 0.60], [0.15, 0.06]],       // EBU
    [[0.618, 0.350], [0.280, 0.605], [0.152, 0.063]], // NTSC-J: the P22 phosphors listed with ARIB TR-B9
];

/// RGB to XYZ with a D65 white.
fn rgb_to_xyz(p: &Primaries) -> M3 {
    let (wx, wy) = (0.3127, 0.3290);
    let mut m = M3::default();
    for (c, [x, y]) in p.iter().enumerate() {
        m[0][c] = x / y;
        m[1][c] = 1.0;
        m[2][c] = (1.0 - x - y) / y;
    }
    let white = [wx / wy, 1.0, (1.0 - wx - wy) / wy];
    let inv = inverse(&m);
    for c in 0..3 {
        let s = inv[c][0] * white[0] + inv[c][1] * white[1] + inv[c][2] * white[2];
        for row in &mut m {
            row[c] *= s;
        }
    }
    m
}

/// Linear Rec.709 RGB of a white of this color temperature (CIE daylight).
fn white_rgb(t: f64) -> [f64; 3] {
    let x = if t <= 7000.0 {
        -4.6070e9 / (t * t * t) + 2.9678e6 / (t * t) + 0.09911e3 / t + 0.244063
    } else {
        -2.0064e9 / (t * t * t) + 1.9018e6 / (t * t) + 0.24748e3 / t + 0.237040
    };
    let y = -3.0 * x * x + 2.87 * x - 0.275;
    let (cx, cz) = (x / y, (1.0 - x - y) / y);
    inverse(&rgb_to_xyz(&PRIMARIES[0])).map(|r| r[0] * cx + r[1] + r[2] * cz)
}

/// The tube's light, in its phosphors' colors, to the screen's linear Rec.709, with white point and saturation.
pub fn tube_color_matrix(st: &Settings) -> M3 {
    let phosphors = st.phosphors.clamp(0, 3) as usize;
    let mut m = mul(&inverse(&rgb_to_xyz(&PRIMARIES[0])), &rgb_to_xyz(&PRIMARIES[phosphors]));
    // White point relative to 6500 K, scaled so no channel gains (nothing clips).
    let w = white_rgb(f64::from(st.temperature).clamp(4000.0, 25000.0));
    let d65 = white_rgb(6500.0);
    let g: [f64; 3] = std::array::from_fn(|i| w[i] / d65[i]);
    let top = g.iter().fold(0.0f64, |a, b| a.max(*b));
    for i in 0..3 {
        for v in &mut m[i] {
            *v *= g[i] / top;
        }
    }
    let luma = [0.2126, 0.7152, 0.0722];
    let sat = f64::from(st.saturation).clamp(0.0, 2.0);
    let s: M3 = std::array::from_fn(|i| std::array::from_fn(|j| (1.0 - sat) * luma[j] + if i == j { sat } else { 0.0 }));
    mul(&s, &m)
}

/// How a mask lights one color: its strength, "In highlights", the highest value of its soft stripes (1 for the hard
/// mask) and the share of pixels the color is lit on.
#[derive(Clone, Copy)]
pub struct Stripe {
    pub strength: f32,
    pub highlights: f32,
    pub soft_peak: f32,
    pub avg: f32,
}

impl Stripe {
    /// One color under the mask (crt.frag). `c` is its light, `m` the mask here, `soft` the mask blurred across. The mask
    /// is weakened just enough that a lit stripe never passes white, so over one period the color always averages `c`.
    pub fn light(&self, c: f32, m: f32, soft: f32) -> f32 {
        let Stripe { strength, highlights, soft_peak, avg } = *self;
        let st = strength.max(1e-4);
        let need = ((1.0 - st + st * avg) / c.max(1e-4) - (1.0 - st)) / st; // highest peak that fits
        let k = if soft_peak < 1.0 { ((1.0 - need) / (1.0 - soft_peak)).clamp(0.0, 1.0) * (1.0 - highlights) } else { 0.0 };
        let (mk, peak) = (m + (soft - m) * k, 1.0 + (soft_peak - 1.0) * k);
        let fit = strength.min(((1.0 - c) / (1.0 - avg - c * (1.0 - peak)).max(1e-4)).max(0.0));
        let s = fit + (strength - fit) * highlights;
        c * (1.0 + (mk - 1.0) * s) / (1.0 - s + s * avg)
    }
}

/// Where a cell sits in the composite signal: its column, line and frame, the console's timing (1 most, 2 NES and SNES,
/// 3 Mega Drive) and the columns in a line.
#[derive(Clone, Copy)]
pub struct Carrier {
    pub x: i32,
    pub line: i32,
    pub frame: i32,
    pub timing: i32,
    pub columns: f64,
}

/// Decodes one cell the way a TV takes the composite signal apart (signal.frag, compositeYiq). `row(k)` is the console's
/// Y, I and Q in cell k of the line; k may lie outside it.
pub fn composite_decode(row: impl Fn(i32) -> [f32; 3], at: Carrier) -> [f32; 3] {
    const TWO_PI: f64 = std::f64::consts::TAU;
    let pc = at.columns / 170.667; // source pixels per carrier cycle
    let step = match at.timing {
        2 => 1.0 / 3.0,
        3 => 0.0,
        _ => 0.5,
    };
    let phase = step * (f64::from(at.line) + f64::from(at.frame % 6));
    let phase = phase - phase.floor();
    let reach = ((2.5 * pc).ceil() as i32 + 1).min(12);
    let x0 = f64::from(at.x) + 0.5;
    // Brightness: the signal averaged over exactly one carrier cycle, pixel by pixel.
    let (lo, hi, k2) = (x0 - 0.5 * pc, x0 + 0.5 * pc, pc / TWO_PI);
    let mut y = 0.0;
    for p in lo.floor() as i32..=hi.floor() as i32 {
        let (a, b) = (lo.max(f64::from(p)), hi.min(f64::from(p) + 1.0));
        if b <= a {
            continue;
        }
        let c = row(p).map(f64::from);
        let (ta, tb) = (TWO_PI * (a / pc + phase), TWO_PI * (b / pc + phase));
        y += c[0] * (b - a) + c[1] * k2 * (tb.sin() - ta.sin()) - c[2] * k2 * (tb.cos() - ta.cos());
    }
    // Color: the signal times the carrier, smoothed over about two cycles, sampled eight times a cycle.
    let h = pc / 8.0;
    let (mut i, mut q, mut weight) = (0.0, 0.0, 0.0);
    for k in -20..=20 {
        let d = f64::from(k) * h;
        let p = ((x0 + d).floor() as i32 - at.x).clamp(-reach, reach);
        let c = row(at.x + p).map(f64::from);
        let (sin, cos) = {
            let theta = TWO_PI * ((x0 + d) / pc + phase);
            (theta.sin(), theta.cos())
        };
        let signal = c[0] + c[1] * cos + c[2] * sin;
        let w = (-0.5 * (d / pc) * (d / pc)).exp();
        i += signal * 2.0 * cos * w;
        q += signal * 2.0 * sin * w;
        weight += w;
    }
    [(y / pc) as f32, (i / weight) as f32, (q / weight) as f32]
}

/// Corner misconvergence and corner softness in one number: the CRT pass's 128 bytes are full.
pub fn pack_convergence(convergence: f32, focus: f32) -> f32 {
    let unit = |v: f32| if v > 0.0 { v.min(1.0) } else { 0.0 };
    unit(convergence) + 2.0 * (unit(focus) * 100.0 + 0.5).floor()
}

/// Blur of each cable in source pixels for a line of `columns`: brightness, color. From the samples each cable carries
/// per line.
pub fn cable_blur(cable: i32, columns: f64) -> [f64; 2] {
    const SAMPLES: [[f64; 2]; 5] = [[0.0, 0.0], [600.0, 300.0], [440.0, 140.0], [300.0, 110.0], [240.0, 80.0]];
    SAMPLES[cable.clamp(0, 4) as usize].map(|n| if n > 0.0 { 0.45 * columns / n } else { 0.0 })
}

/// Width of a bezel style, as a share of the picture's height.
pub fn bezel_width(st: &Settings) -> f64 {
    const WIDTH: [f64; 5] = [0.0, 0.085, 0.05, 0.03, 0.10];
    WIDTH[st.bezel.clamp(0, 4) as usize] * f64::from(st.bezel_size).clamp(0.5, 1.5)
}
