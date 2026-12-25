//! "Get new presets": looks in Phosphor's own preset library on GitHub, only when asked. What comes back is checked
//! (size, SHA-256, file name, that it is a preset) before the person is asked what to add.

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, PoisonError};
use std::{fs, io};

use appkit::net::{self, NetError};
use appkit::{fsx, sys};
use phosphor_core::library::{EXTENSION, Entry, FOLDER, INDEX_FILE, Index, LibraryError, MAX_BYTES, STATE_FILE, State};
use phosphor_core::preset::{self, Preset};
use phosphor_core::suggest::{self, SuggestList};
use windows::Win32::System::SystemInformation::GetLocalTime;

use crate::engine::{LIBRARY, post};

const UNREADABLE: &str = "The preset library on GitHub isn't readable, so nothing was added. Try again later.";
const UNSAFE: &str = "A download didn't pass its safety check, so nothing was added. Try again later.";
const SUGGEST_MAX: usize = 64 * 1024;
/// For tests: `http://127.0.0.1:<port>` in place of GitHub; nothing else is accepted.
const TEST_SERVER: &str = "PHOSPHOR_TEST_LIBRARY_SERVER";

pub struct Item {
    file: String,
    bytes: Vec<u8>,
    pub preset: Preset,
}

/// What the library has that this copy hasn't.
#[derive(Default)]
pub struct Found {
    version: i64,
    pub new: Vec<Item>,
    pub updated: Vec<Item>,
    /// The person removed these.
    pub removed: Vec<Item>,
    /// How many need a newer Phosphor.
    pub too_new: usize,
    /// A newer list of which preset suits which console.
    pub suggestions: Option<Vec<u8>>,
}

pub type Answer = Result<Found, String>;

/// A check that runs. Dropping it stops it.
pub struct Check {
    stop: Arc<AtomicBool>,
    answer: Arc<Mutex<Option<Answer>>>,
}

impl Check {
    /// `folder`: the Presets folder.
    pub fn start(agent: String, folder: PathBuf) -> Check {
        let check = Check { stop: Arc::default(), answer: Arc::default() };
        let (stop, answer) = (check.stop.clone(), check.answer.clone());
        let run = move || {
            let found = look(&mut Source { agent, stop: &stop, limited: false }, &folder.join(FOLDER));
            *answer.lock().unwrap_or_else(PoisonError::into_inner) = Some(found);
            post(LIBRARY, 0);
        };
        if std::thread::Builder::new().spawn(run).is_err() {
            *check.answer.lock().unwrap_or_else(PoisonError::into_inner) = Some(Err("Windows couldn't start the check.".into()));
            post(LIBRARY, 0);
        }
        check
    }
    pub fn answer(&self) -> Option<Answer> {
        self.answer.lock().unwrap_or_else(PoisonError::into_inner).take()
    }
}

impl Drop for Check {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
    }
}

struct Source<'a> {
    agent: String,
    stop: &'a AtomicBool,
    /// GitHub's API answers only so many questions an hour; the plain files have no such limit but can be minutes old.
    limited: bool,
}

impl Source<'_> {
    fn get(&mut self, file: &str, max: usize) -> Result<Vec<u8>, String> {
        let test = std::env::var(TEST_SERVER).ok().filter(|s| s.starts_with("http://127.0.0.1:"));
        let urls = match test {
            Some(s) => [format!("{s}/api/{file}"), format!("{s}/raw/{file}")],
            None => [
                format!("https://api.github.com/repos/EeK9X/Phosphor/contents/{file}?ref=builds"),
                format!("https://raw.githubusercontent.com/EeK9X/Phosphor/builds/{file}"),
            ],
        };
        let get = |url| net::get(&self.agent, url, "Accept: application/vnd.github.raw+json\r\n", max, self.stop, &mut |_, _| ());
        let r = if self.limited {
            get(&urls[1])
        } else {
            match get(&urls[0]) {
                Err(NetError::Status(403 | 429)) => {
                    self.limited = true;
                    get(&urls[1])
                }
                r => r,
            }
        };
        r.map_err(|e| match e {
            NetError::Status(403 | 429) => "GitHub is limiting requests right now. Try again in an hour.".into(),
            NetError::Status(404) => "The preset library isn't published yet. Try again later.".into(),
            NetError::Status(n) => format!("GitHub answered with an error ({n}). Try again later."),
            NetError::TooLarge => UNSAFE.into(),
            _ => "Phosphor couldn't reach GitHub. Check your internet connection and try again.".into(),
        })
    }

    /// A file of the library, with the checksum its list gives.
    fn checked(&mut self, e: &Entry, max: usize) -> Result<Vec<u8>, String> {
        let bytes = self.get(&format!("presets/{}", e.file), max)?;
        if sys::sha256(&bytes).as_deref() != Some(e.sha256.as_str()) {
            return Err(UNSAFE.into());
        }
        Ok(bytes)
    }
}

