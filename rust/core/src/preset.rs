//! Presets: a CRT look as one small text file, `<name>.phosphor`, to keep, share and paste. It holds only look values,
//! never what belongs to one game, so it works in any game.
//!
//! Reading never trusts the file: it is parsed in memory with limits on its size, every value is brought into its range,
//! and unknown keys are skipped. Nothing in a preset is a path, a command or shader code. Writing gives one fixed form,
//! so the preset library can check a file by its SHA-256.

use std::cmp::Ordering;

use crate::look::Model;
use crate::settings::{Field, Page, Settings};
use crate::text::lower;

pub const FORMAT: i32 = 1;
pub const MAX_BYTES: usize = 16 * 1024;
const MAX_LINES: usize = 256;
const MAX_LINE: usize = 1024;
pub const NAME_MAX: usize = 40;
pub const AUTHOR_MAX: usize = 40;
pub const DESCRIPTION_MAX: usize = 120;
const VERSION_MAX: usize = 20;

/// The look values in a file's order. New ones go at the end, so older files keep their checksum.
const LOOK_KEYS: [&str; 31] = [
    "scanline_strength",
    "beam_min",
    "beam_max",
    "mask_type",
    "mask_size",
    "mask_bgr",
    "mask_strength",
    "mask_highlights",
    "blur",
    "glow",
    "cable",
    "ringing",
    "gamma",
    "color_temperature",
    "saturation",
    "phosphors",
    "brightness",
    "screen_curve",
    "curve_type",
    "convergence",
    "bezel",
    "bezel_size",
    "bezel_reflection",
    "bezel_glow",
    "bezel_extended",
    "black_level",
    "video_levels",
    "bezel_color",
    "bezel_fit",
    "mask_soft",
    "corner_focus",
];

fn look_fields() -> impl Iterator<Item = &'static Field> {
    LOOK_KEYS.iter().filter_map(|k| Field::find(k))
}

/// Tube and bezel: used only with "Use the model's tube and bezel".
fn is_shape(f: &Field) -> bool {
    f.page == Some(Page::Bezel) || (f.page == Some(Page::Tube) && f.key != "black_level")
}

#[derive(Clone, PartialEq, Debug)]
pub struct Preset {
    pub name: String,
    pub author: String,
    pub description: String,
    /// The version that wrote it.
    pub made_with: String,
    /// Empty when any version can use it.
    pub min_version: String,
    pub format: i32,
    /// Everything that isn't part of a look stays at the factory values.
    pub look: Settings,
    /// Pixel art or 3D; `None` keeps the game's own.
    pub pixel_art: Option<bool>,
}

