//! What the Games tab says about the running program.

use crate::hotkeys::Hotkeys;
use crate::program::Program;
use crate::settings::EXPERIMENTAL;
use crate::status::{Api, Hdr, Output, Status};
use crate::text::{file_name, fixed};

/// The color of the dot and the status line.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Tone {
    #[default]
    Plain,
    Good,
    Warn,
    Bad,
}

/// How far the Direct3D and OpenGL module got in this program.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Module {
    #[default]
    NotTried,
    Loading,
    Loaded,
    /// With Windows' error number.
    Failed(u32),
}

/// Everything the card depends on.
#[derive(Clone, Copy)]
pub struct Facts<'a> {
    pub program: &'a Program,
    pub name: &'a str,
    pub listed: bool,
    /// From the filter in the game, once it reports, with the API it runs in.
    pub status: Option<(Status, Option<Api>)>,
    pub keys: &'a Hotkeys,
    pub module: Module,
    /// The module or its helper isn't next to the app.
    pub files_missing: bool,
    /// The program started after Phosphor was switched on for it, so the Vulkan loader knew.
    pub started_after: bool,
    /// Another program's settings for the Vulkan loader are in the way (Vulkan Configurator).
    pub loader_taken: bool,
    /// "Old games" is on in Options.
    pub old_games: bool,
    /// OLEDTextFix runs: it redraws the screen over windowed games and softens the mask.
    pub text_fix: bool,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Card {
    pub name: String,
    pub detail: String,
    pub status: String,
    pub tone: Tone,
    /// "Use Phosphor in this game" can be clicked. It always can to switch it off.
    pub can_switch: bool,
}

pub const NO_GAME: [&str; 2] = ["No game running", "Start a game and Phosphor finds it. Keep Phosphor open while you play."];
const LEGACY: &str = "Phosphor can't filter DirectX 8 or older games directly. Set up DXVK or dgVoodoo2 for this game first. \
                      README.txt shows how.";
const VULKAN_32: &str = "Phosphor can't filter this game in Vulkan mode. If the game's settings offer DirectX or OpenGL, \
                         switch to that and restart the game.";
const OLD_FILTER: &str = "This game still has the filter from before the update. Restart the game to use the new one.";
const RESTART: &str = "Restart the game to load the filter.";

/// An old game the screen copy may filter: Phosphor is on for it and never goes into it.
pub fn copies(p: &Program, listed: bool, old_games: bool) -> bool {
    EXPERIMENTAL && old_games && listed && p.old_game() && p.anti_cheat.is_none() && p.readable && !p.module
}

/// Why the module didn't start.
pub fn module_error(code: u32) -> String {
    const ACCESS_DENIED: u32 = 5;
    const MOD_NOT_FOUND: u32 = 126;
    const WAIT_TIMEOUT: u32 = 258;
    match code {
        ACCESS_DENIED => "Windows blocked it. Try running Phosphor as administrator".into(),
        MOD_NOT_FOUND => "the game refused the filter. Restart the game and try again".into(),
        WAIT_TIMEOUT => "the game didn't respond. Restart the game and try again".into(),
        _ => format!("error {code}. Restart the game and try again"),
    }
}

fn legacy_help(f: &Facts) -> String {
    let p = f.program;
    if !EXPERIMENTAL || !p.old_game() {
        LEGACY.into()
    } else if !f.old_games {
        format!("{LEGACY} Or try Options, Old games (test).")
    } else if p.module {
        // The module went in before "Old games" was on.
        "Restart the game to start the filter.".into()
    } else {
        "Turn on “Use Phosphor in this game” below to filter it through a screen copy.".into()
    }
}

impl Card {
    pub fn new(f: &Facts) -> Card {
        let p = f.program;
        let mut detail = file_name(&p.path).to_string();
        let mut add = |api: &str| detail += &format!("   ·   {api}");
        // Games with anti-cheat, protected ones: the switch can only go off.
        let mut can_switch = true;
        let (tone, status) = if let Some(what) = p.anti_cheat {
            can_switch = f.listed;
            (Tone::Bad, format!("{what} found. Phosphor stays out of games with anti-cheat."))
        } else if p.other_phosphor {
            (Tone::Warn, "Your installed Phosphor is in this game. Close both, then open only the one you want to use.".into())
        } else if let Some((status, api)) = &f.status {
            if copies(p, f.listed, f.old_games) {
                add(&format!("{}, screen copy", p.api_name().unwrap_or_default()));
            } else if let Some(api) = api {
                add(api.name());
            }
            running(f, status, *api)
        } else if !p.readable {
            can_switch = f.listed;
            (Tone::Bad, "Phosphor can't look inside this game. It runs as administrator or is protected.".into())
        } else if p.is_32bit && p.vulkan && !p.by_module() {
            can_switch = f.listed;
            (Tone::Plain, VULKAN_32.into())
        } else {
            if let Some(api) = p.api_name() {
                add(api);
            }
            if f.listed { waiting(f) } else { (Tone::Plain, not_listed(f)) }
        };
        Card { name: f.name.to_string(), detail, status, tone, can_switch }
    }
}