fn read_state(folder: &Path) -> State {
    let bytes = fsx::read_limited(&folder.join(STATE_FILE), MAX_BYTES).unwrap_or_default();
    State::parse(&phosphor_core::text::from_bytes(&bytes))
}

fn look(source: &mut Source, folder: &Path) -> Answer {
    let index = Index::parse(&source.get(INDEX_FILE, MAX_BYTES)?).map_err(|e| match e {
        LibraryError::NewerFormat => "The preset library needs a newer Phosphor. Check for updates on the About tab.",
        _ => UNREADABLE,
    })?;
    let state = read_state(folder);
    if index.version < state.version {
        return Err("The preset library on GitHub is older than the one you already have, so nothing was changed.".into());
    }
    let mut have = BTreeMap::new();
    for e in &index.presets {
        let file = folder.join(&e.file);
        if file.is_file() {
            let bytes = fsx::read_limited(&file, preset::MAX_BYTES).ok();
            have.insert(e.file.clone(), bytes.and_then(|b| sys::sha256(&b)).unwrap_or_default());
        }
    }
    let plan = index.plan(&have, &state);
    let mut found = Found { version: index.version, ..Found::default() };
    let mut too_new = 0;
    let mut fetch = |list: &[Entry]| -> Result<Vec<Item>, String> {
        let mut out = Vec::new();
        for e in list {
            let bytes = source.checked(e, preset::MAX_BYTES)?;
            let p = preset::read(&bytes, e.file.trim_end_matches(EXTENSION)).map_err(|_| UNSAFE)?;
            if p.needs_newer() {
                too_new += 1;
            } else {
                out.push(Item { file: e.file.clone(), bytes, preset: p });
            }
        }
        Ok(out)
    };
    (found.new, found.updated, found.removed) = (fetch(&plan.add)?, fetch(&plan.update)?, fetch(&plan.removed)?);
    found.too_new = too_new;
    // A missing or broken list of suggestions doesn't stop the presets.
    if let Some(e) = index.data.iter().find(|e| e.file == suggest::FILE) {
        let own = fsx::read_limited(&folder.join(suggest::FILE), SUGGEST_MAX).unwrap_or_default();
        if sys::sha256(&own).as_deref() != Some(e.sha256.as_str())
            && let Ok(bytes) = source.checked(e, SUGGEST_MAX)
            && let Ok(fresh) = SuggestList::parse(&bytes)
            && SuggestList::parse(&own).map_or(true, |old| fresh.version > old.version)
        {
            found.suggestions = Some(bytes);
        }
    }
    Ok(found)
}

/// Remembers the check, keeps a newer suggestions list, and adds the presets the person chose. The files written.
pub fn keep(folder: &Path, found: &Found, chosen: &[&Item]) -> io::Result<Vec<PathBuf>> {
    fs::create_dir_all(folder)?;
    let mut state = read_state(folder);
    let mut files = Vec::new();
    let mut write = |name: &str, bytes: &[u8]| -> io::Result<()> {
        fsx::write_replace(&folder.join(name), bytes)?;
        files.push(folder.join(name));
        Ok(())
    };
    if let Some(s) = &found.suggestions {
        write(suggest::FILE, s)?;
    }
    for item in chosen {
        write(&item.file, &item.bytes)?;
        state.removed.retain(|r| *r != item.file);
    }
    if !chosen.is_empty() {
        state.version = state.version.max(found.version);
    }
    state.checked = today();
    write(STATE_FILE, state.text().as_bytes())?;
    Ok(files)
}

/// A downloaded preset was deleted: it isn't offered as new again.
pub fn note_removed(folder: &Path, file: &str) -> io::Result<()> {
    let mut state = read_state(folder);
    if !state.removed.iter().any(|r| r == file) {
        state.removed.push(file.to_string());
    }
    fsx::write_replace(&folder.join(STATE_FILE), state.text().as_bytes())
}

