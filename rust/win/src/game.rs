//! The filter's state in a running game: its settings, shortcuts, the app's changes, and what the app and Flatline are
//! told. Used by the Vulkan layer, the Direct3D and OpenGL module and the screen copy. All of it runs on the game's
//! present path, so a frame costs a few memory reads and key states: no files, no waiting, no threads.

use std::sync::atomic::{AtomicBool, AtomicI32, AtomicU32, AtomicU64, Ordering::*};
use std::sync::{Mutex, MutexGuard, OnceLock};
use std::time::{Duration, Instant};

use phosphor_core::control::{CONTROL_NAME, ControlBlock, GameEvent, MSG_GAME_EVENT, Target};
use phosphor_core::hotkeys::{Hotkey, Hotkeys};
use phosphor_core::params::{BarFinder, FieldClock, Frame, Live, Params, finds_bars};
use phosphor_core::profiles::{VideoSwitches, is_screen_copy};
use phosphor_core::settings::{EXPERIMENTAL, Settings};
use phosphor_core::status::{self, Api, Hdr, Output, Status, StatusBlock};
use phosphor_core::{VERSION, ini};
use windows::Win32::Foundation::{HWND, LPARAM, WPARAM};
use windows::Win32::System::Threading::GetCurrentProcessId;
use windows::Win32::UI::Input::KeyboardAndMouse::GetAsyncKeyState;
use windows::Win32::UI::WindowsAndMessaging::{GetForegroundWindow, GetWindowThreadProcessId, IsWindow, PostMessageW};

use crate::log;
use crate::places::{exe_name, folders};
use crate::shared::Shared;

const MASKS: [&str; 4] = ["off", "aperture grille", "slot mask", "shadow mask"];

pub struct Game {
    look: Mutex<Look>,
    turn: Mutex<Turn>,
    /// One for each size of window the game shows, the one used last at the end.
    bars: Mutex<[(u32, u32, BarFinder); 4]>,
    loaded_at: Instant,
    /// The game this process stands in for (`act_for`), 0: itself.
    stand_in: AtomicU32,
    /// Shortcuts also count while this process has the focus, 0: none.
    shortcut_process: AtomicU32,
    enabled: AtomicBool,
    /// The compare shortcut is held.
    comparing: AtomicBool,
    /// Anti-cheat came up in the game: the filter stays off.
    out: AtomicBool,
    /// The mask picked with the shortcut, -1: the settings' own.
    mask: AtomicI32,
    oled_care: AtomicBool,
    output: AtomicU32,
    hdr: AtomicU32,
    /// Goes up when the filter should be built anew.
    epoch: AtomicU32,
    frames: AtomicU64,
    /// 480i: which lines the next frame shows, and how many pairs were shown.
    field: AtomicI32,
    field_pairs: AtomicU32,
    probed: AtomicBool,
    no_probe: AtomicBool,
}

struct Look {
    exe: String,
    /// A player on the Videos tab, or the screen copy: follows the shared video look.
    video: bool,
    /// Settings of its own, saved or not: changes to the defaults leave it alone.
    own: bool,
    settings: Settings,
}

/// What only the presenting thread uses. A game may present from several, so it is behind a lock.
struct Turn {
    hotkeys: Hotkeys,
    held: [bool; 5],
    status: Option<Shared<StatusBlock>>,
    /// The app's block, `None` until the app has been open.
    control: Option<Shared<ControlBlock>>,
    generation: u32,
    app_open: bool,
    /// The window of an app that ended without clearing it (a crash).
    dead_window: u32,
    /// The filter is off because the app is closed.
    off_for_quit: bool,
    started: bool,
    gpu_ms: f64,
    gpu_samples: u32,
    average: Option<f32>,
    shown: u64,
    last_report: Instant,
    last_tick: Instant,
    field_clock: FieldClock,
    field_time: Instant,
    field_changes: u32,
}

/// The game's HDR settings.
#[derive(Clone, Copy, PartialEq, Debug)]
pub struct HdrSettings {
    pub on: bool,
    /// What the person said the game shows: 0 nothing, 1 HDR10, 2 SDR.
    pub answer: i32,
    pub white: f32,
}

fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

/// This process's game. The first call reads its settings. Never freed: a game may present while it exits.
pub fn game() -> &'static Game {
    static GAME: OnceLock<Game> = OnceLock::new();
    GAME.get_or_init(|| {
        let look = Look::of(exe_name());
        let ini = folders().read_settings();
        let enabled = look.settings.enabled;
        log!(
            "Phosphor {VERSION} loaded. Filter {}. Source {} lines. Settings: {}",
            on_off(enabled),
            look.settings.source_lines,
            folders().settings.display()
        );
        let now = Instant::now();
        Game {
            look: Mutex::new(look),
            turn: Mutex::new(Turn {
                hotkeys: Hotkeys::from_ini(&ini),
                held: [false; 5],
                status: None,
                control: None,
                generation: 0,
                app_open: false,
                dead_window: 0,
                off_for_quit: false,
                started: false,
                gpu_ms: 0.0,
                gpu_samples: 0,
                average: None,
                shown: 0,
                last_report: now,
                last_tick: now,
                field_clock: FieldClock::default(),
                field_time: now,
                field_changes: 0,
            }),
            bars: Mutex::default(),
            loaded_at: now,
            stand_in: AtomicU32::new(0),
            shortcut_process: AtomicU32::new(0),
            enabled: AtomicBool::new(enabled),
            comparing: AtomicBool::new(false),
            out: AtomicBool::new(false),
            mask: AtomicI32::new(-1),
            oled_care: AtomicBool::new(ini::value(&ini, "app", "oled_care") != "0"),
            output: AtomicU32::new(Output::None as u32),
            hdr: AtomicU32::new(Hdr::Off as u32),
            epoch: AtomicU32::new(1),
            frames: AtomicU64::new(0),
            field: AtomicI32::new(0),
            field_pairs: AtomicU32::new(0),
            probed: AtomicBool::new(false),
            no_probe: AtomicBool::new(false),
        }
    })
}

fn on_off(on: bool) -> &'static str {
    if on { "on" } else { "off" }
}

impl Look {
    fn of(exe: &str) -> Look {
        Look { exe: exe.to_string(), video: folders().is_video_player(exe), own: has_own(exe), settings: folders().load(exe) }
    }
}

fn has_own(exe: &str) -> bool {
    folders().profile(&folders().read_settings(), exe).is_file()
}

/// `[app] test.filter_without_app`: the automated tests run games without the app.
fn runs_without_app() -> bool {
    ini::value(&folders().read_settings(), "app", "test.filter_without_app") == "1"
}

fn window(handle: u32) -> HWND {
    HWND(handle as i32 as isize as *mut _)
}
fn is_window(handle: u32) -> bool {
    // SAFETY: only asks Windows whether the number is a window.
    handle != 0 && unsafe { IsWindow(Some(window(handle))) }.as_bool()
}

fn down(key: u32) -> bool {
    // SAFETY: reads a key's state.
    unsafe { GetAsyncKeyState(key as i32) < 0 }
}
/// The shortcut's key is down with exactly its modifiers.
fn held(shortcut: Hotkey) -> bool {
    shortcut.key() != 0 && down(shortcut.key()) && [down(0x11), down(0x12), down(0x10)] == shortcut.ctrl_alt_shift()
}

impl Game {
    /// The person's on/off state; off while the compare shortcut is held.
    pub fn enabled(&self) -> bool {
        self.enabled.load(Relaxed) && !self.comparing.load(Relaxed) && !self.out.load(Relaxed)
    }
    pub fn settings(&self) -> Settings {
        lock(&self.look).settings
    }
    pub fn hdr(&self) -> HdrSettings {
        let s = &lock(&self.look).settings;
        HdrSettings { on: s.hdr_output, answer: s.hdr_game, white: s.hdr_white }
    }
    /// The program whose settings apply.
    pub fn exe(&self) -> String {
        lock(&self.look).exe.clone()
    }
    fn pid(&self) -> u32 {
        match self.stand_in.load(Relaxed) {
            // SAFETY: gives a number.
            0 => unsafe { GetCurrentProcessId() },
            pid => pid,
        }
    }
    /// What the status block says about the game's picture.
    pub fn set_output(&self, output: Output) {
        self.output.store(output as u32, Relaxed);
    }
    /// Once per present, after `before_frame`, in APIs that can do HDR (Direct3D 11 and 12).
    pub fn set_hdr(&self, hdr: Hdr) {
        self.hdr.store(hdr as u32, Relaxed);
    }
    pub fn set_shortcut_process(&self, pid: u32) {
        self.shortcut_process.store(pid, Relaxed);
    }

