//! Other copies of Phosphor in the game, which would filter the picture twice.

use std::sync::atomic::{AtomicBool, Ordering::Relaxed};

use phosphor_core::VERSION;
use phosphor_win::log;
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::core::PCWSTR;

use crate::same_name;

/// This version's Vulkan layer, in a 64-bit game on DXVK or another translation to Vulkan.
static LAYER: AtomicBool = AtomicBool::new(false);
/// The installed Phosphor.
static INSTALLED: AtomicBool = AtomicBool::new(false);

static DLLS: [(&str, &AtomicBool); 4] = [
    ("phosphor_rust_layer.dll", &LAYER),
    ("phosphor_layer.dll", &INSTALLED),
    ("phosphor_dx.dll", &INSTALLED),
    ("phosphor_dx32.dll", &INSTALLED),
];

/// A DLL that is being loaded. The loader lock is held.
pub fn note(name: &[u16]) {
    for (dll, seen) in DLLS {
        if same_name(name, dll) {
            seen.store(true, Relaxed);
        }
    }
}

/// Asks for the ones that are loaded already.
pub fn look() {
    for (dll, seen) in DLLS {
        let dll = phosphor_win::wide(dll);
        // SAFETY: only asks whether a module is loaded.
        if unsafe { GetModuleHandleW(PCWSTR(dll.as_ptr())) }.is_ok() {
            seen.store(true, Relaxed);
        }
    }
}

/// Whether to leave this game's picture alone. Two memory reads: asked at every present.
pub fn stand_aside() -> bool {
    static LOGGED: AtomicBool = AtomicBool::new(false);
    let (installed, layer) = (INSTALLED.load(Relaxed), LAYER.load(Relaxed));
    if (installed || layer) && !LOGGED.swap(true, Relaxed) {
        if installed {
            log!("Phosphor {VERSION}: the installed Phosphor is in this game too, so this one stands aside.");
        } else {
            log!(
                "Phosphor's Vulkan layer is in this game (DXVK or similar): it filters the picture; the Direct3D/OpenGL \
                 passes stand aside."
            );
        }
    }
    installed || layer
}
