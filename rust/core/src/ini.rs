//! Reading ini text the way Phosphor's settings files are written: `[section]`, `key = value ; comment`.

use crate::text::{lower, trim};

/// Values that may hold ; or #: folders, lists of names, and the screens HDR is on for. No comment ends their lines.
const WHOLE: [&str; 5] = ["profiles", "not_games", "suggest_off", "preset_author", "exp.hdr_restore"];

/// Every entry of one section (its name in lower case), keys in lower case. A section may appear more than once.
pub fn entries<'a>(text: &'a str, section: &'a str) -> impl Iterator<Item = (String, &'a str)> {
    let mut inside = false;
    text.split('\n').filter_map(move |line| {
        let line = trim(line);
        if line.is_empty() || line.starts_with([';', '#']) {
            return None;
        }
        if let Some(name) = section_name(line) {
            inside = name == section;
            return None;
        }
        let (key, value) = line.split_once('=')?;
        if !inside {
            return None;
        }
        let key = lower(trim(key));
        let mut value = trim(value);
        if !WHOLE.contains(&key.as_str())
            && let Some(at) = value.find([';', '#'])
        {
            value = trim(&value[..at]);
        }
        Some((key, value))
    })
}

/// The section a line starts, in lower case.
pub fn section_name(line: &str) -> Option<String> {
    let name = line.strip_prefix('[')?.strip_suffix(']')?;
    Some(lower(trim(name)))
}

/// One value, the last one if the key is there twice. Empty when it is missing.
pub fn value<'a>(text: &'a str, section: &'a str, key: &str) -> &'a str {
    entries(text, section).filter(|(k, _)| k == key).last().map_or("", |(_, v)| v)
}

/// Writes values into one section and keeps everything else in the text: other sections, comments, unknown keys. `None`
/// takes the key out. A key that is there twice keeps one line.
pub fn set(text: &str, section: &str, values: &[(&str, Option<&str>)]) -> String {
    let newline = if text.contains("\r\n") { "\r\n" } else { "\n" };
    let mut out: Vec<String> = Vec::new();
    let mut done = vec![false; values.len()];
    let mut inside = false;
    let mut last_in_section = None; // where new keys go: after the section's last entry
    for raw in text.lines() {
        let line = trim(raw);
        if let Some(name) = section_name(line) {
            inside = name == section;
            out.push(raw.to_string());
            if inside {
                last_in_section = Some(out.len());
            }
            continue;
        }
        if inside
            && !line.starts_with([';', '#'])
            && let Some((key, old)) = line.split_once('=')
        {
            let key = lower(trim(key));
            if let Some(i) = values.iter().position(|(k, _)| *k == key) {
                if let (Some(new), false) = (values[i].1, done[i]) {
                    let comment = if WHOLE.contains(&key.as_str()) { None } else { old.find([';', '#']).map(|at| &old[at..]) };
                    let head = raw.split_once('=').map_or("", |(h, _)| h);
                    let space = if old.starts_with(' ') { " " } else { "" };
                    out.push(match comment {
                        Some(c) => format!("{head}={space}{new} {}", trim(c)),
                        None => format!("{head}={space}{new}"),
                    });
                    last_in_section = Some(out.len());
                }
                done[i] = true;
                continue;
            }
            last_in_section = Some(out.len() + 1);
        }
        out.push(raw.to_string());
    }
    let new: Vec<String> =
        values.iter().zip(&done).filter_map(|((k, v), done)| if *done { None } else { v.map(|v| format!("{k}={v}")) }).collect();
    if !new.is_empty() {
        let at = last_in_section.unwrap_or_else(|| {
            if out.last().is_some_and(|l| !trim(l).is_empty()) {
                out.push(String::new());
            }
            out.push(format!("[{section}]"));
            out.len()
        });
        out.splice(at..at, new);
    }
    let mut text = out.join(newline);
    if !text.is_empty() {
        text.push_str(newline);
    }
    text
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_and_folders_are_read_and_written_whole() {
        let text = "[app]\nnot_games=a.exe; b.exe\nexp.hdr_restore=\\\\?\\DISPLAY#X#1\nvideos=1 ; why\n";
        assert_eq!(value(text, "app", "not_games"), "a.exe; b.exe");
        assert_eq!(value(text, "app", "exp.hdr_restore"), "\\\\?\\DISPLAY#X#1");
        assert_eq!(value(text, "app", "videos"), "1");
        let text = set(text, "app", &[("not_games", Some("c.exe")), ("videos", Some("0"))]);
        assert_eq!(value(&text, "app", "not_games"), "c.exe");
        assert!(text.contains("not_games=c.exe\n") && text.contains("; why"), "{text}");
    }
}
