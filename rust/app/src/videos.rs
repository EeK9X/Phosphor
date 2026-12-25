//! The Videos tab: players and apps that get the CRT filter with one video look, and that look as a file for mpv.

use std::path::{Path, PathBuf};

use appkit::canvas::{Canvas, CENTER, Font, LEFT, RIGHT, WRAP};
use appkit::dialog::{CANCEL, Dialog};
use appkit::geom::rect;
use appkit::ui::{CONTROL_H, Kind, Ui};
use appkit::{fsx, sys};
use phosphor_core::text::file_name;
use phosphor_core::{VERSION, game_filter, mpv};

use crate::data::VIDEO;
use crate::engine::{now, stem};
use crate::players::{self, BROWSERS, Known, PLAYERS, STORE_APPS};
use crate::widgets::{LEFT_X, WIDE, heading};
use crate::{Phosphor, Tab, detect, files};

const ON: u32 = 300;
const SCREEN: u32 = 301;
const LOOK: u32 = 302;
const ADD: u32 = 303;
const MPV: u32 = 304;
const SCROLL: u32 = 305;
const ROWS: u32 = 310;

/// A player or app that could be added.
pub struct Suggested {
    path: String,
    known: &'static Known,
    why: &'static str,
}

struct Row {
    path: String,
    name: String,
    detail: String,
    suggested: bool,
}

impl Phosphor {
    /// Known players and browsers that are installed or were seen running, and aren't on the lists yet.
    pub fn find_players(&mut self) {
        self.suggested.clear();
        if !self.data.choices.videos || self.engine.demo {
            return;
        }
        self.note_running_players();
        let mut out: Vec<Suggested> = Vec::new();
        let listed: Vec<String> = self.data.players.paths().chain(self.data.screen_apps.paths()).map(str::to_string).collect();
        let mut add = |path: String, known: &'static Known, why: &'static str| {
            let there = |p: &String| {
                file_name(p).eq_ignore_ascii_case(file_name(&path)) || players::player(p).is_some_and(|k| k.name == known.name)
            };
            if !self.data.games.has(&path) && !listed.iter().any(there) && !out.iter().any(|s| s.known.name == known.name) {
                out.push(Suggested { path, known, why });
            }
        };
        for p in &self.engine.seen_players {
            if let Some(k) = players::player(p) {
                add(p.clone(), k, "open now");
            }
        }
        let found = |k, per_user| players::installed(k, per_user).map(|p| p.to_string_lossy().into_owned());
        for k in &PLAYERS {
            if let Some(p) = found(k, false) {
                add(p, k, "installed");
            }
        }
        for k in &BROWSERS {
            if let Some(p) = found(k, true) {
                add(p, k, "full screen only · installed");
            }
        }
        for k in &STORE_APPS {
            add(k.exe.into(), k, "full screen only · comes with Windows");
        }
        self.suggested = out;
    }

    fn player_rows(&self) -> Vec<Row> {
        let name = |e: &phosphor_core::games::Entry| if e.name.is_empty() { stem(&e.path).to_string() } else { e.name.clone() };
        let mut rows = Vec::new();
        for e in self.data.players.distinct() {
            rows.push(Row { path: e.path.clone(), name: name(e), detail: file_name(&e.path).into(), suggested: false });
        }
        let off = if self.data.choices.screen { "" } else { " · its switch is off" };
        for e in self.data.screen_apps.distinct() {
            rows.push(Row { path: e.path.clone(), name: name(e), detail: format!("Full screen only{off}"), suggested: false });
        }
        rows.extend(self.suggested.iter().map(|s| Row {
            path: s.path.clone(),
            name: s.known.name.into(),
            detail: format!(" · {}", s.why),
            suggested: true,
        }));
        rows
    }

