//! Tells the Vulkan loader which programs get Phosphor's layer: one settings file, named in one registry value of this
//! user, there only while Phosphor is open.

use std::path::{Path, PathBuf};

use appkit::fsx;
use appkit::sys::{self, Wide};
use phosphor_core::games::{LAYER, LOADER_FILE, LOADER_KEY, loader_settings};
use windows::Win32::Foundation::ERROR_SUCCESS;
use windows::Win32::System::Registry::{
    HKEY, HKEY_CURRENT_USER, KEY_QUERY_VALUE, KEY_SET_VALUE, REG_DWORD, REG_OPTION_NON_VOLATILE, RegCloseKey, RegCreateKeyExW,
    RegDeleteKeyW, RegEnumValueW, RegOpenKeyExW, RegSetValueExW,
};
use windows::core::PWSTR;

use crate::data::same_path;

fn file(data: &Path) -> PathBuf {
    data.join(LOADER_FILE)
}

/// Phosphor's layer for these programs, or for none.
pub fn apply<'a>(data: &Path, manifest: &Path, programs: impl Iterator<Item = &'a str>) -> std::io::Result<()> {
    let mut programs = programs.peekable();
    if programs.peek().is_none() {
        remove(data);
        return Ok(());
    }
    let file = file(data);
    fsx::write_replace(&file, loader_settings(programs, &manifest.to_string_lossy()).as_bytes())?;
    register(&file)
}

fn register(file: &Path) -> std::io::Result<()> {
    let (key, name) = (Wide::new(LOADER_KEY), Wide::new(file));
    let mut h = HKEY::default();
    // SAFETY: texts that end with a zero, a place of our own, and a key closed once.
    let r = unsafe {
        let access = KEY_SET_VALUE;
        let mut r = RegCreateKeyExW(HKEY_CURRENT_USER, key.p(), None, None, REG_OPTION_NON_VOLATILE, access, None, &mut h, None);
        if r == ERROR_SUCCESS {
            r = RegSetValueExW(h, name.p(), None, REG_DWORD, Some(&0u32.to_le_bytes()));
            _ = RegCloseKey(h);
        }
        r
    };
    if r == ERROR_SUCCESS { Ok(()) } else { Err(std::io::Error::from_raw_os_error(r.0.cast_signed())) }
}

pub fn remove(data: &Path) {
    let file = file(data);
    if names().iter().any(|n| Path::new(n) == file) {
        sys::reg_delete(LOADER_KEY, &file.to_string_lossy());
        if names().is_empty() {
            // Goes only when it has no keys inside either.
            // SAFETY: a text that ends with a zero.
            unsafe { _ = RegDeleteKeyW(HKEY_CURRENT_USER, Wide::new(LOADER_KEY).p()) };
        }
    }
    _ = fsx::delete_file(&file);
}

/// Another program's file of this kind (Vulkan Configurator, or the installed Phosphor). The loader takes one.
/// One that a copy of this app in another folder left when it crashed is taken off the list: only one copy runs at a time.
/// What to do about it, in a line.
pub fn other(data: &Path) -> Option<&'static str> {
    let ours = file(data);
    names().iter().find_map(|name| {
        let f = Path::new(name);
        if !f.file_name().is_some_and(|n| n.eq_ignore_ascii_case(LOADER_FILE)) || same_path(f, &ours) || !f.exists() {
            return None;
        }
        let text = fsx::read_limited(f, 1 << 20).unwrap_or_default();
        let text = String::from_utf8_lossy(&text);
        if text.contains(LAYER) {
            sys::reg_delete(LOADER_KEY, name);
            None
        } else if text.contains("VK_LAYER_PHOSPHOR_crt") {
            Some("Your normal Phosphor left a Vulkan setting behind. Open it and quit it, then restart your game.")
        } else {
            Some("Vulkan Configurator is blocking Phosphor. Close it, then restart your game.")
        }
    })
}

/// The names of the key's values, which are paths.
fn names() -> Vec<String> {
    let key = Wide::new(LOADER_KEY);
    let mut h = HKEY::default();
    let mut out = Vec::new();
    // SAFETY: the buffer's length goes with it, and the key is closed once.
    unsafe {
        if RegOpenKeyExW(HKEY_CURRENT_USER, key.p(), None, KEY_QUERY_VALUE, &mut h) != ERROR_SUCCESS {
            return out;
        }
        for i in 0..256 {
            let mut name = [0u16; 2048];
            let mut n = name.len() as u32;
            if RegEnumValueW(h, i, Some(PWSTR(name.as_mut_ptr())), &mut n, None, None, None, None) != ERROR_SUCCESS {
                break;
            }
            out.push(String::from_utf16_lossy(&name[..n as usize]));
        }
        _ = RegCloseKey(h);
    }
    out
}