impl Default for Preset {
    fn default() -> Self {
        Preset {
            name: String::new(),
            author: String::new(),
            description: String::new(),
            made_with: String::new(),
            min_version: String::new(),
            format: FORMAT,
            look: Settings::factory(),
            pixel_art: None,
        }
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum PresetError {
    Empty,
    TooBig,
    /// Not text.
    Binary,
    NotPreset,
}

/// Reads the bytes of a file or the clipboard: UTF-8, or UTF-16 with its mark, with any line ends. One without a name
/// gets `fallback_name`.
pub fn read(raw: &[u8], fallback_name: &str) -> Result<Preset, PresetError> {
    if raw.is_empty() {
        return Err(PresetError::Empty);
    }
    if raw.len() > MAX_BYTES * 2 {
        return Err(PresetError::TooBig);
    }
    let utf16 = |unit: fn([u8; 2]) -> u16| {
        let units: Vec<u16> = raw[2..].as_chunks::<2>().0.iter().map(|b| unit(*b)).collect();
        String::from_utf16_lossy(&units)
    };
    let text = match raw {
        [0xFF, 0xFE, ..] => utf16(u16::from_le_bytes),
        [0xFE, 0xFF, ..] => utf16(u16::from_be_bytes),
        _ if raw.len() > MAX_BYTES + 3 => return Err(PresetError::TooBig),
        _ => crate::text::from_bytes(raw),
    };
    if text.len() > MAX_BYTES {
        return Err(PresetError::TooBig);
    }
    if text.contains('\0') {
        return Err(PresetError::Binary);
    }
    if text.trim_matches([' ', '\t', '\r', '\n']).is_empty() {
        return Err(PresetError::Empty);
    }
    let text = text.replace("\r\n", "\n").replace('\r', "\n");
    let lines: Vec<&str> = text.strip_suffix('\n').unwrap_or(&text).split('\n').collect();
    if lines.len() > MAX_LINES || lines.iter().any(|l| l.len() > MAX_LINE) {
        return Err(PresetError::TooBig);
    }

    let mut p = Preset { format: 0, ..Preset::default() };
    let mut section = String::new();
    let mut is_preset = false;
    for line in lines.into_iter().map(trim) {
        if line.is_empty() || line.starts_with([';', '#']) {
            continue;
        }
        if let Some(name) = line.strip_prefix('[').and_then(|l| l.strip_suffix(']')) {
            section = lower(trim(name));
            is_preset |= section == "preset";
            continue;
        }
        let Some((key, value)) = line.split_once('=') else {
            continue;
        };
        let (key, value) = (lower(trim(key)), trim(value));
        match section.as_str() {
            // Text keeps ; and #: a name may be "Best #1".
            "preset" => match key.as_str() {
                "format" => p.format = value.parse().ok().filter(|f| (1..=1000).contains(f)).unwrap_or(p.format),
                "name" => p.name = clean(value, NAME_MAX),
                "author" => p.author = clean(value, AUTHOR_MAX),
                "description" => p.description = clean(value, DESCRIPTION_MAX),
                "made_with" => p.made_with = clean(value, VERSION_MAX),
                "min_version" => p.min_version = clean(value, VERSION_MAX),
                _ => {}
            },
            "look" => {
                let value = value.find([';', '#']).map_or(value, |at| trim(&value[..at]));
                match key.as_str() {
                    "game_type" => match value {
                        "0" => p.pixel_art = Some(false),
                        "1" => p.pixel_art = Some(true),
                        _ => {}
                    },
                    // The model and "model_shape" only say what it was made from.
                    "crt_model" | "model_shape" => p.look.apply(&key, value),
                    _ if LOOK_KEYS.contains(&key.as_str()) => p.look.apply(&key, value),
                    _ => {}
                }
            }
            _ => {}
        }
    }
    if !is_preset || p.format == 0 {
        return Err(PresetError::NotPreset);
    }
    p.look = p.look.tidy();
    if p.name.is_empty() {
        p.name = clean(fallback_name, NAME_MAX);
    }
    if p.name.is_empty() {
        p.name = "Preset".into();
    }
    Ok(p)
}

fn trim(s: &str) -> &str {
    s.trim_matches([' ', '\t'])
}

impl Preset {
    /// A preset with this look, as reading its file back gives it.
    pub fn new(look: &Settings, name: &str, author: &str, description: &str) -> Preset {
        let mut p = Preset {
            name: name.into(),
            author: author.into(),
            description: description.into(),
            made_with: crate::BASE_VERSION.into(),
            pixel_art: Some(look.decimate_x),
            ..Preset::default()
        };
        copy_look(&mut p.look, look, true);
        p.look.model = if look.model != 0 { look.model } else { look.base_model };
        p.look.model_shape = look.model_shape;
        read(p.text().as_bytes(), "").unwrap_or(p)
    }

    /// Written by a newer Phosphor: some of its values may be skipped.
    pub fn newer_format(&self) -> bool {
        self.format > FORMAT
    }
    /// It can be listed, but not used, by this version.
    pub fn needs_newer(&self) -> bool {
        !self.min_version.is_empty() && compare_versions(&self.min_version, crate::BASE_VERSION).is_gt()
    }

    /// The one form a preset file has.
    pub fn text(&self) -> String {
        let mut out =
            String::from("; Phosphor preset. To use it: Phosphor > CRT filter > Presets > Import preset from file.\n[preset]\n");
        let mut put = |key: &str, value: &str| {
            for part in [key, "=", value, "\n"] {
                out.push_str(part);
            }
        };
        let some = |value: &str, max| Some(clean(value, max)).filter(|v| !v.is_empty());
        put("format", &self.format.max(1).to_string());
        put("name", &clean(&self.name, NAME_MAX));
        if let Some(v) = some(&self.author, AUTHOR_MAX) {
            put("author", &v);
        }
        if let Some(v) = some(&self.description, DESCRIPTION_MAX) {
            put("description", &v);
        }
        put("made_with", &clean(&self.made_with, VERSION_MAX));
        if let Some(v) = some(&self.min_version, VERSION_MAX) {
            put("min_version", &v);
        }
        out.push_str("\n[look]\n");
        let mut put = |key: &str, value: &str| {
            for part in [key, "=", value, "\n"] {
                out.push_str(part);
            }
        };
        put("crt_model", &self.look.model.to_string());
        put("model_shape", &u8::from(self.look.model_shape).to_string());
        for f in look_fields() {
            // Newer than the published presets: written only when used, so those keep their checksum.
            if f.key != "corner_focus" || self.look.corner_focus >= 0.005 {
                put(f.key, &f.text(&self.look));
            }
        }
        if let Some(pixel_art) = self.pixel_art {
            put("game_type", &u8::from(pixel_art).to_string());
        }
        out
    }

    /// The file sets the tube and bezel itself.
    pub fn carries_shape(&self) -> bool {
        self.look.model_shape || has_shape(&self.look)
    }

    /// Uses the preset on a game: its look, its game type if it has one, and with `with_shape` its tube and bezel, or
    /// those of the model it was made from.
    pub fn use_on(&self, s: &mut Settings, with_shape: bool) {
        let own = self.carries_shape();
        copy_look(s, &self.look, with_shape && own);
        s.model = Model::Custom.index();
        if self.look.model != 0 {
            s.base_model = self.look.model;
        }
        if with_shape && !own {
            s.apply_model_shape(s.shape_model());
        }
        if let Some(pixel_art) = self.pixel_art {
            s.decimate_x = pixel_art;
            s.line_average = !pixel_art;
        }
    }

    /// Whether `s` looks like this preset, as written in a file.
    pub fn matches(&self, s: &Settings, with_shape: bool) -> bool {
        let with_shape = with_shape && self.carries_shape();
        look_fields().filter(|f| with_shape || !is_shape(f)).all(|f| f.text(s) == f.text(&self.look))
    }
}

fn copy_look(to: &mut Settings, from: &Settings, with_shape: bool) {
    look_fields().filter(|f| with_shape || !is_shape(f)).for_each(|f| f.copy(from, to));
}

/// Its tube or bezel is not a flat screen without a bezel.
pub fn has_shape(look: &Settings) -> bool {
    look.curve > 0.004 || look.convergence > 0.004 || look.corner_focus > 0.004 || look.bezel != 0
}

/// Characters that don't show, or that change the direction of the text around them.
fn hidden(c: char) -> bool {
    c.is_control()
        || matches!(c, '\u{200B}' | '\u{200E}' | '\u{200F}' | '\u{202A}'..='\u{202E}' | '\u{2066}'..='\u{2069}'
            | '\u{061C}' | '\u{FEFF}' | '\u{FFFD}' | '\u{FFF9}'..='\u{FFFB}')
}

/// Text fit to show or write: one line, single spaces, no hidden characters, at most `max` characters.
pub fn clean(text: &str, max: usize) -> String {
    let mut out = String::new();
    let (mut chars, mut space) = (0, false);
    for c in text.chars() {
        if chars >= max {
            break;
        }
        if matches!(c, ' ' | '\t' | '\r' | '\n' | '\u{2028}' | '\u{2029}' | '\u{A0}' | '\u{3000}') {
            space = !out.is_empty();
            continue;
        }
        if hidden(c) {
            continue;
        }
        if space && chars + 1 < max {
            out.push(' ');
            chars += 1;
        }
        space = false;
        out.push(c);
        chars += 1;
    }
    out
}

/// A safe file name for a preset's name, without its extension: never a path, a device name Windows reserves, or empty.
pub fn file_stem(name: &str) -> String {
    let name: String = clean(name, NAME_MAX).chars().map(|c| if "<>:\"/\\|?*".contains(c) { '_' } else { c }).collect();
    let name = name.trim_matches(['.', ' ']);
    if name.is_empty() {
        return "Preset".into();
    }
    let base = lower(name.split('.').next().unwrap_or_default());
    let base = base.trim_end_matches(' ');
    let device = matches!(base, "con" | "prn" | "aux" | "nul" | "conin$" | "conout$")
        || base.strip_prefix("com").or(base.strip_prefix("lpt")).is_some_and(|n| {
            let mut n = n.chars();
            n.next().is_some_and(|c| c.is_ascii_digit() || matches!(c, '¹' | '²' | '³')) && n.next().is_none()
        });
    if device { format!("_{name}") } else { name.to_string() }
}

/// "Name (2)", still within the longest name.
pub fn numbered_name(name: &str, n: usize) -> String {
    let suffix = format!(" ({n})");
    clean(name, NAME_MAX.saturating_sub(suffix.len())) + &suffix
}

/// "TV: Trinitron living room" is "Trinitron living room" in the group "TV". Without a group, the name is all of it.
pub fn split_name(name: &str) -> (&str, &str) {
    const GROUP_MAX: usize = 16;
    if let Some((group, title)) = name.split_once(':')
        && let Some(title) = title.strip_prefix(' ')
        && (1..=GROUP_MAX).contains(&group.len())
        && !group.starts_with(' ')
        && !title.trim_start_matches(' ').is_empty()
    {
        return (group, title.trim_start_matches(' '));
    }
    ("", name)
}

/// "0.19.0" < "0.20.0" < "1.0.0". Missing parts count as 0.
pub fn compare_versions(a: &str, b: &str) -> Ordering {
    let parts = |v: &str| {
        let mut out = [0u32; 3];
        for (to, part) in out.iter_mut().zip(v.split('.')) {
            let digits = part.bytes().take_while(u8::is_ascii_digit).count();
            *to = part[..digits].parse().unwrap_or(0);
            if digits != part.len() {
                break;
            }
        }
        out
    };
    parts(a).cmp(&parts(b))
}
