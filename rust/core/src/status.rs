//! What a filtered game tells others: a small block of shared memory with the state and cost of the filter. The layout
//! is the one of docs/flatline-status.md; the name is the preview's own.

use std::sync::atomic::{AtomicU32, AtomicU64, Ordering::*, fence};

use crate::control;

const MAGIC: u32 = u32::from_le_bytes(*b"PHOS");
/// 4 is the layout's. A game with a filter from before a change to the settings' block counts as one that says nothing,
/// so the app asks to restart it.
const VERSION: u32 = 4 + ((control::VERSION - 1) << 16);

pub fn name(pid: u32) -> String {
    format!("Local\\PhosphorRustStatus-{pid}")
}

/// The graphics API the filter runs in.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
#[repr(u32)]
pub enum Api {
    Vulkan = 1,
    D3D12 = 2,
    D3D11 = 3,
    D3D10 = 4,
    OpenGl = 5,
    D3D9 = 6,
}
impl Api {
    pub fn from_number(n: u32) -> Option<Self> {
        use Api::*;
        [Vulkan, D3D12, D3D11, D3D10, OpenGl, D3D9].into_iter().find(|a| *a as u32 == n)
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Default, Debug)]
#[repr(u32)]
pub enum Output {
    /// The game shows no picture yet.
    #[default]
    None = 0,
    Filtered = 1,
    /// HDR or a format the filter doesn't know.
    NotSupported = 2,
}
impl Output {
    pub fn from_number(n: u32) -> Self {
        match n {
            1 => Output::Filtered,
            2 => Output::NotSupported,
            _ => Output::None,
        }
    }
}

/// Phosphor's HDR output.
#[derive(Clone, Copy, PartialEq, Eq, Default, Debug)]
#[repr(u32)]
pub enum Hdr {
    #[default]
    Off = 0,
    Active = 1,
    /// Until the game makes its swap chain again.
    Waiting = 2,
    /// Not a Direct3D 11 or 12 game.
    Unsupported = 3,
    /// The game runs in its own HDR.
    Game = 4,
    /// It may, and nothing says so.
    Ask = 5,
    /// This game's picture format can't.
    NotThisGame = 6,
}
impl Hdr {
    pub fn from_number(n: u32) -> Self {
        use Hdr::*;
        [Off, Active, Waiting, Unsupported, Game, Ask, NotThisGame].into_iter().find(|h| *h as u32 == n).unwrap_or(Off)
    }
}

#[repr(C)]
#[derive(Default)]
pub struct StatusBlock {
    magic: AtomicU32,
    version: AtomicU32,
    pid: AtomicU32,
    enabled: AtomicU32,
    gpu_ms: AtomicU32,
    source_lines: AtomicU32,
    frames: AtomicU64,
    sequence: AtomicU32,
    app_version: [AtomicU32; 3],
    filter_on: AtomicU32,
    mask: AtomicU32,
    output: AtomicU32,
    api: AtomicU32,
    hdr: AtomicU32,
    // Room up to a multiple of 8, the same in 32-bit and 64-bit programs.
    spare: AtomicU32,
}

/// One consistent copy.
#[derive(Clone, Copy, PartialEq, Debug)]
pub struct Status {
    pub pid: u32,
    /// The filter is drawing.
    pub enabled: bool,
    /// Average cost on the graphics card.
    pub gpu_ms: Option<f32>,
    pub source_lines: i32,
    pub frames: u64,
    /// The user's on/off state.
    pub filter_on: bool,
    pub mask: i32,
    pub output: Output,
    pub hdr: Hdr,
}