    /// The screen copy: draw for an old game from now on, with its settings, status block and shortcuts, as if this
    /// process were the game; `None` goes back to the video look. No frame may be drawn meanwhile.
    pub fn act_for(&self, game: Option<(&str, u32)>) {
        let (exe, pid) = game.unwrap_or((exe_name(), 0));
        let mut turn = lock(&self.turn);
        if self.stand_in.load(Relaxed) == pid {
            // Back in the same game: a change sent while nothing was drawn may be lost, so ask for it.
            if pid != 0 {
                turn.tell_app(GameEvent::Started, pid);
            }
            return;
        }
        let look = Look::of(exe);
        log!("Screen copy: settings of {exe}.");
        self.enabled.store(look.settings.enabled, Relaxed);
        *lock(&self.look) = look;
        self.stand_in.store(pid, Relaxed);
        self.mask.store(-1, Relaxed);
        self.comparing.store(false, Relaxed);
        turn.off_for_quit = false;
        turn.status = None;
        turn.started = false; // the next frame opens the new status block and tells the app
        *lock(&self.bars) = Default::default();
    }

    /// Once per present, before drawing: the app's changes and the shortcuts. The first call opens the status block and
    /// tells the app that this game runs with Phosphor.
    pub fn before_frame(&self, api: Api) {
        self.frames.fetch_add(1, Relaxed);
        let mut turn = lock(&self.turn);
        if EXPERIMENTAL {
            self.next_field(&mut turn);
        }
        if !turn.started {
            turn.started = true;
            turn.hotkeys = Hotkeys::from_ini(&folders().read_settings());
            let pid = self.pid();
            turn.status = Shared::create(&status::name(pid));
            if let Some(s) = &turn.status {
                s.init(api, pid);
            }
            turn.open_control();
            if self.enabled.load(Relaxed) && !turn.app_running() && !runs_without_app() {
                self.enabled.store(false, Relaxed);
                turn.off_for_quit = true;
                log!("Filter waiting: Phosphor isn't running. It switches on when Phosphor opens.");
            }
            self.tell_switches(&turn, GameEvent::Started);
        } else if let Some(s) = &turn.status
            && s.api() != Some(api)
        {
            s.set_api(api); // an emulator that switched renderers
        }
        self.check_app(&mut turn, false);
        self.take_change(&mut turn);
        self.shortcuts(&mut turn);
        if !matches!(api, Api::D3D11 | Api::D3D12) {
            self.set_hdr(if self.hdr().on { Hdr::Unsupported } else { Hdr::Off });
        }
    }

    /// Once per present, after drawing. `gpu_ms`: what the filter cost, when known.
    pub fn after_frame(&self, drawing: bool, gpu_ms: Option<f64>) {
        let lines = lock(&self.look).settings.source_lines;
        let mask = self.mask_now();
        let mut turn = lock(&self.turn);
        let turn = &mut *turn;
        if let Some(ms) = gpu_ms.filter(|ms| ms.is_finite() && *ms >= 0.0) {
            turn.gpu_ms += ms;
            turn.gpu_samples += 1;
        }
        turn.shown += 1;
        let now = Instant::now();
        let average = (turn.gpu_samples > 0).then(|| (turn.gpu_ms / f64::from(turn.gpu_samples)) as f32);
        if now - turn.last_report >= Duration::from_secs(10) {
            if let Some(ms) = average {
                turn.average = average;
                log!("Filter cost: {ms:.3} ms per frame on the GPU (average of {} frames).", turn.gpu_samples);
            }
            turn.gpu_ms = 0.0;
            turn.gpu_samples = 0;
            turn.last_report = now;
        }
        if let Some(block) = &turn.status {
            block.write(&Status {
                pid: self.pid(),
                enabled: drawing || self.comparing.load(Relaxed),
                gpu_ms: average.or(turn.average).filter(|_| drawing),
                source_lines: lines,
                frames: turn.shown,
                filter_on: self.enabled.load(Relaxed),
                mask,
                output: Output::from_number(self.output.load(Relaxed)),
                hdr: Hdr::from_number(self.hdr.load(Relaxed)),
            });
        }
        // Once a second: find an app that opened after the game, and let it refresh its status line.
        if now - turn.last_tick >= Duration::from_secs(1) {
            turn.last_tick = now;
            turn.open_control();
            self.check_app(turn, true);
            turn.tell_app(GameEvent::Tick, self.pid());
        }
    }

