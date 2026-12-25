//! Phosphor's window. It finds the running game, keeps the settings, and gets the filter into the game.
#![windows_subsystem = "windows"]

mod data;
mod detect;
mod editor;
mod engine;
mod hdr;
mod loader;
mod players;
mod presets;

use appkit::AppInfo;
use appkit::portable::{self, Hooks};
use appkit::sys::Wide;
use appkit::ui::Ui;
use appkit::update::{self, Updater};
use appkit::window::{self, App, Event, Host, Options};
use phosphor_core::control::{GameEvent, MSG_GAME_EVENT};
use windows::Win32::Foundation::{CloseHandle, HWND};
use windows::Win32::System::Threading::{OpenMutexW, SYNCHRONIZATION_SYNCHRONIZE};
use windows::Win32::UI::WindowsAndMessaging::{WM_DISPLAYCHANGE, WM_DROPFILES};

use crate::data::{DEFAULTS, Data};
use crate::editor::Editor;
use crate::engine::Engine;
use crate::presets::Presets;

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
        "+Presets\\Downloaded\\*.*|presets",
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

pub struct Phosphor {
    host: &'static Host,
    data: Data,
    editor: Editor,
    engine: Engine,
    presets: Presets,
    updater: Updater,
}

impl App for Phosphor {
    fn frame(&mut self, _ui: &mut Ui) {}

    fn event(&mut self, host: &'static Host, event: Event) {
        match event {
            Event::Close | Event::Command(portable::CMD_EXIT) => host.exit(),
            Event::SecondStart | Event::TrayClick => host.show(),
            Event::Posted(update::CHANGED, _) => {
                if self.updater.changed(host) {
                    self.updater.restart(host);
                }
            }
            Event::Posted(engine::FOREGROUND, w) => self.on_foreground(HWND(std::ptr::without_provenance_mut(w))),
            Event::Posted(engine::ENDED, pid) => self.on_ended(pid as u32),
            Event::Posted(engine::MODULE, value) => self.on_module(value),
            Event::Message { msg: MSG_GAME_EVENT, wp, lp } => {
                if let Some(event) = GameEvent::from_number(lp.cast_unsigned()) {
                    self.on_game_event(wp as u32, event);
                }
            }
            Event::Message { msg: WM_DISPLAYCHANGE, .. } => self.restore_hdr(),
            Event::Exit => {
                self.commit();
                self.stop_engine();
            }
            _ => {}
        }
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
    let hooks = Hooks { valid: data::valid, look: data::look, revert: |_| Ok(()) };
    let Some(started) = portable::start(&INFO, hooks) else {
        return;
    };
    let options =
        Options { design: (840.0, 706.0), forward: &[MSG_GAME_EVENT, WM_DISPLAYCHANGE, WM_DROPFILES], ..Options::default() };
    window::run(&INFO, options, |host| {
        let updater = Updater::new(host, &started.home);
        let mut app = Phosphor {
            host,
            engine: Engine::new(&started.home.dir),
            data: Data::new(started.home, started.store, started.settings),
            editor: Editor::new(DEFAULTS),
            presets: Presets::default(),
            updater,
        };
        app.load_edit();
        app.start_engine();
        if !(started.autostart && app.data.choices.start_in_tray) {
            host.show();
        }
        app
    });
}
