//! Which folder this copy of Phosphor keeps its files in.

use std::ffi::OsString;
use std::os::windows::ffi::{OsStrExt, OsStringExt};
use std::path::{Path, PathBuf};
use std::sync::OnceLock;

use phosphor_core::anticheat;
use phosphor_core::profiles::Folders;
use windows::Win32::Foundation::HMODULE;
use windows::Win32::System::LibraryLoader::{
    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, GetModuleFileNameW, GetModuleHandleExW,
};
use windows::core::PCWSTR;

/// Names the settings file to use, for the automated tests.
pub const CONFIG: &str = "PHOSPHOR_RUST_CONFIG";

/// Full path of a module of this process; `None` is the program itself.
fn module_path(module: Option<HMODULE>) -> PathBuf {
    let mut buf = vec![0u16; 1024];
    loop {
        // SAFETY: Windows writes at most `buf.len()` characters.
        let n = unsafe { GetModuleFileNameW(module, &mut buf) } as usize;
        if n < buf.len() || buf.len() > 32_768 {
            return OsString::from_wide(&buf[..n.min(buf.len())]).into();
        }
        buf.resize(buf.len() * 2, 0);
    }
}

/// The program's file name: the game's, when this code runs inside one.
pub fn exe_name() -> &'static str {
    static NAME: OnceLock<String> = OnceLock::new();
    NAME.get_or_init(|| module_path(None).file_name().unwrap_or_default().to_string_lossy().into_owned())
}

/// The program's full path.
pub fn exe_path() -> PathBuf {
    module_path(None)
}

/// Names in a game's folder and up to three above it, where anti-cheat programs keep their files.
pub fn nearby(exe: &Path) -> Vec<String> {
    let mut out = Vec::new();
    // Not a whole drive.
    for dir in exe.ancestors().skip(1).take(4).take_while(|d| d.as_os_str().encode_wide().count() > 3) {
        let entries = std::fs::read_dir(dir).into_iter().flatten().flatten();
        out.extend(entries.take(4000).map(|e| e.file_name().to_string_lossy().into_owned()));
    }
    out
}

/// The anti-cheat a program that isn't running has, by its name and the files next to it.
pub fn anti_cheat(exe: &Path) -> Option<&'static str> {
    anticheat::find::<&str, _>(&exe.to_string_lossy(), &[], &nearby(exe))
}

/// The file this code is in: Phosphor's DLL inside a game, else the program.
pub fn own_file() -> PathBuf {
    let mut module = HMODULE::default();
    let here = own_file as fn() -> PathBuf as *const u16;
    // SAFETY: with these flags the call only looks up which module holds the address.
    let found = unsafe {
        GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            PCWSTR(here),
            &mut module,
        )
    };
    module_path(found.is_ok().then_some(module))
}

/// The folder Phosphor's files are in.
pub fn app_folder() -> PathBuf {
    own_file().parent().map(PathBuf::from).unwrap_or_default()
}

/// Phosphor is portable: everything it keeps is in `Data` next to its files.
pub fn find() -> Folders {
    if let Some(file) = std::env::var_os(CONFIG).map(PathBuf::from) {
        let mut folders = Folders::in_data(file.parent().unwrap_or(&file));
        folders.settings = file;
        return folders;
    }
    Folders::in_data(&app_folder().join("Data"))
}

/// The same, found once: inside a game, where the folder never changes while it runs.
pub fn folders() -> &'static Folders {
    static FOLDERS: OnceLock<Folders> = OnceLock::new();
    FOLDERS.get_or_init(find)
}
