//! What Phosphor's app, its parts inside games and its screen copy share on Windows: where the files are, the log, shared
//! memory, and `game`, the filter's state in a running game.
#![cfg(windows)]

pub mod game;
pub mod inject;
pub mod log;
pub mod places;
pub mod shared;

pub use inject::handle;

/// Runs code a game or Windows calls: a panic stays here, is logged, and the caller gets `otherwise`.
pub fn guard<T>(what: &str, otherwise: T, run: impl FnOnce() -> T) -> T {
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(run)).unwrap_or_else(|_| {
        log::write(format_args!("{what}: Phosphor had an error here and left the picture alone."));
        otherwise
    })
}

/// Text for a Windows call.
pub fn wide(text: impl AsRef<std::ffi::OsStr>) -> Vec<u16> {
    use std::os::windows::ffi::OsStrExt;
    text.as_ref().encode_wide().chain([0]).collect()
}
