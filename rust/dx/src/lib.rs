//! Phosphor inside Direct3D 9 to 12 and OpenGL games. The app has the game load this DLL. It waits for a graphics API to
//! show up, hooks how that API presents, and on every present draws the filter over the finished frame first. Nothing the
//! game needs back is held between frames, so resizing and full-screen switches work as usual.
#![cfg(windows)]

mod attached;
mod d3d10;
mod d3d12;
mod d3d9;
mod dxgi;
mod hdr;
mod hook;
mod opengl;
mod others;
mod present;
mod screen;

use std::ffi::c_void;
use std::ptr::null_mut;
use std::sync::atomic::{AtomicPtr, Ordering::Relaxed};
use std::sync::{Mutex, MutexGuard};

use phosphor_core::VERSION;
use phosphor_win::game::game;
use phosphor_win::{guard, log};
use windows::Win32::Foundation::{CloseHandle, HMODULE, TRUE};
use windows::Win32::System::LibraryLoader::{
    DisableThreadLibraryCalls, GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, GET_MODULE_HANDLE_EX_FLAG_PIN, GetModuleHandleExW,
    GetModuleHandleW, GetProcAddress,
};
use windows::Win32::System::Threading::{CreateThread, LPTHREAD_START_ROUTINE};
use windows::core::{BOOL, PCWSTR, s, w};

/// This DLL, which never unloads.
static MODULE: AtomicPtr<c_void> = AtomicPtr::new(null_mut());

fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

/// Text from Windows, without regard to upper and lower case.
fn same_name(a: &[u16], b: &str) -> bool {
    let lower = |c: u16| if (0x41..=0x5A).contains(&c) { c | 0x20 } else { c };
    a.iter().copied().map(lower).eq(b.encode_utf16().map(lower))
}

/// One installation of hooks.
#[derive(Clone, Copy, PartialEq)]
enum Api {
    D3D12,
    D3D11,
    OpenGl,
    D3D9,
}

/// The DLLs that say which API a game uses.
const API_DLLS: [(PCWSTR, &str, Api); 6] = [
    (w!("d3d12.dll"), "d3d12.dll", Api::D3D12),
    (w!("d3d11.dll"), "d3d11.dll", Api::D3D11),
    (w!("d3d10.dll"), "d3d10.dll", Api::D3D11),
    (w!("d3d10_1.dll"), "d3d10_1.dll", Api::D3D11),
    (w!("opengl32.dll"), "opengl32.dll", Api::OpenGl),
    (w!("d3d9.dll"), "d3d9.dll", Api::D3D9),
];

/// Installs the hooks for one API, once. On a thread of Phosphor's own, never under the loader lock.
fn start(api: Api) {
    struct Started {
        library: bool,
        done: Vec<Api>,
    }
    static STARTED: Mutex<Started> = Mutex::new(Started { library: false, done: Vec::new() });
    if others::stand_aside() {
        return;
    }
    let mut started = lock(&STARTED);
    if started.done.contains(&api) {
        return;
    }
    started.done.push(api);
    let game = game(); // reads the settings
    if !started.library {
        started.library = hook::initialize();
        if !started.library {
            return;
        }
    }
    let (name, ready) = match api {
        Api::D3D12 => ("Direct3D 12", dxgi::install_d3d12()),
        Api::D3D11 => ("Direct3D 11/10", dxgi::install_d3d11()),
        // Wine draws Direct3D 9 with OpenGL on a thread of its own, out of sight of the Direct3D 9 hooks. Tests leave
        // OpenGL alone there so that pass runs. Windows never does this.
        Api::OpenGl => ("OpenGL", std::env::var_os("PHOSPHOR_TEST_NO_GL").is_none() && opengl::install()),
        Api::D3D9 => ("Direct3D 9", d3d9::install()),
    };
    if ready && hook::enable() {
        log!("Phosphor {VERSION} loaded for {name}. Filter {}.", if game.enabled() { "on" } else { "off" });
    }
}

