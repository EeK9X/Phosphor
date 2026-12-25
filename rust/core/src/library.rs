//! The preset library: presets published in Phosphor's own repository, fetched when the person presses "Get new
//! presets". This is the reading and planning; the files hold only setting values, and file names are checked here.
//!
//! `presets/library.txt`:
//! ```text
//! [library]
//! format=1
//! version=3                goes up with every change; an older one is refused
//! [presets]
//! sony-pvm-sharp.phosphor=<sha256>
//! [data]
//! suggest.txt=<sha256>
//! ```

use std::collections::{BTreeMap, BTreeSet};

use crate::text::{count, trim};

pub const FORMAT: i64 = 1;
pub const MAX_BYTES: usize = 64 * 1024;
pub const MAX_PRESETS: usize = 100;
const NAME_MAX: usize = 48;
pub const EXTENSION: &str = ".phosphor";
pub const INDEX_FILE: &str = "presets/library.txt";
/// Under the Presets folder. Only this feature writes here.
pub const FOLDER: &str = "Downloaded";
pub const STATE_FILE: &str = "library.ini";

#[derive(Clone, PartialEq, Eq, Debug)]
pub struct Entry {
    pub file: String,
    /// Lower-case hex.
    pub sha256: String,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum LibraryError {
    Empty,
    TooBig,
    NotLibrary,
    /// Written for a newer Phosphor.
    NewerFormat,
    /// A name or checksum that isn't allowed, or a file listed twice.
    BadEntry,
}

#[derive(Clone, PartialEq, Eq, Default, Debug)]
pub struct Index {
    pub version: i64,
    pub presets: Vec<Entry>,
    pub data: Vec<Entry>,
}

/// Lines of a list file, trimmed, without comments, as section and `key = value`.
pub(crate) fn list_lines(text: &str) -> impl Iterator<Item = (&str, &str, &str)> {
    let mut section = "";
    text.strip_prefix('\u{FEFF}').unwrap_or(text).split('\n').filter_map(move |line| {
        let line = trim(line);
        if line.is_empty() || line.starts_with([';', '#']) {
            return None;
        }
        if line.starts_with('[') {
            section = line;
            return None;
        }
        let (key, value) = line.split_once('=')?;
        Some((section, trim(key), trim(value)))
    })
}

/// `format` and `version` of a list file.
#[derive(Default)]
pub(crate) struct Head {
    format: Option<i64>,
    version: Option<i64>,
}
impl Head {
    pub(crate) fn take(&mut self, key: &str, value: &str) {
        match key {
            "format" => self.format = count(value).or(self.format),
            "version" => self.version = count(value).or(self.version),
            _ => {}
        }
    }
    /// The version; `Err(true)` for a newer format, `Err(false)` when it isn't such a file.
    pub(crate) fn check(&self, format: i64) -> Result<i64, bool> {
        match (self.format, self.version) {
            (Some(f), Some(_)) if f > format => Err(true),
            (Some(1..), Some(v)) => Ok(v),
            _ => Err(false),
        }
    }
}

/// 1 to 48 of a-z, 0-9, '-' and '_', starting with a letter or digit, then ".phosphor". Lower case, so it is the same
/// file everywhere, and never a Windows device name.
pub fn file_name_ok(file: &str) -> bool {
    let Some(stem) = file.strip_suffix(EXTENSION) else {
        return false;
    };
    let device = matches!(stem, "con" | "prn" | "aux" | "nul")
        || matches!(stem.as_bytes(), [b'c', b'o', b'm', b'1'..=b'9'] | [b'l', b'p', b't', b'1'..=b'9']);
    !stem.is_empty()
        && stem.len() <= NAME_MAX
        && !device
        && !stem.starts_with(['-', '_'])
        && stem.bytes().all(|c| matches!(c, b'a'..=b'z' | b'0'..=b'9' | b'-' | b'_'))
}

/// Other files of the library this Phosphor knows.
pub fn data_name_ok(file: &str) -> bool {
    file == crate::suggest::FILE
}

fn sha_ok(s: &str) -> bool {
    s.len() == 64 && s.bytes().all(|c| matches!(c, b'0'..=b'9' | b'a'..=b'f'))
}

impl Index {
    pub fn parse(bytes: &[u8]) -> Result<Index, LibraryError> {
        let text = list_text(bytes, MAX_BYTES).map_err(|e| match e {
            NoText::Empty => LibraryError::Empty,
            NoText::TooBig => LibraryError::TooBig,
            NoText::Binary => LibraryError::NotLibrary,
        })?;
        let mut head = Head::default();
        let mut index = Index::default();
        let mut seen = BTreeSet::new();
        for (section, key, value) in list_lines(&text) {
            let list = match section {
                "[library]" => {
                    head.take(key, value);
                    continue;
                }
                "[presets]" if !file_name_ok(key) => return Err(LibraryError::BadEntry),
                "[presets]" => &mut index.presets,
                "[data]" if data_name_ok(key) => &mut index.data,
                _ => continue, // a later version's
            };
            if !sha_ok(value) || !seen.insert(key.to_string()) {
                return Err(LibraryError::BadEntry);
            }
            if list.len() >= MAX_PRESETS {
                return Err(LibraryError::TooBig);
            }
            list.push(Entry { file: key.to_string(), sha256: value.to_string() });
        }
        index.version =
            head.check(FORMAT).map_err(|newer| if newer { LibraryError::NewerFormat } else { LibraryError::NotLibrary })?;
        Ok(index)
    }

