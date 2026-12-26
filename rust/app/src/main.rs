//! Phosphor's window. It finds the running game, keeps the settings, and gets the filter into the game.
#![windows_subsystem = "windows"]

mod about;
mod data;
mod detect;
mod editor;
mod engine;
mod files;
mod filter;
mod games;
mod hdr;
mod library;
mod loader;
mod menu;
mod options;
mod panels;
mod picker;
mod players;
mod presets;
mod samples;
mod videos;
mod widgets;

use std::os::windows::ffi::OsStringExt;

use appkit::AppInfo;
use appkit::canvas::{Canvas, Font, LEFT};
use appkit::geom::rect;
use appkit::portable::{self, Hooks};
use appkit::sys::Wide;
use appkit::ui::Ui;
use appkit::update::{self, Updater};
use appkit::window::{self, App, Event, Host, Item, Options, Raw};
use phosphor_core::control::{GameEvent, MSG_GAME_EVENT};
use windows::Win32::Foundation::{CloseHandle, HWND};
use windows::Win32::System::Threading::{OpenMutexW, SYNCHRONIZATION_SYNCHRONIZE};
use windows::Win32::UI::Input::KeyboardAndMouse::*;
use windows::Win32::UI::Shell::{DragAcceptFiles, DragFinish, DragQueryFileW, HDROP};
use windows::Win32::UI::WindowsAndMessaging::{WM_DISPLAYCHANGE, WM_DROPFILES};

use crate::data::{DEFAULTS, Data};
use crate::editor::Editor;
use crate::engine::Engine;
use crate::panels::Panel;
use crate::picker::Picker;
use crate::presets::Presets;
use crate::samples::Samples;
use crate::videos::Suggested;

static INFO: AppInfo = AppInfo {
    name: "Phosphor (Rust preview)",
    id: "Phosphor-Rust",
    version: phosphor_core::VERSION,
    settings_file: "phosphor.ini",
    data_files: &[
        "+games.txt|game lists",
        "+players.txt|game lists",
        "+screen_apps.txt|game lists",
        "+Profiles\\*.ini|game settings",
        "+Presets\\*.phosphor|presets",
        "+Presets\\Downloaded\\*.phosphor|presets",
        "+Presets\\Downloaded\\library.ini|presets",
        "+Presets\\Downloaded\\suggest.txt|presets",
        "vk_loader_settings.json",
        "phosphor.log",
        "phosphor.old.log",
    ],
    shipped: &[
        ("phosphor_rust_layer.dll", ""),
        ("phosphor_rust_layer.json", ""),
        ("phosphor_rust_dx.dll", ""),
        ("phosphor_rust_dx32.dll", ""),
        ("phosphor_rust_load32.exe", ""),
        ("phosphor_rust_screen.exe", ""),
        ("README.txt", "Phosphor (Rust preview)"),
        ("LICENSE.txt", "GNU GENERAL PUBLIC LICENSE"),
        ("THIRD-PARTY.txt", "Third-party software in this app"),
    ],
    // The installed version's settings are never offered at the first start: only a button in Options reads them.
    import_from: &[],
    update_repo: "EeK9X/Phosphor",
    update_branch: "rust-builds",
};

/// Held by the installed version while it is open.
pub const NORMAL_MUTEX: &str = "Local\\PhosphorApp";

/// Whether a program that holds this mutex runs.
pub fn is_open(mutex: &str) -> bool {
    // SAFETY: a text that ends with a zero; the handle is closed at once.
    unsafe { OpenMutexW(SYNCHRONIZATION_SYNCHRONIZE, false, Wide::new(mutex).p()).map(|h| CloseHandle(h)).is_ok() }
}

/// Size of the page at the default size, in units.
pub const DESIGN: (f32, f32) = (840.0, 706.0);

const TABS: u32 = 10;
/// The page under the tabs scrolls when the window is lower than it.
const PAGE: u32 = 90;
const NAV_H: f32 = 48.0;
const BANNER_H: f32 = 40.0;

