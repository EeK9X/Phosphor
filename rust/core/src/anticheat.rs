//! Signs of anti-cheat. Phosphor refuses games that show any. Flatline has the same list.

use crate::text::file_name;

/// DLLs anti-cheat systems load into the game: the starts of their names.
static MODULES: &[(&str, &str)] = &[
    ("easyanticheat", "Easy Anti-Cheat"),
    ("eosanticheat", "Easy Anti-Cheat"),
    ("beclient", "BattlEye"),
    ("battleye", "BattlEye"),
    ("ace-", "Anti-Cheat Expert"),
    ("sguard", "Anti-Cheat Expert"),
    ("npgg", "nProtect GameGuard"),
    ("gameguard", "nProtect GameGuard"),
    ("xhunter", "XIGNCODE3"),
    ("x3.xem", "XIGNCODE3"),
    ("pbcl", "PunkBuster"),
    ("pbsv", "PunkBuster"),
    ("faceit", "FACEIT"),
    ("equ8", "EQU8"),
    ("mhyprot", "miHoYo anti-cheat"),
    ("mhypbase", "miHoYo anti-cheat"),
    ("ehsvc", "AhnLab HackShield"),
    ("vgk", "Riot Vanguard"),
    ("anticheat", "anti-cheat"),
];

/// Files and folders near the game.
static NEARBY: &[(&str, &str)] = &[
    ("easyanticheat", "Easy Anti-Cheat"),
    ("easyanticheat_eos", "Easy Anti-Cheat"),
    ("easyanticheat_eos_setup.exe", "Easy Anti-Cheat"),
    ("easyanticheat_setup.exe", "Easy Anti-Cheat"),
    ("start_protected_game.exe", "Easy Anti-Cheat"),
    ("battleye", "BattlEye"),
    ("beservice.exe", "BattlEye"),
    ("beservice_x64.exe", "BattlEye"),
    ("anticheatexpert", "Anti-Cheat Expert"),
    ("gameguard", "nProtect GameGuard"),
    ("gameguard.des", "nProtect GameGuard"),
    ("xigncode", "XIGNCODE3"),
    ("punkbuster", "PunkBuster"),
    ("equ8", "EQU8"),
    ("mhypbase.dll", "miHoYo anti-cheat"),
    ("faceit", "FACEIT"),
];

/// Online games whose anti-cheat lives outside the game folder (VAC, Vanguard, Ricochet, Warden).
static PROGRAMS: &[(&str, &str)] = &[
    ("cs2.exe", "Valve Anti-Cheat"),
    ("csgo.exe", "Valve Anti-Cheat"),
    ("dota2.exe", "Valve Anti-Cheat"),
    ("tf_win64.exe", "Valve Anti-Cheat"),
    ("tf.exe", "Valve Anti-Cheat"),
    ("left4dead2.exe", "Valve Anti-Cheat"),
    ("deadlock.exe", "Valve Anti-Cheat"),
    ("project8.exe", "Valve Anti-Cheat"),
    ("valorant-win64-shipping.exe", "Riot Vanguard"),
    ("valorant.exe", "Riot Vanguard"),
    ("league of legends.exe", "Riot Vanguard"),
    ("cod.exe", "Ricochet"),
    ("cod24-cod.exe", "Ricochet"),
    ("blackops6.exe", "Ricochet"),
    ("modernwarfare.exe", "Ricochet"),
    ("overwatch.exe", "Warden"),
    ("wow.exe", "Warden"),
    ("destiny2.exe", "BattlEye"),
    ("r5apex.exe", "Easy Anti-Cheat"),
    ("r5apex_dx12.exe", "Easy Anti-Cheat"),
    ("fortniteclient-win64-shipping.exe", "Easy Anti-Cheat"),
    ("rainbowsix.exe", "BattlEye"),
    ("rainbowsix_be.exe", "BattlEye"),
    ("tslgame.exe", "BattlEye"),
    ("gta5.exe", "BattlEye"),
    ("gta5_enhanced.exe", "BattlEye"),
    ("escapefromtarkov.exe", "BattlEye"),
    ("marvel-win64-shipping.exe", "Anti-Cheat Expert"),
    ("thefinals.exe", "Easy Anti-Cheat"),
    ("robloxplayerbeta.exe", "Hyperion"),
];

/// The anti-cheat found, if any: by the game's name, by what it has loaded, then by the files next to it.
pub fn find<S: AsRef<str>, T: AsRef<str>>(exe: &str, modules: &[S], nearby: &[T]) -> Option<&'static str> {
    let name = |path: &str| file_name(path).to_ascii_lowercase();
    let look = |list: &[(&str, &'static str)], fits: &dyn Fn(&str) -> bool| {
        list.iter().find(|(sign, _)| fits(sign)).map(|(_, what)| *what)
    };
    let exe = name(exe);
    look(PROGRAMS, &|sign| exe == sign)
        .or_else(|| {
            modules.iter().find_map(|m| {
                let m = name(m.as_ref());
                look(MODULES, &|sign| m.starts_with(sign))
            })
        })
        .or_else(|| {
            nearby.iter().find_map(|n| {
                let n = name(n.as_ref());
                look(NEARBY, &|sign| n == sign)
            })
        })
}