/// Phosphor isn't on for the program.
fn not_listed(f: &Facts) -> String {
    let p = f.program;
    if p.by_layer() {
        "Turn on “Use Phosphor in this game” below, then restart the game.".into()
    } else if p.legacy_only() {
        legacy_help(f)
    } else if p.by_module() {
        "Turn on “Use Phosphor in this game” below to start the filter.".into()
    } else {
        "Turn on “Use Phosphor in this game” below to try the filter. It works with Vulkan, OpenGL and DirectX 9 to 12 games."
            .into()
    }
}

/// Phosphor is on for the game and the filter hasn't reported yet.
fn waiting(f: &Facts) -> (Tone, String) {
    let p = f.program;
    if p.by_layer() {
        return if !f.started_after {
            (Tone::Warn, RESTART.into())
        } else if f.loader_taken {
            (Tone::Bad, "Vulkan Configurator is blocking Phosphor. Close it, then restart the game.".into())
        } else {
            (Tone::Bad, "The filter didn't load. The game may ship an old Vulkan loader. See phosphor.log.".into())
        };
    }
    if let Module::Failed(code) = f.module {
        return (Tone::Bad, format!("Phosphor couldn't start in this game: {}.", module_error(code)));
    }
    if f.files_missing {
        let text = "Some Phosphor files are missing. Unzip everything from the download into one folder, then start Phosphor \
                    again.";
        return (Tone::Bad, text.into());
    }
    // A module that is in the game and says nothing this version understands.
    if p.module && f.module == Module::NotTried {
        return (Tone::Warn, OLD_FILTER.into());
    }
    let text = if copies(p, true, f.old_games) {
        "The filter starts when the game is in front and fills the screen.".into()
    } else if p.legacy_only() {
        legacy_help(f)
    } else if p.by_module() {
        "Starting the filter…".into()
    } else {
        "Waiting for the game to start…".into()
    };
    (Tone::Plain, text)
}

