//! Which back buffers can be filtered, and the shaders' numbers for them.

use phosphor_core::params::{Frame, Params};
use phosphor_win::game::game;
use windows::Win32::Graphics::Dxgi::Common::{
    DXGI_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, DXGI_FORMAT_B8G8R8X8_UNORM,
    DXGI_FORMAT_B8G8R8X8_UNORM_SRGB, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_R10G10B10A2_UNORM,
    DXGI_FORMAT_R16G16B16A16_FLOAT,
};

use crate::hdr::Kind;

/// The colors of a swap chain's picture.
#[derive(Clone, Copy, PartialEq, Debug)]
pub struct Color {
    pub kind: Kind,
    /// Games in their own HDR are filtered too (experimental, with the HDR switch on).
    pub filter_hdr: bool,
    /// For those: the game's normal white and the screen's peak, in nits.
    pub white: f32,
    pub peak: f32,
}
impl Default for Color {
    fn default() -> Self {
        Color { kind: Kind::Sdr, filter_hdr: false, white: 203.0, peak: 1000.0 }
    }
}

/// `None`: a back buffer that isn't filtered (HDR, or unusual). `Some(true)`: the shader decodes and encodes sRGB itself;
/// the views of `_SRGB` formats do it in hardware.
pub fn plan(format: DXGI_FORMAT, color: &Color) -> Option<bool> {
    let filtered = match format {
        DXGI_FORMAT_R8G8B8A8_UNORM | DXGI_FORMAT_B8G8R8A8_UNORM | DXGI_FORMAT_B8G8R8X8_UNORM => true,
        DXGI_FORMAT_R8G8B8A8_UNORM_SRGB | DXGI_FORMAT_B8G8R8A8_UNORM_SRGB | DXGI_FORMAT_B8G8R8X8_UNORM_SRGB => {
            return Some(false);
        }
        DXGI_FORMAT_R10G10B10A2_UNORM => color.kind == Kind::Sdr || color.kind == Kind::Hdr10 && color.filter_hdr,
        DXGI_FORMAT_R16G16B16A16_FLOAT => color.kind == Kind::ScRgb && color.filter_hdr,
        _ => false,
    };
    filtered.then_some(true)
}

/// The numbers for a frame of a swap chain that `plan` allows.
pub fn params(format: DXGI_FORMAT, width: u32, height: u32, shader_srgb: bool, color: &Color) -> Params {
    let ten_bit = format == DXGI_FORMAT_R10G10B10A2_UNORM;
    let bits = if ten_bit { 10 } else { 8 };
    let mut params = game().params(Frame { width, height, decode_srgb: shader_srgb, encode_srgb: shader_srgb, bits });
    let hdr10 = color.kind == Kind::Hdr10;
    if format == DXGI_FORMAT_R16G16B16A16_FLOAT || ten_bit && hdr10 {
        params.game_hdr(hdr10, color.white, color.peak);
    }
    params
}
