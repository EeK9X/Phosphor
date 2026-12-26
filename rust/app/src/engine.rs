//! What Phosphor does while its window is closed: notices the game that runs, gets the filter into it, follows what the
//! filter reports, and puts back what it changed in Windows. No timers: Windows tells it about new windows in front and
//! ended programs, and the filter posts its own news.

use std::cell::OnceCell;
use std::collections::HashMap;
use std::ffi::c_void;
use std::os::windows::io::OwnedHandle;
use std::path::{Path, PathBuf};
use std::process::{Child, Command};
use std::sync::OnceLock;

use appkit::fsx;
use appkit::sys::{self, Wide};
use appkit::window::Sender;
use phosphor_core::card::{self, Card, Module};
use phosphor_core::control::{CONTROL_NAME, ControlBlock, GameEvent, MSG_SCREEN_GAME, SCREEN_CLASS, Target};
use phosphor_core::game_filter;
use phosphor_core::games::GameList;
use phosphor_core::ini;
use phosphor_core::library;
use phosphor_core::profiles::SCREEN_EXE;
use phosphor_core::program::Program;
use phosphor_core::settings::Settings;
use phosphor_core::status::{self, Api, Hdr, Status, StatusBlock};
use phosphor_core::suggest::{self, Console, SuggestList};
use phosphor_core::text::{file_name, lower};
use phosphor_win::places::{anti_cheat, is_remote};
use phosphor_win::shared::Shared;
use phosphor_win::{handle, inject};
use windows::Win32::Foundation::{HANDLE, HWND, INVALID_HANDLE_VALUE};
use windows::Win32::System::Threading::{INFINITE, RegisterWaitForSingleObject, UnregisterWaitEx, WT_EXECUTEONLYONCE};
use windows::Win32::UI::Accessibility::{HWINEVENTHOOK, SetWinEventHook, UnhookWinEvent};
use windows::Win32::UI::WindowsAndMessaging::{
    EVENT_SYSTEM_FOREGROUND, FindWindowExW, GetForegroundWindow, HWND_MESSAGE, OBJID_WINDOW, WINEVENT_OUTOFCONTEXT, WINEVENT_SKIPOWNPROCESS, WM_CLOSE,
};

use crate::data::VIDEO;
use crate::{NORMAL_MUTEX, Phosphor, detect, hdr, is_open, loader, players};

/// Numbers other threads send the app.
pub const FOREGROUND: u32 = 1;
pub const ENDED: u32 = 2;
pub const MODULE: u32 = 3;
pub const LIBRARY: u32 = 4;
pub const LOOK_TIMER: u32 = 2;
/// Milliseconds until the next look at a program in front that shows no sign of a game yet, the last one first.
const LOOKS: [u32; 4] = [20_000, 8000, 3000, 1000];

static SENDER: OnceLock<Sender> = OnceLock::new();

pub fn post(what: u32, value: usize) {
    if let Some(s) = SENDER.get() {
        s.send(what, value);
    }
}

/// Tells when a process ends, on one of Windows' own waiting threads.
struct ExitWait {
    wait: HANDLE,
    _process: OwnedHandle,
}

impl ExitWait {
    fn new(pid: u32) -> Option<ExitWait> {
        unsafe extern "system" fn ended(pid: *mut c_void, _: u8) {
            post(ENDED, pid as usize);
        }
        let process = detect::open_to_wait(pid)?;
        let mut wait = HANDLE::default();
        // SAFETY: the process handle outlives the wait, and the pointer is only a number.
        unsafe {
            let pid = std::ptr::without_provenance(pid as usize);
            RegisterWaitForSingleObject(&mut wait, handle(&process), Some(ended), Some(pid), INFINITE, WT_EXECUTEONLYONCE)
                .ok()?;
        }
        Some(ExitWait { wait, _process: process })
    }
}

impl Drop for ExitWait {
    fn drop(&mut self) {
        // SAFETY: our own wait, ended once. It waits for a call that runs, which only posts a number.
        unsafe { _ = UnregisterWaitEx(self.wait, Some(INVALID_HANDLE_VALUE)) };
    }
}

/// The game the Games tab shows.
pub struct Current {
    pub program: Program,
    /// What the filter in it last said.
    pub status: Option<(Status, Option<Api>)>,
    block: Option<Shared<StatusBlock>>,
    _wait: Option<ExitWait>,
}

