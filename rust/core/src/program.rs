//! A running program as Phosphor sees it: which graphics API it draws with, and how the filter gets into it.

use crate::game_filter::Evidence;
use crate::status::Api;
use crate::text::lower;

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Program {
    pub pid: u32,
    /// Its window, as Windows' number; 0 when unknown.
    pub window: usize,
    pub title: String,
    /// As the Vulkan loader sees it.
    pub path: String,
    /// What it has loaded could be read. Not in games that run as administrator or are protected.
    pub readable: bool,
    pub vulkan: bool,
    pub d3d12: bool,
    pub d3d11: bool,
    pub d3d10: bool,
    pub d3d9: bool,
    pub opengl: bool,
    /// Graphics drivers load only while their API is in use, so they tell an API in use from one merely linked. NVIDIA's
    /// shows Vulkan and OpenGL games through a DXGI swap chain, which loads d3d12.dll into them too.
    pub vulkan_driver: bool,
    pub opengl_driver: bool,
    /// d3d8.dll or ddraw.dll: DirectX 8 and older.
    pub legacy: bool,
    /// A DirectX DLL from outside the Windows folder: DXVK, dgVoodoo2 or similar.
    pub wrapper: bool,
    /// Phosphor's Direct3D and OpenGL module is in it.
    pub module: bool,
    /// The installed version of Phosphor is in it.
    pub other_phosphor: bool,
    pub is_32bit: bool,
    pub fullscreen: bool,
    /// Its start, as Windows' FILETIME: tells it from a later program with the same number.
    pub created: u64,
    /// The libretro core RetroArch has loaded ("genesis_plus_gx").
    pub core: Option<String>,
    pub anti_cheat: Option<&'static str>,
    pub evidence: Evidence,
}

impl Program {
    /// Takes note of one loaded module: its file name, its full path (may be empty) and the Windows folder.
    pub fn note_module(&mut self, name: &str, path: &str, windows: &str) {
        let name = lower(name);
        let name = name.as_str();
        const WRAPPED: [&str; 6] = ["d3d8.dll", "ddraw.dll", "d3d9.dll", "d3d10core.dll", "d3d11.dll", "dxgi.dll"];
        let from_windows = path.get(..windows.len()).is_some_and(|start| start.eq_ignore_ascii_case(windows))
            && path[windows.len()..].starts_with('\\');
        self.wrapper |= WRAPPED.contains(&name) && !windows.is_empty() && !path.is_empty() && !from_windows;

        let starts = |list: &[&str]| list.iter().any(|s| name.starts_with(s));
        self.vulkan_driver |= starts(&["nvoglv", "amdvlk", "igvk", "vulkan_"]);
        self.opengl_driver |= starts(&["nvoglv", "atio6axx", "atioglxx"]) || (starts(&["ig"]) && name.contains("icd"));
        match name {
            "vulkan-1.dll" => self.vulkan = true,
            "d3d12.dll" => self.d3d12 = true,
            "d3d11.dll" => self.d3d11 = true,
            "d3d10.dll" | "d3d10_1.dll" => self.d3d10 = true,
            "d3d9.dll" => self.d3d9 = true,
            "opengl32.dll" => self.opengl = true,
            "d3d8.dll" | "ddraw.dll" => self.legacy = true,
            "phosphor_rust_dx.dll" | "phosphor_rust_dx32.dll" => self.module = true,
            "phosphor_dx.dll" | "phosphor_dx32.dll" | "phosphor_layer.dll" => self.other_phosphor = true,
            _ => {
                // RetroArch keeps one core loaded at a time.
                if let (None, Some(core)) = (&self.core, name.strip_suffix("_libretro.dll")) {
                    self.core = (!core.is_empty()).then(|| core.to_string());
                }
            }
        }
    }