    /// The filter runs only while the app is open: quitting it switches the filter off in running games, opening it
    /// again restores it. `full` also notices an app that ended without saying so.
    fn check_app(&self, turn: &mut Turn, full: bool) {
        let Some(control) = &turn.control else { return };
        let out = control.stay_out.load(Relaxed);
        if out != 0 && out == self.pid() && !self.out.swap(true, Relaxed) {
            log!("Filter off: anti-cheat started in this game.");
        }
        let w = control.window.load(Acquire);
        if full && w != 0 && w != turn.dead_window && !is_window(w) {
            turn.dead_window = w;
        }
        let open = w != 0 && w != turn.dead_window;
        if open == turn.app_open {
            return;
        }
        turn.app_open = open;
        if open {
            if std::mem::take(&mut turn.off_for_quit) && !self.enabled.swap(true, Relaxed) {
                self.epoch.fetch_add(1, Relaxed);
                log!("Filter back on: Phosphor is open again.");
            }
        } else if runs_without_app() {
            log!("Phosphor was closed; the filter stays (test setting).");
        } else if self.enabled.swap(false, Relaxed) {
            turn.off_for_quit = true;
            log!("Filter off: Phosphor was closed.");
        }
    }

    /// Settings the app changed. One memory read per present when there are none.
    fn take_change(&self, turn: &mut Turn) {
        let Some(change) = turn.control.as_ref().and_then(|c| c.poll(turn.generation)) else { return };
        turn.generation = change.generation;
        for (i, key) in change.hotkeys.all().into_iter().enumerate().filter(|(_, k)| k.0 != 0) {
            *turn.hotkeys.slot(i) = key;
        }
        self.oled_care.store(change.oled_care, Relaxed);
        let mut look = lock(&self.look);
        let was_on = match change.target {
            // Rare.
            Target::Everyone => {
                let fresh = Look::of(&look.exe);
                std::mem::replace(&mut *look, fresh).settings.enabled
            }
            Target::Defaults if !look.video && !look.own => {
                std::mem::replace(&mut look.settings, change.settings).enabled
            }
            Target::Video if look.video => {
                // The look's own switch reaches players and the screen copy only while theirs is on. The app writes the
                // file before it sends.
                let on = VideoSwitches::read(&folders().read_settings());
                look.settings = change.settings;
                look.settings.enabled &= if is_screen_copy(&look.exe) { on.screen } else { on.players };
                self.enabled.load(Relaxed)
            }
            // The app shows what the shortcut did, so what it sends for this game always wins.
            Target::Game { own, .. } if change.target.is_game(&look.exe) => {
                look.settings = change.settings;
                look.own = own;
                self.enabled.load(Relaxed)
            }
            _ => return,
        };
        let on = look.settings.enabled;
        drop(look);
        self.mask.store(-1, Relaxed);
        if on != was_on {
            self.enabled.store(on, Relaxed);
            turn.off_for_quit = false;
            if on {
                self.epoch.fetch_add(1, Relaxed); // a pass that gave up gets a fresh start
            }
            log!("Filter {} (Phosphor app).", on_off(on));
        }
    }

