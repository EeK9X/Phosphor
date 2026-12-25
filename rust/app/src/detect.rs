//! Looks at running programs: which one is a game, what it draws with, and what else is in it.

use std::os::windows::ffi::OsStrExt;
use std::os::windows::io::{FromRawHandle, OwnedHandle};
use std::path::Path;
use std::sync::OnceLock;

use phosphor_core::program::Program;
use phosphor_core::text::lower;
use phosphor_core::{anticheat, game_filter};
use phosphor_win::{handle, wide};
use windows::Win32::Foundation::{ERROR_BAD_LENGTH, FILETIME, HMODULE, HWND, LPARAM, RECT, WAIT_OBJECT_0};
use windows::Win32::Graphics::Dwm::{DWMWA_CLOAKED, DwmGetWindowAttribute};
use windows::Win32::Graphics::Gdi::{GetMonitorInfoW, MONITOR_DEFAULTTONEAREST, MONITORINFO, MonitorFromWindow};
use windows::Win32::Storage::FileSystem::{GetFileVersionInfoSizeW, GetFileVersionInfoW, VerQueryValueW};
use windows::Win32::System::Diagnostics::ToolHelp::{
    CreateToolhelp32Snapshot, MODULEENTRY32W, Module32FirstW, Module32NextW, PROCESSENTRY32W, Process32FirstW, Process32NextW,
    TH32CS_SNAPMODULE, TH32CS_SNAPMODULE32, TH32CS_SNAPPROCESS,
};
use windows::Win32::System::ProcessStatus::{K32EnumProcessModulesEx, K32GetModuleFileNameExW, LIST_MODULES_ALL};
use windows::Win32::System::SystemInformation::GetWindowsDirectoryW;
use windows::Win32::System::Threading::{
    GetProcessTimes, IsWow64Process, OpenProcess, PROCESS_ACCESS_RIGHTS, PROCESS_NAME_WIN32, PROCESS_QUERY_INFORMATION,
    PROCESS_QUERY_LIMITED_INFORMATION, PROCESS_SYNCHRONIZE, PROCESS_VM_READ, QueryFullProcessImageNameW, WaitForSingleObject,
};
use windows::Win32::UI::WindowsAndMessaging::{
    EnumWindows, GW_OWNER, GWL_EXSTYLE, GetWindow, GetWindowLongW, GetWindowRect, GetWindowTextW, GetWindowThreadProcessId,
    IsIconic, IsWindowVisible, WS_EX_TOOLWINDOW,
};
use windows::core::{BOOL, PCWSTR, PWSTR};

/// Text from a buffer Windows filled, up to the first zero.
fn text(buf: &[u16]) -> String {
    String::from_utf16_lossy(buf.split(|&c| c == 0).next().unwrap_or_default())
}

/// `C:\Windows`
pub fn windows_folder() -> &'static str {
    static FOLDER: OnceLock<String> = OnceLock::new();
    FOLDER.get_or_init(|| {
        let mut buf = [0u16; 260];
        // SAFETY: the buffer's length goes with it.
        unsafe { GetWindowsDirectoryW(Some(&mut buf)) };
        text(&buf)
    })
}

fn open(pid: u32, access: PROCESS_ACCESS_RIGHTS) -> Option<OwnedHandle> {
    // SAFETY: a new handle, owned from here on.
    unsafe { OpenProcess(access, false, pid).ok().map(|h| OwnedHandle::from_raw_handle(h.0)) }
}

/// Waits for the process to end, or `None` when it already has or can't be opened.
pub fn open_to_wait(pid: u32) -> Option<OwnedHandle> {
    let process = open(pid, PROCESS_SYNCHRONIZE)?;
    (!ended(&process)).then_some(process)
}

pub fn ended(process: &OwnedHandle) -> bool {
    // SAFETY: an open handle; doesn't wait.
    unsafe { WaitForSingleObject(handle(process), 0) == WAIT_OBJECT_0 }
}