impl Current {
    fn read(&mut self) {
        if self.block.is_none() {
            self.block = Shared::open(&status::name(self.program.pid));
        }
        // A block that can't be read this moment keeps the last answer.
        match &self.block {
            Some(b) => self.status = b.read().map(|s| (s, b.api())).or(self.status),
            None => self.status = None,
        }
    }
}

/// Phosphor's other files, those that are there.
struct Files {
    module: Option<PathBuf>,
    /// The 32-bit module, and the helper that loads it.
    module32: Option<(PathBuf, PathBuf)>,
    screen: Option<PathBuf>,
    manifest: PathBuf,
}

pub struct Engine {
    control: Option<Shared<ControlBlock>>,
    pub current: Option<Current>,
    files: Files,
    /// One of Phosphor's files wasn't there at the start.
    pub missing: bool,
    /// The module in each program it was sent to, by process number and start time.
    modules: Vec<(u32, u64, Module)>,
    /// Video players' processes: news from their filter isn't about a game.
    player_processes: Vec<(u32, u64)>,
    /// Players seen running that aren't on the list.
    pub seen_players: Vec<String>,
    /// Listed games and players with anti-cheat next to them.
    pub guarded: Vec<String>,
    /// Phosphor couldn't tell the Vulkan loader about its layer.
    pub loader_error: Option<String>,
    /// Another program's file for the loader is there.
    pub loader_other: Option<&'static str>,
    /// The installed version is open, so this one does nothing.
    pub waiting: bool,
    screen: Option<Child>,
    /// The old game the screen copy was told to filter.
    screen_game: u32,
    /// The current game's screen, when HDR is on there because of Phosphor.
    hdr_screen: String,
    hdr_wanted: bool,
    hdr_guard: Option<Child>,
    /// The console section whose look the current emulator shows.
    console: String,
    suggest: OnceCell<SuggestList>,
    /// What exe files say about themselves.
    descriptions: std::cell::RefCell<HashMap<String, Option<String>>>,
    hook: HWINEVENTHOOK,
    closing: bool,
    looks_left: usize,
}

impl Engine {
    pub fn new(folder: &std::path::Path) -> Engine {
        let there = |name: &str| Some(folder.join(name)).filter(|f| f.is_file());
        Engine {
            missing: crate::INFO.shipped.iter().any(|(name, text)| text.is_empty() && there(name).is_none()),
            control: None,
            current: None,
            files: Files {
                module: there("phosphor_rust_dx.dll"),
                module32: there("phosphor_rust_dx32.dll").zip(there("phosphor_rust_load32.exe")),
                screen: there(SCREEN_EXE),
                manifest: folder.join("phosphor_rust_layer.json"),
            },
            modules: Vec::new(),
            player_processes: Vec::new(),
            seen_players: Vec::new(),
            guarded: Vec::new(),
            loader_error: None,
            loader_other: None,
            waiting: false,
            screen: None,
            screen_game: 0,
            hdr_screen: String::new(),
            hdr_wanted: false,
            hdr_guard: None,
            console: String::new(),
            suggest: OnceCell::new(),
            descriptions: Default::default(),
            hook: HWINEVENTHOOK::default(),
            closing: false,
            looks_left: 0,
        }
    }
    pub fn has_screen_copy(&self) -> bool {
        self.files.screen.is_some()
    }
    /// The list of presets for consoles changed.
    pub fn forget_suggestions(&mut self) {
        self.suggest = OnceCell::new();
    }
    fn module(&self, p: &Program) -> Module {
        self.modules.iter().find(|(pid, created, _)| (*pid, *created) == (p.pid, p.created)).map_or(Module::NotTried, |m| m.2)
    }
    fn is_player_process(&self, pid: u32) -> bool {
        self.player_processes.iter().any(|&(id, created)| id == pid && detect::started(pid) == Some(created))
    }
    fn screen_window() -> Option<HWND> {
        let class = Wide::new(SCREEN_CLASS);
        // SAFETY: a text that ends with a zero; only looks for a window.
        unsafe { FindWindowExW(Some(HWND_MESSAGE), None, class.p(), None).ok() }
    }
    fn screen_running(&mut self) -> bool {
        self.screen.as_mut().is_some_and(|c| matches!(c.try_wait(), Ok(None)))
    }
    fn stop_screen(&mut self) {
        let Some(mut child) = self.screen.take() else { return };
        self.screen_game = 0;
        if let Some(w) = Self::screen_window() {
            sys::post(w, WM_CLOSE, 0, 0);
        }
        // Then it is ended if it hasn't closed after 2 seconds.
        for _ in 0..100 {
            if !matches!(child.try_wait(), Ok(None)) {
                return;
            }
            std::thread::sleep(std::time::Duration::from_millis(20));
        }
        _ = child.kill();
    }
    fn stop_guard(&mut self) {
        if let Some(mut guard) = self.hdr_guard.take() {
            _ = guard.kill();
        }
    }
}

