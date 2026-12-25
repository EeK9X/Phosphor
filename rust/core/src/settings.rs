//! The filter's settings: one table (`FIELDS`) says how each value is called in a file, its range, and the settings page
//! it belongs to. Reading, writing, sending to a game, presets and "Reset page" all go through that table.

use crate::look::{MODELS, Model};
use crate::text::{fixed, lower};

/// The features that are Experimental in the C++ version are part of the preview, each behind its own switch.
pub const EXPERIMENTAL: bool = true;

/// How a value is written and which values count.
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Kind {
    /// 1/0, also true, yes, on and their opposites.
    Bool,
    /// Only the numbers 1 and 0.
    Switch,
    Int(i32, i32),
    /// Written with this many decimals.
    Float(f32, f32, u32),
    /// Kept as a fraction, written as a whole number.
    Whole(f32, f32),
}

/// The CRT filter tab's pages.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Page {
    Picture,
    Screen,
    Signal,
    Color,
    Tube,
    Bezel,
}
pub const PAGES: [Page; 6] = [Page::Picture, Page::Screen, Page::Signal, Page::Color, Page::Tube, Page::Bezel];

/// What a value is part of.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Part {
    /// A CRT model sets it.
    Look,
    /// A CRT model sets it when "Use the model's tube and bezel" is on.
    Shape,
    Other,
}

pub enum Slot<'a> {
    B(&'a mut bool),
    I(&'a mut i32),
    F(&'a mut f32),
}
impl<'a> From<&'a mut bool> for Slot<'a> {
    fn from(v: &'a mut bool) -> Self {
        Slot::B(v)
    }
}
impl<'a> From<&'a mut i32> for Slot<'a> {
    fn from(v: &'a mut i32) -> Self {
        Slot::I(v)
    }
}
impl<'a> From<&'a mut f32> for Slot<'a> {
    fn from(v: &'a mut f32) -> Self {
        Slot::F(v)
    }
}

pub struct Field {
    pub key: &'static str,
    pub kind: Kind,
    pub page: Option<Page>,
    pub part: Part,
    slot: fn(&mut Settings) -> Slot<'_>,
}

