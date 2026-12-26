//! The Options tab, and reading the installed version's settings.

use std::path::{Path, PathBuf};
use std::{fs, io};

use appkit::canvas::{Canvas, CENTER, Font, LEFT};
use appkit::geom::rect;
use appkit::ui::{CONTROL_H, Kind, Ui};
use appkit::{fsx, sys};
use phosphor_core::games::{GameList, List};
use phosphor_core::hotkeys::{Hotkey, Hotkeys};
use phosphor_core::library::{EXTENSION, FOLDER};
use phosphor_core::{ini, preset};
use windows::Win32::UI::Input::KeyboardAndMouse::*;

use crate::data::{self, DEFAULTS, same_path};
use crate::engine::now;
use crate::panels::Panel;
use crate::widgets::{FOOTER, HALF, LEFT_X, RIGHT_X, WIDE, heading, right_link};
use crate::{Phosphor, hdr};

const CLOSE: u32 = 400;
const OLED: u32 = 402;
const START: u32 = 403;
const START_IN_TRAY: u32 = 404;
const NOT_GAMES: u32 = 405;
const VIDEOS: u32 = 406;
const OLD_GAMES: u32 = 407;
const KEYS: u32 = 410;
const KEYS_RESET: u32 = 416;
const THEME: u32 = 420;
const TEXT_SIZE: u32 = 425;
const PROFILES_OPEN: u32 = 430;
const PROFILES_CHANGE: u32 = 431;
const COPY: u32 = 432;
const IMPORT: u32 = 433;
const UNINSTALL: u32 = 434;

/// In the order of [`Hotkeys::KEYS`].
const KEY_NAMES: [&str; 6] =
    ["Filter on/off", "Next mask", "Reload settings", "Previous preset", "Next preset", "Hold to compare"];

impl Phosphor {
    pub fn options_page(&mut self, ui: &mut Ui, y: f32) {
        const UPPER: f32 = 330.0;
        self.general_card(ui, y, UPPER);
        self.shortcuts_card(ui, y, UPPER);
        self.appearance_card(ui, y + UPPER + 16.0, FOOTER - UPPER - 32.0);
        self.files_card(ui, y + UPPER + 16.0, FOOTER - UPPER - 32.0);
        let p = ui.colors();
        let y = y + FOOTER;
        ui.divider(LEFT_X, y, WIDE);
        let text = "Portable: everything stays in this folder.";
        ui.text(text, rect(LEFT_X, y + 10.0, 500.0, CONTROL_H), Font::Body, p.text2, LEFT);
        let w = ui.button_w("Uninstall…");
        if ui.button(UNINSTALL, rect(LEFT_X + WIDE - w, y + 10.0, w, CONTROL_H), "Uninstall…", Kind::Danger)
            && self.data.home.uninstall(self.host.main_window())
        {
            self.data.frozen = true;
            self.host.exit();
        }
        ui.tip("Takes this preview off your PC. Your normal Phosphor is not touched.");
    }