    pub fn videos_page(&mut self, ui: &mut Ui, y: f32) {
        const ROW_H: f32 = 48.0;
        let p = ui.colors();
        let r = rect(LEFT_X, y, WIDE, 146.0);
        ui.card(r);
        let x = r.x + 16.0;
        ui.text("Videos", rect(x, r.y + 14.0, 300.0, 28.0), Font::Title, p.text, LEFT);
        let text = "Adds the CRT filter to the players and apps listed below, with one video look for all. Browsers and Store apps \
                    are filtered in full screen only. Videos with copy protection (DRM) stay unfiltered.";
        ui.text(text, rect(x, r.y + 46.0, 400.0, 90.0), Font::Body, p.text2, WRAP);
        let c = &self.data.choices;
        let (players_on, screen_on) = (c.players, c.screen);
        let line = |i: f32| rect(r.right() - 344.0, r.y + 8.0 + i * 42.0, 340.0, 40.0);
        if ui.toggle_row(ON, line(0.0), "Filter video players", "", players_on, None) {
            self.data.switch("video_players", !players_on);
            self.apply_players();
        }
        ui.tip(
            "Turns the filter on or off in every player on the list. The look is set under Edit video look; in a player, the \
             filter on/off shortcut works too.",
        );
        if ui.toggle_row(SCREEN, line(1.0), "Browsers and Store apps", "", screen_on, None) {
            self.data.switch("exp.screen_filter", !screen_on);
            self.apply_players();
        }
        ui.tip(
            "Filters the browsers and Store apps in the list while one fills the screen (a video in full screen). Phosphor copies \
             the screen and draws the look on top; it goes into no app. Off by default.",
        );
        let w = ui.button_w("Edit video look");
        let b = rect(r.right() - 16.0 - w, r.bottom() - 12.0 - CONTROL_H, w, CONTROL_H);
        if ui.button(LOOK, b, "Edit video look", Kind::Normal) {
            self.select(VIDEO, "");
            self.set_tab(Tab::Filter);
        }
        ui.tip(
            "Change how videos look: the same CRT settings as games, saved apart from them. Auto shape finds the black bars around \
             a video.",
        );

        heading(ui, LEFT_X, r.bottom() + 12.0, 400.0, "Your video players and apps");
        let list = rect(LEFT_X, r.bottom() + 42.0, WIDE, ROW_H * 6.0 + 26.0);
        ui.card(list);
        let rows = self.player_rows();
        let mut hit = None;
        ui.scroll(SCROLL, list.inset(4.0), |ui, b| {
            for (i, row) in rows.iter().enumerate() {
                let r = rect(b.x, b.y + i as f32 * ROW_H, b.w, ROW_H);
                if i > 0 {
                    ui.divider(r.x + 12.0, r.y, r.w - 24.0);
                }
                ui.text_cut(&row.name, rect(r.x + 16.0, r.y, 240.0, r.h), Font::Body, p.text, LEFT);
                let mut x = r.x + 268.0;
                if row.suggested {
                    // Only this word in the accent color: more of it would read as a link.
                    ui.text("Suggested", rect(x, r.y, 90.0, r.h), Font::Body, p.accent_hi, LEFT);
                    x += ui.c.text_width("Suggested", Font::Body);
                }
                ui.text_cut(&row.detail, rect(x, r.y, r.right() - 124.0 - x, r.h), Font::Body, p.text2, LEFT);
                let button = rect(r.right() - 108.0, r.y + 8.0, 92.0, CONTROL_H);
                let label = if row.suggested { "Add" } else { "Remove" };
                if ui.button(ROWS + i as u32, button, label, Kind::Normal) {
                    hit = Some(i);
                }
                ui.tip(if row.suggested {
                    "Adds this player to the list."
                } else {
                    "Phosphor stops going into this player. If the player is open now, it keeps the filter until you close it."
                });
            }
            rows.len() as f32 * ROW_H
        });
        if rows.is_empty() {
            let text = "Nothing listed yet. Click Add a player and pick its .exe file (for example vlc.exe).";
            ui.text(text, list, Font::Body, p.text2, CENTER);
        }
        let y = list.bottom() + 12.0;
        let add = rect(LEFT_X, y, ui.button_w("Add a player…"), CONTROL_H);
        if ui.button(ADD, add, "Add a player…", Kind::Primary)
            && let Some(f) = sys::pick_file(self.host.main_window(), "Add a video player to Phosphor", "Programs", "*.exe")
        {
            self.add_player(&f.to_string_lossy());
        }
        ui.tip("Pick a video player's .exe file. Phosphor goes into it the next time it opens a window, as into a game.");
        let export = rect(add.right() + 12.0, y, ui.button_w("Export look for mpv…"), CONTROL_H);
        if ui.button(MPV, export, "Export look for mpv…", Kind::Normal) {
            self.export_for_mpv();
        }
        ui.tip("Save the video look as a shader file for mpv, so mpv draws the CRT look itself. Export again after changing it.");
        if !self.engine.has_screen_copy() && !self.engine.demo {
            let r = rect(export.right() + 16.0, y, LEFT_X + WIDE - export.right() - 16.0, CONTROL_H);
            let text = "phosphor_rust_screen.exe is missing: no filter for browsers and Store apps.";
            ui.text_cut(text, r, Font::Small, p.text2, RIGHT);
        }
        let Some(row) = hit.and_then(|i| rows.get(i)) else { return };
        if row.suggested {
            self.add_player(&row.path);
        } else {
            self.data.players.remove(&row.path);
            self.data.screen_apps.remove(&row.path);
            self.players_changed();
        }
    }