macro_rules! settings {
    ($($(#[$doc:meta])* $name:ident: $ty:ty = $default:expr, $key:literal, $kind:expr, $page:expr, $part:expr;)*) => {
        #[derive(Clone, Copy, PartialEq, Debug)]
        pub struct Settings { $($(#[$doc])* pub $name: $ty,)* }
        impl Default for Settings {
            fn default() -> Self { Settings { $($name: $default,)* } }
        }
        /// Every setting, in the order a settings file has them.
        pub static FIELDS: &[Field] = {
            use Kind::*;
            use Page::*;
            use Part::*;
            &[$(Field { key: $key, kind: $kind, page: $page, part: $part, slot: |s| Slot::from(&mut s.$name) },)*]
        };
    };
}

settings! {
    enabled: bool = true, "enabled_at_start", Bool, None, Other;
    /// The CRT model the values came from; 0 is Custom.
    model: i32 = 0, "crt_model", Int(0, MODELS as i32 - 1), None, Other;
    /// The last CRT model picked, kept when the values are changed. 0: unknown.
    base_model: i32 = 0, "base_model", Int(0, MODELS as i32 - 1), None, Other;
    /// The game's original line count.
    source_lines: i32 = 480, "source_lines", Int(120, 2160), Some(Picture), Other;
    /// 480i: every other line each frame, from 400 lines up.
    interlaced: bool = false, "interlaced", Switch, Some(Picture), Other;
    /// 0: from the picture's shape.
    source_width: i32 = 0, "source_width", Int(0, 3840), Some(Picture), Other;
    /// Picture shape: 0 fills the frame, 1 is 4:3, 2 is 16:9, 3 finds black bars, 4 the same and stretches to 4:3.
    aspect: i32 = 0, "picture_shape", Int(0, 4), Some(Picture), Other;
    even_lines: bool = false, "even_lines", Bool, Some(Picture), Other;
    /// Pixel art: snap to the original pixel grid.
    decimate_x: bool = false, "decimate_x", Bool, Some(Picture), Other;
    /// Average the rows inside a line (3D drawn above the line count).
    line_average: bool = true, "line_average", Bool, Some(Picture), Other;
    scan_strength: f32 = 1.0, "scanline_strength", Float(0.0, 1.0, 2), Some(Picture), Look;
    /// Beam width for black and for white, in line heights.
    beam_min: f32 = 0.16, "beam_min", Float(0.08, 0.6, 2), Some(Picture), Look;
    beam_max: f32 = 0.42, "beam_max", Float(0.08, 0.8, 2), Some(Picture), Look;
    /// 0 off, 1 aperture grille, 2 slot mask, 3 dot mask.
    mask: i32 = 1, "mask_type", Int(0, 3), Some(Screen), Look;
    /// Screen pixels per color group: 2, 3, 4 or 6.
    mask_size: i32 = 3, "mask_size", Int(2, 6), Some(Screen), Look;
    mask_bgr: bool = false, "mask_bgr", Bool, Some(Screen), Look;
    /// Grille only: bright light falls off softly from each stripe.
    mask_soft: bool = false, "mask_soft", Bool, Some(Screen), Look;
    mask_strength: f32 = 0.30, "mask_strength", Float(0.0, 1.0, 2), Some(Screen), Look;
    mask_highlights: f32 = 0.0, "mask_highlights", Float(0.0, 1.0, 2), Some(Screen), Look;
    blur: f32 = 0.20, "blur", Float(0.0, 1.0, 2), Some(Signal), Look;
    glow: f32 = 0.0, "glow", Float(0.0, 0.5, 2), Some(Signal), Look;
    /// 0 RGB, 1 component, 2 S-Video, 3 composite, 4 RF.
    cable: i32 = 0, "cable", Int(0, 4), Some(Signal), Look;
    ringing: f32 = 0.0, "ringing", Float(0.0, 1.0, 2), Some(Signal), Look;
    gamma: f32 = 2.2, "gamma", Float(1.8, 2.8, 2), Some(Color), Look;
    /// White point in kelvin.
    temperature: f32 = 6500.0, "color_temperature", Whole(5000.0, 9300.0), Some(Color), Look;
    saturation: f32 = 1.0, "saturation", Float(0.0, 2.0, 2), Some(Color), Look;
    /// 0 sRGB, 1 SMPTE-C, 2 EBU, 3 NTSC-J.
    phosphors: i32 = 0, "phosphors", Int(0, 3), Some(Color), Look;
    brightness: f32 = 1.0, "brightness", Float(0.5, 2.0, 2), Some(Color), Look;
    /// 0..0.1: lifts black like a tube's brightness knob.
    black_level: f32 = 0.0, "black_level", Float(0.0, 0.1, 3), Some(Tube), Other;
    /// 0 full range, 1 limited range (16 to 235), stretched to full.
    video_levels: i32 = 0, "video_levels", Int(0, 1), Some(Signal), Other;
    /// A vertical arcade game shown upright: the lines run up and down.
    vertical_game: bool = false, "vertical_game", Bool, Some(Screen), Other;
    hdr_output: bool = false, "hdr_output", Bool, Some(Picture), Other;
    /// What a 10-bit game's picture is when Phosphor can't tell: 0 not said, 1 HDR10, 2 SDR.
    hdr_game: i32 = 0, "hdr_game", Int(0, 2), Some(Picture), Other;
    /// How bright an HDR game shows normal white, in nits.
    hdr_white: f32 = 203.0, "hdr_white", Whole(80.0, 480.0), Some(Color), Other;
    /// Real composite: 0 off, 1 most consoles, 2 NES and SNES, 3 Mega Drive.
    composite: i32 = 0, "exp.composite", Int(0, 3), Some(Signal), Other;
    curve: f32 = 0.0, "screen_curve", Float(0.0, 1.0, 2), Some(Tube), Shape;
    /// 0 spherical, 1 cylindrical.
    curve_type: i32 = 0, "curve_type", Int(0, 1), Some(Tube), Shape;
    convergence: f32 = 0.0, "convergence", Float(0.0, 1.0, 2), Some(Tube), Shape;
    corner_focus: f32 = 0.0, "corner_focus", Float(0.0, 1.0, 2), Some(Tube), Shape;
    /// 0 off, 1 home TV, 2 PVM, 3 slim, 4 rounded.
    bezel: i32 = 0, "bezel", Int(0, 4), Some(Bezel), Shape;
    bezel_size: f32 = 1.0, "bezel_size", Float(0.5, 1.5, 2), Some(Bezel), Other;
    bezel_reflect: f32 = 1.0, "bezel_reflection", Float(0.0, 2.0, 2), Some(Bezel), Other;
    bezel_glow: f32 = 0.3, "bezel_glow", Float(0.0, 1.0, 2), Some(Bezel), Other;
    /// The bezel reaches the screen's edges.
    bezel_extended: bool = false, "bezel_extended", Bool, Some(Bezel), Other;
    /// 0 black, 1 dark gray.
    bezel_color: i32 = 0, "bezel_color", Int(0, 1), Some(Bezel), Other;
    /// The picture shrinks so the whole bezel shows.
    bezel_fit: bool = false, "bezel_fit", Bool, Some(Bezel), Other;
    /// Picking a CRT model also sets its curve, misconvergence and bezel.
    model_shape: bool = false, "model_shape", Bool, None, Other;
}

pub const FIELD_COUNT: usize = 47;

impl Field {
    pub fn find(key: &str) -> Option<&'static Field> {
        FIELDS.iter().find(|f| f.key == key)
    }

    /// The value as 32 bits, for the shared memory a game reads.
    pub fn bits(&self, s: &Settings) -> u32 {
        match (self.slot)(&mut { *s }) {
            Slot::B(b) => u32::from(*b),
            Slot::I(i) => i.cast_unsigned(),
            Slot::F(f) => f.to_bits(),
        }
    }

    /// Takes 32 bits from shared memory. A value out of its range is brought back into it, one that isn't a number is
    /// ignored.
    pub fn set_bits(&self, s: &mut Settings, bits: u32) {
        match ((self.slot)(s), self.kind) {
            (Slot::B(b), _) => *b = bits != 0,
            (Slot::I(i), Kind::Int(lo, hi)) => *i = bits.cast_signed().clamp(lo, hi),
            (Slot::F(f), Kind::Float(lo, hi, _) | Kind::Whole(lo, hi)) => {
                let v = f32::from_bits(bits);
                if !v.is_nan() {
                    *f = v.clamp(lo, hi);
                }
            }
            _ => {}
        }
    }

    pub fn copy(&self, from: &Settings, to: &mut Settings) {
        match ((self.slot)(&mut { *from }), (self.slot)(to)) {
            (Slot::B(a), Slot::B(b)) => *b = *a,
            (Slot::I(a), Slot::I(b)) => *b = *a,
            (Slot::F(a), Slot::F(b)) => *b = *a,
            _ => {}
        }
    }

    pub fn same(&self, a: &Settings, b: &Settings) -> bool {
        match ((self.slot)(&mut { *a }), (self.slot)(&mut { *b })) {
            (Slot::F(a), Slot::F(b)) => *a == *b,
            _ => self.bits(a) == self.bits(b),
        }
    }

    /// The value as a file holds it.
    pub fn text(&self, s: &Settings) -> String {
        match ((self.slot)(&mut { *s }), self.kind) {
            (Slot::B(b), _) => u8::from(*b).to_string(),
            (Slot::I(i), _) => i.to_string(),
            (Slot::F(f), Kind::Float(_, _, digits)) => fixed(*f, digits),
            (Slot::F(f), _) => fixed(*f, 0),
        }
    }

    fn parse(&self, s: &mut Settings, value: &str) {
        match ((self.slot)(s), self.kind) {
            (Slot::B(b), Kind::Switch) => *b = parse_int(value, i32::from(*b), 0, 1) != 0,
            (Slot::B(b), _) => match lower(value).as_str() {
                "1" | "true" | "yes" | "on" => *b = true,
                "0" | "false" | "no" | "off" => *b = false,
                _ => {}
            },
            (Slot::I(i), Kind::Int(lo, hi)) => *i = parse_int(value, *i, lo, hi),
            (Slot::F(f), Kind::Float(lo, hi, _) | Kind::Whole(lo, hi)) => *f = parse_float(value, *f, lo, hi),
            _ => {}
        }
    }
}

/// Only plain decimal numbers count, all of the value: "nan", "inf", hex and "0.5abc" keep the value there was. A NaN
/// reaching the filter would turn the game's picture black.
fn plain_number(v: &str, allow_point: bool) -> bool {
    let v = v.strip_prefix(['-', '+']).unwrap_or(v);
    let (mantissa, exponent) = match v.split_once(['e', 'E']) {
        Some((m, e)) if allow_point => (m, Some(e.strip_prefix(['-', '+']).unwrap_or(e))),
        Some(_) => return false,
        None => (v, None),
    };
    let digits = |s: &str| s.bytes().filter(u8::is_ascii_digit).count();
    let points = mantissa.matches('.').count();
    digits(mantissa) > 0
        && digits(mantissa) + points == mantissa.len()
        && points <= usize::from(allow_point)
        && exponent.is_none_or(|e| !e.is_empty() && digits(e) == e.len())
}

fn parse_float(v: &str, now: f32, lo: f32, hi: f32) -> f32 {
    match v.parse::<f64>() {
        // A number too large for a computer counts as the largest one.
        Ok(d) if plain_number(v, true) => (d.clamp(-1e30, 1e30) as f32).clamp(lo, hi),
        _ => now,
    }
}

fn parse_int(v: &str, now: i32, lo: i32, hi: i32) -> i32 {
    if !plain_number(v, false) {
        return now;
    }
    let far = if v.starts_with('-') { i64::MIN } else { i64::MAX };
    v.parse::<i64>().unwrap_or(far).clamp(lo.into(), hi.into()) as i32
}

impl Settings {
    /// Sets one value from a settings file (key in lower case). Unknown keys and values that aren't plain numbers are
    /// ignored.
    pub fn apply(&mut self, key: &str, value: &str) {
        if key == "mask" {
            // Files from Phosphor 0.7: 0 off, 1 RGB, 2 BGR, 3 magenta and green.
            let old = parse_int(value, 1, 0, 3);
            self.mask = i32::from(old != 0);
            self.mask_size = if old == 3 { 2 } else { 3 };
            self.mask_bgr = old == 2;
            return;
        }
        let Some(field) = Field::find(key) else {
            return;
        };
        field.parse(self, value);
        match key {
            // A game's settings from before 480i don't take it over from the default ones. The key comes after this one.
            "source_lines" => self.interlaced = false,
            "mask_size" if self.mask_size == 5 => self.mask_size = 4,
            _ => {}
        }
    }

    /// Every value as a settings file holds it, in the file's order. `None`: a key of an old version, taken out.
    pub fn values(&self) -> Vec<(&'static str, Option<String>)> {
        let mut out: Vec<_> = FIELDS.iter().map(|f| (f.key, Some(f.text(self)))).collect();
        out.push(("mask", None));
        out
    }

    /// What Phosphor comes with, and "Reset to factory settings" goes back to.
    pub fn factory() -> Self {
        let mut s = Settings::default();
        s.apply_model(Model::Pvm);
        s
    }

    /// The video look's start: a Sony TV, 480 lines, and the shape found from the black bars.
    pub fn video_factory() -> Self {
        let mut s = Settings::default();
        s.apply_model(Model::Trinitron);
        s.source_lines = 480;
        s.aspect = 3;
        s.line_average = true;
        s
    }

    /// The widest beam is never thinner than the thinnest one.
    pub fn tidy(mut self) -> Self {
        self.beam_max = self.beam_max.max(self.beam_min);
        self
    }
}

/// One entry of the Resolution list.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Resolution {
    pub lines: i32,
    /// 0: from the picture's shape.
    pub width: i32,
    pub label: &'static str,
    pub hint: &'static str,
    /// A PC monitor's mode, listed after a line.
    pub pc: bool,
    pub interlaced: bool,
}

const fn tv(lines: i32, label: &'static str, hint: &'static str) -> Resolution {
    Resolution { lines, width: 0, label, hint, pc: false, interlaced: false }
}
const fn pc(lines: i32, width: i32, label: &'static str, hint: &'static str) -> Resolution {
    Resolution { lines, width, label, hint, pc: true, interlaced: false }
}

static GAMES: &[Resolution] = &[
    tv(224, "224p", "SNES, Mega Drive, arcade"),
    tv(240, "240p", "NES, PS1, N64, Saturn"),
    tv(480, "480p", "PS2, GameCube, Dreamcast, Xbox"),
    Resolution { interlaced: true, ..tv(480, "480i", "The same on an older TV: it shimmers") },
    tv(720, "720p", "HD-era games"),
    // A VGA monitor drew each of the 200 lines twice.
    pc(400, 320, "VGA 320 × 200", "Most DOS games"),
    pc(350, 640, "EGA 640 × 350", "Older DOS games"),
    pc(400, 640, "PC-98 640 × 400", "Also DOS high-res and text modes"),
    pc(200, 640, "PC-88 640 × 200", "Japanese 8-bit computers"),
];
static VIDEOS: &[Resolution] = &[
    tv(240, "240p", "US and Japanese TVs (NTSC)"),
    tv(288, "288p", "European TVs (PAL)"),
    tv(480, "480p", "US and Japanese TVs (NTSC), most videos"),
    tv(576, "576p", "European TVs (PAL)"),
];

pub fn resolutions(video: bool) -> &'static [Resolution] {
    if video { VIDEOS } else { GAMES }
}

impl Settings {
    /// The Resolution list's entry these values match.
    pub fn resolution(&self, video: bool) -> Option<usize> {
        resolutions(video).iter().position(|r| {
            r.lines == self.source_lines
                && r.width == self.source_width
                && r.interlaced == (EXPERIMENTAL && !video && self.interlaced)
        })
    }

    pub fn resolution_text(&self, video: bool) -> String {
        match self.resolution(video) {
            Some(i) => resolutions(video)[i].label.to_string(),
            None => format!("{}p", self.source_lines),
        }
    }

    pub fn set_resolution(&mut self, r: &Resolution) {
        self.source_lines = r.lines;
        self.source_width = r.width;
        self.interlaced = r.interlaced;
    }
}

/// The text of a new settings file, with a comment on each value.
pub const DEFAULT_FILE: &str = include_str!("default.ini");

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_table_covers_every_setting() {
        assert_eq!(FIELDS.len(), FIELD_COUNT);
        for f in FIELDS {
            assert_eq!(FIELDS.iter().filter(|o| o.key == f.key).count(), 1, "{}", f.key);
        }
    }

    #[test]
    fn numbers_that_are_not_plain_are_refused() {
        for bad in ["", "nan", "inf", "0x1p3", "0.5abc", "1e", "1e+", ".", "+", "1.2.3", "1 2", "e5"] {
            assert!(!plain_number(bad, true), "{bad}");
        }
        for good in ["1", "-1", "+1", ".5", "1.", "1e5", "1.5E-3"] {
            assert!(plain_number(good, true), "{good}");
        }
        assert!(!plain_number("1.5", false));
    }

    #[test]
    fn a_default_file_reads_as_the_factory_settings() {
        let mut s = Settings::default();
        for (k, v) in crate::ini::entries(DEFAULT_FILE, "default") {
            s.apply(&k, v);
        }
        assert_eq!(s, Settings { base_model: 0, ..Settings::factory() });
    }

    #[test]
    fn bits_from_shared_memory_stay_in_range() {
        let mut s = Settings::factory();
        for f in FIELDS {
            for bits in [u32::MAX, 0x7FC0_0000, 0x7F80_0000, 0xFF80_0000, 0x8000_0000] {
                f.set_bits(&mut s, bits);
            }
            let mut again = Settings::factory();
            f.set_bits(&mut again, f.bits(&s));
            assert!(f.same(&s, &again), "{}", f.key);
        }
    }
}
