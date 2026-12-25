//! Video players and apps Phosphor knows by name: suggested on the Videos tab, and never taken for a game.

use std::path::{Path, PathBuf};

use phosphor_core::text::file_name;

/// `folder`: where it is usually installed, under Program Files; none for players that come as a zip.
pub struct Known {
    pub exe: &'static str,
    pub name: &'static str,
    folder: Option<&'static str>,
}

const fn known(exe: &'static str, name: &'static str, folder: Option<&'static str>) -> Known {
    Known { exe, name, folder }
}

pub const PLAYERS: [Known; 10] = [
    known("vlc.exe", "VLC media player", Some("VideoLAN\\VLC")),
    known("mpv.exe", "mpv", None),
    known("mpc-hc64.exe", "MPC-HC", Some("MPC-HC")),
    known("mpc-hc.exe", "MPC-HC", Some("MPC-HC")),
    known("mpc-be64.exe", "MPC-BE", Some("MPC-BE x64")),
    known("mpc-be.exe", "MPC-BE", Some("MPC-BE")),
    known("potplayermini64.exe", "PotPlayer", Some("DAUM\\PotPlayer")),
    known("potplayermini.exe", "PotPlayer", Some("DAUM\\PotPlayer")),
    known("kodi.exe", "Kodi", Some("Kodi")),
    known("wmplayer.exe", "Windows Media Player Legacy", None),
];

/// Filtered by screen copy: Phosphor never goes into browsers, and can't go into Store apps.
pub const BROWSERS: [Known; 6] = [
    known("msedge.exe", "Microsoft Edge", Some("Microsoft\\Edge\\Application")),
    known("chrome.exe", "Google Chrome", Some("Google\\Chrome\\Application")),
    known("firefox.exe", "Firefox", Some("Mozilla Firefox")),
    known("brave.exe", "Brave", Some("BraveSoftware\\Brave-Browser\\Application")),
    known("opera.exe", "Opera", None),
    known("vivaldi.exe", "Vivaldi", None),
];

/// They come with Windows, in a folder that changes with every update: listed by file name.
pub const STORE_APPS: [Known; 2] =
    [known("Photos.exe", "Photos", None), known("Microsoft.Media.Player.exe", "Media Player", None)];

fn find<'a>(list: impl IntoIterator<Item = &'a Known>, path: &str) -> Option<&'a Known> {
    list.into_iter().find(|k| file_name(path).eq_ignore_ascii_case(k.exe))
}
pub fn player(path: &str) -> Option<&'static Known> {
    find(&PLAYERS, path)
}
/// The app, and whether it is a Store app.
pub fn screen_app(path: &str) -> Option<(&'static Known, bool)> {
    find(&BROWSERS, path).map(|k| (k, false)).or_else(|| find(&STORE_APPS, path).map(|k| (k, true)))
}

/// Where a program from this list is installed, spelled as on the disk: the Vulkan loader compares paths with case.
pub fn installed(k: &Known, per_user: bool) -> Option<PathBuf> {
    let vars = ["ProgramW6432", "ProgramFiles", "ProgramFiles(x86)", "LOCALAPPDATA"];
    let vars = &vars[..if per_user { 4 } else { 3 }];
    vars.iter().find_map(|v| {
        let folder = PathBuf::from(std::env::var_os(v)?).join(k.folder?);
        spelled(&folder, k.exe)
    })
}

fn spelled(folder: &Path, exe: &str) -> Option<PathBuf> {
    let same = |n: &std::ffi::OsStr| n.eq_ignore_ascii_case(exe);
    if !folder.join(exe).is_file() {
        return None;
    }
    let name = std::fs::read_dir(folder).ok()?.flatten().map(|f| f.file_name()).find(|n| same(n))?;
    Some(folder.join(name))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn known_by_file_name() {
        assert_eq!(player("C:\\Tools\\VLC.EXE").map(|k| k.name), Some("VLC media player"));
        assert!(player("C:\\Games\\game.exe").is_none());
        assert_eq!(screen_app("photos.exe").map(|(k, store)| (k.name, store)), Some(("Photos", true)));
        assert_eq!(screen_app("C:\\x\\chrome.exe").map(|(_, store)| store), Some(false));
    }
}