/// For the APIs the game has loaded.
fn start_loaded() {
    others::look();
    for (dll, _, api) in API_DLLS {
        // SAFETY: only asks whether a module is loaded.
        if unsafe { GetModuleHandleW(dll) }.is_ok() {
            start(api);
        }
    }
}

/// Runs `run` on a thread of its own. Not Rust's threads: this is called while Windows loads this DLL.
fn on_thread(run: LPTHREAD_START_ROUTINE, value: usize) {
    // SAFETY: `run` gets the number it expects. The handle isn't needed.
    unsafe {
        if let Ok(thread) = CreateThread(None, 0, run, Some(value as *const c_void), Default::default(), None) {
            let _ = CloseHandle(thread);
        }
    }
}

unsafe extern "system" fn start_thread(index: *mut c_void) -> u32 {
    guard("Start", (), || {
        if let Some((_, _, api)) = API_DLLS.get(index as usize) {
            start(*api);
        }
    });
    0
}

/// What the loader says about a DLL it loads.
#[repr(C)]
struct Loaded {
    flags: u32,
    path: *const Name,
    name: *const Name,
    base: *mut c_void,
    size: u32,
}
/// Windows' UNICODE_STRING.
#[repr(C)]
struct Name {
    bytes: u16,
    room: u16,
    text: *const u16,
}

unsafe extern "system" fn dll_loaded(reason: u32, data: *const Loaded, _: *mut c_void) {
    const LOADED: u32 = 1;
    guard("Start", (), || {
        // SAFETY: the loader's own structures, valid during this call.
        let name = unsafe {
            let Some(name) = data.as_ref().and_then(|d| d.name.as_ref()) else { return };
            if reason != LOADED || name.text.is_null() {
                return;
            }
            std::slice::from_raw_parts(name.text, name.bytes as usize / 2)
        };
        others::note(name);
        // The loader lock is held here: the work goes on a thread, which runs once the load has finished.
        if let Some(index) = API_DLLS.iter().position(|(_, dll, _)| same_name(name, dll)) {
            on_thread(Some(start_thread), index);
        }
    });
}

/// Waits for the graphics API without looking again and again: the loader tells when a DLL loads.
unsafe extern "system" fn attach(_: *mut c_void) -> u32 {
    type Told = unsafe extern "system" fn(u32, *const Loaded, *mut c_void);
    type Register = unsafe extern "system" fn(u32, Told, *mut c_void, *mut *mut c_void) -> i32;
    guard("Start", (), || {
        start_loaded();
        let mut cookie = null_mut();
        // SAFETY: the function has this type. `dll_loaded` stays valid, because the DLL never unloads.
        let registered = unsafe {
            let ntdll = GetModuleHandleW(w!("ntdll.dll")).ok();
            let register = ntdll.and_then(|dll| GetProcAddress(dll, s!("LdrRegisterDllNotification")));
            register.is_some_and(|f| {
                let register = std::mem::transmute::<unsafe extern "system" fn() -> isize, Register>(f);
                register(0, dll_loaded, null_mut(), &mut cookie) == 0
            })
        };
        if registered {
            start_loaded(); // anything that loaded in between
        }
    });
    0
}

/// # Safety
/// Called by Windows.
#[unsafe(no_mangle)]
pub unsafe extern "system" fn DllMain(module: HMODULE, reason: u32, _: *mut c_void) -> BOOL {
    const PROCESS_ATTACH: u32 = 1;
    if reason == PROCESS_ATTACH {
        MODULE.store(module.0, Relaxed);
        // SAFETY: asks to keep this DLL, which `DllMain` is in: hooks point into it, so it must never unload.
        unsafe {
            let _ = DisableThreadLibraryCalls(module);
            let mut pinned = HMODULE::default();
            let how = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN;
            let _ = GetModuleHandleExW(how, PCWSTR(DllMain as *const () as *const u16), &mut pinned);
        }
        on_thread(Some(attach), 0);
    }
    TRUE
}
