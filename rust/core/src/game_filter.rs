//! Which programs the Games tab treats as games. Flatline uses the same rules, so both apps agree:
//!   1. Games the person switched Phosphor on for are always games.
//!   2. The person's "Not a game" list, the list below and everything in the Windows folder never are.
//!   3. Anything else is judged by its graphics API and signs of a game.

use std::collections::BTreeSet;

use crate::text::file_name;

/// Wrong or missing names cost nothing: the program is then judged by its graphics API and signs of a game.
static NOT_GAMES: &[(&str, &[&str])] = &[
    (
        "Windows",
        &[
            "explorer.exe",
            "applicationframehost.exe",
            "searchhost.exe",
            "searchapp.exe",
            "startmenuexperiencehost.exe",
            "shellexperiencehost.exe",
            "textinputhost.exe",
            "lockapp.exe",
            "systemsettings.exe",
            "taskmgr.exe",
            "widgets.exe",
            "phoneexperiencehost.exe",
            "gamebar.exe",
            "gamebarftserver.exe",
            "xboxpcapp.exe",
            "xboxpcappft.exe",
            "gamelaunchhelper.exe",
            "winstore.app.exe",
            "notepad.exe",
            "mspaint.exe",
            "calculatorapp.exe",
            "photos.exe",
            "microsoft.photos.exe",
            "microsoft.media.player.exe",
            "video.ui.exe",
            "snippingtool.exe",
            "screenclippinghost.exe",
            "clipchamp.exe",
            "windowsterminal.exe",
            "wt.exe",
            "openconsole.exe",
            "conhost.exe",
            "powershell.exe",
            "pwsh.exe",
            "cmd.exe",
            "mstsc.exe",
            "onedrive.exe",
            "msedgewebview2.exe",
            "outlook.exe",
            "olk.exe",
            "hxoutlook.exe",
        ],
    ),
    (
        "Browsers",
        &[
            "chrome.exe",
            "msedge.exe",
            "firefox.exe",
            "brave.exe",
            "opera.exe",
            "vivaldi.exe",
            "arc.exe",
            "waterfox.exe",
            "librewolf.exe",
            "floorp.exe",
            "zen.exe",
            "thorium.exe",
            "chromium.exe",
            "iexplore.exe",
        ],
    ),
    (
        "Game launchers",
        &[
            "steam.exe",
            "steamwebhelper.exe",
            "epicgameslauncher.exe",
            "epicwebhelper.exe",
            "goggalaxy.exe",
            "galaxyclient.exe",
            "battle.net.exe",
            "eadesktop.exe",
            "origin.exe",
            "ubisoftconnect.exe",
            "upc.exe",
            "riotclientux.exe",
            "riotclientservices.exe",
            "itch.exe",
            "heroic.exe",
            "playnite.desktopapp.exe",
            "playnite.fullscreenapp.exe",
            "launchbox.exe",
            "bigbox.exe",
        ],
    ),
    (
        "Chat and calls",
        &[
            "discord.exe",
            "slack.exe",
            "teams.exe",
            "ms-teams.exe",
            "zoom.exe",
            "skype.exe",
            "whatsapp.exe",
            "telegram.exe",
            "signal.exe",
            "element.exe",
            "teamspeak.exe",
            "ts3client_win64.exe",
        ],
    ),
    (
        "Music and video",
        &[
            "spotify.exe",
            "itunes.exe",
            "applemusic.exe",
            "tidal.exe",
            "plex.exe",
            "plex htpc.exe",
            "foobar2000.exe",
            "musicbee.exe",
            "aimp.exe",
        ],
    ),
    (
        "Overlays, capture and system tools",
        &[
            "phosphor-rust.exe",
            "phosphor_rust_screen.exe",
            "msiafterburner.exe",
            "rtss.exe",
            "nvidia app.exe",
            "nvidia overlay.exe",
            "nvcontainer.exe",
            "nvcplui.exe",
            "nvidia broadcast.exe",
            "radeonsoftware.exe",
            "obs64.exe",
            "obs32.exe",
            "streamlabs obs.exe",
            "sharex.exe",
            "capframex.exe",
            "presentmon.exe",
            "lossless scaling.exe",
            "skif.exe",
            "phosphor.exe",
            "phosphor_screen.exe",
            "flatline.exe",
            "hwinfo64.exe",
            "wallpaper32.exe",
            "wallpaper64.exe",
            "lively.exe",
            "rainmeter.exe",
            "powertoys.exe",
            "displayfusion.exe",
            "signalrgb.exe",
            "icue.exe",
            "lghub.exe",
            "steelseriesgg.exe",
            "anydesk.exe",
            "teamviewer.exe",
            "parsecd.exe",
            "everything.exe",
            "oledtextfix.exe",
            "puretype.exe",
            "puretypeui.exe",
            "mactray.exe",
            "macloader.exe",
            "macloader64.exe",
            "macwiz.exe",
        ],
    ),
    (
        "Office and notes",
        &[
            "winword.exe",
            "excel.exe",
            "powerpnt.exe",
            "onenote.exe",
            "msaccess.exe",
            "acrobat.exe",
            "acrord32.exe",
            "notion.exe",
            "obsidian.exe",
            "claude.exe",
            "chatgpt.exe",
            "1password.exe",
            "bitwarden.exe",
            "keepassxc.exe",
            "dropbox.exe",
        ],
    ),
    (
        "Creative and developer apps",
        &[
            "photoshop.exe",
            "illustrator.exe",
            "afterfx.exe",
            "adobe premiere pro.exe",
            "lightroom.exe",
            "resolve.exe",
            "blender.exe",
            "krita.exe",
            "figma.exe",
            "code.exe",
            "cursor.exe",
            "devenv.exe",
            "notepad++.exe",
            "unrealeditor.exe",
            "unity.exe",
            "qrenderdoc.exe",
        ],
    ),
];

