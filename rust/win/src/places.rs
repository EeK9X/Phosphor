//! Which folder this copy of Phosphor keeps its files in.

use std::ffi::OsString;
use std::os::windows::ffi::OsStringExt;
use std::path::PathBuf;
use std::sync::OnceLock;

use phosphor_core::profiles::Folders;
use windows::Win32::Foundation::HMODULE;
use windows::Win32::System::Com::CoTaskMemFree;
use windows::Win32::System::LibraryLoader::{
    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, GetModuleFileNameW, GetModuleHandleExW,
};
use windows::Win32::UI::Shell::{FOLDERID_LocalAppData, KNOWN_FOLDER_FLAG, SHGetKnownFolderPath};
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

/// `%LOCALAPPDATA%\Phosphor Rust`, for people who chose not to be portable.
pub fn standard_data() -> Option<PathBuf> {
    // SAFETY: Windows gives a string it allocated, freed below.
    unsafe {
        let path = SHGetKnownFolderPath(&FOLDERID_LocalAppData, KNOWN_FOLDER_FLAG(0), None).ok()?;
        let folder = OsString::from_wide(path.as_wide());
        CoTaskMemFree(Some(path.0.cast()));
        Some(PathBuf::from(folder).join("Phosphor Rust"))
    }
}

pub fn portable_data() -> PathBuf {
    app_folder().join("Data")
}

/// Portable is a `Data` folder next to Phosphor's files.
pub fn is_portable() -> bool {
    portable_data().is_dir()
}

/// Looked up anew: the app calls this again when the person moves between portable and standard.
pub fn find() -> Folders {
    if let Some(file) = std::env::var_os(CONFIG).map(PathBuf::from) {
        let mut folders = Folders::in_data(file.parent().unwrap_or(&file));
        folders.settings = file;
        return folders;
    }
    match standard_data() {
        Some(data) if !is_portable() => Folders::in_data(&data),
        _ => Folders::in_data(&portable_data()),
    }
}

/// The same, found once: inside a game, where the folder never changes while it runs.
pub fn folders() -> &'static Folders {
    static FOLDERS: OnceLock<Folders> = OnceLock::new();
    FOLDERS.get_or_init(find)
}