impl StatusBlock {
    pub fn init(&self, api: Api, pid: u32) {
        self.version.store(VERSION, Relaxed);
        self.pid.store(pid, Relaxed);
        self.gpu_ms.store((-1.0f32).to_bits(), Relaxed);
        self.api.store(api as u32, Relaxed);
        let mut version = [0u8; 12];
        let text = crate::BASE_VERSION.as_bytes();
        version[..text.len()].copy_from_slice(text);
        for (i, word) in self.app_version.iter().enumerate() {
            word.store(u32::from_le_bytes([version[i * 4], version[i * 4 + 1], version[i * 4 + 2], version[i * 4 + 3]]), Relaxed);
        }
        self.magic.store(MAGIC, Release);
    }
    pub fn api(&self) -> Option<Api> {
        Api::from_number(self.api.load(Relaxed))
    }
    /// An emulator can move to another API while it runs.
    pub fn set_api(&self, api: Api) {
        self.api.store(api as u32, Relaxed);
    }

    pub fn write(&self, s: &Status) {
        self.sequence.fetch_add(1, AcqRel);
        fence(Release);
        self.enabled.store(s.enabled.into(), Relaxed);
        self.gpu_ms.store(s.gpu_ms.unwrap_or(-1.0).to_bits(), Relaxed);
        self.source_lines.store(s.source_lines.cast_unsigned(), Relaxed);
        self.frames.store(s.frames, Relaxed);
        self.filter_on.store(s.filter_on.into(), Relaxed);
        self.mask.store(s.mask.cast_unsigned(), Relaxed);
        self.output.store(s.output as u32, Relaxed);
        self.hdr.store(s.hdr as u32, Relaxed);
        self.sequence.fetch_add(1, Release);
    }

    /// Only what the shortcuts change.
    pub fn write_switches(&self, filter_on: bool, mask: i32) {
        self.sequence.fetch_add(1, AcqRel);
        fence(Release);
        self.filter_on.store(filter_on.into(), Relaxed);
        self.mask.store(mask.cast_unsigned(), Relaxed);
        self.sequence.fetch_add(1, Release);
    }

    pub fn read(&self) -> Option<Status> {
        if self.magic.load(Acquire) != MAGIC {
            return None;
        }
        (0..8).find_map(|_| {
            let before = self.sequence.load(Acquire);
            let gpu_ms = f32::from_bits(self.gpu_ms.load(Relaxed));
            let s = Status {
                pid: self.pid.load(Relaxed),
                enabled: self.enabled.load(Relaxed) != 0,
                gpu_ms: (gpu_ms >= 0.0).then_some(gpu_ms),
                source_lines: self.source_lines.load(Relaxed).cast_signed(),
                frames: self.frames.load(Relaxed),
                filter_on: self.filter_on.load(Relaxed) != 0,
                mask: self.mask.load(Relaxed).cast_signed(),
                output: Output::from_number(self.output.load(Relaxed)),
                hdr: Hdr::from_number(self.hdr.load(Relaxed)),
            };
            fence(Acquire);
            (before & 1 == 0 && self.sequence.load(Relaxed) == before).then_some(s)
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_layout_is_the_documented_one() {
        assert_eq!(size_of::<StatusBlock>(), 72);
        assert_eq!(std::mem::offset_of!(StatusBlock, frames), 24);
        assert_eq!(std::mem::offset_of!(StatusBlock, app_version), 36);
        assert_eq!(std::mem::offset_of!(StatusBlock, api), 60);
        assert_eq!(std::mem::offset_of!(StatusBlock, hdr), 64);
    }

    #[test]
    fn what_is_written_is_read() {
        let block = StatusBlock::default();
        assert_eq!(block.read(), None);
        block.init(Api::D3D11, 42);
        let s = Status {
            pid: 42,
            enabled: true,
            gpu_ms: Some(0.25),
            source_lines: 240,
            frames: 9,
            filter_on: true,
            mask: 2,
            output: Output::Filtered,
            hdr: Hdr::Ask,
        };
        block.write(&s);
        assert_eq!(block.read(), Some(s));
        assert_eq!(block.api(), Some(Api::D3D11));
        block.write_switches(false, 1);
        assert_eq!(block.read(), Some(Status { filter_on: false, mask: 1, ..s }));
    }
}
