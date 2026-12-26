//! Windows HDR of the screen a game is on, and the note of the screens Phosphor turned it on for, so a crash is undone.

use std::path::{Path, PathBuf};

use appkit::{fsx, sys};
use phosphor_core::ini;
use windows::Win32::Devices::Display::{
    DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,
    DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, DISPLAYCONFIG_DEVICE_INFO_HEADER,
    DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE, DISPLAYCONFIG_DEVICE_INFO_TYPE, DISPLAYCONFIG_SOURCE_DEVICE_NAME,
    DISPLAYCONFIG_TARGET_DEVICE_NAME, DisplayConfigGetDeviceInfo, DisplayConfigSetDeviceInfo, GetDisplayConfigBufferSizes,
    QDC_ONLY_ACTIVE_PATHS, QueryDisplayConfig,
};
use windows::Win32::Foundation::{ERROR_SUCCESS, HWND, LUID};
use windows::Win32::Graphics::Dxgi::Common::DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
use windows::Win32::Graphics::Dxgi::{CreateDXGIFactory1, IDXGIFactory1, IDXGIOutput6};
use windows::Win32::Graphics::Gdi::{GetMonitorInfoW, HMONITOR, MONITOR_DEFAULTTOPRIMARY, MONITORINFOEXW, MonitorFromWindow};
use windows::core::Interface;

/// Windows 11 24H2 has its own calls for HDR. The older ones switch "advanced color", which with automatic color
/// management is not HDR.
const BUILD_24H2: u32 = 26100;
const GET_ADVANCED_COLOR_INFO_2: DISPLAYCONFIG_DEVICE_INFO_TYPE = DISPLAYCONFIG_DEVICE_INFO_TYPE(15);
const SET_HDR_STATE: DISPLAYCONFIG_DEVICE_INFO_TYPE = DISPLAYCONFIG_DEVICE_INFO_TYPE(16);

/// Tests: a file that stands in for a screen with HDR, with "on" or "off" in it. While `<file>.refuse` exists, "Windows"
/// refuses the change.
const TEST_SCREEN: &str = "PHOSPHOR_TEST_WINDOWS_HDR";
const TEST_NAME: &str = r"\\?\DISPLAY#TEST#1";

fn test_screen() -> Option<PathBuf> {
    std::env::var_os(TEST_SCREEN).map(PathBuf::from)
}

/// One screen as Windows' display settings know it.
#[derive(Clone, Copy)]
struct Target {
    adapter: LUID,
    id: u32,
}

/// Header plus numbers, the form of every question and order about a screen.
#[repr(C)]
struct Packet<const N: usize> {
    header: DISPLAYCONFIG_DEVICE_INFO_HEADER,
    values: [u32; N],
}