fn start_time(process: &OwnedHandle) -> Option<u64> {
    let mut t = [FILETIME::default(); 4];
    let [created, exited, kernel, user] = &mut t;
    // SAFETY: four places of our own.
    unsafe { GetProcessTimes(handle(process), created, exited, kernel, user).ok()? };
    Some(u64::from(t[0].dwHighDateTime) << 32 | u64::from(t[0].dwLowDateTime))
}

/// When the process with this number started. Tells it from a later one with the same number.
pub fn started(pid: u32) -> Option<u64> {
    start_time(&open(pid, PROCESS_QUERY_LIMITED_INFORMATION)?)
}

pub fn window_title(window: HWND) -> String {
    let mut buf = [0u16; 256];
    // SAFETY: the buffer's length goes with it; any window number is allowed.
    unsafe { GetWindowTextW(window, &mut buf) };
    text(&buf)
}

pub fn process_of(window: HWND) -> u32 {
    let mut pid = 0;
    // SAFETY: a place of our own.
    unsafe { GetWindowThreadProcessId(window, Some(&mut pid)) };
    pid
}

/// A main window as Alt+Tab shows it, large enough to be a game.
pub fn is_app_window(window: HWND) -> bool {
    // SAFETY: questions about a window; one that is gone answers with an error or nothing.
    unsafe {
        if !IsWindowVisible(window).as_bool()
            || GetWindow(window, GW_OWNER).is_ok()
            || GetWindowLongW(window, GWL_EXSTYLE).cast_unsigned() & WS_EX_TOOLWINDOW.0 != 0
        {
            return false;
        }
        let mut cloaked = 0u32;
        let known = DwmGetWindowAttribute(window, DWMWA_CLOAKED, (&raw mut cloaked).cast(), 4).is_ok();
        let mut r = RECT::default();
        !(known && cloaked != 0)
            && GetWindowRect(window, &mut r).is_ok()
            && (IsIconic(window).as_bool() || (r.right - r.left >= 320 && r.bottom - r.top >= 200))
    }
}

/// Calls `f` for every top window until it says to stop.
fn each_window(f: &mut dyn FnMut(HWND) -> bool) {
    unsafe extern "system" fn call(window: HWND, lp: LPARAM) -> BOOL {
        // SAFETY: `lp` is the reference below, alive while `EnumWindows` runs.
        let f = unsafe { &mut *(lp.0 as *mut &mut dyn FnMut(HWND) -> bool) };
        f(window).into()
    }
    let mut f = f;
    // SAFETY: `call` gets back the pointer it expects. It fails when `f` stopped it, which is fine.
    let _ = unsafe { EnumWindows(Some(call), LPARAM(&raw mut f as isize)) };
}

pub fn main_window(pid: u32) -> Option<HWND> {
    let mut found = None;
    each_window(&mut |w| {
        if process_of(w) == pid && is_app_window(w) {
            found = Some(w);
        }
        found.is_none()
    });
    found
}

/// Every program with a window, once each.
pub fn with_windows() -> Vec<Program> {
    let (mut out, mut seen) = (Vec::new(), vec![0, std::process::id()]);
    each_window(&mut |w| {
        let pid = process_of(w);
        if !seen.contains(&pid) && is_app_window(w) {
            seen.push(pid);
            out.extend(inspect(pid, Some(w)));
        }
        true
    });
    out
}

fn covers_screen(window: HWND) -> bool {
    let mut info = MONITORINFO { cbSize: size_of::<MONITORINFO>() as u32, ..Default::default() };
    let mut r = RECT::default();
    // SAFETY: structures of our own.
    let known = unsafe {
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &mut info).as_bool()
            && GetWindowRect(window, &mut r).is_ok()
            && !IsIconic(window).as_bool()
    };
    let m = info.rcMonitor;
    known && r.left <= m.left && r.top <= m.top && r.right >= m.right && r.bottom >= m.bottom
}