    fn general_card(&mut self, ui: &mut Ui, y: f32, h: f32) {
        const ROW: f32 = 40.0;
        let p = ui.colors();
        let r = rect(LEFT_X, y, HALF, h);
        ui.card(r);
        heading(ui, r.x + 16.0, r.y + 12.0, 300.0, "General");
        let line = |i: f32| rect(r.x + 4.0, r.y + 42.0 + i * ROW, r.w - 8.0, ROW);
        let label = |ui: &mut Ui, i: f32, text: &str| {
            let l = line(i);
            ui.text(text, rect(l.x + 16.0, l.y, 200.0, l.h), Font::Bold, p.text, LEFT);
        };
        let c = self.data.choices.clone();
        label(ui, 0.0, "When I close the window");
        let l = line(0.0);
        let part = rect(l.right() - 12.0 - 150.0, l.y + 4.0, 150.0, CONTROL_H);
        if let Some(i) = ui.segmented(CLOSE, part, &["To tray", "Quit"], usize::from(!c.close_to_tray)) {
            self.data.switch("close_to_tray", i == 0);
        }
        ui.tip(
            "To tray: closing the window leaves Phosphor in the tray, ready for your games. Quit: closing the window ends Phosphor \
             and switches the filter off in running games.",
        );
        if ui.toggle_row(OLED, line(1.0), "OLED pixel shift", "", c.oled_care, None) {
            self.data.switch("oled_care", !c.oled_care);
            self.push_live();
        }
        ui.tip(
            "Moves the picture by 1 pixel a minute (2 at most) so an OLED screen wears evenly under scanlines and the mask. You \
             won't see it. Turn it off if your screen already shifts pixels.",
        );
        let starts = self.data.home.autostart();
        if ui.toggle_row(START, line(2.0), "Start with Windows", "", starts, None) {
            self.data.home.toggle_autostart(self.host.main_window());
        }
        ui.tip("Starts this preview when you sign in to Windows. Turn it off before you delete its folder.");
        let tray = c.start_in_tray && starts;
        if ui.enabled(starts, |ui| ui.toggle_row(START_IN_TRAY, line(3.0), "Start in the tray", "", tray, None)) {
            self.data.switch("start_in_tray", !c.start_in_tray);
        }
        ui.tip("Needs Start with Windows. Phosphor then goes straight to the tray instead of opening its window.");
        label(ui, 4.0, "Programs that aren't games");
        let l = line(4.0);
        let w = ui.button_w("Edit list…");
        if ui.button(NOT_GAMES, rect(l.right() - 12.0 - w, l.y + 4.0, w, CONTROL_H), "Edit list…", Kind::Normal) {
            self.open(Panel::NotGames);
        }
        ui.tip(
            "Programs you marked “Not a game” on the Games tab. Browsers, launchers, chat, Windows' own apps and other common \
             programs are never games already.",
        );
        if ui.toggle_row(VIDEOS, line(5.0), "Videos and other apps", "", c.videos, None) {
            self.data.switch("videos", !c.videos);
            if c.videos && self.editor.is_video() {
                self.select(DEFAULTS, "");
            }
            self.apply_players();
        }
        ui.tip(
            "On: a Videos tab appears, where you can add video players (VLC, mpv, MPC and others) that get the filter with their own \
             look. Games are not affected either way.",
        );
        if ui.toggle_row(OLD_GAMES, line(6.0), "Old games (test)", "", c.old_games, None) {
            self.data.switch("exp.old_games", !c.old_games);
            self.sync_screen();
            self.load_module();
        }
        ui.tip(
            "Experimental. Filters games that use DirectDraw or DirectX 8 and older: Phosphor copies the screen and draws the look \
             on top, and goes into no game. Turn Phosphor on for the game and let it fill the screen. Games with anti-cheat stay \
             unfiltered.",
        );
    }

    fn shortcuts_card(&mut self, ui: &mut Ui, y: f32, h: f32) {
        const ROW: f32 = 40.0;
        let p = ui.colors();
        let r = rect(RIGHT_X, y, HALF, h);
        ui.card(r);
        heading(ui, r.x + 16.0, r.y + 12.0, 200.0, "In-game shortcuts");
        if right_link(ui, KEYS_RESET, r.right() - 16.0, r.y + 14.0, "Reset shortcuts", Font::Body).0 {
            self.capture = None;
            self.capture_note.clear();
            self.save_keys(Hotkeys::default());
        }
        ui.tip("Back to Ctrl+F10, Ctrl+F11, Ctrl+F9, Ctrl+F7, Ctrl+F8 and Ctrl+F6.");
        let (note, ink) = match self.capture_note.as_str() {
            "" => ("Click a box, then press the new keys.", p.text2),
            note => (note, p.warning),
        };
        ui.text(note, rect(r.x + 16.0, r.y + 38.0, r.w - 32.0, 20.0), Font::Small, ink, LEFT);
        for (i, key) in self.data.keys.all().into_iter().enumerate() {
            let id = KEYS + i as u32;
            let l = rect(r.x + 16.0, r.y + 66.0 + i as f32 * ROW, r.w - 32.0, ROW);
            ui.text(KEY_NAMES[i], rect(l.x, l.y, 180.0, l.h), Font::Bold, p.text, LEFT);
            let b = rect(l.right() - 144.0, l.y + 4.0, 144.0, CONTROL_H);
            if ui.click(id, b) {
                self.capture_note.clear();
                self.capture = Some(i);
            }
            ui.tip(match i {
                5 => "Click, then press the new keys. In the game, hold them to see the picture without the filter.",
                3 | 4 => {
                    "Click, then press the new keys. Steps through your presets and the downloaded ones in the Presets menu's \
                     order, also in fullscreen games. Phosphor must be open."
                }
                _ => "Click, then press the new keys. Works while the game is in front.",
            });
            let waits = self.capture == Some(i);
            let fill = if waits { p.accent_dim } else if ui.hovered(id) { p.surface3 } else { p.surface2 };
            ui.c.fill_round(b, 8.0, fill);
            ui.c.stroke_round(b, 8.0, if waits { p.accent } else { p.control }, 1.0);
            let name = key.name();
            let (text, font) = match () {
                () if waits => ("Press keys…", Font::Body),
                () if name.is_empty() => ("Not set", Font::Body),
                () => (name.as_str(), Font::Bold),
            };
            ui.text(text, b, font, p.text, CENTER);
            ui.ring(id, b, 8.0);
        }
    }