    fn players_changed(&mut self) {
        self.apply_players();
        self.find_players();
    }

    pub fn add_player(&mut self, path: &str) {
        if let Some((k, store)) = players::screen_app(path) {
            // Store apps by file name: their folder changes with every update.
            self.data.screen_apps.add(if store { k.exe } else { path }, k.name, now());
            self.players_changed();
            return;
        }
        if game_filter::never_a_player(path) {
            self.say(
                "Phosphor can't filter this app",
                "It isn't a video player, and Phosphor can't go into it. Browsers, Photos and Media Player are filtered by screen \
                 copy instead: they're suggested in the list.",
            );
            return;
        }
        if self.data.games.has(path) {
            self.say(
                "This app is in Your games",
                "Remove it on the Games tab first, then add it here to give it the video look.",
            );
            return;
        }
        if let Some(what) = phosphor_win::places::anti_cheat(Path::new(path)) {
            let text = "Anti-cheat can treat a filter as cheating, so Phosphor stays out of this program.";
            self.say("This program has anti-cheat", &format!("{what} is next to it. {text}"));
            return;
        }
        let known = players::player(path).map(|k| k.name.to_string());
        let name = known.or_else(|| detect::description(path)).unwrap_or_else(|| stem(path).to_string());
        self.data.players.add(path, &name, now());
        self.players_changed();
    }

    // ---- the look as a shader for mpv ----

    fn export_for_mpv(&mut self) {
        const ADD_LINE: i32 = 10;
        self.commit();
        let own = std::env::var_os("APPDATA").map(|a| PathBuf::from(a).join("mpv")).filter(|d| d.is_dir());
        let start = own.as_ref().map(|d| Some(d.join("shaders")).filter(|s| s.is_dir()).unwrap_or_else(|| d.clone()));
        let owner = self.host.main_window();
        let picked = files::save_as(owner, "Export the video look for mpv", "mpv shader", "glsl", mpv::FILE, start.as_deref());
        let Some(file) = picked else { return };
        let text = mpv::shader(&self.data.load(VIDEO), VERSION).replace("\r\n", "\n").replace('\n', "\r\n");
        if fsx::write_replace(&file, text.as_bytes()).is_err() {
            let text = format!("Phosphor couldn't write {}. Pick a folder you can write to and try again.", file.display());
            self.say("Couldn't save the shader", &text);
            return;
        }
        let place = Place::of(&file, own.as_deref());
        if let Some(w) = owner {
            sys::copy_to_clipboard(w, &place.line);
        }
        let mut text = Vec::new();
        let listed = self.data.players.paths().any(|p| file_name(p).eq_ignore_ascii_case("mpv.exe"));
        if listed && self.data.choices.players {
            text.push("mpv is in your list of players. Remove it there, or the CRT look is drawn twice.".to_string());
        }
        let after = "mpv then draws the CRT look itself, even with Phosphor closed. Export again after you change the video look.";
        let old = place.conf.as_ref().and_then(|c| fsx::read_limited(c, 1 << 20).ok());
        let there = place.conf.as_ref().is_some_and(|c| c.exists());
        let done = old.as_ref().is_some_and(|b| has_line(&String::from_utf8_lossy(b), &place.shader));
        let can_add = place.conf.is_some() && !done && (old.is_some() || !there);
        if done {
            text.push(format!("mpv.conf already has this line:\n{}", place.line));
            text.push(format!("Restart mpv to see the new look. {after}"));
        } else {
            text.push(format!("Add this line to mpv.conf (it's on the clipboard):\n{}", place.line));
            match &place.conf {
                Some(c) if there => text.push(format!("Phosphor can add it for you, in {}. {after}", c.display())),
                Some(c) => text.push(format!("Phosphor can create mpv.conf with this line: {}. {after}", c.display())),
                None => text.push(format!("Paste it into mpv.conf in mpv's settings folder. {after}")),
            }
        }
        let d = Dialog::new(self.host.info().name, "Saved the video look for mpv", &text.join("\n\n"));
        let d = if can_add {
            d.button(ADD_LINE, if there { "Add to mpv.conf" } else { "Create mpv.conf" }, Kind::Primary)
                .button(CANCEL, "Not now", Kind::Normal)
        } else {
            d.button(CANCEL, "OK", Kind::Primary)
        };
        let Some(conf) = place.conf.filter(|_| d.show(owner).id == ADD_LINE) else { return };
        match fsx::write_replace(&conf, &with_line(&old.unwrap_or_default(), &place.line)) {
            Ok(()) => self.say(
                "Added to mpv.conf",
                "Restart mpv to see the CRT look. To turn it off, delete the two Phosphor lines in mpv.conf.",
            ),
            Err(_) => self.say(
                "Couldn't change mpv.conf",
                &format!("Phosphor couldn't write {}. Open it in Notepad and paste the line from the clipboard.", conf.display()),
            ),
        }
    }
}

