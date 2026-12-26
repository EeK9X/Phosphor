//! How the app talks to the filter inside running games: one block of shared memory. The app writes a game's settings
//! here on every change, so a slider applies while it moves, then raises `generation`. The filter reads that one number
//! per present and copies the rest when it changed, so a game never waits on a file.
//!
//! Every part is an atomic number: a game that reads while the app writes sees an odd or changed `sequence` and tries
//! again on the next frame.

use std::array;
use std::sync::atomic::{AtomicU32, Ordering::*, fence};

use crate::hotkeys::{Hotkey, Hotkeys};
use crate::settings::{FIELD_COUNT, FIELDS, Settings};

/// The preview's own names: the installed version never sees them. It ends with the layout's number: after an update, a
/// game that is still open keeps to the block it knows, and new games get a new one.
pub const CONTROL_NAME: &str = "Local\\PhosphorRustControl-1";
/// The class of the screen copy's hidden window, where [`MSG_SCREEN_GAME`] goes.
pub const SCREEN_CLASS: &str = "PhosphorRustScreenCopy";
const MAGIC: u32 = u32::from_le_bytes(*b"PRCT");
/// Goes up, here and in the name, with any change to [`ControlBlock`], the settings' fields or the events.
pub(crate) const VERSION: u32 = 1;
const _: () = {
    let name = CONTROL_NAME.as_bytes();
    assert!(name[name.len() - 1] == b'0' + VERSION as u8 && name[name.len() - 2] == b'-');
};
const EXE_WORDS: usize = 32;

/// Posted to the app's window by a game: wParam is the game's process, lParam the event.
pub const MSG_GAME_EVENT: u32 = 0x8000 + 0x50;
/// Posted by the app to the screen copy's window: wParam is the old game to filter, 0 for none.
pub const MSG_SCREEN_GAME: u32 = 0x8000 + 0x51;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
#[repr(u32)]
pub enum GameEvent {
    Started = 1,
    Tick = 2,
    Hotkey = 3,
    Swapchain = 4,
    PresetPrev = 5,
    PresetNext = 6,
}
impl GameEvent {
    pub fn from_number(n: usize) -> Option<Self> {
        use GameEvent::*;
        [Started, Tick, Hotkey, Swapchain, PresetPrev, PresetNext].into_iter().find(|e| *e as usize == n)
    }
}

/// Who a change is for.
#[derive(Clone, PartialEq, Eq, Debug)]
pub enum Target {
    /// Files changed: every game reads them again.
    Everyone,
    /// The default settings: every game without settings of its own.
    Defaults,
    /// The video look: every listed player.
    Video,
    /// One game, by its file name. `own`: it has settings of its own, saved or not, so the defaults leave it alone.
    Game { exe: String, own: bool },
}

#[repr(C)]
pub struct ControlBlock {
    magic: AtomicU32,
    version: AtomicU32,
    /// The app's window, 0 when it is closed. Windows keeps handles within 32 bits, so 32-bit games can use it too.
    pub window: AtomicU32,
    sequence: AtomicU32,
    generation: AtomicU32,
    exe: [AtomicU32; EXE_WORDS],
    own: AtomicU32,
    settings: [AtomicU32; FIELD_COUNT],
    hotkeys: [AtomicU32; 6],
    oled_care: AtomicU32,
    /// A game where anti-cheat came up after the filter: it stays off there until the game ends.
    pub stay_out: AtomicU32,
}

/// One change as a game reads it.
#[derive(Clone, PartialEq, Debug)]
pub struct Change {
    pub generation: u32,
    pub target: Target,
    pub settings: Settings,
    pub hotkeys: Hotkeys,
    pub oled_care: bool,
}

fn exe_words(target: &Target) -> [u32; EXE_WORDS] {
    let mut bytes = [0u8; EXE_WORDS * 4];
    let name = match target {
        Target::Everyone => "",
        Target::Defaults => "default",
        Target::Video => "video",
        Target::Game { exe, .. } => exe,
    };
    // A name too long is cut the same way on both sides (`Target::is_for`).
    let name = cut(name);
    bytes[..name.len()].copy_from_slice(name.as_bytes());
    array::from_fn(|i| u32::from_le_bytes([bytes[i * 4], bytes[i * 4 + 1], bytes[i * 4 + 2], bytes[i * 4 + 3]]))
}

fn cut(name: &str) -> &str {
    let mut end = name.len().min(EXE_WORDS * 4 - 1);
    while !name.is_char_boundary(end) {
        end -= 1;
    }
    &name[..end]
}

impl Target {
    fn from_words(words: [u32; EXE_WORDS], own: bool) -> Target {
        let bytes: Vec<u8> = words.iter().flat_map(|w| w.to_le_bytes()).take_while(|b| *b != 0).collect();
        match String::from_utf8_lossy(&bytes).as_ref() {
            "" => Target::Everyone,
            "default" => Target::Defaults,
            "video" => Target::Video,
            exe => Target::Game { exe: exe.to_string(), own },
        }
    }
    pub fn is_game(&self, exe: &str) -> bool {
        matches!(self, Target::Game { exe: name, .. } if name.eq_ignore_ascii_case(cut(exe)))
    }
}