    pub fn save_keys(&mut self, keys: Hotkeys) {
        self.data.save_keys(keys);
        // Running games take them at once.
        self.push_live();
        self.host.repaint();
    }

    /// A key while a shortcut's box waits for one. True when it was used.
    pub fn capture_key(&mut self, vk: u16, ctrl: bool, alt: bool, shift: bool) -> bool {
        let Some(at) = self.capture else { return false };
        let key = VIRTUAL_KEY(vk);
        if [VK_CONTROL, VK_MENU, VK_SHIFT, VK_LWIN, VK_RWIN].contains(&key) || (VK_LSHIFT.0..=VK_RMENU.0).contains(&vk) {
            // The key that goes with it comes next.
            return true;
        }
        self.host.repaint();
        if key == VK_ESCAPE {
            self.capture = None;
            return true;
        }
        if key == VK_F4 && alt {
            // Closes the window, as everywhere.
            self.capture = None;
            return false;
        }
        if let Err(why) = shortcut(&self.data.keys, at, vk, [ctrl, alt, shift]).map(|keys| {
            self.capture_note.clear();
            self.save_keys(keys);
        }) {
            self.capture_note = why;
        }
        self.capture = None;
        true
    }

    fn appearance_card(&mut self, ui: &mut Ui, y: f32, h: f32) {
        let p = ui.colors();
        let r = rect(LEFT_X, y, HALF, h);
        ui.card(r);
        let (x, w) = (r.x + 16.0, r.w - 32.0);
        heading(ui, x, r.y + 12.0, 300.0, "Appearance");
        ui.text("Theme", rect(x, r.y + 42.0, w, 20.0), Font::Bold, p.text, LEFT);
        if let Some(mode) = ui.theme_choice(THEME, rect(x, r.y + 66.0, w, CONTROL_H)) {
            let i = appkit::theme::Mode::ALL.iter().position(|m| *m == mode).unwrap_or(0);
            self.data.choose("theme", &i.to_string());
            ui.apply_look(mode, appkit::theme::text_size());
        }
        ui.text("Text size", rect(x, r.y + 112.0, w, 20.0), Font::Bold, p.text, LEFT);
        if let Some(size) = ui.text_size_choice(TEXT_SIZE, rect(x, r.y + 136.0, w, CONTROL_H)) {
            self.data.choose("text_size", &size.to_string());
            ui.apply_look(appkit::theme::mode(), size);
        }
        ui.tip("The size of Phosphor's text and window. 100% is the default. Dragging the window's corner resizes it too.");
    }

    fn files_card(&mut self, ui: &mut Ui, y: f32, h: f32) {
        let p = ui.colors();
        let r = rect(RIGHT_X, y, HALF, h);
        ui.card(r);
        let (x, w) = (r.x + 16.0, r.w - 32.0);
        heading(ui, x, r.y + 12.0, 300.0, "Settings and game profiles");
        let folder = self.data.profiles_folder();
        let shown = short_path(&folder.to_string_lossy(), |s| ui.c.text_width(s, Font::Small) <= w);
        ui.text("Each saved game has a file here:", rect(x, r.y + 40.0, w, 18.0), Font::Small, p.text2, LEFT);
        ui.text_cut(&shown, rect(x, r.y + 58.0, w, 18.0), Font::Small, p.text, LEFT);
        let half = (w - 12.0) / 2.0;
        let b = |i: f32, j: f32| rect(x + i * (half + 12.0), r.y + 84.0 + j * 42.0, half, CONTROL_H);
        if ui.button(PROFILES_OPEN, b(0.0, 0.0), "Open folder", Kind::Normal) {
            _ = fs::create_dir_all(&folder);
            sys::open(&folder.to_string_lossy());
        }
        ui.tip("Opens the folder with your game profiles.");
        if ui.button(PROFILES_CHANGE, b(1.0, 0.0), "Change…", Kind::Normal) {
            self.change_profiles_folder(&folder);
        }
        ui.tip("Keep profiles in a folder of your choice. Your profiles are copied there.");
        if ui.button(COPY, b(0.0, 1.0), "Settings copy…", Kind::Normal) {
            self.data.change_copy(self.host.main_window());
        }
        ui.tip("Keep a copy of your settings, lists, profiles and presets outside this folder, or stop keeping one.");
        if ui.button(IMPORT, b(1.0, 1.0), "Copy from Phosphor…", Kind::Normal) {
            self.import_normal();
        }
        ui.tip("Reads the settings, games, profiles and presets of your normal Phosphor. Nothing there is changed.");
    }

