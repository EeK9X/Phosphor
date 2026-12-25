//! The main thread: watches which window is in front, and starts and stops the filter over it.

use std::os::windows::io::{FromRawHandle, OwnedHandle};
use std::path::PathBuf;
use std::process::ExitCode;
use std::time::Duration;

use phosphor_core::VERSION;
use phosphor_core::control::{MSG_SCREEN_GAME, SCREEN_CLASS};
use phosphor_win::game::game;
use phosphor_win::places::anti_cheat;
use phosphor_win::{handle, log, wide};
use windows::Win32::Foundation::{
    COLORREF, ERROR_ALREADY_EXISTS, GetLastError, HINSTANCE, HWND, LPARAM, LRESULT, RECT, WAIT_OBJECT_0, WPARAM,
};
use windows::Win32::Graphics::Gdi::{GetMonitorInfoW, MONITOR_DEFAULTTOPRIMARY, MONITORINFO, MonitorFromWindow};
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::System::Threading::{CreateMutexW, OpenProcess, PROCESS_SYNCHRONIZE};
use windows::Win32::UI::Accessibility::{HWINEVENTHOOK, SetWinEventHook, UnhookWinEvent};
use windows::Win32::UI::WindowsAndMessaging::*;
use windows::core::{Owned, PCWSTR, Result, w};

use crate::capture::{Capture, End};
use crate::target::{self, Front, Target};
use crate::{notice, testing};

// From the copy's thread, with the copy's number in lParam.
/// wParam 1: the first filtered picture is up. 0: hide it.
pub const WM_SHOW: u32 = WM_APP + 1;
/// The picture stays black: say why it isn't filtered.
pub const WM_PROTECTED: u32 = WM_APP + 2;
/// Another window may be in front. wParam: the window that moved, 0 when it isn't about a move.
pub const WM_LOOK: u32 = WM_APP + 3;
/// The copy ended by itself; wParam: `End`.
pub const WM_ENDED: u32 = WM_APP + 4;

const TIMER_NOTICE: usize = 1;
const TIMER_LOOK: usize = 2;
/// Apps that switch to full screen move and resize a few times in a row: look when they are done.
const SETTLE: u32 = 150;
/// The installed version's screen copy.
const OTHER_CLASS: PCWSTR = w!("PhosphorScreenCopy");

/// The program's windows, destroyed at the end.
struct Window(HWND);
impl Drop for Window {
    fn drop(&mut self) {
        // SAFETY: made by this thread.
        let _ = unsafe { DestroyWindow(self.0) };
    }
}

type Procedure = unsafe extern "system" fn(HWND, u32, WPARAM, LPARAM) -> LRESULT;

/// A window of a class of its own. `over`: on top of everything, never active, without a taskbar button, and clicks pass
/// through it.
fn window(class: &str, title: PCWSTR, procedure: Procedure, over: Option<WINDOW_EX_STYLE>) -> Result<Window> {
    let class = wide(class);
    // SAFETY: the texts end with a zero and outlive the calls.
    unsafe {
        let instance: HINSTANCE = GetModuleHandleW(None)?.into();
        let name = PCWSTR(class.as_ptr());
        RegisterClassW(&WNDCLASSW {
            hInstance: instance,
            lpfnWndProc: Some(procedure),
            lpszClassName: name,
            ..Default::default()
        });
        let (ex, style, parent) = match over {
            Some(more) => {
                let over = WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
                (over | more, WS_POPUP, None)
            }
            None => (WINDOW_EX_STYLE(0), WINDOW_STYLE(0), Some(HWND_MESSAGE)),
        };
        CreateWindowExW(ex, name, title, style, 0, 0, 0, 0, parent, None, Some(instance), None).map(Window)
    }
}

/// The hidden window. Everything posted to it is handled in `Screen::message`; this is only for what is sent.
unsafe extern "system" fn main_procedure(window: HWND, message: u32, w: WPARAM, l: LPARAM) -> LRESULT {
    // SAFETY: the app closes this window to stop the filter. The rest is passed on.
    unsafe {
        match message {
            WM_CLOSE => PostQuitMessage(0),
            _ => return DefWindowProcW(window, message, w, l),
        }
    }
    LRESULT(0)
}

