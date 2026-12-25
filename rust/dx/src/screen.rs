//! The screen a game shows on: whether Windows HDR is on there, how bright it gets, and Windows' SDR content brightness.

use std::sync::Mutex;

use phosphor_d3d::hdr::Screen;
use windows::Win32::Devices::Display::{
    DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, DISPLAYCONFIG_DEVICE_INFO_HEADER,
    DISPLAYCONFIG_SDR_WHITE_LEVEL, DISPLAYCONFIG_SOURCE_DEVICE_NAME, DisplayConfigGetDeviceInfo, GetDisplayConfigBufferSizes,
    QDC_ONLY_ACTIVE_PATHS, QueryDisplayConfig,
};
use windows::Win32::Foundation::{ERROR_SUCCESS, HWND};
use windows::Win32::Graphics::Dxgi::Common::DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
use windows::Win32::Graphics::Dxgi::{IDXGIFactory1, IDXGIOutput6};
use windows::Win32::Graphics::Gdi::{HMONITOR, MONITOR_DEFAULTTONEAREST, MonitorFromWindow};
use windows::Win32::System::LibraryLoader::{GetModuleHandleW, GetProcAddress};
use windows::core::{Interface, s, w};

use crate::{dxgi, lock};

/// Windows' SDR content brightness in nits, for a screen by its GDI name such as `\\.\DISPLAY1`.
fn paper_white(gdi_name: &[u16]) -> Option<f32> {
    let (mut paths, mut modes) = (Vec::new(), Vec::new());
    let (mut path_count, mut mode_count) = (0, 0);
    // SAFETY: Windows writes at most the counts given, for which there is room.
    unsafe {
        if GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &mut path_count, &mut mode_count) != ERROR_SUCCESS {
            return None;
        }
        paths.resize_with(path_count as usize, Default::default);
        modes.resize_with(mode_count as usize, Default::default);
        let (to_paths, to_modes) = (paths.as_mut_ptr(), modes.as_mut_ptr());
        let r = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &mut path_count, to_paths, &mut mode_count, to_modes, None);
        if r != ERROR_SUCCESS {
            return None;
        }
    }
    let end = |name: &[u16]| name.iter().position(|c| *c == 0).unwrap_or(name.len());
    let wanted = String::from_utf16_lossy(&gdi_name[..end(gdi_name)]);
    for path in paths.iter().take(path_count as usize) {
        let mut source = DISPLAYCONFIG_SOURCE_DEVICE_NAME::default();
        source.header = DISPLAYCONFIG_DEVICE_INFO_HEADER {
            r#type: DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,
            size: size_of_val(&source) as u32,
            adapterId: path.sourceInfo.adapterId,
            id: path.sourceInfo.id,
        };
        // SAFETY: the header says how large the structure it starts is.
        let known = unsafe { DisplayConfigGetDeviceInfo((&raw mut source).cast()) } == 0;
        let name = &source.viewGdiDeviceName;
        if !known || !crate::same_name(&name[..end(name)], &wanted) {
            continue;
        }
        let mut white = DISPLAYCONFIG_SDR_WHITE_LEVEL::default();
        white.header = DISPLAYCONFIG_DEVICE_INFO_HEADER {
            r#type: DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL,
            size: size_of_val(&white) as u32,
            adapterId: path.targetInfo.adapterId,
            id: path.targetInfo.id,
        };
        // SAFETY: as above.
        let known = unsafe { DisplayConfigGetDeviceInfo((&raw mut white).cast()) } == 0;
        // 1000 is 80 nits.
        return (known && white.SDRWhiteLevel != 0).then(|| (f64::from(white.SDRWhiteLevel) / 1000.0 * 80.0) as f32);
    }
    None
}

/// A stand-in HDR screen for the tests: Wine has none. Windows never sets this.
fn test_screen() -> bool {
    std::env::var_os("PHOSPHOR_TEST_HDR_DISPLAY").is_some()
}

fn look(factory: &IDXGIFactory1, monitor: HMONITOR) -> (Screen, bool) {
    // SAFETY: each call gives an object or fails, which ends the list.
    let screens = (0..)
        .map_while(|i| unsafe { factory.EnumAdapters1(i) }.ok())
        .flat_map(|adapter| (0..).map_while(move |i| unsafe { adapter.EnumOutputs(i) }.ok()));
    for screen in screens {
        // SAFETY: gives a structure.
        let Ok(desc) = screen.cast::<IDXGIOutput6>().and_then(|s| unsafe { s.GetDesc1() }) else { continue };
        if desc.Monitor != monitor {
            continue;
        }
        let known = |nits: f32| Some(nits).filter(|n| *n > 0.0);
        let usual = Screen::default(); // the HDR reference white (ITU-R BT.2408)
        let screen = Screen {
            paper: paper_white(&desc.DeviceName).and_then(known).unwrap_or(usual.paper),
            peak: known(desc.MaxLuminance).unwrap_or(usual.peak),
        };
        return (screen, desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);
    }
    (Screen::default(), false)
}

fn monitor(window: HWND) -> HMONITOR {
    // SAFETY: a window that is gone gives the main screen.
    unsafe { MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST) }
}

fn factory() -> Option<IDXGIFactory1> {
    // SAFETY: the game shows a picture through DXGI, so it is loaded.
    unsafe {
        let dll = GetModuleHandleW(w!("dxgi.dll")).ok()?;
        dxgi::new_factory(GetProcAddress(dll, s!("CreateDXGIFactory1")))
    }
}

/// The screen under a window, if Windows HDR is on there. Not from the game's own DXGI factory, which may still know the
/// screens as they were before Windows HDR went on.
pub fn hdr(window: HWND) -> Option<Screen> {
    if test_screen() {
        return Some(Screen::default());
    }
    let (screen, on) = look(&factory()?, monitor(window));
    on.then_some(screen)
}

/// The same for asking often: looks again only when Windows says that the screens changed, or the window is on another
/// one. Also says what the screen can do when Windows HDR is off.
pub fn hdr_now(window: HWND) -> (Screen, bool) {
    struct Seen {
        /// Kept while the screens stay as they are.
        factory: IDXGIFactory1,
        monitor: usize,
        answer: (Screen, bool),
    }
    static SEEN: Mutex<Option<Seen>> = Mutex::new(None);
    if test_screen() {
        return (Screen::default(), true);
    }
    let monitor = monitor(window);
    let mut seen = lock(&SEEN);
    // SAFETY: gives a yes or no.
    let current = seen.take().filter(|s| unsafe { s.factory.IsCurrent() }.as_bool());
    let same = match current {
        Some(s) if s.monitor == monitor.0 as usize => s,
        old => {
            let Some(factory) = old.map(|s| s.factory).or_else(factory) else { return (Screen::default(), false) };
            Seen { answer: look(&factory, monitor), monitor: monitor.0 as usize, factory }
        }
    };
    let answer = same.answer;
    *seen = Some(same);
    answer
}
