//! A short note at the bottom of the screen that clicks pass through.

use std::cell::Cell;

use windows::Win32::Foundation::{COLORREF, HWND, LPARAM, LRESULT, RECT, WPARAM};
use windows::Win32::Graphics::Gdi::*;
use windows::Win32::UI::HiDpi::GetDpiForWindow;
use windows::Win32::UI::WindowsAndMessaging::{
    DefWindowProcW, GetClientRect, HTTRANSPARENT, HWND_TOPMOST, SET_WINDOW_POS_FLAGS, SWP_NOACTIVATE, SWP_NOSIZE, SWP_SHOWWINDOW,
    SetWindowPos, WM_NCHITTEST, WM_PAINT,
};
use windows::core::{PCWSTR, w};

pub const PROTECTED: &str =
    "Phosphor: this picture is black in the copy (copy-protected video?), so it plays without the CRT filter.";
pub const FAILED: &str = "Phosphor: the CRT filter can't copy this app, so it shows as it is.";

thread_local! {
    static TEXT: Cell<&'static str> = const { Cell::new("") };
}

unsafe extern "system" fn found(_: *const LOGFONTW, _: *const TEXTMETRICW, _: u32, yes: LPARAM) -> i32 {
    // SAFETY: the `bool` in `installed`, which waits for this.
    unsafe { (yes.0 as *mut bool).write(true) };
    0
}
/// # Safety
/// `dc` can be drawn to.
unsafe fn installed(dc: HDC, face: PCWSTR) -> bool {
    let mut font = LOGFONTW { lfCharSet: DEFAULT_CHARSET, ..Default::default() };
    let mut yes = false;
    // SAFETY: the name ends with a zero, and `yes` outlives the call.
    unsafe {
        for (to, c) in font.lfFaceName.iter_mut().zip(face.as_wide()) {
            *to = *c;
        }
        EnumFontFamiliesExW(dc, &font, Some(found), LPARAM(&raw mut yes as isize), 0);
    }
    yes
}

/// Runs `draw` with the app's font, 14 pixels at 100%, and the text.
/// # Safety
/// As `installed`.
unsafe fn with_font(dc: HDC, dpi: i32, draw: impl FnOnce(&mut [u16])) {
    let mut text: Vec<u16> = TEXT.get().encode_utf16().collect();
    // SAFETY: the font is let go of when it is no longer in use.
    unsafe {
        let variable = w!("Segoe UI Variable Text");
        let face = if installed(dc, variable) { variable } else { w!("Segoe UI") };
        let weight = FW_NORMAL.0 as i32;
        let (out, clip) = (OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS);
        let font = CreateFontW(-14 * dpi / 96, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, out, clip, DEFAULT_QUALITY, 0, face);
        let old = SelectObject(dc, font.into());
        draw(&mut text);
        SelectObject(dc, old);
        let _ = DeleteObject(font.into());
    }
}

fn dpi(window: HWND) -> i32 {
    // SAFETY: gives a number, 0 for no window.
    unsafe { GetDpiForWindow(window) }.clamp(96, 960).cast_signed()
}

unsafe fn paint(window: HWND) {
    let mut ps = PAINTSTRUCT::default();
    let mut area = RECT::default();
    // SAFETY: draws between Begin and End, into a window of this thread.
    unsafe {
        let dc = BeginPaint(window, &mut ps);
        let _ = GetClientRect(window, &mut area);
        let back = CreateSolidBrush(COLORREF(0x24_20_20));
        FillRect(dc, &area, back);
        let _ = DeleteObject(back.into());
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, COLORREF(0xF0_EC_EC));
        with_font(dc, dpi(window), |text| {
            DrawTextW(dc, text, &mut area, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        });
        let _ = EndPaint(window, &ps);
    }
}

pub unsafe extern "system" fn procedure(window: HWND, message: u32, w: WPARAM, l: LPARAM) -> LRESULT {
    match message {
        WM_PAINT => {
            // SAFETY: Windows calls this on the window's thread.
            unsafe { paint(window) };
            LRESULT(0)
        }
        WM_NCHITTEST => LRESULT(HTTRANSPARENT as isize),
        // SAFETY: passes on what Windows gave.
        _ => unsafe { DefWindowProcW(window, message, w, l) },
    }
}

/// Shows `text` on a screen, in one line that is as wide as it needs.
pub fn show(window: HWND, text: &'static str, screen: &RECT) {
    TEXT.set(text);
    let place = |x, y, w, h, flags: SET_WINDOW_POS_FLAGS| {
        // SAFETY: moves a window of this thread.
        let _ = unsafe { SetWindowPos(window, Some(HWND_TOPMOST), x, y, w, h, SWP_NOACTIVATE | flags) };
    };
    place(screen.left, screen.top, 0, 0, SWP_NOSIZE); // onto that screen first, for its scale
    let dpi = dpi(window);
    let mut line = RECT::default();
    // SAFETY: measures with the window's own drawing surface, given back below.
    unsafe {
        let dc = GetDC(Some(window));
        with_font(dc, dpi, |text| {
            DrawTextW(dc, text, &mut line, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
        });
        ReleaseDC(Some(window), dc);
    }
    let width = (line.right - line.left + 40 * dpi / 96).min(screen.right - screen.left);
    let height = 40 * dpi / 96;
    let x = (screen.left + screen.right - width) / 2;
    place(x, screen.bottom - height - 48 * dpi / 96, width, height, SWP_SHOWWINDOW);
    // SAFETY: asks for a repaint.
    let _ = unsafe { InvalidateRect(Some(window), None, true) };
}