/// "December 6, 2026", or nothing before the first check.
pub fn last_check(folder: &Path) -> Option<String> {
    const MONTHS: [&str; 12] = [
        "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December",
    ];
    let date = read_state(folder).checked;
    let mut parts = date.split('-').map(|p| p.parse::<usize>().ok());
    let (year, month, day) = (parts.next()??, parts.next()??, parts.next()??);
    Some(format!("{} {day}, {year}", MONTHS.get(month.checked_sub(1)?)?))
}

fn today() -> String {
    // SAFETY: gives back a filled-in structure.
    let t = unsafe { GetLocalTime() };
    format!("{:04}-{:02}-{:02}", t.wYear, t.wMonth, t.wDay)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::{Read, Write};
    use std::net::TcpListener;

    /// Answers every request with a status and a body. Returns the address.
    fn serve(answer: impl Fn(&str) -> (u32, Vec<u8>) + Send + 'static) -> String {
        let port = TcpListener::bind("127.0.0.1:0").unwrap();
        let address = format!("http://{}", port.local_addr().unwrap());
        std::thread::spawn(move || {
            for mut c in port.incoming().flatten() {
                let mut request = [0; 4096];
                let n = c.read(&mut request).unwrap_or(0);
                let request = String::from_utf8_lossy(&request[..n]).into_owned();
                let (status, body) = answer(request.split(' ').nth(1).unwrap_or(""));
                _ = write!(c, "HTTP/1.1 {status} X\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", body.len());
                _ = c.write_all(&body);
            }
        });
        address
    }

    fn folder(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("phosphor-library-{name}-{}", std::process::id()));
        _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        d
    }
    fn preset(name: &str) -> Vec<u8> {
        let look = phosphor_core::settings::Settings::factory();
        Preset::new(&look, name, "", "").text().into_bytes()
    }

    #[test]
    fn adds_checked_presets_and_remembers_removed_ones() {
        let (a, b) = (preset("TV: One"), preset("TV: Two"));
        let sha = |x: &[u8]| sys::sha256(x).unwrap();
        let list = format!("[library]\nformat=1\nversion=3\n[presets]\none.phosphor={}\ntwo.phosphor={}\n", sha(&a), sha(&b));
        let wrong = std::sync::Arc::new(AtomicBool::new(false));
        let bad = wrong.clone();
        let server = serve(move |path| match path {
            "/raw/presets/library.txt" => (200, list.clone().into_bytes()),
            "/raw/presets/one.phosphor" if bad.load(Ordering::Relaxed) => (200, b"[preset]\nformat=1\n".to_vec()),
            "/raw/presets/one.phosphor" => (200, a.clone()),
            "/raw/presets/two.phosphor" => (200, b.clone()),
            // The limited API: everything comes from the plain files.
            p if p.starts_with("/api/") => (403, Vec::new()),
            _ => (404, Vec::new()),
        });
        // SAFETY: this program's tests read this one variable only here.
        unsafe { std::env::set_var(TEST_SERVER, &server) };
        let dir = folder("add");
        let stop = AtomicBool::new(false);
        let mut source = Source { agent: "Test/1".into(), stop: &stop, limited: false };
        let found = look(&mut source, &dir).unwrap();
        assert_eq!(found.new.iter().map(|i| i.preset.name.as_str()).collect::<Vec<_>>(), ["TV: One", "TV: Two"]);
        assert!(last_check(&dir).is_none());
        keep(&dir, &found, &found.new.iter().collect::<Vec<_>>()).unwrap();
        assert!(dir.join("one.phosphor").is_file() && last_check(&dir).is_some());
        assert!(look(&mut source, &dir).unwrap().new.is_empty());

        fs::remove_file(dir.join("two.phosphor")).unwrap();
        note_removed(&dir, "two.phosphor").unwrap();
        let found = look(&mut source, &dir).unwrap();
        assert!(found.new.is_empty() && found.removed.len() == 1);

        fs::remove_file(dir.join("one.phosphor")).unwrap();
        wrong.store(true, Ordering::Relaxed);
        assert_eq!(look(&mut source, &dir).err().as_deref(), Some(UNSAFE));
        fs::remove_dir_all(&dir).unwrap();
    }
}