unsafe extern "system" fn overlay_procedure(window: HWND, message: u32, w: WPARAM, l: LPARAM) -> LRESULT {
    match message {
        WM_NCHITTEST => return LRESULT(HTTRANSPARENT as isize),
        WM_MOUSEACTIVATE => return LRESULT(MA_NOACTIVATE as isize),
        // SAFETY: Windows' way to end a program politely goes to the windows on the screen.
        WM_CLOSE => unsafe { PostQuitMessage(0) },
        // The hidden window doesn't hear of this one. SAFETY: posts to this thread.
        WM_DISPLAYCHANGE => unsafe {
            let _ = PostMessageW(None, WM_DISPLAYCHANGE, w, l);
        },
        // SAFETY: passes on what Windows gave.
        _ => return unsafe { DefWindowProcW(window, message, w, l) },
    }
    LRESULT(0)
}

/// Windows tells of another window in front, or of a move of the watched program's windows.
unsafe extern "system" fn on_event(_: HWINEVENTHOOK, event: u32, window: HWND, object: i32, _: i32, _: u32, _: u32) {
    if object == OBJID_WINDOW.0 && !window.is_invalid() {
        let moved = if event == EVENT_OBJECT_LOCATIONCHANGE { window.0 as usize } else { 0 };
        // SAFETY: posts to this thread, which is the one that set the hook.
        let _ = unsafe { PostMessageW(None, WM_LOOK, WPARAM(moved), LPARAM(0)) };
    }
}

struct Hook(HWINEVENTHOOK);
impl Hook {
    /// One kind of event from every program, or from one (`pid`).
    fn new(event: u32, pid: u32) -> Hook {
        let flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
        // SAFETY: `on_event` is there as long as the program.
        Hook(unsafe { SetWinEventHook(event, event, None, Some(on_event), pid, 0, flags) })
    }
}
impl Drop for Hook {
    fn drop(&mut self) {
        // SAFETY: set by this thread.
        let _ = unsafe { UnhookWinEvent(self.0) };
    }
}

struct Screen {
    main: Window,
    overlay: Window,
    notice: Window,
    /// The old game to filter in full screen, 0 for none. The app says which.
    game: u32,
    capture: Option<Capture>,
    last_id: isize,
    /// Copies in a row that didn't last.
    tries: u32,
    /// This Windows can't copy a screen.
    unsupported: bool,
    /// The installed version's screen copy runs.
    stands_aside: bool,
    /// The program last looked at for anti-cheat, and whether it has any.
    checked: Option<(PathBuf, bool)>,
    /// Moves of the watched program's windows, and its process. Moves of every window on the PC would come with each step
    /// of the mouse.
    moves: Option<(Hook, u32)>,
}

impl Screen {
    fn new(game: u32) -> Result<Screen> {
        Ok(Screen {
            main: window(SCREEN_CLASS, w!("Phosphor screen copy"), main_procedure, None)?,
            // Drawn only by DirectComposition.
            overlay: window(
                "PhosphorRustScreenOverlay",
                w!("Phosphor screen copy"),
                overlay_procedure,
                Some(WS_EX_NOREDIRECTIONBITMAP),
            )?,
            notice: window("PhosphorRustScreenNotice", w!("Phosphor"), notice::procedure, Some(WINDOW_EX_STYLE(0)))?,
            game,
            capture: None,
            last_id: 0,
            tries: 0,
            unsupported: false,
            stands_aside: false,
            checked: None,
            moves: None,
        })
    }

    /// Whether Windows keeps the overlay out of screen copies.
    fn prepare_windows(&self) -> bool {
        // SAFETY: windows of this thread.
        unsafe {
            // Not quite opaque: browsers (Chromium's occlusion check) never count a layered window below full opacity as
            // covering them, so they keep drawing every frame under it. The app's own picture shows through at 0.4 %.
            let _ = SetLayeredWindowAttributes(self.overlay.0, COLORREF(0), 254, LWA_ALPHA);
            let _ = SetLayeredWindowAttributes(self.notice.0, COLORREF(0), 235, LWA_ALPHA);
            let _ = SetWindowDisplayAffinity(self.notice.0, WDA_EXCLUDEFROMCAPTURE);
            SetWindowDisplayAffinity(self.overlay.0, WDA_EXCLUDEFROMCAPTURE).is_ok()
        }
    }

    fn look_in(&self, milliseconds: u32) {
        self.timer(TIMER_LOOK, milliseconds);
    }
    fn timer(&self, id: usize, milliseconds: u32) {
        // SAFETY: a timer of the hidden window.
        unsafe { SetTimer(Some(self.main.0), id, milliseconds, None) };
    }

    fn stop(&mut self) {
        // Off the screen first: letting go of the graphics card can take a moment.
        // SAFETY: a window of this thread.
        let _ = unsafe { ShowWindow(self.overlay.0, SW_HIDE) };
        self.capture = None;
    }

