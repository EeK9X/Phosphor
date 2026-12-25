//! For the automated tests; Windows never sets any of these.
//! - `PHOSPHOR_SCREEN_TEST_SOURCE=1`: draws a test card instead of copying the screen, which Wine can't do. With
//!   `PHOSPHOR_SCREEN_TEST_BLANK=1` it goes black for a while, with `PHOSPHOR_SCREEN_TEST_STILL=1` it never changes, and
//!   with `PHOSPHOR_SCREEN_TEST_LOST=1` the first copy ends after 60 pictures as if the graphics driver had restarted.
//! - `PHOSPHOR_SCREEN_DUMP=<file.bmp>`: saves the first filtered picture (of the test card the 30th). With `%d` in the
//!   name it saves every 30th (`PHOSPHOR_SCREEN_DUMP_EVERY=<n>`: every nth), up to 60 of them.
//! - `PHOSPHOR_SCREEN_STATS=<file>`: gets `drawn=<n> copied=<n> aside=<0|1> looks=<n>` once a second.

use std::ffi::OsString;
use std::sync::OnceLock;
use std::sync::atomic::{AtomicBool, Ordering::Relaxed};
use std::time::{Duration, Instant};

use windows::Win32::Graphics::Direct3D11::{
    D3D11_MAP_READ, D3D11_MAPPED_SUBRESOURCE, D3D11_TEXTURE2D_DESC, ID3D11Device, ID3D11DeviceContext, ID3D11Texture2D,
};

use crate::checks;

fn set(name: &str) -> bool {
    std::env::var_os(name).is_some_and(|v| !v.is_empty())
}

pub struct TestCard {
    pub still: bool,
    blank: bool,
}

/// What stands in for the screen, if a test asked for it.
pub fn card() -> Option<&'static TestCard> {
    static CARD: OnceLock<Option<TestCard>> = OnceLock::new();
    CARD.get_or_init(|| {
        set("PHOSPHOR_SCREEN_TEST_SOURCE")
            .then(|| TestCard { still: set("PHOSPHOR_SCREEN_TEST_STILL"), blank: set("PHOSPHOR_SCREEN_TEST_BLANK") })
    })
    .as_ref()
}

/// Once in this process.
pub fn loses_copy(taken: u64) -> bool {
    static LOST: AtomicBool = AtomicBool::new(false);
    taken >= 60 && set("PHOSPHOR_SCREEN_TEST_LOST") && !LOST.swap(true, Relaxed)
}

impl TestCard {
    /// Color bars over a gray ramp, with black at the sides like a 4:3 video.
    pub fn draw(&self, c: &ID3D11DeviceContext, to: &ID3D11Texture2D, width: u32, height: u32, frame: u64) {
        const BARS: [u32; 7] = [0xffc0c0c0, 0xffc0c000, 0xff00c0c0, 0xff00c000, 0xffc000c0, 0xffc00000, 0xff0000c0];
        let picture = (height * 4 / 3).min(width);
        let left = (width - picture) / 2;
        let blank = self.blank && (60..180).contains(&frame);
        let flash = !self.still && frame / 30 % 2 == 1; // changes now and then, like a video
        let mut pixels = vec![0xff000000u32; width as usize * height as usize];
        for (y, row) in (0..height).zip(pixels.chunks_exact_mut(width as usize)).filter(|_| !blank) {
            for (x, pixel) in (0..picture).zip(&mut row[left as usize..]) {
                let gray = (x * 255 / picture) & 0xff;
                *pixel = if flash && y < 8 {
                    u32::MAX
                } else if y > height * 2 / 3 {
                    0xff000000 | (gray * 0x010101)
                } else {
                    BARS[(x * 7 / picture) as usize]
                };
            }
        }
        // SAFETY: the texture is `width` x `height` pixels of 4 bytes, as is `pixels`.
        unsafe { c.UpdateSubresource(to, 0, None, pixels.as_ptr().cast(), width * 4, 0) };
    }
}

pub struct TestFiles {
    dump: Option<OsString>,
    every: u64,
    stats: Option<OsString>,
    last_stats: Option<Instant>,
}

impl TestFiles {
    pub fn new() -> TestFiles {
        let text = |name| std::env::var_os(name).filter(|v| !v.is_empty());
        let every = std::env::var("PHOSPHOR_SCREEN_DUMP_EVERY").ok().and_then(|n| n.parse().ok());
        TestFiles {
            dump: text("PHOSPHOR_SCREEN_DUMP"),
            every: every.unwrap_or(30u64).clamp(1, 1000),
            stats: text("PHOSPHOR_SCREEN_STATS"),
            last_stats: None,
        }
    }

    /// Whether to save the filtered picture number `drawn`, and where.
    fn path(&self, drawn: u64) -> Option<OsString> {
        let dump = self.dump.as_ref()?;
        let name = dump.to_string_lossy();
        if name.contains("%d") {
            let n = drawn / self.every;
            return (drawn.is_multiple_of(self.every) && n <= 60).then(|| name.replace("%d", &n.to_string()).into());
        }
        (drawn == if card().is_some() { 30 } else { 1 }).then(|| dump.clone())
    }

    pub fn after_draw(&self, device: &ID3D11Device, c: &ID3D11DeviceContext, back: &ID3D11Texture2D, drawn: u64) {
        if let Some(path) = self.path(drawn)
            && let Some(bmp) = bmp(device, c, back)
        {
            let _ = std::fs::write(path, bmp);
        }
    }

    pub fn stats(&mut self, drawn: u64, copied: u64, aside: bool, looks: u64) {
        let Some(path) = &self.stats else { return };
        if self.last_stats.is_none_or(|t| t.elapsed() >= Duration::from_secs(1)) {
            self.last_stats = Some(Instant::now());
            let aside = u8::from(aside);
            let _ = std::fs::write(path, format!("drawn={drawn} copied={copied} aside={aside} looks={looks}\r\n"));
        }
    }
}

/// A 32-bit picture file.
fn bmp(device: &ID3D11Device, c: &ID3D11DeviceContext, from: &ID3D11Texture2D) -> Option<Vec<u8>> {
    const HEADERS: u32 = 14 + 40;
    let mut desc = D3D11_TEXTURE2D_DESC::default();
    // SAFETY: Direct3D fills it in.
    unsafe { from.GetDesc(&mut desc) };
    let (width, height) = (desc.Width, desc.Height);
    let copy = checks::texture(device, width, height, true)?;
    let mut out = b"BM".to_vec();
    for n in [HEADERS + width * height * 4, 0, HEADERS, 40, width, height.wrapping_neg(), 1 | (32 << 16), 0, 0, 0, 0, 0, 0] {
        out.extend(n.to_le_bytes());
    }
    let mut m = D3D11_MAPPED_SUBRESOURCE::default();
    // SAFETY: both textures have the same size and format, and each mapped row holds `width` pixels.
    unsafe {
        c.CopyResource(&copy, from);
        c.Map(&copy, 0, D3D11_MAP_READ, 0, Some(&mut m)).ok()?;
        for y in 0..height as usize {
            let row = m.pData.cast::<u8>().add(y * m.RowPitch as usize);
            out.extend_from_slice(std::slice::from_raw_parts(row, width as usize * 4));
        }
        c.Unmap(&copy, 0);
    }
    Some(out)
}
