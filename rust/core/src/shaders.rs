//! The shaders, translated from `src/shaders` for each graphics API when Phosphor is built (`build.rs`).

macro_rules! text {
    ($file:literal) => {
        include_str!(concat!(env!("OUT_DIR"), "/", $file))
    };
}

/// SPIR-V for Vulkan.
pub static VERT_SPV: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/fullscreen.spv"));
pub static SIGNAL_SPV: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/signal.spv"));
pub static CRT_SPV: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/crt.spv"));
/// HLSL, shader model 5.0 (Direct3D 12).
pub static SIGNAL_HLSL50: &str = text!("signal50.hlsl");
pub static CRT_HLSL50: &str = text!("crt50.hlsl");
/// HLSL, shader model 4.0 (Direct3D 10 and 11).
pub static SIGNAL_HLSL40: &str = text!("signal40.hlsl");
pub static CRT_HLSL40: &str = text!("crt40.hlsl");
/// GLSL 3.30 (OpenGL, and the mpv export).
pub static SIGNAL_GLSL: &str = text!("signal.glsl");
pub static CRT_GLSL: &str = text!("crt.glsl");
/// HLSL, shader model 3.0, written by hand (Direct3D 9).
pub static SIGNAL_HLSL30: &str = include_str!("../../../src/shaders/signal_sm3.hlsl");
pub static CRT_HLSL30: &str = include_str!("../../../src/shaders/crt_sm3.hlsl");