    /// The mask in use: the shortcut's, else the settings'.
    fn mask_now(&self) -> i32 {
        Some(self.mask.load(Relaxed)).filter(|m| *m >= 0).unwrap_or_else(|| lock(&self.look).settings.mask)
    }
    /// Tells the app, with the switches as they are now.
    fn tell_switches(&self, turn: &Turn, event: GameEvent) {
        if let Some(block) = &turn.status {
            block.write_switches(self.enabled.load(Relaxed), self.mask_now());
        }
        turn.tell_app(event, self.pid());
    }

    fn has_focus(&self) -> bool {
        let mut pid = 0;
        // SAFETY: `pid` outlives the call; a window that is gone leaves it 0.
        unsafe { GetWindowThreadProcessId(GetForegroundWindow(), Some(&mut pid)) };
        // SAFETY: gives a number.
        pid != 0 && (pid == unsafe { GetCurrentProcessId() } || pid == self.shortcut_process.load(Relaxed))
    }

    fn shortcuts(&self, turn: &mut Turn) {
        let keys = turn.hotkeys;
        let mut pressed = [false; 5];
        for (i, key) in [keys.reload, keys.toggle, keys.mask, keys.preset_prev, keys.preset_next].into_iter().enumerate() {
            let now = held(key);
            pressed[i] = now && !turn.held[i];
            turn.held[i] = now;
        }
        if pressed.contains(&true) && !self.has_focus() {
            pressed = [false; 5];
        }
        self.comparing.store(self.enabled.load(Relaxed) && held(keys.compare) && self.has_focus(), Relaxed);
        let [reload, toggle, mask, prev, next] = pressed;
        if toggle {
            let on = !self.enabled.fetch_xor(true, Relaxed);
            turn.off_for_quit = false; // the person chose: opening the app doesn't change it
            log!("Filter {} (shortcut {}).", on_off(on), keys.toggle.name());
        }
        if mask {
            let to = (self.mask_now() + 1).rem_euclid(4);
            self.mask.store(to, Relaxed);
            log!("Mask: {} (shortcut).", MASKS[to as usize]);
        }
        if reload {
            turn.hotkeys = Hotkeys::from_ini(&folders().read_settings());
            let fresh = {
                let mut look = lock(&self.look);
                look.settings = folders().load(&look.exe);
                look.settings
            };
            self.mask.store(-1, Relaxed);
            self.epoch.fetch_add(1, Relaxed);
            log!("Settings reloaded and filter restarted (shortcut). Source {} lines, mask {}.", fresh.source_lines, fresh.mask);
        }
        if toggle || mask || reload {
            self.tell_switches(turn, GameEvent::Hotkey);
        }
        // The app picks the preset and sends its look like any change, which also works in exclusive full screen.
        if prev || next {
            log!("{} preset (shortcut).", if next { "Next" } else { "Previous" });
            turn.tell_app(if next { GameEvent::PresetNext } else { GameEvent::PresetPrev }, self.pid());
        }
    }

    fn next_field(&self, turn: &mut Turn) {
        let now = Instant::now();
        let since = (now - turn.field_time).as_secs_f64();
        turn.field_time = now;
        let field = turn.field_clock.next(since);
        let before = self.field.swap(field, Relaxed);
        self.field_pairs.store(turn.field_clock.pairs(), Relaxed);
        if (before != 0) != (field != 0) && turn.field_changes < 20 && self.settings().interlaced {
            turn.field_changes += 1;
            log!(
                "480i: {}.",
                if field == 0 { "the game is too slow, every line in every frame" } else { "every other line each frame" }
            );
        }
    }

    /// The numbers both passes need for a frame.
    pub fn params(&self, frame: Frame) -> Params {
        let settings = self.settings();
        let bars = *lock(&self.bars);
        let bars = bars.iter().find(|b| (b.0, b.1) == (frame.width, frame.height)).map(|b| b.2).unwrap_or_default();
        Params::new(
            &settings,
            frame,
            Live {
                frame: self.frames.load(Relaxed),
                mask: Some(self.mask.load(Relaxed)).filter(|m| *m >= 0),
                oled_minutes: self.oled_care.load(Relaxed).then(|| self.loaded_at.elapsed().as_secs() / 60),
                bars: (!self.no_probe.load(Relaxed)).then_some(&bars),
                field: self.field.load(Relaxed),
                field_pairs: self.field_pairs.load(Relaxed),
            },
        )
    }

