//! What the shared parts don't have: "Save as", and text from the clipboard.

use std::path::{Path, PathBuf};

use appkit::sys::{Wide, from_wide};
use windows::Win32::Foundation::{HGLOBAL, HWND};
use windows::Win32::System::DataExchange::{CloseClipboard, GetClipboardData, OpenClipboard};
use windows::Win32::System::Memory::{GlobalLock, GlobalSize, GlobalUnlock};
use windows::Win32::System::Ole::CF_UNICODETEXT;
use windows::Win32::UI::Controls::Dialogs::{
    GetSaveFileNameW, OFN_DONTADDTORECENT, OFN_EXPLORER, OFN_NOCHANGEDIR, OFN_OVERWRITEPROMPT, OFN_PATHMUSTEXIST, OPENFILENAMEW,
};
use windows::core::{PCWSTR, PWSTR};

/// Asks where to save. `kind`: "Phosphor preset", `ext`: "phosphor".
pub fn save_as(owner: Option<HWND>, title: &str, kind: &str, ext: &str, name: &str, folder: Option<&Path>) -> Option<PathBuf> {
    if let Some(p) = std::env::var_os("APPKIT_TEST_PICK") {
        return Some(p.into());
    }
    let filter: Vec<u16> = format!("{kind} (*.{ext})\0*.{ext}\0\0").encode_utf16().collect();
    let (title, ext, folder) = (Wide::new(title), Wide::new(ext), folder.map(Wide::new));
    let mut file: Vec<u16> = name.encode_utf16().collect();
    file.resize(32768, 0);
    let mut o = OPENFILENAMEW {
        lStructSize: size_of::<OPENFILENAMEW>() as u32,
        hwndOwner: owner.unwrap_or_default(),
        lpstrFilter: PCWSTR(filter.as_ptr()),
        lpstrFile: PWSTR(file.as_mut_ptr()),
        nMaxFile: file.len() as u32,
        lpstrTitle: title.p(),
        lpstrDefExt: ext.p(),
        lpstrInitialDir: folder.as_ref().map_or(PCWSTR::null(), Wide::p),
        Flags: OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT | OFN_EXPLORER,
        ..Default::default()
    };
    // SAFETY: every text outlives the call, and the size of the one written to goes with it.
    let picked = unsafe { GetSaveFileNameW(&mut o) }.as_bool();
    let end = file.iter().position(|c| *c == 0).unwrap_or(file.len());
    picked.then(|| std::ffi::OsString::from(from_wide(&file[..end])).into())
}

/// The clipboard's text, or nothing when it has none or more than `most` characters.
pub fn clipboard(owner: Option<HWND>, most: usize) -> String {
    // SAFETY: the clipboard is closed again; its memory is read only while locked, and not past its size.
    unsafe {
        if OpenClipboard(owner).is_err() {
            return String::new();
        }
        let mut out = String::new();
        if let Ok(h) = GetClipboardData(u32::from(CF_UNICODETEXT.0)) {
            let h = HGLOBAL(h.0);
            let p = GlobalLock(h).cast::<u16>();
            if !p.is_null() {
                let all = std::slice::from_raw_parts(p, GlobalSize(h) / 2);
                let end = all.iter().position(|c| *c == 0).unwrap_or(all.len());
                if end <= most {
                    out = String::from_utf16_lossy(&all[..end]);
                }
                _ = GlobalUnlock(h);
            }
        }
        _ = CloseClipboard();
        out
    }
}