impl Default for ControlBlock {
    fn default() -> Self {
        let zero = |_| AtomicU32::new(0);
        ControlBlock {
            magic: AtomicU32::new(0),
            version: AtomicU32::new(0),
            window: AtomicU32::new(0),
            sequence: AtomicU32::new(0),
            generation: AtomicU32::new(0),
            exe: array::from_fn(zero),
            own: AtomicU32::new(0),
            settings: array::from_fn(zero),
            hotkeys: array::from_fn(zero),
            oled_care: AtomicU32::new(0),
            stay_out: AtomicU32::new(0),
        }
    }
}

impl ControlBlock {
    /// The app: makes a fresh block of zeros usable.
    pub fn init(&self) {
        self.version.store(VERSION, Release);
        self.magic.store(MAGIC, Release);
    }
    /// A game: the block is this version's.
    pub fn is_ours(&self) -> bool {
        self.magic.load(Acquire) == MAGIC && self.version.load(Acquire) == VERSION
    }
    pub fn generation(&self) -> u32 {
        self.generation.load(Acquire)
    }

    /// The app: sends settings to running games. For `Everyone`, write the files first.
    pub fn send(&self, target: &Target, s: &Settings, keys: &Hotkeys, oled_care: bool) {
        self.sequence.fetch_add(1, AcqRel);
        fence(Release);
        for (to, word) in self.exe.iter().zip(exe_words(target)) {
            to.store(word, Relaxed);
        }
        self.own.store(u32::from(matches!(target, Target::Game { own: true, .. })), Relaxed);
        for (to, field) in self.settings.iter().zip(FIELDS) {
            to.store(field.bits(s), Relaxed);
        }
        for (to, key) in self.hotkeys.iter().zip(keys.all()) {
            to.store(key.0, Relaxed);
        }
        self.oled_care.store(u32::from(oled_care), Relaxed);
        self.sequence.fetch_add(1, Release);
        self.generation.fetch_add(1, AcqRel);
    }

    /// A game: the change since `seen`, `None` when there is none or the app is still writing it.
    pub fn poll(&self, seen: u32) -> Option<Change> {
        let generation = self.generation();
        if generation == seen {
            return None;
        }
        (0..4).find_map(|_| {
            let before = self.sequence.load(Acquire);
            if before & 1 != 0 {
                return None;
            }
            let target = Target::from_words(array::from_fn(|i| self.exe[i].load(Relaxed)), self.own.load(Relaxed) != 0);
            let mut settings = Settings::default();
            for (from, field) in self.settings.iter().zip(FIELDS) {
                field.set_bits(&mut settings, from.load(Relaxed));
            }
            let mut hotkeys = Hotkeys::default();
            for (i, from) in self.hotkeys.iter().enumerate() {
                *hotkeys.slot(i) = Hotkey(from.load(Relaxed));
            }
            let oled_care = self.oled_care.load(Relaxed) != 0;
            fence(Acquire);
            (self.sequence.load(Relaxed) == before).then(|| Change {
                generation,
                target,
                settings: settings.tidy(),
                hotkeys,
                oled_care,
            })
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_change_arrives_whole() {
        let block = ControlBlock::default();
        assert!(!block.is_ours());
        block.init();
        assert!(block.is_ours());
        assert_eq!(block.poll(0), None);
        let s = Settings { source_lines: 240, curve: 0.3, bezel_fit: true, ..Settings::factory() };
        let keys = Hotkeys { mask: Hotkey(0), ..Hotkeys::default() };
        block.send(&Target::Game { exe: "Conker.exe".into(), own: true }, &s, &keys, true);
        let c = block.poll(0).unwrap();
        assert_eq!((c.settings, c.hotkeys, c.oled_care, c.generation), (s, keys, true, 1));
        assert!(matches!(c.target, Target::Game { own: true, .. }) && c.target.is_game("conker.EXE") && !c.target.is_game("conker2.exe"));
        assert_eq!(block.poll(1), None);
        for target in [Target::Everyone, Target::Defaults, Target::Video] {
            block.send(&target, &s, &keys, false);
            assert_eq!(block.poll(0).unwrap().target, target);
        }
    }

    #[test]
    fn a_very_long_name_still_matches() {
        let name = format!("{}é.exe", "a".repeat(126));
        let block = ControlBlock::default();
        block.send(&Target::Game { exe: name.clone(), own: false }, &Settings::default(), &Hotkeys::default(), false);
        assert!(block.poll(0).unwrap().target.is_game(&name));
    }

    #[test]
    fn a_reader_never_sees_half_a_change() {
        let block = ControlBlock::default();
        let looks = [
            Settings { source_lines: 240, bezel_glow: 0.0, ..Settings::default() },
            Settings { source_lines: 480, bezel_glow: 1.0, ..Settings::default() },
        ];
        std::thread::scope(|scope| {
            scope.spawn(|| {
                for i in 0..20_000 {
                    block.send(&Target::Video, &looks[i % 2], &Hotkeys::default(), i % 2 == 0);
                }
            });
            let mut seen = 0;
            while seen < 20_000 {
                if let Some(c) = block.poll(seen) {
                    seen = c.generation;
                    assert!(looks.contains(&c.settings), "{:?}", c.settings);
                    assert_eq!(c.settings.source_lines == 240, c.oled_care);
                }
            }
        });
    }
}
