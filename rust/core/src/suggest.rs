//! Preset suggestions: which console an emulator or a retro collection runs, and the library's preset for it. The list
//! is data (`presets/suggest.txt`): one copy is built in, and the preset library can bring a newer one.
//!
//! Names are lower case; a '*' at the end matches any ending. A line that isn't allowed makes the whole file unreadable,
//! so a broken download is never half used. Unknown sections and keys are skipped.

use std::collections::BTreeSet;

use crate::library::{Head, NoText, file_name_ok, list_lines, list_text};
use crate::text::{lower, trim};

const FORMAT: i64 = 1;
const MAX_BYTES: usize = 64 * 1024;
const MAX_RULES: usize = 600;
const NAME_MAX: usize = 40;
pub const FILE: &str = "suggest.txt";
/// In `[programs]`: the console comes from the libretro core that is loaded.
const CORES: &str = "cores";
/// The list built into Phosphor.
pub const BUILT_IN: &[u8] = include_bytes!("../../../presets/suggest.txt");

#[derive(Clone, PartialEq, Eq, Debug)]
pub struct Console {
    pub id: String,
    pub name: String,
    /// A file of the preset library.
    pub preset: Option<String>,
}

#[derive(Clone, PartialEq, Eq, Debug)]
struct Rule {
    pattern: String,
    /// `None`: from the loaded core.
    console: Option<usize>,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum SuggestError {
    Empty,
    TooBig,
    NotList,
    NewerFormat,
    BadEntry,
}

#[derive(Clone, PartialEq, Eq, Default, Debug)]
pub struct SuggestList {
    pub version: i64,
    legacy_api: Option<usize>,
    consoles: Vec<Console>,
    programs: Vec<Rule>,
    cores: Vec<Rule>,
    folders: Vec<Rule>,
}

fn id_ok(id: &str) -> bool {
    !id.is_empty() && id.len() <= 32 && id.bytes().all(|c| matches!(c, b'a'..=b'z' | b'0'..=b'9' | b'_'))
}

fn pattern_ok(p: &str) -> bool {
    let name = p.strip_suffix('*').unwrap_or(p);
    !name.is_empty()
        && p.len() <= 80
        && name.bytes().all(|c| matches!(c, b'a'..=b'z' | b'0'..=b'9') || b" ._-+!&'()".contains(&c))
}

fn name_ok(n: &str) -> bool {
    !n.is_empty() && n.chars().count() <= NAME_MAX && !n.chars().any(|c| (c as u32) < 0x20 || c == '\x7F' || c == '|')
}

/// The rule for a name. An exact one wins over one with '*', whatever the order.
fn find<'a>(rules: &'a [Rule], name: &str) -> Option<&'a Rule> {
    rules
        .iter()
        .find(|r| r.pattern == name)
        .or_else(|| rules.iter().find(|r| r.pattern.strip_suffix('*').is_some_and(|p| name.starts_with(p))))
}

/// What a program is running.
#[derive(Clone, Copy, Default, Debug)]
pub struct Facts<'a> {
    /// Full path, any case, either slash.
    pub path: &'a str,
    /// The loaded libretro core, see `libretro_core`.
    pub core: Option<&'a str>,
    /// It uses DirectX 8 or DirectDraw.
    pub legacy_api: bool,
}

#[derive(Clone, Copy, PartialEq, Eq, Default, Debug)]
pub struct Match<'a> {
    pub console: Option<&'a Console>,
    /// An emulator for many systems: each console keeps its own look.
    pub per_console: bool,
}