/// Name and path of everything the process has loaded. `None` when Windows doesn't let us look.
fn modules(pid: u32) -> Option<Vec<(String, String)>> {
    // A list that grows while Windows writes it down fails with "bad length" and is worth another try.
    let snapshot = (0..3).find_map(|_| {
        // SAFETY: a new handle, owned from here on.
        match unsafe { CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid) } {
            // SAFETY: OpenProcess just gave this handle, and nothing else closes it.
            Ok(h) => Some(Some(unsafe { OwnedHandle::from_raw_handle(h.0) })),
            Err(e) if e.code() == ERROR_BAD_LENGTH.to_hresult() => None,
            Err(_) => Some(None),
        }
    });
    let Some(Some(snapshot)) = snapshot else {
        return modules_by_handle(pid);
    };
    let mut out = Vec::new();
    let mut e = MODULEENTRY32W { dwSize: size_of::<MODULEENTRY32W>() as u32, ..Default::default() };
    // SAFETY: an entry of our own with its size filled in.
    let mut more = unsafe { Module32FirstW(handle(&snapshot), &mut e) };
    while more.is_ok() {
        out.push((text(&e.szModule), text(&e.szExePath)));
        // SAFETY: as above.
        more = unsafe { Module32NextW(handle(&snapshot), &mut e) };
    }
    Some(out)
}

/// The same in another way: Wine can't list a 32-bit program's modules from a 64-bit one with the first.
fn modules_by_handle(pid: u32) -> Option<Vec<(String, String)>> {
    let process = open(pid, PROCESS_QUERY_INFORMATION | PROCESS_VM_READ)?;
    let mut list = vec![HMODULE::default(); 1024];
    let mut bytes = 0;
    let size = size_of_val(list.as_slice()) as u32;
    // SAFETY: the list's size goes with it.
    let ok = unsafe { K32EnumProcessModulesEx(handle(&process), list.as_mut_ptr(), size, &mut bytes, LIST_MODULES_ALL.0) };
    ok.as_bool().then(|| {
        list.truncate(bytes as usize / size_of::<HMODULE>());
        let path = |m| module_file(&process, Some(m)).unwrap_or_default();
        list.into_iter().map(path).map(|p| (phosphor_core::text::file_name(&p).to_string(), p)).collect()
    })
}

/// Path of one module, as the process itself sees it; `None` is its exe.
fn module_file(process: &OwnedHandle, module: Option<HMODULE>) -> Option<String> {
    let mut buf = vec![0u16; 32768];
    // SAFETY: the buffer's length goes with it.
    let n = unsafe { K32GetModuleFileNameExW(Some(handle(process)), module, &mut buf) } as usize;
    (n > 0 && n < buf.len()).then(|| String::from_utf16_lossy(&buf[..n]))
}

fn image_name(process: &OwnedHandle) -> Option<String> {
    let mut buf = vec![0u16; 32768];
    let mut n = buf.len() as u32;
    // SAFETY: the buffer's length goes with it.
    unsafe { QueryFullProcessImageNameW(handle(process), PROCESS_NAME_WIN32, PWSTR(buf.as_mut_ptr()), &mut n).ok()? };
    Some(String::from_utf16_lossy(buf.get(..n as usize)?))
}

/// Names in the game's folder and up to three above it, where anti-cheat programs keep their files.
fn nearby(exe: &str) -> Vec<String> {
    let mut out = Vec::new();
    // Not a whole drive.
    for dir in Path::new(exe).ancestors().skip(1).take(4).take_while(|d| d.as_os_str().encode_wide().count() > 3) {
        let entries = std::fs::read_dir(dir).into_iter().flatten().flatten();
        out.extend(entries.take(4000).map(|e| e.file_name().to_string_lossy().into_owned()));
    }
    out
}