/// A listed or known player is never the game the Games tab shows, unless it was added as a game.
fn is_player_app(games: &GameList, players: &GameList, path: &str) -> bool {
    !games.has(path) && (players.has(path) || players::player(path).is_some())
}

/// The settings section of a program.
pub fn section_for(path: &str) -> String {
    lower(file_name(path))
}

impl Phosphor {
    pub fn start_engine(&mut self) {
        _ = SENDER.set(self.host.sender());
        self.engine.control = Shared::create(CONTROL_NAME);
        if let Some(c) = &self.engine.control {
            c.init();
            // Windows keeps window numbers within 32 bits.
            c.window.store(self.host.hidden_window().0 as usize as u32, std::sync::atomic::Ordering::Release);
        }
        // SAFETY: called back on this thread, from its message loop.
        self.engine.hook = unsafe {
            let flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
            SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, None, Some(foreground_changed), 0, 0, flags)
        };
        self.restore_hdr();
        self.engine.waiting = is_open(NORMAL_MUTEX);
        self.push_live();
        if !self.data.choices.players_on() && !self.data.players.is_empty() {
            // Players that still have the filter stay without it.
            self.push(&Target::Video, &self.data.load(VIDEO));
        }
        self.apply_games();
        self.rescan();
        self.scan_players();
    }

    /// The app ends, or Windows does.
    pub fn stop_engine(&mut self) {
        let e = &mut self.engine;
        e.closing = true;
        if let Some(c) = &e.control {
            c.window.store(0, std::sync::atomic::Ordering::Release);
        }
        // SAFETY: our own hook.
        unsafe { _ = UnhookWinEvent(e.hook) };
        e.stop_screen();
        e.current = None;
        e.hdr_screen.clear();
        loader::remove(&self.data.home.data);
        self.restore_hdr();
    }

    pub fn push(&self, target: &Target, s: &Settings) {
        if let Some(c) = &self.engine.control {
            c.send(target, s, &self.data.keys, self.data.choices.oled_care);
        }
    }

    /// The installed version opened or closed. True when that changed something.
    pub fn check_normal(&mut self) -> bool {
        let open = is_open(NORMAL_MUTEX);
        if open == self.engine.waiting {
            return false;
        }
        self.engine.waiting = open;
        self.apply_games();
        self.host.repaint();
        true
    }

    // ---- names and consoles ----

    /// The name saved with the game, else the exe's own, the window's title, the file name.
    pub fn game_name(&self, path: &str, title: &str) -> String {
        if let Some(n) = self.data.games.name(path) {
            return n.to_string();
        }
        let mut known = self.engine.descriptions.borrow_mut();
        if let Some(d) = known.entry(path.to_string()).or_insert_with(|| detect::description(path)) {
            return d.clone();
        }
        if !title.is_empty() && title.chars().count() <= 60 { title.to_string() } else { stem(path).to_string() }
    }

    pub fn suggestions(&self) -> &SuggestList {
        self.engine.suggest.get_or_init(|| {
            let file = self.data.folders.presets.join(library::FOLDER).join(suggest::FILE);
            SuggestList::newest(fsx::read_limited(&file, 1 << 20).ok().and_then(|b| SuggestList::parse(&b).ok()))
        })
    }
    /// The console a program runs, and whether each of its consoles has settings of its own.
    pub fn console_of(&self, p: &Program) -> (Option<&Console>, bool) {
        let m = self.suggestions().find(&suggest::Facts { path: &p.path, core: p.core.as_deref(), legacy_api: p.legacy });
        (m.console, m.per_console)
    }
    /// The settings section a running program uses.
    pub fn section_of(&self, p: &Program) -> String {
        match self.console_of(p) {
            (Some(c), true) => suggest::section_name(file_name(&p.path), &c.id),
            _ => section_for(&p.path),
        }
    }

    // ---- the lists, for the Vulkan loader ----

    /// The lists or a switch changed.
    pub fn apply_games(&mut self) {
        self.editor.summaries.clear();
        self.data.save_lists();
        let data = &self.data;
        self.engine.loader_error = None;
        if self.engine.waiting {
            loader::remove(&data.home.data);
        } else {
            // Players that use Vulkan (mpv can) get the layer like games do.
            let players = data.players.paths().filter(|_| data.choices.players_on());
            // Nothing is loaded into a program with anti-cheat, also when it got it after it was added. One on another
            // computer isn't looked at here: the layer does that itself.
            let guarded = |p: &str| !is_remote(Path::new(p)) && anti_cheat(Path::new(p)).is_some();
            let (guarded, programs): (Vec<&str>, Vec<&str>) = data.games.paths().chain(players).partition(|p| guarded(p));
            self.engine.guarded = guarded.into_iter().map(String::from).collect();
            if let Err(e) = loader::apply(&data.home.data, &self.engine.files.manifest, programs.into_iter()) {
                self.engine.loader_error =
                    Some(format!("Vulkan games won't get the filter: Windows didn't save the setting for them ({e})."));
            }
        }
        self.engine.loader_other = loader::other(&self.data.home.data);
        self.sync_screen();
    }

    /// The players list or one of its switches changed.
    pub fn apply_players(&mut self) {
        self.commit();
        self.apply_games();
        self.push(&Target::Video, &self.data.load(VIDEO));
        self.scan_players();
        self.host.repaint();
    }

    // ---- the running game ----

    fn is_player(&self, path: &str) -> bool {
        self.data.choices.players_on() && self.data.players.has(path)
    }
    fn has_status(pid: u32) -> bool {
        Shared::<StatusBlock>::open(&status::name(pid)).is_some()
    }

    /// How likely a program is the game the person means; 0: not a game.
    fn score(&self, p: &Program) -> u32 {
        let d = &self.data;
        if is_player_app(&d.games, &d.players, &p.path) {
            return 0;
        }
        game_filter::score(&game_filter::Facts {
            filtered: Self::has_status(p.pid),
            listed: d.games.has(&p.path),
            not_game: game_filter::is_not_game(&p.path, detect::windows_folder(), &d.choices.not_game_names),
            vulkan_or_d3d12: p.vulkan || p.d3d12,
            other_api: p.d3d11 || p.d3d10 || p.opengl || p.d3d9 || p.legacy,
            fullscreen: p.fullscreen,
            emulator: game_filter::is_emulator(&p.path),
            evidence: p.evidence,
        })
    }

    pub fn clear_current(&mut self) {
        self.engine.current = None;
        self.engine.console.clear();
        // Also tries again to turn HDR off where Windows refused before.
        self.engine.hdr_wanted = true;
        self.sync_hdr();
        self.sync_screen();
    }

    /// A listed game runs with anti-cheat that wasn't there when the Vulkan loader got its list. Where the files around
    /// it show it, the list leaves it out from now on. Where only the running game does, it leaves Phosphor's list too,
    /// because a look at its files before the next start wouldn't find it. Its settings stay.
    fn leave_to_anti_cheat(&mut self, p: &Program) {
        if p.anti_cheat.is_none() {
            return;
        }
        if let Some(c) = &self.engine.control {
            c.stay_out.store(p.pid, std::sync::atomic::Ordering::Release); // the filter may be in it already
        }
        let guarded = |app: &Self| app.engine.guarded.iter().any(|g| g.eq_ignore_ascii_case(&p.path));
        if guarded(self) || !(self.data.games.has(&p.path) || self.data.players.has(&p.path)) {
            return;
        }
        self.apply_games(); // looks again
        if !guarded(self) {
            self.data.games.remove(&p.path);
            self.data.players.remove(&p.path);
            self.apply_games();
        }
    }

    fn set_current(&mut self, p: Program) {
        self.leave_to_anti_cheat(&p);
        let same = self.engine.current.as_ref().is_some_and(|c| (c.program.pid, c.program.created) == (p.pid, p.created));
        let path = p.path.clone();
        match &mut self.engine.current {
            Some(c) if same => c.program = p,
            _ => {
                self.clear_current();
                let wait = ExitWait::new(p.pid);
                self.engine.current = Some(Current { program: p, status: None, block: None, _wait: wait });
            }
        }
        self.read_status();
        // Started with other capitals than the listed path: list that one too, so the loader finds it next time.
        let games = &mut self.data.games;
        if self.engine.current.as_ref().is_some_and(|c| c.program.readable) && games.has(&path) && !games.has_exact(&path) {
            games.add(&path, "", now());
            self.apply_games();
        }
        self.load_module();
        self.sync_screen();
        if !same && self.may_change_game() && self.data.games.has(&path) {
            let section = self.engine.current.as_ref().map(|c| self.section_of(&c.program)).unwrap_or_default();
            self.select(&section, &path);
        }
        self.sync_console();
        self.host.repaint();
    }

    /// Open panels and "Pick over the game" stay about the game they were opened for.
    fn may_change_game(&self) -> bool {
        self.panels.is_empty() && self.picker.is_none()
    }

    fn read_status(&mut self) {
        if let Some(c) = &mut self.engine.current {
            c.read();
        }
        self.sync_hdr();
    }

    /// The status of the game whose settings are shown.
    pub fn live_status(&self) -> Option<Status> {
        let c = self.engine.current.as_ref()?;
        let shown = self.data.games.has(&c.program.path) && self.editor.section == self.section_of(&c.program);
        c.status.map(|s| s.0).filter(|_| shown)
    }
    /// The settings shown belong to the running game.
    pub fn selected_runs(&self) -> bool {
        self.engine.current.as_ref().is_some_and(|c| c.program.path.eq_ignore_ascii_case(&self.editor.path))
    }

    /// Looks at everything again.
    pub fn rescan(&mut self) {
        if let Some(pid) = self.engine.current.as_ref().map(|c| c.program.pid) {
            if let Some(fresh) = detect::inspect(pid, detect::main_window(pid)).filter(|p| self.score(p) > 0) {
                self.set_current(fresh);
                return;
            }
            self.clear_current();
        }
        let mut best: Option<(u32, Program)> = None;
        for p in detect::with_windows() {
            if self.is_player(&p.path) {
                self.load_in_player(&p);
            }
            let score = self.score(&p);
            if score > best.as_ref().map_or(0, |b| b.0) {
                best = Some((score, p));
            }
        }
        if let Some((_, p)) = best {
            self.set_current(p);
        }
        self.host.repaint();
    }

    /// Another program's window came to the front.
    pub fn on_foreground(&mut self, window: HWND) {
        self.engine.looks_left = LOOKS.len();
        self.look_at(window);
    }

    /// A game's window can be there before the game loads Direct3D, OpenGL or Vulkan: a few more looks at it.
    pub fn look_later(&mut self) {
        self.host.timer(LOOK_TIMER, 0, 0);
        // SAFETY: no requirements.
        self.look_at(unsafe { GetForegroundWindow() });
    }

    fn look_at(&mut self, window: HWND) {
        let pid = detect::process_of(window);
        if pid == 0 || self.engine.current.as_ref().is_some_and(|c| c.program.pid == pid) {
            return;
        }
        if !detect::is_app_window(window) {
            return;
        }
        let Some(p) = detect::inspect(pid, Some(window)) else { return };
        self.check_normal();
        if is_player_app(&self.data.games, &self.data.players, &p.path) {
            if self.is_player(&p.path) {
                self.load_in_player(&p);
            } else {
                self.note_player(&p.path);
            }
            return;
        }
        // A game Phosphor is on for stays shown until another one comes up; any other program gives way to the one in
        // front.
        let shown = self.engine.current.as_ref().map_or(0, |c| self.score(&c.program));
        let score = self.score(&p);
        if game_filter::follow(shown, score) {
            self.set_current(p);
        } else if score == 0
            && !game_filter::is_not_game(&p.path, detect::windows_folder(), &self.data.choices.not_game_names)
            && let Some(next) = self.engine.looks_left.checked_sub(1)
        {
            self.engine.looks_left = next;
            self.host.timer(LOOK_TIMER, LOOKS[next], LOOKS[next] / 4);
        }
    }

    pub fn on_ended(&mut self, pid: u32) {
        let Some(c) = self.engine.current.as_ref().filter(|c| c.program.pid == pid) else { return };
        let program = section_for(&c.program.path);
        self.clear_current();
        self.drop_unsaved(&program);
        self.rescan();
    }

    /// The filter in a game says something.
    pub fn on_game_event(&mut self, pid: u32, event: GameEvent) {
        let Some(c) = self.engine.current.as_ref().filter(|c| c.program.pid == pid) else {
            // Another game keeps running while this one is shown, or a video player.
            let shown = self.engine.current.as_ref().is_some_and(|c| c.status.is_some());
            if (event == GameEvent::Tick && shown) || self.engine.is_player_process(pid) {
                return;
            }
            let Some(p) = detect::inspect(pid, detect::main_window(pid)) else { return };
            if is_player_app(&self.data.games, &self.data.players, &p.path) {
                self.remember_player(&p);
            } else {
                self.set_current(p);
            }
            return;
        };
        match event {
            GameEvent::PresetPrev | GameEvent::PresetNext => {
                let (section, path) = (self.section_of(&c.program), c.program.path.clone());
                let shown = self.editor.section == section;
                if self.may_change_game() || (shown && self.panels.is_empty()) {
                    if !shown {
                        self.select(&section, &path);
                    }
                    self.step_preset(event == GameEvent::PresetNext);
                }
                return;
            }
            GameEvent::Started if self.is_copied(&c.program) => {
                // The screen copy starts with the saved settings: send what the app shows, unsaved changes too.
                let s = self.settings_of(&self.section_of(&c.program));
                self.push(&Target::Game { exe: section_for(&c.program.path), own: self.has_own(&self.section_of(&c.program)) }, &s);
            }
            _ => {}
        }
        self.read_status();
        let Some(c) = &self.engine.current else { return };
        // RetroArch's title names the core it runs: a new title can be a new console.
        if event == GameEvent::Tick && c.program.window != 0 && self.console_of(&c.program).1 {
            let window = HWND(std::ptr::without_provenance_mut(c.program.window));
            if detect::window_title(window) != c.program.title
                && let Some(fresh) = detect::inspect(pid, Some(window))
            {
                if let Some(c) = &mut self.engine.current {
                    c.program = fresh;
                }
                self.sync_console();
            }
        }
        if event == GameEvent::Hotkey
            && let Some(s) = self.live_status()
        {
            // Follow the shortcuts, so the next change in the app doesn't undo them.
            self.editor.now.enabled = s.filter_on;
            if (0..=3).contains(&s.mask) {
                self.editor.now.mask = s.mask;
            }
            self.write_edit();
        }
        self.host.repaint();
    }

    /// An emulator for many systems gets the look of the console it runs, sent when that changes.
    fn sync_console(&mut self) {
        let Some(c) = &self.engine.current else { return };
        if !self.console_of(&c.program).1 {
            return;
        }
        let (section, path) = (self.section_of(&c.program), c.program.path.clone());
        if section == self.engine.console {
            return;
        }
        let program = section_for(&path);
        // The game starts with the emulator's look, so only a console with its own, or one after it, needs anything.
        let own = |s: &str| !s.is_empty() && s != program && (self.data.has_profile(s) || self.editor.unsaved(s));
        if self.data.games.has(&path) && (own(&section) || own(&self.engine.console)) {
            self.push(&Target::Game { exe: program.clone(), own: self.has_own(&section) }, &self.settings_of(&section));
        }
        self.engine.console.clone_from(&section);
        if self.may_change_game()
            && self.editor.section != section && crate::editor::program_of(&self.editor.section) == program {
            self.select(&section, &path);
        }
    }

    // ---- getting the filter in ----

    /// The game is an old one, filtered through a copy of the screen.
    fn is_copied(&self, p: &Program) -> bool {
        card::copies(p, self.data.games.has(&p.path), self.data.choices.old_games)
    }

    /// The Direct3D and OpenGL module for the current game. One that hasn't loaded a graphics API yet gets it too: it
    /// waits inside.
    pub fn load_module(&mut self) {
        let Some(c) = &self.engine.current else { return };
        let p = &c.program;
        if self.data.games.has(&p.path) && c.status.is_none() && !self.is_copied(p) {
            let p = p.clone();
            self.start_module(&p);
        }
    }

    fn start_module(&mut self, p: &Program) {
        let e = &mut self.engine;
        // The layer comes with the loader. A game that also has Direct3D 12 gets the module too: it stands aside when
        // the layer is there (an NVIDIA Vulkan game presents through DXGI).
        let layer_only = p.vulkan && !p.d3d12 && !p.is_32bit;
        if e.waiting || layer_only || p.anti_cheat.is_some() || !p.readable || p.module || p.other_phosphor {
            return;
        }
        if matches!(e.module(p), Module::Loading | Module::Loaded) {
            return;
        }
        let (module, helper) = match (&e.files.module, &e.files.module32) {
            (_, Some((module, helper))) if p.is_32bit => (module.as_path().into(), Some(helper.as_path().into())),
            (Some(module), _) if !p.is_32bit => (module.as_path().into(), None),
            _ => return,
        };
        let pid = p.pid;
        let started = inject::load_later(pid, module, helper, move |r| {
            post(MODULE, pid as usize | (r.err().unwrap_or(0) as usize) << 32);
        });
        let state = if started { Module::Loading } else { Module::Failed(inject::INVALID_PARAMETER) };
        e.modules.retain(|m| m.0 != pid);
        if e.modules.len() >= 64 {
            e.modules.remove(0);
        }
        e.modules.push((pid, p.created, state));
    }

    pub fn on_module(&mut self, value: usize) {
        let (pid, error) = (value as u32, (value >> 32) as u32);
        for m in self.engine.modules.iter_mut().filter(|m| m.0 == pid && m.2 == Module::Loading) {
            m.2 = if error == 0 { Module::Loaded } else { Module::Failed(error) };
        }
        if let Some(c) = self.engine.current.as_mut().filter(|c| c.program.pid == pid) {
            if let Some(fresh) = detect::inspect(pid, detect::main_window(pid)) {
                c.program = fresh;
            }
            self.host.repaint();
        }
    }

    // ---- video players ----

    fn remember_player(&mut self, p: &Program) {
        let list = &mut self.engine.player_processes;
        list.retain(|(pid, _)| *pid != p.pid);
        if list.len() >= 32 {
            list.remove(0);
        }
        list.push((p.pid, p.created));
    }
    fn load_in_player(&mut self, p: &Program) {
        self.leave_to_anti_cheat(p);
        self.remember_player(p);
        if !Self::has_status(p.pid) {
            self.start_module(p);
        }
    }
    /// Listed players that run already.
    fn scan_players(&mut self) {
        if !self.data.choices.players_on() || self.data.players.is_empty() {
            return;
        }
        for p in detect::with_windows() {
            if self.is_player(&p.path) {
                self.load_in_player(&p);
            }
        }
    }
    fn note_player(&mut self, path: &str) {
        let seen = &mut self.engine.seen_players;
        if self.data.choices.videos && !self.data.players.has(path) && !seen.iter().any(|s| s.eq_ignore_ascii_case(path)) {
            if seen.len() >= 16 {
                seen.remove(0);
            }
            seen.push(path.to_string());
        }
    }
    /// Known players that are open now, for the Videos tab's suggestions.
    pub fn note_running_players(&mut self) {
        if !self.data.choices.videos {
            return;
        }
        for p in detect::with_windows() {
            if players::player(&p.path).is_some() && !self.data.games.has(&p.path) {
                self.note_player(&p.path);
            }
        }
    }

    // ---- the screen copy ----

    /// Runs the screen copy while its switch is on and has apps, or an old game needs it, and only then.
    pub fn sync_screen(&mut self) {
        let game = self.engine.current.as_ref().filter(|c| self.is_copied(&c.program)).map_or(0, |c| c.program.pid);
        let c = &self.data.choices;
        let apps = c.videos && c.screen && !self.data.screen_apps.is_empty();
        let e = &mut self.engine;
        if e.screen_game != 0
            && game == 0
            && let Some(cur) = e.current.as_mut().filter(|c| c.program.pid == e.screen_game)
        {
            // Switched off: the filter is gone at once.
            (cur.status, cur.block) = (None, None);
        }
        let want = (apps || game != 0) && !e.closing && !e.waiting;
        let Some(exe) = e.files.screen.clone().filter(|_| want) else {
            e.stop_screen();
            return;
        };
        if e.screen_running() {
            // No window yet: it still starts, and the next look at the game sends it.
            if game != e.screen_game
                && let Some(w) = Engine::screen_window()
                && sys::post(w, MSG_SCREEN_GAME, game as usize, 0)
            {
                e.screen_game = game;
            }
            return;
        }
        let mut cmd = Command::new(exe);
        cmd.arg("--parent").arg(std::process::id().to_string());
        if game != 0 {
            cmd.arg("--game").arg(game.to_string());
        }
        e.screen = cmd.spawn().ok();
        e.screen_game = if e.screen.is_some() { game } else { 0 };
    }

    // ---- Windows HDR ----

    /// Turns HDR off on every screen Phosphor turned it on for, except the current game's.
    pub fn restore_hdr(&mut self) {
        let note = hdr::parse_note(ini::value(&self.data.text, "app", hdr::NOTE));
        if !note.is_empty() {
            let before = note.len();
            let left = hdr::restore(note, &self.engine.hdr_screen);
            if left.len() != before {
                self.data.choose(hdr::NOTE, &left.join("|"));
            }
            if !left.is_empty() {
                self.start_guard();
                return;
            }
        }
        self.engine.stop_guard();
    }
    /// Turns HDR off after a crash: a second Phosphor that waits for this one to end.
    fn start_guard(&mut self) {
        if self.engine.hdr_guard.is_none() {
            let me = std::process::id().to_string();
            self.engine.hdr_guard = Command::new(sys::exe_path()).args(["--hdr-guard", &me]).spawn().ok();
        }
    }
    /// HDR goes on while a game that wants it runs. Does nothing while that stays the same.
    fn sync_hdr(&mut self) {
        let e = &mut self.engine;
        let state = e.current.as_ref().and_then(|c| c.status).map(|(s, _)| s.hdr);
        // `NotThisGame`: with HDR on, the game may offer its own, which the filter can take.
        let wanted = matches!(state, Some(Hdr::Active | Hdr::Waiting | Hdr::Game | Hdr::Ask | Hdr::NotThisGame));
        if wanted == e.hdr_wanted {
            return;
        }
        e.hdr_wanted = wanted;
        if !wanted {
            e.hdr_screen.clear();
            self.restore_hdr();
            return;
        }
        let Some(c) = &e.current else { return };
        let window = Some(c.program.window).filter(|w| *w != 0).map(|w| HWND(std::ptr::without_provenance_mut(w)));
        let screen = hdr::Screen::of(window.or_else(|| detect::main_window(c.program.pid)));
        e.hdr_screen = screen.name();
        self.restore_hdr();
        if screen.hdr_on() || !screen.supports_hdr() {
            return;
        }
        // The note first: a crash between the two is undone as well.
        let name = self.engine.hdr_screen.clone();
        let mut note = hdr::parse_note(ini::value(&self.data.text, "app", hdr::NOTE));
        if !note.contains(&name) {
            note.push(name.clone());
        }
        self.data.choose(hdr::NOTE, &note.join("|"));
        if hdr::set(&name, true) {
            self.start_guard();
        } else {
            note.retain(|n| *n != name);
            self.data.choose(hdr::NOTE, &note.join("|"));
        }
    }

    // ---- what the Games tab says ----

    /// The card's facts and texts, or `None` without a game.
    pub fn card(&self) -> Option<Card> {
        let c = self.engine.current.as_ref()?;
        let p = &c.program;
        let missing = if p.is_32bit { self.engine.files.module32.is_none() } else { self.engine.files.module.is_none() };
        Some(Card::new(&card::Facts {
            program: p,
            name: &self.game_name(&p.path, &p.title),
            listed: self.data.games.has(&p.path),
            status: c.status,
            keys: &self.data.keys,
            module: self.engine.module(p),
            files_missing: missing,
            started_after: p.created >= self.data.games.added(&p.path) && self.data.games.has_exact(&p.path),
            loader_taken: self.engine.loader_other.is_some(),
            old_games: self.data.choices.old_games,
            text_fix: detect::text_fix_running(),
        }))
    }
}

unsafe extern "system" fn foreground_changed(_: HWINEVENTHOOK, _: u32, w: HWND, object: i32, _: i32, _: u32, _: u32) {
    if object == OBJID_WINDOW.0 && !w.is_invalid() {
        post(FOREGROUND, w.0 as usize);
    }
}

pub fn stem(path: &str) -> &str {
    let name = file_name(path);
    name.rsplit_once('.').map_or(name, |(s, _)| s)
}

/// Windows' FILETIME, as the lists keep it.
pub fn now() -> u64 {
    const TO_1970: u64 = 11_644_473_600;
    let since = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default();
    (since.as_nanos() / 100) as u64 + TO_1970 * 10_000_000
}
