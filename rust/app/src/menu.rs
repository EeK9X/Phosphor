//! Windows' own menus, for lists with a hint at the right and one level of submenus.

use appkit::geom::Rect;
use appkit::sys::Wide;
use appkit::window::Host;
use windows::Win32::Foundation::{HWND, LPARAM, POINT, WPARAM};
use windows::Win32::Graphics::Gdi::ClientToScreen;
use windows::Win32::UI::WindowsAndMessaging::*;

pub enum Line {
    Item { id: u32, text: String, hint: String, on: bool },
    /// Gray text that can't be chosen.
    Note(String),
    Sub { text: String, hint: String, on: bool, lines: Vec<Line> },
    Rule,
}

impl Line {
    pub fn item(id: u32, text: &str) -> Line {
        Line::hint(id, text, "", false)
    }
    pub fn check(id: u32, text: &str, on: bool) -> Line {
        Line::hint(id, text, "", on)
    }
    pub fn hint(id: u32, text: &str, hint: &str, on: bool) -> Line {
        Line::Item { id, text: text.into(), hint: hint.into(), on }
    }
}

fn label(text: &str, hint: &str) -> Wide {
    let text = text.replace('&', "&&").replace('\t', " ");
    Wide::new(if hint.is_empty() { text } else { format!("{text}\t{hint}") })
}

fn build(lines: &[Line]) -> windows::core::Result<HMENU> {
    // SAFETY: a new menu; Windows copies the texts, and a submenu belongs to its menu once it is in it.
    unsafe {
        let m = CreatePopupMenu()?;
        for l in lines {
            let checked = |on: bool| if on { MF_CHECKED } else { MF_STRING };
            _ = match l {
                Line::Item { id, text, hint, on } => AppendMenuW(m, checked(*on), *id as usize, label(text, hint).p()),
                Line::Note(text) => AppendMenuW(m, MF_GRAYED, 0, label(text, "").p()),
                Line::Rule => AppendMenuW(m, MF_SEPARATOR, 0, None),
                Line::Sub { text, hint, on, lines } => {
                    let sub = build(lines)?;
                    AppendMenuW(m, MF_POPUP | checked(*on), sub.0 as usize, label(text, hint).p())
                }
            };
        }
        Ok(m)
    }
}

/// Shows a menu under a control (`at`, in units on the screen) and returns the chosen id. `right`: a menu wider than
/// its control grows to the left.
pub fn show(host: &Host, scale: f32, at: Rect, right: bool, lines: &[Line]) -> Option<u32> {
    let owner: HWND = host.main_window()?;
    let m = build(lines).ok()?;
    let x = if right { at.right() } else { at.x };
    let mut p = POINT { x: (x * scale).round() as i32, y: ((at.bottom() + 2.0) * scale).round() as i32 };
    // SAFETY: our own window and menu. The empty message after it is what Microsoft asks for, so it always closes.
    let id = unsafe {
        _ = ClientToScreen(owner, &mut p);
        let side = if right { TPM_RIGHTALIGN } else { TPM_LEFTALIGN };
        let id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY | side, p.x, p.y, None, owner, None);
        _ = PostMessageW(Some(owner), WM_NULL, WPARAM(0), LPARAM(0));
        _ = DestroyMenu(m);
        id.0 as u32
    };
    (id != 0).then_some(id)
}
