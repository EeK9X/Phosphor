//! The lists of games, video players and screen-copy apps Phosphor is on for, and the file that tells the Vulkan loader
//! about them.

use crate::text::from_bytes;

/// Which of the lists. Each is a file of its own.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum List {
    Games,
    Players,
    ScreenApps,
}

impl List {
    pub const fn file(self) -> &'static str {
        match self {
            List::Games => "games.txt",
            List::Players => "players.txt",
            List::ScreenApps => "screen_apps.txt",
        }
    }
    fn header(self) -> &'static str {
        match self {
            List::Games => "# Games Phosphor is on for: FILETIME <tab> exe path as the game reports it <tab> name.",
            List::Players => "# Video players Phosphor is on for: FILETIME <tab> exe path <tab> name.",
            List::ScreenApps => "# Apps the screen-copy filter is on for: FILETIME <tab> exe path or name <tab> name.",
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Entry {
    /// Exactly as the game's process reports it: the Vulkan loader compares it with case.
    pub path: String,
    /// Windows' FILETIME.
    pub added: u64,
    /// What the app shows: the game's window title or its file description.
    pub name: String,
}

#[derive(Clone, Debug)]
pub struct GameList {
    pub list: List,
    entries: Vec<Entry>,
}

fn same(a: &str, b: &str) -> bool {
    a.eq_ignore_ascii_case(b)
}

impl GameList {
    pub fn new(list: List) -> GameList {
        GameList { list, entries: Vec::new() }
    }

    pub fn parse(list: List, bytes: &[u8]) -> GameList {
        let mut out = GameList::new(list);
        for line in from_bytes(bytes).lines() {
            let mut parts = line.splitn(3, '\t');
            let (Some(added), Some(path)) = (parts.next(), parts.next()) else {
                continue;
            };
            if !path.is_empty() && !out.has_exact(path) {
                let name = parts.next().unwrap_or_default().to_string();
                out.entries.push(Entry { path: path.to_string(), added: added.trim().parse().unwrap_or(0), name });
            }
        }
        out
    }

    pub fn text(&self) -> String {
        let mut out = format!("{} Edit in the Phosphor app.\r\n", self.list.header());
        for e in &self.entries {
            out += &format!("{}\t{}\t{}\r\n", e.added, e.path, e.name);
        }
        out
    }

    /// One entry per game, in the order added: paths that differ only in case are one game.
    pub fn distinct(&self) -> Vec<&Entry> {
        let mut out: Vec<&Entry> = Vec::new();
        for e in &self.entries {
            if !out.iter().any(|o| same(&o.path, &e.path)) {
                out.push(e);
            }
        }
        out
    }

    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }
    pub fn paths(&self) -> impl Iterator<Item = &str> {
        self.entries.iter().map(|e| e.path.as_str())
    }
    fn variants(&self, path: &str) -> impl Iterator<Item = &Entry> {
        self.entries.iter().filter(move |e| same(&e.path, path))
    }
    pub fn has(&self, path: &str) -> bool {
        self.variants(path).next().is_some()
    }
    pub fn has_exact(&self, path: &str) -> bool {
        self.paths().any(|p| p == path)
    }
    /// When it was last added; 0 when it isn't there.
    pub fn added(&self, path: &str) -> u64 {
        self.variants(path).map(|e| e.added).max().unwrap_or(0)
    }
    pub fn name(&self, path: &str) -> Option<&str> {
        self.variants(path).map(|e| e.name.as_str()).find(|n| !n.is_empty())
    }

    /// False when exactly this path was there already. An empty name takes the one known for the game.
    pub fn add(&mut self, path: &str, name: &str, now: u64) -> bool {
        if self.has_exact(path) {
            return false;
        }
        let name = if name.is_empty() { self.name(path).unwrap_or_default() } else { name };
        self.entries.push(Entry { path: path.to_string(), added: now, name: one_line(name) });
        true
    }
    pub fn set_name(&mut self, path: &str, name: &str) {
        for e in self.entries.iter_mut().filter(|e| same(&e.path, path)) {
            e.name = one_line(name);
        }
    }
    /// Every case variant goes.
    pub fn remove(&mut self, path: &str) {
        self.entries.retain(|e| !same(&e.path, path));
    }
}