    /// Outranks Direct3D 12 (see `vulkan_driver`).
    pub fn vulkan_in_use(&self) -> bool {
        self.vulkan && self.vulkan_driver
    }
    pub fn opengl_in_use(&self) -> bool {
        self.opengl && self.opengl_driver && !self.vulkan_in_use()
    }
    /// The filter comes with Phosphor's Vulkan layer: 64-bit games that draw with Vulkan, DXVK included.
    pub fn by_layer(&self) -> bool {
        self.vulkan && (self.vulkan_in_use() || !self.d3d12) && !self.is_32bit
    }
    /// The filter comes with the Direct3D and OpenGL module.
    pub fn by_module(&self) -> bool {
        !self.vulkan_in_use() && (self.d3d12 || self.d3d11 || self.d3d10 || self.opengl || self.d3d9)
    }
    /// DirectX 8 or older without a translation layer. Windows may run it on Direct3D 9 inside, which the module then
    /// tries, but the card points to a wrapper.
    pub fn legacy_only(&self) -> bool {
        self.legacy && !self.wrapper && !self.d3d12 && !self.d3d11 && !self.d3d10
    }
    /// Draws with nothing newer than Direct3D 8. Some newer games load ddraw.dll too, to ask about the graphics card.
    pub fn old_game(&self) -> bool {
        self.legacy_only() && !self.d3d9 && !self.opengl_in_use() && !self.vulkan_in_use()
    }

    /// The API as the card names it, or None when no known one is loaded.
    pub fn api_name(&self) -> Option<&'static str> {
        Some(if self.legacy_only() {
            "DirectX 8 or older"
        } else if self.legacy && self.wrapper && !self.by_layer() {
            "DirectX 8, translated"
        } else if self.vulkan_in_use() {
            "Vulkan"
        } else if self.opengl_in_use() {
            "OpenGL"
        } else if self.d3d12 {
            "DirectX 12"
        } else if self.by_layer() {
            "Vulkan"
        } else if self.d3d11 {
            "DirectX 11"
        } else if self.d3d10 {
            "DirectX 10"
        } else if self.opengl {
            "OpenGL"
        } else if self.d3d9 {
            "DirectX 9"
        } else if self.vulkan {
            "Vulkan"
        } else {
            return None;
        })
    }
}

impl Api {
    pub fn name(self) -> &'static str {
        match self {
            Api::Vulkan => "Vulkan",
            Api::D3D12 => "DirectX 12",
            Api::D3D11 => "DirectX 11",
            Api::D3D10 => "DirectX 10",
            Api::OpenGl => "OpenGL",
            Api::D3D9 => "DirectX 9",
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn with(modules: &[&str]) -> Program {
        let mut p = Program::default();
        for m in modules {
            let (path, name) = m.rsplit_once('\\').map_or(("C:\\Windows\\System32", *m), |(p, n)| (p, n));
            p.note_module(name, &format!("{path}\\{name}"), "C:\\windows");
        }
        p
    }

    #[test]
    fn apis_by_what_is_loaded() {
        for (modules, name, layer, module) in [
            (&["Vulkan-1.dll"][..], Some("Vulkan"), true, false),
            // NVIDIA shows Vulkan through DXGI, which brings d3d12.dll.
            (&["vulkan-1.dll", "nvoglv64.dll", "D3D12.dll"], Some("Vulkan"), true, false),
            (&["vulkan-1.dll", "d3d12.dll"], Some("DirectX 12"), false, true),
            (&["opengl32.dll", "nvoglv64.dll", "d3d12.dll"], Some("OpenGL"), false, true),
            (&["opengl32.dll", "igxelpicd64.dll", "d3d11.dll"], Some("OpenGL"), false, true),
            (&["d3d11.dll", "opengl32.dll"], Some("DirectX 11"), false, true),
            (&["d3d10_1.dll"], Some("DirectX 10"), false, true),
            (&["d3d9.dll"], Some("DirectX 9"), false, true),
            (&["d3d8.dll", "d3d9.dll"], Some("DirectX 8 or older"), false, true),
            (&["C:\\Game\\d3d8.dll", "d3d11.dll"], Some("DirectX 8, translated"), false, true),
            (&["C:\\Game\\d3d9.dll", "vulkan-1.dll"], Some("Vulkan"), true, true),
            (&["user32.dll"], None, false, false),
        ] {
            let p = with(modules);
            assert_eq!((p.api_name(), p.by_layer(), p.by_module()), (name, layer, module), "{modules:?}");
        }
        assert!(with(&["ddraw.dll"]).old_game());
        assert!(!with(&["ddraw.dll", "d3d9.dll"]).old_game());
        assert!(!with(&["C:\\Windowsx\\ddraw.dll"]).old_game());
        assert_eq!(with(&["Genesis_Plus_GX_libretro.dll", "nes_libretro.dll"]).core.as_deref(), Some("genesis_plus_gx"));
        assert!(with(&["phosphor_dx32.dll"]).other_phosphor && with(&["phosphor_rust_dx.dll"]).module);
    }
}