    /// What a check would change, given the files already downloaded with their checksums.
    pub fn plan(&self, have: &BTreeMap<String, String>, state: &State) -> Plan {
        let mut plan = Plan::default();
        for e in &self.presets {
            let list = match have.get(&e.file) {
                Some(sha) if *sha == e.sha256 => continue,
                Some(_) => &mut plan.update,
                None if state.removed.contains(&e.file) => &mut plan.removed,
                None => &mut plan.add,
            };
            list.push(e.clone());
        }
        plan
    }
}

pub(crate) enum NoText {
    Empty,
    TooBig,
    Binary,
}
pub(crate) fn list_text(bytes: &[u8], max: usize) -> Result<String, NoText> {
    if bytes.is_empty() {
        Err(NoText::Empty)
    } else if bytes.len() > max {
        Err(NoText::TooBig)
    } else if bytes.contains(&0) {
        Err(NoText::Binary)
    } else {
        Ok(crate::text::from_bytes(bytes))
    }
}

#[derive(Clone, PartialEq, Eq, Default, Debug)]
pub struct Plan {
    pub add: Vec<Entry>,
    pub update: Vec<Entry>,
    /// In the library, but the person removed them.
    pub removed: Vec<Entry>,
}

/// What this copy remembers, in `Presets\Downloaded\library.ini`.
#[derive(Clone, PartialEq, Eq, Default, Debug)]
pub struct State {
    /// 0: never checked.
    pub version: i64,
    /// Date of the last check, "2026-12-06".
    pub checked: String,
    pub removed: Vec<String>,
}

impl State {
    pub fn parse(text: &str) -> State {
        let mut s = State::default();
        if text.len() > MAX_BYTES {
            return s;
        }
        for (_, key, value) in list_lines(text) {
            match key {
                "version" => s.version = count(value).unwrap_or(s.version),
                "checked" if value.len() == 10 => s.checked = value.to_string(),
                "removed" if file_name_ok(value) && s.removed.len() < MAX_PRESETS && !s.removed.iter().any(|r| r == value) => {
                    s.removed.push(value.to_string());
                }
                _ => {}
            }
        }
        s
    }

    pub fn text(&self) -> String {
        let mut out = format!(
            "; Phosphor preset library: what was downloaded last. Written by Phosphor.\n[library]\nversion={}\n",
            self.version
        );
        if !self.checked.is_empty() {
            out += &format!("checked={}\n", self.checked);
        }
        for r in self.removed.iter().filter(|r| file_name_ok(r)) {
            out += &format!("removed={r}\n");
        }
        out
    }
}