impl Target {
    fn packet<const N: usize>(&self, r#type: DISPLAYCONFIG_DEVICE_INFO_TYPE, values: [u32; N]) -> Packet<N> {
        let size = size_of::<Packet<N>>() as u32;
        Packet { header: DISPLAYCONFIG_DEVICE_INFO_HEADER { r#type, size, adapterId: self.adapter, id: self.id }, values }
    }
    /// First of the values Windows answers with.
    fn ask<const N: usize>(&self, what: DISPLAYCONFIG_DEVICE_INFO_TYPE) -> Option<u32> {
        let mut p = self.packet(what, [0; N]);
        // SAFETY: the header holds the size of the packet it is the start of.
        (unsafe { DisplayConfigGetDeviceInfo((&raw mut p).cast()) } == 0).then_some(p.values[0])
    }
    fn order(&self, what: DISPLAYCONFIG_DEVICE_INFO_TYPE, value: u32) -> bool {
        let p = self.packet(what, [value]);
        // SAFETY: as above.
        unsafe { DisplayConfigSetDeviceInfo((&raw const p).cast()) == 0 }
    }
}

fn text(buf: &[u16]) -> String {
    String::from_utf16_lossy(buf.split(|&c| c == 0).next().unwrap_or_default())
}

/// The screen with this name (`\\.\DISPLAY1`, or its lasting device path), and that device path.
fn find(name: &str) -> Option<(Target, String)> {
    let (mut paths, mut modes) = (0, 0);
    // SAFETY: places of our own; both lists are as long as Windows asked for.
    let list = unsafe {
        if GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &mut paths, &mut modes) != ERROR_SUCCESS {
            return None;
        }
        let mut p = vec![Default::default(); paths as usize];
        let mut m = vec![Default::default(); modes as usize];
        let r = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &mut paths, p.as_mut_ptr(), &mut modes, m.as_mut_ptr(), None);
        if r != ERROR_SUCCESS {
            return None;
        }
        p.truncate(paths as usize);
        p
    };
    let header = |kind, size: usize, adapter, id| DISPLAYCONFIG_DEVICE_INFO_HEADER {
        r#type: kind,
        size: size as u32,
        adapterId: adapter,
        id,
    };
    list.iter().find_map(|p| {
        let mut source = DISPLAYCONFIG_SOURCE_DEVICE_NAME {
            header: header(
                DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,
                size_of::<DISPLAYCONFIG_SOURCE_DEVICE_NAME>(),
                p.sourceInfo.adapterId,
                p.sourceInfo.id,
            ),
            ..Default::default()
        };
        let mut screen = DISPLAYCONFIG_TARGET_DEVICE_NAME {
            header: header(
                DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,
                size_of::<DISPLAYCONFIG_TARGET_DEVICE_NAME>(),
                p.targetInfo.adapterId,
                p.targetInfo.id,
            ),
            ..Default::default()
        };
        // SAFETY: both headers hold the size of the structure they are the start of.
        let path = unsafe {
            if DisplayConfigGetDeviceInfo(&mut source.header) != 0 {
                return None;
            }
            if DisplayConfigGetDeviceInfo(&mut screen.header) == 0 { text(&screen.monitorDevicePath) } else { String::new() }
        };
        let hit =
            text(&source.viewGdiDeviceName).eq_ignore_ascii_case(name) || (!path.is_empty() && path.eq_ignore_ascii_case(name));
        hit.then_some((Target { adapter: p.targetInfo.adapterId, id: p.targetInfo.id }, path))
    })
}

/// The screen a window is on.
#[derive(Clone, Copy)]
pub struct Screen(HMONITOR);

impl Screen {
    pub fn of(window: Option<HWND>) -> Screen {
        // SAFETY: any window number is allowed; it answers with the main screen for one that is gone.
        Screen(unsafe { MonitorFromWindow(window.unwrap_or_default(), MONITOR_DEFAULTTOPRIMARY) })
    }
    fn gdi_name(self) -> String {
        let mut info = MONITORINFOEXW::default();
        info.monitorInfo.cbSize = size_of::<MONITORINFOEXW>() as u32;
        // SAFETY: a structure of our own with its size filled in.
        let ok = unsafe { GetMonitorInfoW(self.0, (&raw mut info).cast()) }.as_bool();
        if ok { text(&info.szDevice) } else { String::new() }
    }
    /// A name that stays the same when the screens are plugged in again.
    pub fn name(self) -> String {
        if test_screen().is_some() {
            return TEST_NAME.into();
        }
        let gdi = self.gdi_name();
        find(&gdi).map(|f| f.1).filter(|p| !p.is_empty()).unwrap_or(gdi)
    }
    pub fn hdr_on(self) -> bool {
        if let Some(f) = test_screen() {
            return std::fs::read(f).is_ok_and(|t| t.starts_with(b"on"));
        }
        self.shows_hdr10().unwrap_or(false)
    }
    fn shows_hdr10(self) -> Option<bool> {
        // SAFETY: plain COM calls; the interfaces release themselves.
        unsafe {
            let factory: IDXGIFactory1 = CreateDXGIFactory1().ok()?;
            let adapters = (0..).map_while(|i| factory.EnumAdapters1(i).ok());
            let mut outputs = adapters.flat_map(|a| (0..).map_while(move |i| a.EnumOutputs(i).ok()));
            let output = outputs.find(|o| o.GetDesc().is_ok_and(|d| d.Monitor == self.0))?;
            let d = output.cast::<IDXGIOutput6>().ok()?.GetDesc1().ok()?;
            Some(d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020)
        }
    }
    pub fn supports_hdr(self) -> bool {
        if test_screen().is_some() {
            return true;
        }
        let Some((target, _)) = find(&self.gdi_name()) else {
            return false;
        };
        // Color encoding, bits per channel and the mode follow the flags.
        if sys::windows_build() >= BUILD_24H2
            && let Some(flags) = target.ask::<4>(GET_ADVANCED_COLOR_INFO_2)
        {
            return flags & 1 << 4 != 0;
        }
        // Bit 0: supported. Bit 3: a policy forbids it.
        target.ask::<3>(DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO).is_some_and(|flags| flags & 0b1001 == 1)
    }
}

