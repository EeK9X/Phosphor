//! Compiling HLSL with `d3dcompiler_47.dll`, which is part of Windows.

use std::ffi::{CStr, c_void};
use std::sync::OnceLock;

use phosphor_core::shaders::{CRT_HLSL40, SIGNAL_HLSL40};
use phosphor_win::log;
use windows::Win32::Graphics::Direct3D::Fxc::D3DCOMPILE_OPTIMIZATION_LEVEL3;
use windows::Win32::Graphics::Direct3D::ID3DBlob;
use windows::Win32::System::LibraryLoader::{GetProcAddress, LoadLibraryW};
use windows::core::{HRESULT, PCSTR, s, w};

/// Three corners that cover the screen, made up from their numbers.
pub const VERTEX_HLSL: &str = "
struct VSOut { float2 uv : TEXCOORD0; float4 pos : SV_Position; };
VSOut main(uint id : SV_VertexID) {
    VSOut o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.uv = p;
    o.pos = float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
    return o;
}
";

type Compile = unsafe extern "system" fn(
    source: *const c_void,
    size: usize,
    name: PCSTR,
    defines: *const c_void,
    include: *const c_void,
    entry: PCSTR,
    target: PCSTR,
    flags: u32,
    effect_flags: u32,
    code: *mut Option<ID3DBlob>,
    errors: *mut Option<ID3DBlob>,
) -> HRESULT;

fn compiler() -> Option<Compile> {
    static COMPILE: OnceLock<Option<Compile>> = OnceLock::new();
    *COMPILE.get_or_init(|| {
        // SAFETY: loads Windows' own compiler, whose `D3DCompile` has this type.
        unsafe {
            let compile = GetProcAddress(LoadLibraryW(w!("d3dcompiler_47.dll")).ok()?, s!("D3DCompile"))?;
            Some(std::mem::transmute::<unsafe extern "system" fn() -> isize, Compile>(compile))
        }
    })
}

fn bytes(blob: &ID3DBlob) -> &[u8] {
    // SAFETY: a blob keeps this many bytes there as long as it lives.
    unsafe { std::slice::from_raw_parts(blob.GetBufferPointer().cast(), blob.GetBufferSize()) }
}

/// The bytecode of `source`'s `main` for a shader model such as `ps_5_0`. `api` names the caller in the log, and `flags`
/// (`D3DCOMPILE_*`) come on top of the usual ones.
pub fn compile(api: &str, source: &str, target: &CStr, flags: u32) -> Option<Vec<u8>> {
    let Some(compile) = compiler() else {
        log!("{api}: d3dcompiler_47.dll is missing; the filter stays off.");
        return None;
    };
    let (mut code, mut errors) = (None, None);
    let flags = D3DCOMPILE_OPTIMIZATION_LEVEL3 | flags;
    // SAFETY: every pointer outlives the call.
    let hr = unsafe {
        let target = PCSTR(target.as_ptr().cast());
        let (source, size) = (source.as_ptr().cast(), source.len());
        let none = std::ptr::null();
        compile(source, size, s!("phosphor"), none, none, s!("main"), target, flags, 0, &mut code, &mut errors)
    };
    match code {
        Some(code) if hr.is_ok() => Some(bytes(&code).to_vec()),
        _ => {
            // The first lines only.
            let why = errors.as_ref().map_or(&[][..], bytes);
            let why = String::from_utf8_lossy(&why[..why.len().min(600)]);
            let (target, why) = (target.to_string_lossy(), why.trim_end_matches('\0'));
            log!("{api}: shader {target} did not compile (0x{:08x}): {why}", hr.0);
            None
        }
    }
}

/// The shaders of one shader model.
pub struct Shaders {
    pub vertex: Vec<u8>,
    pub signal: Vec<u8>,
    pub crt: Vec<u8>,
}

/// Shader model 4.0, for Direct3D 10 and 11. Compiled once, on first use.
pub fn model4() -> Option<&'static Shaders> {
    static SHADERS: OnceLock<Option<Shaders>> = OnceLock::new();
    let make = |source, target| compile("Direct3D 11/10", source, target, 0);
    SHADERS
        .get_or_init(|| {
            let vertex = make(VERTEX_HLSL, c"vs_4_0")?;
            Some(Shaders { vertex, signal: make(SIGNAL_HLSL40, c"ps_4_0")?, crt: make(CRT_HLSL40, c"ps_4_0")? })
        })
        .as_ref()
}