    fn change_profiles_folder(&mut self, old: &Path) {
        let Some(folder) = sys::pick_folder(self.host.main_window(), "Choose a folder for your game profiles") else { return };
        // Its own folder inside the one picked, so other files there are never mixed up with profiles.
        let folder = if folder.file_name().is_some_and(|n| n.eq_ignore_ascii_case("Phosphor Profiles"))
            || same_path(&folder, &self.data.folders.default_profiles)
        {
            folder
        } else {
            folder.join("Phosphor Profiles")
        };
        if same_path(&folder, old) {
            return;
        }
        self.commit();
        if self.data.move_profiles(&folder).is_err() {
            let text = format!("Phosphor can't copy them to that folder. Nothing was changed.\n{}", folder.display());
            self.say("Couldn't move your profiles", &text);
            return;
        }
        self.settings_replaced();
    }

    /// The files changed under the app: everything that shows or uses them reads them again.
    pub fn settings_replaced(&mut self) {
        self.editor.summaries.clear();
        self.load_edit();
        self.push(&phosphor_core::control::Target::Everyone, &self.data.load(DEFAULTS));
        self.push_live();
        self.presets_changed();
        let (mode, size) = data::look(&self.data.text);
        if (mode, size) != (appkit::theme::mode(), appkit::theme::text_size()) {
            appkit::theme::set(mode, size);
            self.host.apply_look();
        }
        self.host.repaint();
    }

    fn import_normal(&mut self) {
        let owner = self.host.main_window();
        let Some(picked) = sys::pick_folder(owner, "Choose your normal Phosphor's folder (it has Phosphor.exe in it)") else {
            return;
        };
        let Some((folder, text)) = self.data.home.find_settings(&picked) else {
            let text = "Pick the folder that has Phosphor.exe in it, or a copy of its settings.";
            self.say("No Phosphor settings in this folder", text);
            return;
        };
        let question = format!(
            "From {}\n\nThis preview's default settings, video look, shortcuts and options are replaced. Games, profiles and presets \
             are added to the ones here. Nothing in that folder is changed.",
            folder.display()
        );
        let title = self.host.info().name;
        if !appkit::dialog::confirm(owner, title, "Copy these settings?", &question, "Copy settings", Kind::Primary) {
            return;
        }
        self.commit();
        let r = self.data.import(&folder, &text);
        self.settings_replaced();
        self.apply_players();
        self.find_players();
        match r {
            Ok(n) => self.say("Settings copied", &format!("{} games, {} profiles and {} presets were added.", n[0], n[1], n[2])),
            Err(e) => self.say("Not everything was copied", &format!("Windows said: {e}. Try again after making room or closing other programs.")),
        }
    }
}

/// The shortcuts with this one changed, or why it can't be.
fn shortcut(keys: &Hotkeys, at: usize, vk: u16, [ctrl, alt, shift]: [bool; 3]) -> Result<Hotkeys, String> {
    if [VK_TAB, VK_RETURN, VK_SPACE].contains(&VIRTUAL_KEY(vk)) {
        return Err("Tab, Enter and Space can't be used as a shortcut.".into());
    }
    let mods = u32::from(ctrl) | u32::from(alt) << 1 | u32::from(shift) << 2;
    let new = Hotkey(u32::from(vk) | mods << 16);
    if let Some(i) = keys.all().iter().position(|k| *k == new).filter(|i| *i != at) {
        return Err(format!("{} is already used for {}.", new.name(), KEY_NAMES[i]));
    }
    let mut keys = *keys;
    *keys.slot(at) = new;
    Ok(keys)
}