/// Turns Windows HDR on or off for the screen with this name (see [`Screen::name`]).
pub fn set(name: &str, on: bool) -> bool {
    if let Some(f) = test_screen() {
        let refuses = fsx::with_suffix(&f, ".refuse").exists();
        return name == TEST_NAME && !refuses && std::fs::write(f, if on { "on\n" } else { "off\n" }).is_ok();
    }
    let Some((target, _)) = find(name) else {
        return false;
    };
    (sys::windows_build() >= BUILD_24H2 && target.order(SET_HDR_STATE, on.into()))
        || target.order(DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE, on.into())
}

/// `[app] exp.hdr_restore`: the screens to turn HDR off on again.
pub const NOTE: &str = "exp.hdr_restore";

pub fn parse_note(value: &str) -> Vec<String> {
    value.split('|').filter(|s| !s.is_empty()).map(str::to_string).collect()
}

/// Turns HDR off on the noted screens except `keep`. Gives the ones Windows refused, and `keep`.
pub fn restore(note: Vec<String>, keep: &str) -> Vec<String> {
    note.into_iter().filter(|s| s == keep || !set(s, false)).collect()
}

/// `--hdr-guard <process number>`: waits for that Phosphor to end, however it ends, and turns HDR off when it couldn't
/// do that itself. When Windows refuses (a screen that is off or being switched), it tries for 10 seconds; after that
/// the next start of Phosphor does.
pub fn guard(pid: u32, mutex: &str, settings: &Path) {
    // The preview writes this file first of all: without it these are another program's settings.
    if !settings.with_file_name("about this folder.txt").is_file() {
        return;
    }
    if let Some(app) = crate::detect::open_to_wait(pid) {
        // SAFETY: an open handle.
        unsafe { windows::Win32::System::Threading::WaitForSingleObject(phosphor_win::handle(&app), u32::MAX) };
    }
    for _ in 0..10 {
        // A Phosphor that is open again looks after the note itself.
        if crate::is_open(mutex) {
            return;
        }
        let text = phosphor_core::profiles::read(settings);
        let note = parse_note(ini::value(&text, "app", NOTE));
        let before = note.len();
        let left = restore(note, "");
        if left.len() != before {
            let left = left.join("|");
            let text = ini::set(&text, "app", &[(NOTE, Some(left.as_str()).filter(|l| !l.is_empty()))]);
            _ = fsx::write_replace(settings, text.as_bytes());
        }
        if left.is_empty() {
            return;
        }
        std::thread::sleep(std::time::Duration::from_secs(1));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_note_keeps_whole_screen_names() {
        // Windows' names of screens have # in them, which starts a comment in other values.
        let screens = [r"\\?\DISPLAY#DEL41A8#5&2c03&0&UID4352#{e6f07b5f}", r"\\.\DISPLAY2"].map(str::to_string);
        let text = ini::set("[app]\nvideos=1 ; mine\n", "app", &[(NOTE, Some(&screens.join("|")))]);
        assert_eq!(parse_note(ini::value(&text, "app", NOTE)), screens);
        let text = ini::set(&text, "app", &[(NOTE, Some(&screens[1]))]);
        assert_eq!(parse_note(ini::value(&text, "app", NOTE)), screens[1..]);
        assert_eq!(ini::value(&text, "app", "videos"), "1");
    }
}
