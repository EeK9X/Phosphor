//! Which window to filter: an old game or a listed app that is in front and covers its whole screen.

use std::os::windows::io::{FromRawHandle, OwnedHandle};
use std::path::PathBuf;

use phosphor_core::profiles::{VideoSwitches, list_has, read};
use phosphor_core::text::file_name;
use phosphor_win::places::folders;
use windows::Win32::Foundation::{HWND, LPARAM, RECT};
use windows::Win32::Graphics::Gdi::{GetMonitorInfoW, HMONITOR, MONITOR_DEFAULTTONULL, MONITORINFO, MonitorFromWindow};
use windows::Win32::System::Threading::{
    OpenProcess, PROCESS_NAME_WIN32, PROCESS_QUERY_LIMITED_INFORMATION, QueryFullProcessImageNameW,
};
use windows::Win32::UI::WindowsAndMessaging::{
    EnumChildWindows, GA_ROOT, GetAncestor, GetClassNameW, GetForegroundWindow, GetWindowRect, GetWindowThreadProcessId,
    IsIconic, IsWindowVisible,
};
use windows::core::{BOOL, PWSTR};

use crate::system;

/// A window to filter, and the screen it covers.
#[derive(Clone, Copy, PartialEq, Debug)]
pub struct Target {
    pub window: HWND,
    pub monitor: HMONITOR,
    pub screen: RECT,
}

/// The window in front, as the filter sees it.
#[derive(Default)]
pub struct Front {
    pub pid: u32,
    /// The old game or a listed app, in full screen or not.
    pub watched: bool,
    /// It covers its screen.
    pub target: Option<Target>,
    /// The old game, not an app.
    pub is_game: bool,
    /// The program's file; empty when it isn't watched or can't be found out.
    pub path: PathBuf,
}

pub fn front_window() -> Option<HWND> {
    // SAFETY: gives a window or null, for which there is no ancestor either.
    let window = unsafe { GetAncestor(GetForegroundWindow(), GA_ROOT) };
    (!window.is_invalid()).then_some(window)
}

pub fn process_of(window: HWND) -> u32 {
    let mut pid = 0;
    // SAFETY: `pid` outlives the call; a window that is gone leaves it 0.
    unsafe { GetWindowThreadProcessId(window, Some(&mut pid)) };
    pid
}

pub fn class_name(window: HWND) -> String {
    let mut buf = [0; 256];
    // SAFETY: Windows writes at most what the buffer holds.
    let n = unsafe { GetClassNameW(window, &mut buf) };
    String::from_utf16_lossy(&buf[..usize::try_from(n).unwrap_or(0).min(buf.len())])
}

fn process_path(pid: u32) -> String {
    let mut buf = vec![0u16; 32_768];
    let mut len = buf.len() as u32;
    // SAFETY: the process is closed when this returns; Windows writes at most `len` characters.
    let known = unsafe {
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid).and_then(|process| {
            let _process = OwnedHandle::from_raw_handle(process.0);
            QueryFullProcessImageNameW(process, PROCESS_NAME_WIN32, PWSTR(buf.as_mut_ptr()), &mut len)
        })
    };
    let len = if known.is_ok() { buf.len().min(len as usize) } else { 0 };
    String::from_utf16_lossy(&buf[..len])
}

unsafe extern "system" fn find_core_window(window: HWND, found: LPARAM) -> BOOL {
    let is_core = class_name(window) == "Windows.UI.Core.CoreWindow";
    if is_core {
        // SAFETY: `found` is the window handle in `program`, which waits for this.
        unsafe { (found.0 as *mut HWND).write(window) };
    }
    BOOL::from(!is_core)
}

/// The program behind a window. Store apps show in a frame window of ApplicationFrameHost.exe; the app itself owns the
/// CoreWindow inside it.
fn program(window: HWND, pid: u32) -> String {
    let path = process_path(pid);
    if !file_name(&path).eq_ignore_ascii_case("ApplicationFrameHost.exe") {
        return path;
    }
    let mut core = HWND::default();
    // SAFETY: `core` outlives the call.
    let _ = unsafe { EnumChildWindows(Some(window), Some(find_core_window), LPARAM(&raw mut core as isize)) };
    if core.is_invalid() { path } else { process_path(process_of(core)) }
}

fn covered_screen(window: HWND) -> Option<Target> {
    let mut info = MONITORINFO { cbSize: size_of::<MONITORINFO>() as u32, ..Default::default() };
    // SAFETY: asks about a window and its screen; `info` says its size.
    let (monitor, known) = unsafe {
        let monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONULL);
        (monitor, GetMonitorInfoW(monitor, &mut info).as_bool())
    };
    let bounds = system::frame_bounds(window).or_else(|| {
        let mut rect = RECT::default();
        // SAFETY: `rect` outlives the call.
        unsafe { GetWindowRect(window, &mut rect) }.is_ok().then_some(rect)
    })?;
    let screen = info.rcMonitor;
    let covers =
        bounds.left <= screen.left && bounds.top <= screen.top && bounds.right >= screen.right && bounds.bottom >= screen.bottom;
    (known && covers).then_some(Target { window, monitor, screen })
}

/// `None`: no window is in front (another is about to be, or the PC is locked). `game`: the old game to filter, 0 for none.
pub fn front(game: u32) -> Option<Front> {
    let window = front_window()?;
    // SAFETY: asks about a window.
    if !unsafe { IsWindowVisible(window) }.as_bool() || unsafe { IsIconic(window) }.as_bool() {
        return Some(Front::default());
    }
    let pid = process_of(window);
    let is_game = game != 0 && pid == game;
    let list =
        if VideoSwitches::read(&folders().read_settings()).screen { read(&folders().screen_apps()) } else { String::new() };
    if !is_game && list.is_empty() {
        return Some(Front { pid, ..Default::default() });
    }
    let path = program(window, pid);
    if !is_game && !list_has(&list, file_name(&path)) {
        return Some(Front { pid, ..Default::default() });
    }
    Some(Front { pid, watched: true, target: covered_screen(window), is_game, path: path.into() })
}
