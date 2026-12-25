//! `phosphor.log` in the data folder: a line per thing worth knowing, never one per frame.

use std::fmt;
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::sync::Mutex;

use crate::places::{exe_name, folders};

/// Past this the log starts over; the last one stays as `phosphor.old.log`.
const MAX: u64 = 1 << 20;

pub fn write(line: fmt::Arguments) {
    static TURN: Mutex<()> = Mutex::new(());
    let _turn = TURN.lock().unwrap_or_else(|e| e.into_inner());
    let path = folders().log();
    // A log that can't be written is no reason to disturb a game.
    let _ = (|| {
        fs::create_dir_all(&folders().data)?;
        if fs::metadata(&path).is_ok_and(|m| m.len() > MAX) {
            fs::rename(&path, path.with_extension("old.log"))?;
        }
        let mut file = OpenOptions::new().append(true).create(true).open(&path)?;
        file.write_all(format!("[{}] {line}\r\n", exe_name()).as_bytes())
    })();
}

/// One line in the log, written like `format!`.
#[macro_export]
macro_rules! log {
    ($($t:tt)*) => { $crate::log::write(format_args!($($t)*)) };
}