    /// Whether this present should copy a few lines of the frame to look for black bars: every 5th while the picture
    /// shape is Auto. An odd number, so that two windows taking turns both get theirs.
    pub fn wants_probe(&self) -> bool {
        self.enabled.load(Relaxed) && self.frames.load(Relaxed).is_multiple_of(5) && finds_bars(&self.settings())
    }
    /// The brightness of `PROBE_LINES` columns and rows of a frame, a few frames later.
    pub fn feed_probe(&self, width: u32, height: u32, cols: &[u8], rows: &[u8]) {
        let mut all = lock(&self.bars);
        // Two windows of different sizes don't start each other's search over.
        let at = all.iter().position(|b| (b.0, b.1) == (width, height)).unwrap_or_else(|| {
            all[0] = (width, height, BarFinder::default());
            0
        });
        all[at..].rotate_left(1);
        let bars = &mut all[3].2;
        let before = bars.bars();
        bars.feed(width, height, cols, rows);
        let [x, y] = bars.bars();
        if before != [x, y] {
            log!("Picture area: {}x{} inside {width}x{height} (Auto shape).", width - 2 * x, height - 2 * y);
        }
    }
    /// The first probe a pass takes.
    pub fn probe_started(&self, api: &str) {
        if !self.probed.swap(true, Relaxed) {
            log!("{api}: Auto picture shape, looking for black bars around the picture.");
        }
    }
    /// A pass that can't take probes: the picture then fills the frame.
    pub fn no_probe(&self, api: &str) {
        if !self.no_probe.swap(true, Relaxed) {
            log!("{api}: the Auto picture shape can't look for black bars here; the picture fills the frame.");
        }
    }
}

impl Turn {
    /// Opens the app's block if the app is running.
    fn open_control(&mut self) {
        if self.control.is_some() {
            return;
        }
        self.control = Shared::<ControlBlock>::open(CONTROL_NAME).filter(|c| c.is_ours());
        if let Some(c) = &self.control {
            // The files are current now, so only later changes count.
            self.generation = c.generation();
            self.app_open = false; // `check_app` then sees the app as just opened
        }
    }
    fn app_running(&self) -> bool {
        self.control.as_ref().is_some_and(|c| is_window(c.window.load(Acquire)))
    }
    /// Never waits for the app.
    fn tell_app(&self, event: GameEvent, pid: u32) {
        let w = self.control.as_ref().map_or(0, |c| c.window.load(Acquire));
        if w != 0 {
            // SAFETY: posts two numbers; a window that is gone makes the call fail, nothing more.
            let _ = unsafe { PostMessageW(Some(window(w)), MSG_GAME_EVENT, WPARAM(pid as usize), LPARAM(event as isize)) };
        }
    }
}

/// A pass that failed (a swap chain made anew in the background, video memory short for a moment) tries again by itself:
/// after the reload shortcut or the app's switch, or after 240 presents, then after ever longer waits. No timers.
#[derive(Default)]
pub struct Retry {
    epoch: u32,
    frame: u64,
    tries: u32,
}
impl Retry {
    pub fn failed(&mut self, what: &str) {
        self.epoch = game().epoch.load(Relaxed);
        self.frame = game().frames.load(Relaxed);
        self.tries += 1;
        log!("{what}; frames pass through for now. Phosphor tries again by itself, or press the reload shortcut.");
    }
    /// Asked once per present after a failure.
    pub fn ready(&mut self) -> bool {
        if self.epoch != game().epoch.load(Relaxed) {
            self.tries = 0;
            log!("Restarting the filter.");
            true
        } else if game().frames.load(Relaxed) - self.frame > 240 << self.tries.saturating_sub(1).min(6) {
            log!("Trying the filter again (attempt {}).", self.tries + 1);
            true
        } else {
            false
        }
    }
}