/// Everything about one process, or `None` when it has ended or belongs to someone else.
pub fn inspect(pid: u32, window: Option<HWND>) -> Option<Program> {
    let mut p = Program { pid, ..Default::default() };
    if let Some(window) = window {
        p.window = window.0 as usize;
        p.title = window_title(window);
        p.fullscreen = covers_screen(window);
    }
    let process = open(pid, PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_SYNCHRONIZE)?;
    if ended(&process) {
        return None;
    }
    // The Vulkan loader compares the path the game itself gets, in the case it was started with. The first way reads
    // that one, but not from a protected game.
    let own = open(pid, PROCESS_QUERY_INFORMATION | PROCESS_VM_READ).and_then(|h| module_file(&h, None));
    p.path = own.or_else(|| image_name(&process)).filter(|p| !p.is_empty())?;
    p.created = start_time(&process).unwrap_or(0);
    let mut wow = BOOL::default();
    // SAFETY: a place of our own.
    p.is_32bit = unsafe { IsWow64Process(handle(&process), &mut wow) }.is_ok() && wow.as_bool();

    let modules = modules(pid);
    p.readable = modules.is_some();
    let modules = modules.unwrap_or_default();
    for (name, path) in &modules {
        p.note_module(name, path, windows_folder());
    }
    let names: Vec<&str> = modules.iter().map(|m| m.0.as_str()).collect();
    p.anti_cheat = anticheat::find(&p.path, &names, &nearby(&p.path));
    p.evidence = game_filter::evidence(&p.path, &names);
    Some(p)
}

/// OLEDTextFix redraws the screen over windowed games. Looked for every 10 seconds at most.
pub fn text_fix_running() -> bool {
    use std::sync::Mutex;
    static LAST: Mutex<Option<(u64, bool)>> = Mutex::new(None);
    let now = appkit::sys::ticks();
    let mut last = LAST.lock().unwrap_or_else(|e| e.into_inner());
    if let Some((_, running)) = last.filter(|(at, _)| now - at < 10_000) {
        return running;
    }
    let running = is_running("oledtextfix.exe");
    *last = Some((now, running));
    running
}

/// `exe`: a file name in lower case.
fn is_running(exe: &str) -> bool {
    // SAFETY: a new handle, owned from here on.
    let Ok(h) = (unsafe { CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0) }) else {
        return false;
    };
    // SAFETY: the snapshot was just made, and nothing else closes it.
    let snapshot = unsafe { OwnedHandle::from_raw_handle(h.0) };
    let mut e = PROCESSENTRY32W { dwSize: size_of::<PROCESSENTRY32W>() as u32, ..Default::default() };
    // SAFETY: an entry of our own with its size filled in.
    let mut more = unsafe { Process32FirstW(handle(&snapshot), &mut e) };
    while more.is_ok() {
        if lower(&text(&e.szExeFile)) == exe {
            return true;
        }
        // SAFETY: as above.
        more = unsafe { Process32NextW(handle(&snapshot), &mut e) };
    }
    false
}

/// What the exe says about itself, for programs without a better name.
pub fn description(exe: &str) -> Option<String> {
    let path = wide(exe);
    // SAFETY: the buffer is as large as Windows asked for, and what `VerQueryValueW` points to lies in it.
    let data = unsafe {
        let size = GetFileVersionInfoSizeW(PCWSTR(path.as_ptr()), None);
        let mut data = vec![0u8; size as usize];
        (size > 0 && GetFileVersionInfoW(PCWSTR(path.as_ptr()), None, size, data.as_mut_ptr().cast()).is_ok()).then_some(data)?
    };
    let find = |what: &str| -> Option<&[u16]> {
        let what = wide(what);
        let (mut at, mut len) = (std::ptr::null_mut(), 0u32);
        // SAFETY: as above. The length is in characters for texts and in bytes for the language list, whose bytes are
        // more than enough: only the first two numbers are used.
        unsafe {
            let found = VerQueryValueW(data.as_ptr().cast(), PCWSTR(what.as_ptr()), &mut at, &mut len).as_bool();
            let end = data.as_ptr().add(data.len()) as usize;
            let room = end.saturating_sub(at as usize) / 2;
            (found && !at.is_null() && at.cast::<u16>().is_aligned())
                .then(|| std::slice::from_raw_parts(at.cast::<u16>(), (len as usize).min(room)))
        }
    };
    let &[language, codepage, ..] = find("\\VarFileInfo\\Translation")? else {
        return None;
    };
    ["FileDescription", "ProductName"].into_iter().find_map(|key| {
        let value = text(find(&format!("\\StringFileInfo\\{language:04x}{codepage:04x}\\{key}"))?);
        (2..=60).contains(&value.chars().count()).then_some(value)
    })
}