/// They always look like games, although they load no game library. A test keeps them in step with `presets/suggest.txt`.
static EMULATORS: &[&str] = &[
    "retroarch.exe",
    "dolphin.exe",
    "pcsx2.exe",
    "pcsx2-qt.exe",
    "pcsx2-qtx64.exe",
    "pcsx2-qtx64-avx2.exe",
    "rpcs3.exe",
    "ryujinx.exe",
    "yuzu.exe",
    "suyu.exe",
    "citron.exe",
    "eden.exe",
    "citra-qt.exe",
    "azahar.exe",
    "lime3ds.exe",
    "cemu.exe",
    "xemu.exe",
    "xenia.exe",
    "xenia_canary.exe",
    "duckstation-qt-x64-releaseltcg.exe",
    "duckstation.exe",
    "ppssppwindows64.exe",
    "ppssppwindows.exe",
    "vita3k.exe",
    "shadps4.exe",
    "flycast.exe",
    "redream.exe",
    "melonds.exe",
    "mame.exe",
    "mame64.exe",
    "mednafen.exe",
    "ares.exe",
    "bsnes.exe",
    "mesen.exe",
    "snes9x.exe",
    "snes9x-x64.exe",
    "project64.exe",
    "mgba.exe",
    "scummvm.exe",
    "dosbox.exe",
    "dosbox-x.exe",
    "dosbox-staging.exe",
    "86box.exe",
    "pcem.exe",
    "mameui64.exe",
    "fbneo.exe",
    "fbneo64.exe",
    "stella.exe",
    "stella64.exe",
    "nestopia.exe",
    "punes.exe",
    "punes64.exe",
    "fceux.exe",
    "fceux64.exe",
    "simple64-gui.exe",
    "rmg.exe",
    "sudachi.exe",
    "sameboy.exe",
    "nanoboyadvance.exe",
    "visualboyadvance-m.exe",
    "desmume.exe",
    "blastem.exe",
    "yabasanshiro.exe",
    "kronos.exe",
    "winuae.exe",
    "winuae64.exe",
    "x64sc.exe",
];

/// Folders game stores install into.
static STORES: &[&str] = &[
    "\\steamapps\\common\\",
    "\\epic games\\",
    "\\gog games\\",
    "\\gog galaxy\\games\\",
    "\\xboxgames\\",
    "\\ea games\\",
    "\\origin games\\",
    "\\ubisoft game launcher\\games\\",
    "\\riot games\\",
    "\\amazon games\\library\\",
    "\\battle.net\\games\\",
    "\\itch\\apps\\",
    "\\heroic\\games\\",
];

/// Game SDKs, engines and upscalers.
static STRONG_MODULES: &[&str] = &[
    "steam_api.dll",
    "steam_api64.dll",
    "eossdk-win64-shipping.dll",
    "eossdk-win32-shipping.dll",
    "galaxy.dll",
    "galaxy64.dll",
    "xgameruntime.dll",
    "discord_game_sdk.dll",
    "unityplayer.dll",
    "gameassembly.dll",
    "nvngx_dlss.dll",
    "nvngx_dlssg.dll",
    "nvngx_dlssd.dll",
    "sl.interposer.dll",
    "amd_fidelityfx_dx12.dll",
    "amd_fidelityfx_vk.dll",
    "amd_fidelityfx_loader_dx12.dll",
    "libxess.dll",
    "libxess_fg.dll",
    "amd_ags_x64.dll",
];

/// Gamepad and game-audio libraries.
static WEAK_MODULES: &[&str] = &[
    "xinput1_4.dll",
    "xinput1_3.dll",
    "xinput9_1_0.dll",
    "xinput1_2.dll",
    "xinput1_1.dll",
    "dinput8.dll",
    "gameinput.dll",
    "sdl2.dll",
    "sdl3.dll",
    "sdl.dll",
    "fmod.dll",
    "fmod64.dll",
    "fmodstudio.dll",
    "fmodstudio64.dll",
    "fmodex.dll",
    "fmodex64.dll",
    "openal32.dll",
    "soft_oal.dll",
    "xaudio2_7.dll",
    "bink2w64.dll",
    "binkw64.dll",
    "binkw32.dll",
    "bink2w32.dll",
    "physx3_x64.dll",
    "physx_64.dll",
    "physxloader.dll",
];