    fn start(&mut self, target: Target, front: &Front) {
        self.stop();
        let exe = front.path.file_name().unwrap_or_default().to_string_lossy();
        game().act_for(front.is_game.then_some((exe.as_ref(), self.game)));
        let r = target.screen;
        let (width, height) = (r.right - r.left, r.bottom - r.top);
        let flags = SWP_NOACTIVATE | SWP_HIDEWINDOW;
        // SAFETY: a window of this thread.
        let _ = unsafe { SetWindowPos(self.overlay.0, Some(HWND_TOPMOST), r.left, r.top, width, height, flags) };
        self.last_id += 1;
        self.capture = Capture::start(self.last_id, self.main.0, self.overlay.0, target, front.is_game).ok();
        if self.capture.is_none() {
            self.ended(End::NotStarted);
        }
    }

    /// Both would filter the same picture.
    fn other_version_runs(&mut self) -> bool {
        // SAFETY: looks for a window.
        let runs = unsafe { FindWindowExW(Some(HWND_MESSAGE), None, OTHER_CLASS, None) }.is_ok();
        if runs && !self.stands_aside {
            log!("Screen copy: the installed Phosphor's screen copy is running, so this one stays off.");
        }
        self.stands_aside = runs;
        runs
    }

    /// Programs with anti-cheat are left alone, whatever the lists say.
    fn has_anti_cheat(&mut self, front: &Front) -> bool {
        if self.checked.as_ref().is_none_or(|c| c.0 != front.path) {
            let found = anti_cheat(&front.path);
            if let Some(name) = found {
                log!("Screen copy: {name} found next to this program, so it is left alone.");
            }
            self.checked = Some((front.path.clone(), found.is_some()));
        }
        self.checked.as_ref().is_some_and(|c| c.1)
    }

    /// Looks at the window in front: starts, keeps or stops the filter.
    fn look(&mut self) {
        let front = target::front(self.game);
        let nothing_in_front = front.is_none();
        let front = front.unwrap_or_default();
        let watched = front.watched.then_some(front.pid);
        if watched != self.moves.as_ref().map(|m| m.1) {
            self.moves = watched.map(|pid| (Hook::new(EVENT_OBJECT_LOCATIONCHANGE, pid), pid));
        }
        match front.target {
            Some(t) if self.capture.as_ref().is_some_and(|c| c.target == t) => return,
            Some(t) if !self.unsupported && !self.other_version_runs() && !self.has_anti_cheat(&front) => self.start(t, &front),
            _ => {
                self.tries = 0;
                if self.capture.is_some() {
                    log!("Screen copy stopped: no listed app or old game fills a screen.");
                    self.stop();
                }
            }
        }
        // An old game that isn't in full screen yet: look again every second, as some change windows without a word. And
        // while nothing is in front, as Windows may not say when the same window is back.
        let game_in_window = self.game != 0 && front.pid == self.game && front.target.is_none();
        if self.capture.is_none() && (game_in_window || nothing_in_front) {
            self.look_in(1000);
        }
    }

    /// The copy ended by itself. It starts again after half a second, then less and less often.
    fn ended(&mut self, why: End) {
        if self.capture.as_ref().is_some_and(|c| c.started.elapsed() >= Duration::from_secs(10)) {
            self.tries = 0;
        }
        self.stop();
        self.tries += 1;
        self.unsupported |= why == End::Unsupported;
        if self.unsupported || self.tries == 3 {
            self.tell(notice::FAILED);
        }
        if !self.unsupported {
            self.look_in(30_000.min(500 << (self.tries - 1).min(6)));
        }
    }

    fn tell(&self, text: &'static str) {
        let mut info = MONITORINFO { cbSize: size_of::<MONITORINFO>() as u32, ..Default::default() };
        // SAFETY: the main screen when nothing is in front; `info` says its size.
        unsafe {
            let monitor = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
            let _ = GetMonitorInfoW(monitor, &mut info);
        }
        if info.rcMonitor != RECT::default() {
            notice::show(self.notice.0, text, &info.rcMonitor);
            self.timer(TIMER_NOTICE, 5000);
        }
    }