const OPEN: u32 = 1;
const QUIT: u32 = 2;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Tab {
    Games,
    Videos,
    Filter,
    Options,
    About,
}

impl Tab {
    fn name(self) -> &'static str {
        match self {
            Tab::Games => "Games",
            Tab::Videos => "Videos",
            Tab::Filter => "CRT filter",
            Tab::Options => "Options",
            Tab::About => "About",
        }
    }
}

pub struct Phosphor {
    host: &'static Host,
    data: Data,
    editor: Editor,
    engine: Engine,
    presets: Presets,
    updater: Updater,
    tab: Tab,
    /// The open page of the CRT filter tab.
    page: usize,
    /// Open panels, the top one last.
    panels: Vec<Panel>,
    picker: Option<Picker>,
    samples: Samples,
    /// Players and apps the Videos tab suggests.
    suggested: Vec<Suggested>,
    /// "Get it" on a suggested preset: tried once the library is here.
    try_after: bool,
    /// The shortcut whose box waits for keys.
    capture: Option<usize>,
    capture_note: String,
    /// A game was added: the list scrolls to it.
    scroll_to_selected: bool,
    takes_files: bool,
}

impl Phosphor {
    fn tabs(&self) -> &'static [Tab] {
        if self.data.choices.videos {
            &[Tab::Games, Tab::Videos, Tab::Filter, Tab::Options, Tab::About]
        } else {
            &[Tab::Games, Tab::Filter, Tab::Options, Tab::About]
        }
    }

    pub fn set_tab(&mut self, tab: Tab) {
        self.commit();
        self.tab = tab;
        self.capture = None;
        self.capture_note.clear();
        if tab == Tab::Videos {
            self.find_players();
        }
        self.host.repaint();
    }

    /// What is in the way, for the line at the top.
    fn banner(&self) -> Option<String> {
        let e = &self.engine;
        if let Some(t) = &self.data.trouble {
            return Some(t.clone());
        }
        if e.waiting {
            return Some("Your normal Phosphor is open. The preview's filter waits until you close it.".into());
        }
        if let Some(t) = &e.loader_error {
            return Some(t.clone());
        }
        if e.missing {
            return Some(
                "Some Phosphor files are missing. Unzip everything from the download into one folder, then start Phosphor again."
                    .into(),
            );
        }
        e.loader_other.map(str::to_string)
    }

    /// From the page to the window: how far the page is scrolled.
    fn page_offset(&self, ui: &Ui) -> f32 {
        -ui.scroll_pos(PAGE)
    }

    /// The window came to the front: files, programs and the normal version may have changed.
    fn look_again(&mut self) {
        if self.data.refresh() {
            self.settings_replaced();
        }
        self.check_normal();
        self.rescan();
    }

    fn close(&mut self) {
        if self.picker.is_some() {
            self.close_picker();
        } else if self.data.choices.close_to_tray {
            self.host.hide();
        } else {
            self.host.exit();
        }
    }
}

impl App for Phosphor {
    fn input(&mut self, ui: &mut Ui, raw: Raw) -> bool {
        let Raw::Key { vk, repeat, ctrl, shift, alt } = raw else { return false };
        if self.capture.is_some() {
            return repeat || self.capture_key(vk, ctrl, alt, shift);
        }
        if !self.panels.is_empty() || self.picker.is_some() || alt {
            return false;
        }
        let key = VIRTUAL_KEY(vk);
        if ctrl {
            return false;
        }
        match key {
            VK_LEFT | VK_UP if self.tab == Tab::Filter => self.step_focused(ui, false),
            VK_RIGHT | VK_DOWN if self.tab == Tab::Filter => self.step_focused(ui, true),
            VK_DELETE if self.tab == Tab::Games && ui.focus() == games::LIST => {
                self.remove_selected();
                true
            }
            _ => false,
        }
    }