/// Where the shader is, as mpv sees it.
struct Place {
    shader: String,
    line: String,
    /// The mpv.conf next to its `shaders` folder.
    conf: Option<PathBuf>,
}

impl Place {
    /// `own`: mpv's settings folder, when there is one.
    fn of(file: &Path, own: Option<&Path>) -> Place {
        let same = |a: Option<&std::ffi::OsStr>, b: &str| a.is_some_and(|a| a.eq_ignore_ascii_case(b));
        let folder = file.parent().filter(|d| same(d.file_name(), "shaders")).and_then(Path::parent).filter(|d| {
            own.is_some_and(|o| crate::data::same_path(d, o))
                || d.join("mpv.conf").exists()
                || same(d.file_name(), "portable_config")
        });
        let name = file.file_name().unwrap_or_default().to_string_lossy();
        let shader = match folder {
            Some(_) => format!("~~/shaders/{name}"),
            None => file.to_string_lossy().replace('\\', "/"),
        };
        Place { line: format!("glsl-shaders-append=\"{shader}\""), shader, conf: folder.map(|d| d.join("mpv.conf")) }
    }
}

/// Whether mpv.conf loads this shader already. A line with # before it does nothing.
fn has_line(conf: &str, shader: &str) -> bool {
    conf.lines().any(|l| !l.trim_start().starts_with('#') && l.contains(shader))
}

/// mpv.conf with the line added. It goes before the first `[profile]`: what stands after one belongs to that profile.
fn with_line(conf: &[u8], line: &str) -> Vec<u8> {
    let mut at = 0;
    for l in conf.split_inclusive(|b| *b == b'\n') {
        if l.trim_ascii_start().starts_with(b"[") {
            break;
        }
        at += l.len();
    }
    let (before, after) = conf.split_at(at);
    let mut out = before.to_vec();
    if !out.is_empty() && !out.ends_with(b"\n") {
        out.extend(b"\r\n");
    }
    out.extend(format!("# Phosphor's CRT look (remove this line to turn it off)\r\n{line}\r\n").as_bytes());
    out.extend(after);
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn mpv_line_goes_before_the_first_profile() {
        let text = |b: &[u8]| String::from_utf8(with_line(b, "x=1")).unwrap();
        let ours = "# Phosphor's CRT look (remove this line to turn it off)\r\nx=1\r\n";
        assert_eq!(text(b""), ours);
        assert_eq!(text(b"vo=gpu"), format!("vo=gpu\r\n{ours}"));
        assert_eq!(text(b"vo=gpu\n[fast]\nscale=x\n"), format!("vo=gpu\n{ours}[fast]\nscale=x\n"));
        // Any bytes stay as they are.
        assert!(with_line(b"a=\xff\n[p]\n", "x=1").starts_with(b"a=\xff\n#"));
        assert!(has_line("glsl-shaders-append=\"~~/shaders/a.glsl\"", "~~/shaders/a.glsl"));
        assert!(!has_line(" # glsl-shaders-append=\"~~/shaders/a.glsl\"", "~~/shaders/a.glsl"));
    }

    #[test]
    fn mpv_paths() {
        let p = Place::of(Path::new(r"C:\Tools\mpv\portable_config\shaders\p.glsl"), None);
        assert_eq!(p.line, "glsl-shaders-append=\"~~/shaders/p.glsl\"");
        assert_eq!(p.conf.unwrap(), Path::new(r"C:\Tools\mpv\portable_config\mpv.conf"));
        let p = Place::of(Path::new(r"C:\Looks\p.glsl"), None);
        assert_eq!((p.shader.as_str(), p.conf), ("C:/Looks/p.glsl", None));
    }
}