/// A path that fits: its start and its end with "…" between.
fn short_path(path: &str, fits: impl Fn(&str) -> bool) -> String {
    if fits(path) {
        return path.to_string();
    }
    let parts: Vec<&str> = path.split('\\').collect();
    (2..parts.len())
        .map(|i| format!("{}\\…\\{}", parts[0], parts[i..].join("\\")))
        .find(|s| fits(s))
        .unwrap_or_else(|| path.to_string())
}

impl data::Data {
    /// Takes in another copy's settings, which are only read. How many games, profiles and presets came.
    pub fn import(&mut self, folder: &Path, text: &str) -> io::Result<[usize; 3]> {
        // What belongs to one copy alone stays: its profiles folder, and the note about Windows HDR.
        let own = |key: &str| Some(ini::value(&self.text, "app", key).to_string()).filter(|v| !v.is_empty());
        let (hdr_note, profiles) = (own(hdr::NOTE), ini::value(&self.text, "paths", "profiles").to_string());
        let theirs = ini::value(text, "paths", "profiles").to_string();
        let mut new = ini::set(text, "app", &[(hdr::NOTE, hdr_note.as_deref())]);
        new = ini::set(&new, "paths", &[("profiles", Some(profiles.as_str()).filter(|p| !p.is_empty()))]);
        self.replace(new);

        let mut count = [0; 3];
        let read = |l: List| {
            let bytes = fsx::read_limited(&folder.join(l.file()), 4 << 20).unwrap_or_default();
            GameList::parse(l, &bytes)
        };
        for l in [List::Games, List::Players, List::ScreenApps] {
            let from = read(l);
            let to = match l {
                List::Games => &mut self.games,
                List::Players => &mut self.players,
                List::ScreenApps => &mut self.screen_apps,
            };
            let mut added = 0;
            for e in from.distinct() {
                if !to.has(&e.path) && to.add(&e.path, &e.name, now()) {
                    added += 1;
                }
            }
            if l == List::Games {
                count[0] = added;
            }
        }
        self.save_lists();

        let near = |name: &str| [folder.join(name), folder.parent().unwrap_or(folder).join(name)].into_iter().find(|d| d.is_dir());
        // A settings copy has the profiles inside, wherever the folder it names is.
        let from = Some(PathBuf::from(theirs)).filter(|d| d.is_absolute() && d.is_dir()).or_else(|| near("Profiles"));
        let to = self.profiles_folder();
        count[1] = from.map_or(Ok(0), |f| self.copy_new(&f, &to, ".ini"))?;
        if let Some(from) = near("Presets") {
            let to = self.folders.presets.clone();
            count[2] = self.copy_new(&from, &to, EXTENSION)?;
            count[2] += self.copy_new(&from.join(FOLDER), &to.join(FOLDER), EXTENSION)?;
        }
        Ok(count)
    }

    /// Copies files that aren't there yet. How many.
    fn copy_new(&self, from: &Path, to: &Path, ending: &str) -> io::Result<usize> {
        let mut n = 0;
        for f in fs::read_dir(from).into_iter().flatten().flatten().take(5000) {
            let (name, target) = (f.file_name(), to.join(f.file_name()));
            if !name.to_string_lossy().to_ascii_lowercase().ends_with(ending) || target.exists() {
                continue;
            }
            let Ok(bytes) = fsx::read_limited(&f.path(), preset::MAX_BYTES * 4) else { continue };
            fs::create_dir_all(to)?;
            fsx::write_replace(&target, &bytes)?;
            self.copied(&target);
            n += 1;
        }
        Ok(n)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn shortcuts_that_would_break_things_are_refused() {
        let keys = Hotkeys::default();
        for vk in [VK_TAB, VK_RETURN, VK_SPACE] {
            assert!(shortcut(&keys, 0, vk.0, [true, false, false]).is_err());
        }
        let used = shortcut(&keys, 0, VK_F11.0, [true, false, false]).unwrap_err();
        assert_eq!(used, "Ctrl+F11 is already used for Next mask.");
        // Its own keys again are fine.
        assert_eq!(shortcut(&keys, 1, VK_F11.0, [true, false, false]), Ok(keys));
        let new = shortcut(&keys, 5, b'C'.into(), [false, true, true]).unwrap();
        assert_eq!(new.compare.name(), "Alt+Shift+C");
    }

    #[test]
    fn long_paths_keep_their_end() {
        let p = r"C:\Users\Someone\Games\Phosphor\Data\Profiles";
        assert_eq!(short_path(p, |_| true), p);
        assert_eq!(short_path(p, |s| s.chars().count() < 25), r"C:\…\Data\Profiles");
    }
}