impl SuggestList {
    pub fn parse(bytes: &[u8]) -> Result<SuggestList, SuggestError> {
        use SuggestError::*;
        let text = list_text(bytes, MAX_BYTES).map_err(|e| match e {
            NoText::Empty => Empty,
            NoText::TooBig => TooBig,
            NoText::Binary => NotList,
        })?;
        let mut head = Head::default();
        let mut x = SuggestList::default();
        let mut legacy = "";
        // Rules name consoles that may come later in the file, so they are looked up at the end.
        let mut rules: [Vec<(&str, &str)>; 3] = Default::default();
        let mut seen: [BTreeSet<&str>; 3] = Default::default();
        for (section, key, value) in list_lines(&text) {
            let which = match section {
                "[suggest]" => {
                    if key == "legacy_api" {
                        legacy = value;
                    }
                    head.take(key, value);
                    continue;
                }
                "[consoles]" => {
                    let (name, preset) = value.split_once('|').map_or((value, ""), |(n, p)| (trim(n), trim(p)));
                    if !id_ok(key)
                        || key == CORES
                        || !name_ok(name)
                        || !(preset.is_empty() || file_name_ok(preset))
                        || x.console(key).is_some()
                    {
                        return Err(BadEntry);
                    }
                    if x.consoles.len() >= MAX_RULES {
                        return Err(TooBig);
                    }
                    x.consoles.push(Console {
                        id: key.to_string(),
                        name: name.to_string(),
                        preset: (!preset.is_empty()).then(|| preset.to_string()),
                    });
                    continue;
                }
                "[programs]" => 0,
                "[cores]" => 1,
                "[folders]" => 2,
                _ => continue,
            };
            if !pattern_ok(key) || !seen[which].insert(key) || !id_ok(value) || (which != 0 && value == CORES) {
                return Err(BadEntry);
            }
            if rules[which].len() >= MAX_RULES {
                return Err(TooBig);
            }
            rules[which].push((key, value));
        }
        x.version = head.check(FORMAT).map_err(|newer| if newer { NewerFormat } else { NotList })?;
        let resolve = |rules: &[(&str, &str)]| {
            rules
                .iter()
                .map(|(pattern, id)| {
                    let console = if *id == CORES { None } else { Some(x.position(id).ok_or(BadEntry)?) };
                    Ok(Rule { pattern: (*pattern).to_string(), console })
                })
                .collect::<Result<Vec<_>, _>>()
        };
        let [programs, cores, folders] = [resolve(&rules[0])?, resolve(&rules[1])?, resolve(&rules[2])?];
        let legacy_api = if legacy.is_empty() { None } else { Some(x.position(legacy).ok_or(BadEntry)?) };
        Ok(SuggestList { legacy_api, programs, cores, folders, ..x })
    }

    /// The newer of the built-in list and a downloaded one.
    pub fn newest(downloaded: Option<SuggestList>) -> SuggestList {
        let built_in = SuggestList::parse(BUILT_IN).unwrap_or_default();
        downloaded.filter(|d| d.version > built_in.version).unwrap_or(built_in)
    }

    fn position(&self, id: &str) -> Option<usize> {
        self.consoles.iter().position(|c| c.id == id)
    }
    pub fn console(&self, id: &str) -> Option<&Console> {
        self.consoles.iter().find(|c| c.id == id)
    }
    pub fn consoles(&self) -> &[Console] {
        &self.consoles
    }

    pub fn find(&self, facts: &Facts) -> Match<'_> {
        let console = |rule: &Rule| rule.console.and_then(|i| self.consoles.get(i));
        let path = lower(facts.path).replace('/', "\\");
        let (folders, exe) = path.rsplit_once('\\').unwrap_or(("", &path));
        if let Some(rule) = find(&self.programs, exe) {
            return match rule.console {
                Some(_) => Match { console: console(rule), per_console: false },
                None => {
                    Match { console: facts.core.and_then(|c| find(&self.cores, &lower(c))).and_then(console), per_console: true }
                }
            };
        }
        // Steam keeps each game in steamapps\common\<its name>.
        let by_folder = folders.split('\\').filter(|f| !f.is_empty()).find_map(|f| find(&self.folders, f)).and_then(console);
        let by_api = || self.legacy_api.filter(|_| facts.legacy_api).and_then(|i| self.consoles.get(i));
        Match { console: by_folder.or_else(by_api), per_console: false }
    }
}

/// "genesis_plus_gx_libretro.dll" is the core "genesis_plus_gx".
pub fn libretro_core(module: &str) -> Option<String> {
    lower(module).strip_suffix("_libretro.dll").filter(|c| !c.is_empty()).map(str::to_string)
}

/// A console in an emulator for many has settings of its own, under "retroarch.exe@mega_drive".
pub fn section_name(program: &str, console: &str) -> String {
    format!("{}@{console}", lower(program))
}

/// Program and console of such a name. Only when what follows the last '@' is a console id, so a program with '@' in
/// its own name stays one program.
pub fn split_section(section: &str) -> Option<(&str, &str)> {
    section.rsplit_once('@').filter(|(program, console)| !program.is_empty() && id_ok(console))
}

/// The person's "Not now" list, "a.exe, b.exe@nes".
pub fn parse_off_list(text: &str) -> Vec<String> {
    let mut out: Vec<String> = Vec::new();
    for item in text.split(',').map(|i| lower(trim(i))).filter(|i| !i.is_empty()) {
        if !out.contains(&item) {
            out.push(item);
        }
    }
    out
}

pub fn off_list_text(list: &[String]) -> String {
    list.iter().filter(|s| !s.is_empty() && !s.contains(',')).map(String::as_str).collect::<Vec<_>>().join(", ")
}
