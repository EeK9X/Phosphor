//! The Auto picture shape: single columns and rows of the frame go into small pictures and from there to memory, read
//! once the graphics card has drawn them, so the game never waits.

use std::ffi::c_void;

use phosphor_core::params::{PROBE_LINES, level8, level10, probe_pos};
use phosphor_win::game::game;
use windows::Win32::Foundation::{RECT, S_OK};
use windows::Win32::Graphics::Direct3D9::*;
use windows::core::{Interface, Result};

use super::NAME;

const LINES: u32 = PROBE_LINES as u32;

pub struct Probe {
    size: [u32; 2],
    format: D3DFORMAT,
    /// `PROBE_LINES` wide, as high as the frame, and the same in memory.
    cols: [IDirect3DSurface9; 2],
    /// As wide as the frame, `PROBE_LINES` high.
    rows: [IDirect3DSurface9; 2],
    done: IDirect3DQuery9,
    waiting: bool,
}

/// What a query says, once the graphics card got there.
pub fn answer<T: Default>(query: &IDirect3DQuery9) -> Option<T> {
    let mut data = T::default();
    let (to, size) = ((&raw mut data).cast::<c_void>(), size_of::<T>() as u32);
    // SAFETY: at most `size` bytes are written. Not the wrapper: it gives the same for "done" and "not yet".
    let hr =
        unsafe { (Interface::vtable(query).GetData)(query.as_raw(), if size == 0 { std::ptr::null_mut() } else { to }, size, 0) };
    (hr == S_OK).then_some(data)
}

/// Bytes per pixel and the brightness of one, for the formats the filter draws in.
fn reader(format: D3DFORMAT) -> (usize, fn(&[u8]) -> u8) {
    fn word(px: &[u8]) -> u16 {
        px.first_chunk().map_or(0, |b| u16::from_le_bytes(*b))
    }
    /// 5 or 6 bits as 8.
    fn spread(value: u16, bits: u32) -> u8 {
        let value = value & ((1 << bits) - 1);
        (value << (8 - bits) | value >> (2 * bits - 8)) as u8
    }
    match format {
        D3DFMT_R5G6B5 => (2, |px| {
            let v = word(px);
            spread(v >> 11, 5).max(spread(v >> 5, 6)).max(spread(v, 5))
        }),
        D3DFMT_X1R5G5B5 | D3DFMT_A1R5G5B5 => (2, |px| {
            let v = word(px);
            spread(v >> 10, 5).max(spread(v >> 5, 5)).max(spread(v, 5))
        }),
        D3DFMT_A2R10G10B10 | D3DFMT_A2B10G10R10 => (4, |px| px.first_chunk().map_or(0, |b| level10(u32::from_le_bytes(*b)))),
        _ => (4, |px| px.first_chunk().map_or(0, |b| level8(*b))),
    }
}

impl Probe {
    pub fn new(device: &IDirect3DDevice9, size: [u32; 2], format: D3DFORMAT) -> Option<Probe> {
        let pair = |width, height| {
            let (mut picture, mut memory) = (None, None);
            let (none, no_handle) = (D3DMULTISAMPLE_NONE, std::ptr::null_mut());
            // SAFETY: both pictures are written before they are used.
            unsafe {
                device.CreateRenderTarget(width, height, format, none, 0, false, &mut picture, no_handle).ok()?;
                let pool = D3DPOOL_SYSTEMMEM;
                device.CreateOffscreenPlainSurface(width, height, format, pool, &mut memory, no_handle).ok()?;
            }
            Some([picture?, memory?])
        };
        // SAFETY: gives a query or fails.
        let done = unsafe { device.CreateQuery(D3DQUERYTYPE_EVENT) }.ok()?;
        Some(Probe { size, format, cols: pair(LINES, size[1])?, rows: pair(size[0], LINES)?, done, waiting: false })
    }

    /// Reads the last probe if the graphics card is done with it, otherwise starts one from this frame.
    pub fn run(&mut self, device: &IDirect3DDevice9, frame: &IDirect3DSurface9) {
        if !self.waiting {
            self.waiting = self.start(device, frame).is_ok();
        } else if answer::<()>(&self.done).is_some() {
            self.waiting = false;
            let _ = self.read(device);
        }
    }

    fn start(&self, device: &IDirect3DDevice9, frame: &IDirect3DSurface9) -> Result<()> {
        let [w, h] = self.size.map(|n| n as i32);
        for i in 0..PROBE_LINES {
            let [x, y] = self.size.map(|n| probe_pos(i, n) as i32);
            let i = i as i32;
            let (col, to_col) =
                (RECT { left: x, top: 0, right: x + 1, bottom: h }, RECT { left: i, top: 0, right: i + 1, bottom: h });
            let (row, to_row) =
                (RECT { left: 0, top: y, right: w, bottom: y + 1 }, RECT { left: 0, top: i, right: w, bottom: i + 1 });
            // SAFETY: the rectangles are inside their pictures.
            unsafe {
                device.StretchRect(frame, &col, &self.cols[0], &to_col, D3DTEXF_NONE)?;
                device.StretchRect(frame, &row, &self.rows[0], &to_row, D3DTEXF_NONE)?;
            }
        }
        // SAFETY: has no conditions.
        unsafe { self.done.Issue(D3DISSUE_END) }?;
        game().probe_started(NAME);
        Ok(())
    }

    fn read(&self, device: &IDirect3DDevice9) -> Result<()> {
        let [w, h] = self.size;
        let cols = self.levels(device, &self.cols, LINES, h)?;
        let rows = self.levels(device, &self.rows, w, LINES)?;
        // The columns come side by side. The search wants one after another.
        let cols: Vec<u8> = (0..PROBE_LINES).flat_map(|i| cols.iter().skip(i).step_by(PROBE_LINES)).copied().collect();
        game().feed_probe(w, h, &cols, &rows);
        Ok(())
    }

    /// The brightness of every pixel, row by row.
    fn levels(&self, device: &IDirect3DDevice9, [picture, memory]: &[IDirect3DSurface9; 2], w: u32, h: u32) -> Result<Vec<u8>> {
        let (bytes, level) = reader(self.format);
        let mut levels = Vec::with_capacity(w as usize * h as usize);
        let mut locked = D3DLOCKED_RECT::default();
        // SAFETY: while it is locked, `h` rows of `w` pixels can be read, `Pitch` bytes apart.
        unsafe {
            device.GetRenderTargetData(picture, memory)?;
            memory.LockRect(&mut locked, std::ptr::null(), D3DLOCK_READONLY as u32)?;
            for y in 0..h as usize {
                let row = locked.pBits.cast::<u8>().offset(y as isize * locked.Pitch as isize);
                levels.extend(std::slice::from_raw_parts(row, w as usize * bytes).chunks_exact(bytes).map(level));
            }
            memory.UnlockRect()?;
        }
        Ok(levels)
    }
}