/// The filter is in the game and reports.
fn running(f: &Facts, st: &Status, api: Option<Api>) -> (Tone, String) {
    if !f.listed {
        return (Tone::Warn, "Removed. The filter stays until the game closes.".into());
    }
    if st.output == Output::NotSupported {
        let can_hdr = EXPERIMENTAL && matches!(api, Some(Api::D3D11 | Api::D3D12));
        let text = match st.hdr {
            _ if !can_hdr => "HDR is on in this game. Phosphor's filter works with SDR games only for now.",
            Hdr::Ask => {
                "Phosphor can't tell if this game is in HDR. Pick \"On, HDR game\" or \"On, SDR game\" under CRT filter, \
                 Picture, HDR."
            }
            Hdr::Off => "HDR is on in this game. To filter it, turn on HDR under CRT filter, Picture (experimental).",
            _ => "This game's HDR format isn't one Phosphor can filter.",
        };
        return (Tone::Warn, text.into());
    }
    if !st.filter_on {
        let key = f.keys.toggle.name();
        return (Tone::Plain, format!("Filter off. Turn it on with the switch on the right, or press {key} in game."));
    }
    if !st.enabled && st.output == Output::Filtered && st.frames > 0 {
        // On, set up before, but the last frames passed through: the filter is being rebuilt or gave up.
        let key = f.keys.reload.name();
        let text = format!("The filter isn't showing right now. Phosphor retries by itself; press {key} in game to restart it.");
        return (Tone::Warn, text);
    }
    let mut text = match st.gpu_ms {
        Some(ms) if st.output == Output::Filtered => format!("Filter on ({} ms per frame).", fixed(ms, 2)),
        _ => "Filter on.".to_string(),
    };
    text += match st.hdr {
        Hdr::Active => " HDR on.",
        Hdr::Waiting => " HDR starts when the game resizes its picture: press Alt+Enter twice if it doesn't.",
        Hdr::Game => " The game's own HDR (experimental).",
        Hdr::NotThisGame if EXPERIMENTAL => " Phosphor can't show this game in HDR. If the game has its own HDR, turn that on.",
        Hdr::NotThisGame => " Phosphor can't show this game in HDR.",
        Hdr::Unsupported => " HDR works in DirectX 11 and 12 games only.",
        Hdr::Off | Hdr::Ask => "",
    };
    if api != Some(Api::Vulkan) {
        text += " Keep Phosphor open while you play.";
    }
    if f.text_fix && !f.program.fullscreen {
        text += " OLEDTextFix softens the CRT mask in windowed games. Press Ctrl+Alt+F to pause it while you play.";
        return (Tone::Warn, text);
    }
    (Tone::Good, text)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn status() -> Status {
        Status {
            pid: 1,
            enabled: true,
            gpu_ms: Some(0.125),
            source_lines: 240,
            frames: 9,
            filter_on: true,
            mask: 1,
            output: Output::Filtered,
            hdr: Hdr::Off,
        }
    }

    #[test]
    fn says_what_the_person_can_do() {
        let keys = Hotkeys::default();
        let game = |f: fn(&mut Program)| {
            let mut p = Program { path: "C:\\Games\\g.exe".into(), readable: true, d3d11: true, ..Program::default() };
            f(&mut p);
            p
        };
        let check = |p: Program, change: fn(&mut Facts), tone: Tone, status: &str, can: bool| {
            let mut f = Facts {
                program: &p,
                name: "G",
                listed: true,
                status: None,
                keys: &keys,
                module: Module::Loading,
                files_missing: false,
                started_after: true,
                loader_taken: false,
                old_games: false,
                text_fix: false,
            };
            change(&mut f);
            let c = Card::new(&f);
            assert!(c.status.contains(status), "{:?} should say {status:?}", c.status);
            assert_eq!((c.tone, c.can_switch), (tone, can), "{}", c.status);
            c
        };
        let with = |change: fn(&mut Status)| {
            let mut s = status();
            change(&mut s);
            s
        };
        let plain = game(|_| ());
        let c = check(plain.clone(), |_| (), Tone::Plain, "Starting the filter", true);
        assert_eq!(c.detail, "g.exe   ·   DirectX 11");
        check(plain.clone(), |f| f.listed = false, Tone::Plain, "below to start the filter", true);
        check(plain.clone(), |f| f.module = Module::Failed(5), Tone::Bad, "as administrator.", true);
        check(game(|p| p.module = true), |f| f.module = Module::NotTried, Tone::Warn, "before the update", true);
        check(plain.clone(), |f| f.files_missing = true, Tone::Bad, "Unzip everything", true);
        check(game(|p| p.anti_cheat = Some("BattlEye")), |f| f.listed = false, Tone::Bad, "BattlEye found", false);
        check(game(|p| p.anti_cheat = Some("BattlEye")), |_| (), Tone::Bad, "BattlEye found", true);
        check(game(|p| p.readable = false), |f| f.listed = false, Tone::Bad, "administrator", false);
        check(game(|p| p.other_phosphor = true), |_| (), Tone::Warn, "installed Phosphor", true);
        let vulkan = game(|p| (p.d3d11, p.vulkan) = (false, true));
        check(vulkan.clone(), |f| f.listed = false, Tone::Plain, "then restart the game", true);
        check(vulkan.clone(), |f| f.started_after = false, Tone::Warn, "Restart", true);
        check(vulkan.clone(), |f| f.loader_taken = true, Tone::Bad, "Vulkan Configurator", true);
        check(vulkan.clone(), |_| (), Tone::Bad, "old Vulkan loader", true);
        check(Program { is_32bit: true, ..vulkan }, |f| f.listed = false, Tone::Plain, "in Vulkan mode", false);
        let old = game(|p| (p.d3d11, p.legacy) = (false, true));
        check(old.clone(), |_| (), Tone::Plain, "dgVoodoo2", true);
        check(old.clone(), |f| (f.old_games, f.listed) = (true, false), Tone::Plain, "screen copy", true);
        check(old, |f| f.old_games = true, Tone::Plain, "fills the screen", true);
        check(game(|p| p.d3d11 = false), |_| (), Tone::Plain, "Waiting for the game", true);

        // Reporting games.
        let c = check(plain.clone(), |f| f.status = Some((status(), Some(Api::D3D11))), Tone::Good, "Filter on (0.13 ms", true);
        assert!(c.status.ends_with("Keep Phosphor open while you play."));
        let mut f = Facts {
            program: &plain,
            name: "G",
            listed: true,
            status: Some((status(), Some(Api::Vulkan))),
            keys: &keys,
            module: Module::Loaded,
            files_missing: false,
            started_after: true,
            loader_taken: false,
            old_games: false,
            text_fix: false,
        };
        assert_eq!(Card::new(&f).status, "Filter on (0.13 ms per frame).");
        f.text_fix = true;
        assert_eq!(Card::new(&f).tone, Tone::Warn);
        for (s, api, tone, says) in [
            (with(|s| s.filter_on = false), Api::D3D9, Tone::Plain, "press Ctrl+F10"),
            (with(|s| s.enabled = false), Api::D3D9, Tone::Warn, "isn't showing right now"),
            (with(|s| s.hdr = Hdr::Waiting), Api::D3D11, Tone::Good, "Alt+Enter"),
            (with(|s| s.output = Output::NotSupported), Api::Vulkan, Tone::Warn, "SDR games only"),
            (with(|s| (s.output, s.hdr) = (Output::NotSupported, Hdr::Ask)), Api::D3D12, Tone::Warn, "can't tell"),
            (with(|s| s.output = Output::NotSupported), Api::D3D12, Tone::Warn, "turn on HDR under"),
        ] {
            f = Facts { status: Some((s, Some(api))), text_fix: false, ..f };
            let c = Card::new(&f);
            assert!(c.status.contains(says), "{} should say {says}", c.status);
            assert_eq!(c.tone, tone);
        }
    }
}