    /// For the window tests.
    fn query(&mut self, _ui: &Ui, what: usize) -> Option<isize> {
        Some(match what {
            0 => self.tab as isize,
            1 => self.panels.len() as isize,
            2 => self.editor.now.enabled.into(),
            3 => self.editor.now.model as isize,
            4 => self.rows().len() as isize,
            5 => self.engine.current.is_some().into(),
            6 => self.editor.unsaved(&self.editor.section).into(),
            7 => self.picker.is_some().into(),
            8 => self.engine.waiting.into(),
            9 => self.banner().is_some().into(),
            10 => self.engine.current.as_ref().map_or(0, |c| c.program.pid as isize),
            11 => self.live_status().is_some().into(),
            _ => return None,
        })
    }

    fn frame(&mut self, ui: &mut Ui) {
        if self.picker.is_some() {
            self.picker_frame(ui);
            return;
        }
        ui.block_page(!self.panels.is_empty());
        let tabs = self.tabs();
        let at = tabs.iter().position(|t| *t == self.tab).unwrap_or(0);
        let names: Vec<&str> = tabs.iter().map(|t| t.name()).collect();
        let news = self.updater.news().map(|_| tabs.len() - 1).filter(|i| *i != at);
        let p = ui.colors();
        let hit = ui.tabs(TABS, rect(12.0, 4.0, DESIGN.0 - 24.0, NAV_H - 4.0), &names, at, news);
        ui.divider(0.0, NAV_H, DESIGN.0);

        let view = rect(0.0, NAV_H + 1.0, DESIGN.0, ui.bounds().h - NAV_H - 1.0);
        ui.scroll(PAGE, view, |ui, b| {
            let mut y = b.y + 15.0;
            if let Some(text) = self.banner() {
                let r = rect(widgets::LEFT_X, y, widgets::WIDE, BANNER_H);
                ui.c.fill_round(r, 8.0, p.surface2);
                ui.c.stroke_round(r, 8.0, p.warning, 1.0);
                ui.c.fill_circle(r.x + 20.0, r.y + r.h / 2.0, 4.0, p.warning);
                ui.text_cut(&text, rect(r.x + 36.0, r.y, r.w - 52.0, r.h), Font::Body, p.text, LEFT);
                ui.track(r);
                y += BANNER_H + 12.0;
            }
            match self.tab {
                Tab::Games => self.games_page(ui, y),
                Tab::Videos => self.videos_page(ui, y),
                Tab::Filter => self.filter_page(ui, y),
                Tab::Options => self.options_page(ui, y),
                Tab::About => self.about_page(ui, y),
            }
            if matches!(self.tab, Tab::Games | Tab::Videos | Tab::Filter) {
                let player = self.tab == Tab::Videos || (self.tab == Tab::Filter && self.editor.is_video());
                widgets::key_hints(ui, y + widgets::FOOTER, player, &self.data.keys);
            }
            y + widgets::FOOTER + 58.0 - b.y
        });
        if !self.panels.is_empty() {
            self.panel_frame(ui);
        }
        if let Some(i) = hit {
            self.set_tab(tabs[i]);
        }
    }

