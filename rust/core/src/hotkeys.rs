//! Keyboard shortcuts: how a file writes them ("Ctrl+F10") and how the app and the games pass them (a Windows key code
//! with the modifiers above it).

use crate::ini;
use crate::text::{lower, trim};

pub const CTRL: u32 = 1;
pub const ALT: u32 = 2;
pub const SHIFT: u32 = 4;

/// Key code | modifiers << 16; 0 is none.
#[derive(Clone, Copy, PartialEq, Eq, Default, Debug)]
pub struct Hotkey(pub u32);

const KEYS: [(u32, &str); 34] = [
    (0x08, "Backspace"),
    (0x09, "Tab"),
    (0x0D, "Enter"),
    (0x13, "Pause"),
    (0x14, "CapsLock"),
    (0x20, "Space"),
    (0x21, "PageUp"),
    (0x22, "PageDown"),
    (0x23, "End"),
    (0x24, "Home"),
    (0x25, "Left"),
    (0x26, "Up"),
    (0x27, "Right"),
    (0x28, "Down"),
    (0x2C, "PrintScreen"),
    (0x2D, "Insert"),
    (0x2E, "Delete"),
    (0x6A, "Num*"),
    (0x6B, "Num+"),
    (0x6D, "Num-"),
    (0x6E, "Num."),
    (0x6F, "Num/"),
    (0x91, "ScrollLock"),
    (0xBA, ";"),
    (0xBB, "="),
    (0xBC, ","),
    (0xBD, "-"),
    (0xBE, "."),
    (0xBF, "/"),
    (0xC0, "`"),
    (0xDB, "["),
    (0xDC, "\\"),
    (0xDD, "]"),
    (0xDE, "'"),
];

impl Hotkey {
    pub const fn ctrl(key: u32) -> Self {
        Hotkey(key | CTRL << 16)
    }
    pub fn key(self) -> u32 {
        self.0 & 0xFFFF
    }
    pub fn mods(self) -> u32 {
        self.0 >> 16
    }
    pub fn ctrl_alt_shift(self) -> [bool; 3] {
        [CTRL, ALT, SHIFT].map(|m| self.mods() & m != 0)
    }

    /// "Ctrl+F10"; empty for none.
    pub fn name(self) -> String {
        let (key, mods) = (self.key(), self.mods());
        if key == 0 {
            return String::new();
        }
        let mut out = String::new();
        for (bit, name) in [(CTRL, "Ctrl+"), (ALT, "Alt+"), (SHIFT, "Shift+")] {
            if mods & bit != 0 {
                out += name;
            }
        }
        out += &match key {
            0x70..=0x87 => format!("F{}", key - 0x6F),
            0x30..=0x39 | 0x41..=0x5A => char::from(key as u8).to_string(),
            0x60..=0x69 => format!("Num{}", key - 0x60),
            _ => KEYS.iter().find(|(k, _)| *k == key).map_or_else(|| format!("Key{key}"), |(_, n)| (*n).to_string()),
        };
        out
    }

    /// For the settings file, where a semicolon starts a comment.
    pub fn file_name(self) -> String {
        self.name().replace(';', "Key186")
    }

    /// `None` when it isn't a shortcut Phosphor knows.
    pub fn parse(text: &str) -> Option<Hotkey> {
        let mut mods = 0;
        let mut rest = trim(text);
        // The first letter is never the separator, so "Ctrl++" is the plus key.
        while let Some(at) = rest.char_indices().skip(1).find(|(_, c)| *c == '+').map(|(i, _)| i) {
            mods |= match lower(trim(&rest[..at])).as_str() {
                "ctrl" | "control" => CTRL,
                "alt" => ALT,
                "shift" => SHIFT,
                _ => break,
            };
            rest = trim(&rest[at + 1..]);
        }
        let key = lower(rest);
        let number = |s: &str| {
            let digits = s.bytes().take_while(u8::is_ascii_digit).count();
            s[..digits].parse::<u32>().unwrap_or(0)
        };
        let bytes = key.as_bytes();
        let code = match bytes {
            [c] if c.is_ascii_alphanumeric() => u32::from(c.to_ascii_uppercase()),
            [b'f', d, ..] if d.is_ascii_digit() => match number(&key[1..]) {
                n @ 1..=24 => 0x6F + n,
                _ => 0,
            },
            [b'n', b'u', b'm', d] if d.is_ascii_digit() => 0x60 + u32::from(d - b'0'),
            [b'k', b'e', b'y', _, ..] => {
                let n = key[3..].trim_ascii_start();
                number(n.strip_prefix('+').unwrap_or(n))
            }
            _ => KEYS.iter().find(|(_, n)| lower(n) == key).map_or(0, |(k, _)| *k),
        };
        (1..=0xFE).contains(&code).then_some(Hotkey(code | mods << 16))
    }
}

/// The in-game shortcuts, in the order the control block sends them.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Hotkeys {
    pub toggle: Hotkey,
    pub mask: Hotkey,
    pub reload: Hotkey,
    pub preset_prev: Hotkey,
    pub preset_next: Hotkey,
    /// Held: the game without the filter.
    pub compare: Hotkey,
}

impl Default for Hotkeys {
    fn default() -> Self {
        Hotkeys {
            toggle: Hotkey::ctrl(0x79),
            mask: Hotkey::ctrl(0x7A),
            reload: Hotkey::ctrl(0x78),
            preset_prev: Hotkey::ctrl(0x76),
            preset_next: Hotkey::ctrl(0x77),
            compare: Hotkey::ctrl(0x75),
        }
    }
}

impl Hotkeys {
    pub const KEYS: [&'static str; 6] = ["toggle", "mask", "reload", "preset_prev", "preset_next", "compare"];

    pub fn all(&self) -> [Hotkey; 6] {
        [self.toggle, self.mask, self.reload, self.preset_prev, self.preset_next, self.compare]
    }

    pub fn slot(&mut self, i: usize) -> &mut Hotkey {
        match i {
            0 => &mut self.toggle,
            1 => &mut self.mask,
            2 => &mut self.reload,
            3 => &mut self.preset_prev,
            4 => &mut self.preset_next,
            _ => &mut self.compare,
        }
    }

    /// `[hotkeys]` of the settings file.
    pub fn from_ini(text: &str) -> Hotkeys {
        let mut h = Hotkeys::default();
        let mut compare_set = false;
        for (key, value) in ini::entries(text, "hotkeys") {
            let (Some(i), Some(code)) = (Self::KEYS.iter().position(|k| *k == key), Hotkey::parse(value)) else {
                continue;
            };
            *h.slot(i) = code;
            compare_set |= key == "compare";
        }
        // The newest shortcut never takes keys already given to another one.
        if !compare_set && h.all()[..5].contains(&h.compare) {
            h.compare = Hotkey::default();
        }
        h
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_shortcut_survives_the_settings_file() {
        for (key, _) in KEYS {
            let k = Hotkey::ctrl(key);
            let text = ini::set("", "hotkeys", &[("toggle", Some(k.file_name().as_str()))]);
            assert_eq!(Hotkeys::from_ini(&text).toggle, k, "{text}");
        }
    }
}