/// A window title can hold anything; in the list it is one field of one line.
fn one_line(name: &str) -> String {
    name.replace(|c: char| c.is_control(), " ")
}

/// The layer's name in its manifest and in the loader's settings.
pub const LAYER: &str = "VK_LAYER_PHOSPHOR_rust_crt";
/// The Vulkan loader looks for a file of this name.
pub const LOADER_FILE: &str = "vk_loader_settings.json";
/// Under HKEY_CURRENT_USER: one value per settings file, named by its path.
pub const LOADER_KEY: &str = r"SOFTWARE\Khronos\Vulkan\LoaderSettings";

fn json(text: &str) -> String {
    let mut out = String::from("\"");
    for c in text.chars() {
        match c {
            '\\' => out += "\\\\",
            '"' => out += "\\\"",
            c if c < ' ' => out += &format!("\\u{:04x}", c as u32),
            c => out.push(c),
        }
    }
    out + "\""
}

/// The Vulkan loader's settings: Phosphor's layer on for these programs, however they are started, and every other layer
/// as Windows has it.
pub fn loader_settings<'a>(programs: impl IntoIterator<Item = &'a str>, manifest: &str) -> String {
    let keys: Vec<String> = programs.into_iter().map(|p| format!("        {}", json(p))).collect();
    format!(
        r#"{{
  "file_format_version": "1.0.0",
  "settings_array": [
    {{
      "app_keys": [
{}
      ],
      "layers": [
        {{
          "control": "on",
          "name": "{LAYER}",
          "path": {},
          "treat_as_implicit_manifest": false
        }},
        {{ "control": "unordered_layer_location" }}
      ]
    }}
  ]
}}
"#,
        keys.join(",\n"),
        json(manifest)
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn list_survives_a_round_trip_and_odd_lines() {
        let mut l = GameList::new(List::Games);
        assert!(l.add(r"C:\Games\A.exe", "A\tgame\n", 5));
        assert!(!l.add(r"C:\Games\A.exe", "again", 6));
        assert!(l.add(r"c:\games\a.exe", "", 9));
        assert_eq!((l.distinct().len(), l.added(r"C:\GAMES\A.EXE")), (1, 9));
        assert_eq!(l.name(r"C:\GAMES\a.exe"), Some("A game "));
        let back = GameList::parse(List::Games, l.text().as_bytes());
        assert_eq!(back.entries, l.entries);
        l.remove(r"C:\games\A.exe");
        assert!(l.is_empty());

        let odd = "\u{feff}1\tC:\\x.exe\tX\r\nno tab\r\n\t\r\nabc\tC:\\y.exe\r\n7\tC:\\x.exe\ttwice\n8\tC:\\z.exe\tZ\tmore";
        let odd = GameList::parse(List::Games, odd.as_bytes());
        let all: Vec<_> = odd.entries.iter().map(|e| (e.added, e.path.as_str(), e.name.as_str())).collect();
        assert_eq!(all, [(1, "C:\\x.exe", "X"), (0, "C:\\y.exe", ""), (8, "C:\\z.exe", "Z\tmore")]);
    }

    #[test]
    fn loader_settings_escape_paths() {
        let text = loader_settings(["C:\\a \"b\"\\ü.exe", "D:\\c.exe"], "E:\\P\\phosphor_rust_layer.json");
        assert!(text.contains("        \"C:\\\\a \\\"b\\\"\\\\ü.exe\",\n        \"D:\\\\c.exe\"\n      ],"));
        assert!(text.contains("\"path\": \"E:\\\\P\\\\phosphor_rust_layer.json\","));
    }
}