/// Ends of Unreal's program names.
static SHIPPING: &[&str] = &["-win64-shipping.exe", "-wingdk-shipping.exe", "-win32-shipping.exe"];

/// A file name in lower case, from a path or a list item with spaces around it.
fn name(path: &str) -> String {
    file_name(path).trim_matches(|c: char| c.is_ascii_whitespace() || c == '\x0B').to_ascii_lowercase()
}

/// Lower case with back slashes and none at the end.
fn folder(path: &str) -> String {
    let path = path.to_ascii_lowercase().replace('/', "\\");
    path.trim_end_matches('\\').to_string()
}

/// The group of a built-in entry ("Browsers"). `exe` may be a path.
pub fn not_game_group(exe: &str) -> Option<&'static str> {
    let exe = name(exe);
    NOT_GAMES.iter().find(|(_, apps)| apps.contains(&exe.as_str())).map(|(group, _)| *group)
}

/// Not a video player either. Music and video apps can be one (Plex HTPC, foobar2000).
pub fn never_a_player(exe: &str) -> bool {
    not_game_group(exe).is_some_and(|g| g != "Music and video")
}

pub fn is_emulator(exe: &str) -> bool {
    EMULATORS.contains(&name(exe).as_str())
}

/// How sure Phosphor is that a program is a game, from where it is installed and what it has loaded.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, PartialOrd, Ord)]
pub enum Evidence {
    #[default]
    None,
    /// Two gamepad or game-audio libraries. One isn't enough: browsers and chat apps load XInput too.
    Weak,
    /// A game store's folder, a game SDK, an engine or an upscaler.
    Strong,
}

pub fn evidence<S: AsRef<str>>(exe_path: &str, modules: &[S]) -> Evidence {
    let (path, exe) = (folder(exe_path), name(exe_path));
    if STORES.iter().any(|s| path.contains(s)) || SHIPPING.iter().any(|end| exe.len() > end.len() && exe.ends_with(end)) {
        return Evidence::Strong;
    }
    let mut weak = BTreeSet::new();
    for module in modules {
        let module = name(module.as_ref());
        if STRONG_MODULES.contains(&module.as_str()) {
            return Evidence::Strong;
        }
        if let Some(m) = WEAK_MODULES.iter().find(|m| **m == module) {
            // Versions of one library count once.
            let family = ["xinput", "fmod", "bink", "sdl", "physx"].into_iter().find(|f| m.starts_with(f));
            weak.insert(family.unwrap_or(if *m == "soft_oal.dll" { "openal32.dll" } else { m }));
        }
    }
    if weak.len() >= 2 { Evidence::Weak } else { Evidence::None }
}

/// The person's "Not a game" list: names split by commas, semicolons or line ends.
pub fn names(list: &str) -> Vec<String> {
    let mut out = Vec::new();
    for item in list.split([',', ';', '\n', '\r']) {
        let item = name(item);
        if !item.is_empty() && !out.contains(&item) {
            out.push(item);
        }
    }
    out
}

/// The list's text with one name added or taken out.
pub fn with_name(list: &str, exe: &str, present: bool) -> String {
    let (mut all, exe) = (names(list), name(exe));
    all.retain(|n| *n != exe);
    if present && !exe.is_empty() {
        all.push(exe);
    }
    all.join(", ")
}

/// On the person's list, on the built-in one, or in the Windows folder (which may be empty).
pub fn is_not_game(exe_path: &str, windows: &str, own_list: &[String]) -> bool {
    let exe = name(exe_path);
    if exe.is_empty() {
        return false;
    }
    if own_list.contains(&exe) || not_game_group(&exe).is_some() {
        return true;
    }
    let windows = folder(windows);
    !windows.is_empty() && folder(exe_path).strip_prefix(&windows).is_some_and(|rest| rest.len() > 1 && rest.starts_with('\\'))
}

#[derive(Clone, Copy, Debug, Default)]
pub struct Facts {
    pub filtered: bool,
    pub listed: bool,
    pub not_game: bool,
    pub vulkan_or_d3d12: bool,
    pub other_api: bool,
    pub fullscreen: bool,
    pub emulator: bool,
    pub evidence: Evidence,
}

/// How likely a running program is the game the person means; 0 is not a game.
///   4  Phosphor's filter is in it
///   3  Phosphor is on for it
///   2  Vulkan, Direct3D 12, full screen, an emulator or a strong sign of a game
///   1  another graphics API; ordinary apps draw with those too, which is what "Not a game" is for
pub fn score(f: &Facts) -> u32 {
    if f.not_game && !f.listed {
        0
    } else if f.filtered {
        4
    } else if f.listed {
        3
    } else if f.vulkan_or_d3d12 || f.fullscreen || f.emulator || f.evidence == Evidence::Strong {
        2
    } else {
        f.other_api.into()
    }
}

/// Whether the game shown changes to the program that came to the front: when it is at least as likely a game, or when
/// Phosphor isn't on for the one shown.
pub fn follow(shown: u32, new: u32) -> bool {
    new > 0 && (shown < 3 || new >= shown)
}
