//! HDR: what a game's own picture holds, and what drawing a normal game's picture for an HDR screen needs.

/// What a Direct3D 11 or 12 game's picture holds.
#[derive(Clone, Copy, PartialEq, Eq, Default, Debug)]
pub enum Kind {
    #[default]
    Sdr,
    /// 10 bits per color, PQ, BT.2020.
    Hdr10,
    /// 16-bit float, linear, 1.0 is 80 nits.
    ScRgb,
    /// 10 bits per color on an HDR screen: HDR10 or SDR, and nothing says which.
    Ask,
    /// A format or color space Phosphor doesn't filter.
    Other,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Pixels {
    EightBit,
    TenBit,
    Float,
}

/// `DXGI_COLOR_SPACE_TYPE`: normal color, linear (scRGB), HDR10.
pub const SPACE_SDR: i32 = 0;
pub const SPACE_LINEAR: i32 = 1;
pub const SPACE_HDR10: i32 = 12;

/// `space`: the game's color space, when it is known (it set one, or its swap chain is newer than Phosphor). `on_hdr`:
/// Windows HDR is on for the game's screen. `answer`: what the person said, 1 HDR10, 2 SDR.
pub fn kind(pixels: Pixels, space: Option<i32>, on_hdr: bool, answer: i32) -> Kind {
    match (pixels, space) {
        (Pixels::EightBit, _) => Kind::Sdr,
        (Pixels::TenBit, Some(SPACE_SDR)) => Kind::Sdr,
        (Pixels::TenBit, Some(SPACE_HDR10)) => Kind::Hdr10,
        (Pixels::TenBit, Some(_)) => Kind::Other,
        (Pixels::TenBit, None) if !on_hdr => Kind::Sdr,
        (Pixels::TenBit, None) => match answer {
            1 => Kind::Hdr10,
            2 => Kind::Sdr,
            _ => Kind::Ask,
        },
        // Linear is what a float swap chain holds until the game says otherwise (SDR isn't allowed for it).
        (Pixels::Float, None | Some(SPACE_LINEAR | SPACE_SDR)) if on_hdr => Kind::ScRgb,
        (Pixels::Float, _) => Kind::Other,
    }
}

/// An HDR screen, in nits.
#[derive(Clone, Copy, PartialEq, Debug)]
pub struct Screen {
    /// Windows' SDR content brightness.
    pub paper: f32,
    /// The brightest it gets.
    pub peak: f32,
}
impl Default for Screen {
    fn default() -> Self {
        Screen { paper: 203.0, peak: 1000.0 }
    }
}

/// HDR output for one back buffer: the game draws into `game`, 8 bits per color, and Phosphor into the swap chain's
/// `real` one, 16-bit float.
pub struct Target<T> {
    pub real: T,
    pub game: T,
    pub screen: Screen,
}

/// HDR output with the filter off: the game's picture into the real back buffer, decoded with gamma 2.2 (the curve SDR
/// games were made on, after Filippo Tarpini's Luma notes) and scaled so white sits at Windows' SDR content brightness.
pub const PASS_THROUGH_HLSL: &str = "
Texture2D picture : register(t0);
cbuffer Params : register(b0) { float4 scale; };
float4 main(float2 uv : TEXCOORD0, float4 pos : SV_Position) : SV_Target {
    float3 c = picture.Load(int3(pos.xy, 0)).rgb;
    return float4(pow(max(c, 0.0), 2.2) * scale.x, 1.0);
}
";
/// Its numbers. scRGB's 1.0 is 80 nits.
pub fn pass_through_scale(screen: Screen) -> [f32; 4] {
    [screen.paper / 80.0, 0.0, 0.0, 0.0]
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn what_a_picture_holds() {
        use Pixels::*;
        const LINEAR: Option<i32> = Some(SPACE_LINEAR);
        const HDR10: Option<i32> = Some(SPACE_HDR10);
        const SDR: Option<i32> = Some(SPACE_SDR);
        for (pixels, space, on_hdr, answer, expected) in [
            (EightBit, None, true, 0, Kind::Sdr),
            // 10 bits: the game's color space decides; the screen and the answer only when that isn't known.
            (TenBit, SDR, true, 1, Kind::Sdr),
            (TenBit, HDR10, false, 2, Kind::Hdr10),
            (TenBit, LINEAR, true, 0, Kind::Other),
            (TenBit, None, false, 0, Kind::Sdr),
            (TenBit, None, true, 0, Kind::Ask), // never guessed
            (TenBit, None, true, 1, Kind::Hdr10),
            (TenBit, None, true, 2, Kind::Sdr),
            // Float: scRGB on an HDR screen, whatever its color space was left at; HDR10 in float isn't handled.
            (Float, None, true, 0, Kind::ScRgb),
            (Float, LINEAR, true, 0, Kind::ScRgb),
            (Float, SDR, true, 0, Kind::ScRgb),
            (Float, HDR10, true, 0, Kind::Other),
            (Float, LINEAR, false, 0, Kind::Other),
        ] {
            assert_eq!(kind(pixels, space, on_hdr, answer), expected, "{pixels:?} {space:?} {on_hdr} {answer}");
        }
    }
}