    fn message(&mut self, msg: &MSG) {
        let from_copy = self.capture.as_ref().is_some_and(|c| c.id == msg.lParam.0);
        match msg.message {
            WM_TIMER => {
                // SAFETY: a timer of the hidden window, and a window of this thread.
                unsafe {
                    let _ = KillTimer(Some(self.main.0), msg.wParam.0);
                    if msg.wParam.0 == TIMER_NOTICE {
                        let _ = ShowWindow(self.notice.0, SW_HIDE);
                        return;
                    }
                }
                self.look();
            }
            WM_LOOK => {
                // Only a move of the window in front counts, or of the filtered one: not each move of a part of it.
                let moved = HWND(msg.wParam.0 as _);
                let filtered = self.capture.as_ref().map(|c| c.target.window);
                if moved.is_invalid() || target::front_window() == Some(moved) || filtered == Some(moved) {
                    self.look_in(SETTLE);
                }
            }
            WM_SHOW if from_copy => {
                let shown = msg.wParam.0 != 0;
                log!("Screen copy: overlay {}.", if shown { "shown" } else { "hidden" });
                let flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | if shown { SWP_SHOWWINDOW } else { SWP_HIDEWINDOW };
                // SAFETY: a window of this thread.
                let _ = unsafe { SetWindowPos(self.overlay.0, Some(HWND_TOPMOST), 0, 0, 0, 0, flags) };
            }
            WM_PROTECTED if from_copy => self.tell(notice::PROTECTED),
            WM_ENDED if from_copy => self.ended(End::from_number(msg.wParam.0)),
            MSG_SCREEN_GAME => {
                self.game = u32::try_from(msg.wParam.0).unwrap_or(0);
                if self.game == 0 {
                    // The game ended or was switched off: its status block goes too.
                    self.stop();
                    game().act_for(None);
                }
                self.look();
            }
            WM_DISPLAYCHANGE => {
                self.stop();
                self.look_in(500);
            }
            // SAFETY: a message of this thread's queue.
            _ => unsafe {
                DispatchMessageW(msg);
            },
        }
    }

    /// Until the app ends or closes the hidden window.
    fn run(&mut self, parent: Option<&OwnedHandle>) {
        let handles = parent.map(|p| [handle(p)]);
        let handles = handles.as_ref().map_or(&[][..], |h| h);
        let mut msg = MSG::default();
        loop {
            // SAFETY: the handle is open as long as `parent`; `msg` outlives the calls.
            unsafe {
                let woke = MsgWaitForMultipleObjects(Some(handles), false, u32::MAX, QS_ALLINPUT);
                if !handles.is_empty() && woke == WAIT_OBJECT_0 {
                    return;
                }
                while PeekMessageW(&mut msg, None, 0, 0, PM_REMOVE).as_bool() {
                    if msg.message == WM_QUIT {
                        return;
                    }
                    self.message(&msg);
                }
            }
        }
    }
}

/// The number after an option.
fn number(option: &str) -> Option<u32> {
    std::env::args_os().skip_while(|a| a != option).nth(1)?.to_str()?.parse().ok()
}

pub fn run() -> ExitCode {
    // SAFETY: the handle is closed at the end; the error is this call's.
    let (single, exists) = unsafe {
        let single = CreateMutexW(None, true, w!("Local\\PhosphorRustScreenCopy"));
        (single.map(|h| Owned::new(h)), GetLastError() == ERROR_ALREADY_EXISTS)
    };
    if exists {
        return ExitCode::SUCCESS;
    }
    let parent = match number("--parent") {
        None => None,
        // SAFETY: a new handle, owned from here on.
        Some(pid) => match unsafe { OpenProcess(PROCESS_SYNCHRONIZE, false, pid) } {
            Ok(p) => Some(unsafe { OwnedHandle::from_raw_handle(p.0) }),
            Err(_) => return ExitCode::SUCCESS, // the app is gone already
        },
    };
    game();
    log!("Screen copy filter {VERSION} running.");
    let code = watch(parent.as_ref());
    log!("Screen copy filter stopped.");
    drop(single);
    code
}

fn watch(parent: Option<&OwnedHandle>) -> ExitCode {
    let Ok(mut screen) = Screen::new(number("--game").unwrap_or(0)) else { return ExitCode::FAILURE };
    // Without this the filter would filter its own picture over and over. The test card has no copy to worry about.
    if !screen.prepare_windows() && testing::card().is_none() {
        log!(
            "Screen copy: Windows can't leave the overlay out of screen copies (Windows 10 2004 or later needed); the filter \
             for browsers and apps stays off."
        );
        return ExitCode::FAILURE;
    }
    let _fronts = Hook::new(EVENT_SYSTEM_FOREGROUND, 0);
    screen.look();
    screen.run(parent);
    screen.stop();
    ExitCode::SUCCESS
}
