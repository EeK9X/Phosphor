//! phosphor_rust_screen.exe: the filter for browsers, Store apps (Photos, Media Player) and old games (DirectDraw, DirectX 8
//! and older), which Phosphor never loads anything into.
//!
//! The app starts it only while one of those may need it, and it ends with the app. While an app on the list
//! (screen_apps.txt) or the old game the app names is in front and fills its screen, it copies that screen, runs the
//! Direct3D 11 pass of the games over the copy, and shows the result in a window on top that clicks pass through and that
//! every screen copy leaves out. Anything else on the screen, or the app in a window, is left alone.
//!
//! `phosphor_rust_screen.exe --parent <pid> [--game <pid>]`; tests: `testing.rs`.
#![windows_subsystem = "windows"]

#[cfg(windows)]
mod capture;
#[cfg(windows)]
mod checks;
#[cfg(windows)]
mod copy;
#[cfg(windows)]
mod notice;
#[cfg(windows)]
mod screen;
#[cfg(windows)]
mod system;
#[cfg(windows)]
mod target;
#[cfg(windows)]
mod testing;

#[cfg(windows)]
use screen::{WM_ENDED, WM_LOOK, WM_PROTECTED, WM_SHOW};

#[cfg(windows)]
fn main() -> std::process::ExitCode {
    system::system_dlls_only();
    screen::run()
}

#[cfg(not(windows))]
fn main() {}