    fn event(&mut self, host: &'static Host, event: Event) {
        match event {
            Event::Command(OPEN) | Event::SecondStart | Event::TrayClick => host.show(),
            Event::Command(QUIT | portable::CMD_EXIT) => host.exit(),
            Event::Command(id) if filter::PRESET_COMMANDS.contains(&id) && self.panels.is_empty() => {
                self.preset_command(id);
                host.repaint();
            }
            Event::Close => self.close(),
            Event::Escape => {
                if self.picker.is_some() {
                    self.close_picker();
                } else if !self.panels.is_empty() {
                    self.close_panel();
                }
            }
            Event::TrayMenu => {
                let open = Item { main: true, ..Item::new(OPEN, "Open Phosphor") };
                match host.menu(&[open, Item::line(), Item::new(QUIT, "Quit Phosphor")]) {
                    Some(OPEN) => host.show(),
                    Some(QUIT) => host.exit(),
                    _ => {}
                }
            }
            Event::Timer(editor::SAVE_TIMER) => {
                self.commit();
                // The sample picture waited for the slider.
                host.repaint();
            }
            Event::Timer(engine::LOOK_TIMER) => self.look_later(),
            Event::Activated => {
                if !self.takes_files
                    && let Some(w) = host.main_window()
                {
                    self.takes_files = true;
                    // SAFETY: our own window.
                    unsafe { DragAcceptFiles(w, true) };
                }
                self.look_again();
            }
            Event::Hidden => {
                self.commit();
                self.capture = None;
                self.samples.clear();
            }
            Event::Posted(update::CHANGED, _) => {
                if self.updater.changed(host) {
                    self.updater.restart(host);
                }
            }
            Event::Posted(engine::FOREGROUND, w) => self.on_foreground(HWND(std::ptr::without_provenance_mut(w))),
            Event::Posted(engine::ENDED, pid) => self.on_ended(pid as u32),
            Event::Posted(engine::MODULE, value) => self.on_module(value),
            Event::Posted(engine::LIBRARY, _) => self.on_library(),
            Event::Message { msg: MSG_GAME_EVENT, wp, lp } => {
                if let Some(event) = GameEvent::from_number(lp.cast_unsigned()) {
                    self.on_game_event(wp as u32, event);
                }
            }
            Event::Message { msg: WM_DISPLAYCHANGE, .. } => self.restore_hdr(),
            Event::Message { msg: WM_DROPFILES, wp, .. } => {
                let files = dropped(HDROP(std::ptr::without_provenance_mut(wp)));
                if self.picker.is_none() && self.panels.is_empty() {
                    self.drop_files(&files);
                }
            }
            Event::Exit => {
                self.commit();
                self.stop_engine();
            }
            _ => {}
        }
    }
}

fn dropped(drop: HDROP) -> Vec<std::path::PathBuf> {
    // SAFETY: Windows made this for us; the buffers' lengths go with them, and it is freed once.
    unsafe {
        let count = DragQueryFileW(drop, u32::MAX, None).min(200);
        let files = (0..count).map(|i| {
            let mut name = vec![0u16; DragQueryFileW(drop, i, None) as usize + 1];
            let n = DragQueryFileW(drop, i, Some(&mut name)) as usize;
            std::ffi::OsString::from_wide(name.get(..n).unwrap_or_default()).into()
        });
        let files = files.collect();
        DragFinish(drop);
        files
    }
}

fn main() {
    let args: Vec<_> = std::env::args_os().skip(1).take(2).collect();
    if let [mode, pid] = args.as_slice()
        && mode == "--hdr-guard"
    {
        let settings = appkit::sys::exe_path().with_file_name("Data").join(INFO.settings_file);
        if let Some(pid) = pid.to_str().and_then(|p| p.parse().ok()) {
            hdr::guard(pid, &INFO.mutex(), &settings);
        }
        return;
    }
    let hooks = Hooks { valid: data::valid, look: data::look, revert: data::gather_for_uninstall };
    let Some(started) = portable::start(&INFO, hooks) else {
        return;
    };
    let options =
        Options { design: DESIGN, forward: &[MSG_GAME_EVENT, WM_DISPLAYCHANGE, WM_DROPFILES], ..Options::default() };
    window::run(&INFO, options, |host| {
        let updater = Updater::new(host, &started.home);
        let mut app = Phosphor {
            host,
            engine: Engine::new(&started.home.dir),
            data: Data::new(started.home, started.store, started.settings),
            editor: Editor::new(DEFAULTS),
            presets: Presets::default(),
            updater,
            tab: Tab::Games,
            page: 0,
            panels: Vec::new(),
            picker: None,
            samples: Samples::default(),
            suggested: Vec::new(),
            try_after: false,
            capture: None,
            capture_note: String::new(),
            scroll_to_selected: false,
            takes_files: false,
        };
        if started.restored.is_some()
            && let Some(folder) = app.data.came_back()
        {
            let text = format!(
                "The settings you brought back kept game profiles on another computer. To use that folder again, choose it in \
                 Options.\n{folder}"
            );
            app.say("Your profiles are now on this PC", &text);
        }
        app.load_edit();
        host.tray_icon(INFO.name);
        app.start_engine();
        if !(started.autostart && app.data.choices.start_in_tray) {
            host.show();
        }
        app
    });
}
