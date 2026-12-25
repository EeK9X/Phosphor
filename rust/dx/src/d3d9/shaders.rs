//! The shaders for Direct3D 9, shader model 3.0. That model allows short shaders only, so they come in variants: one per
//! combination of the settings that switch parts of them on and off. Each is compiled on first use and kept.

use std::collections::HashMap;
use std::ffi::CStr;
use std::sync::atomic::{AtomicBool, Ordering::Relaxed};
use std::sync::{Arc, LazyLock, Mutex, OnceLock};

use phosphor_core::params::{Crt, Signal};
use phosphor_core::shaders::{CRT_HLSL30, SIGNAL_HLSL30};
use phosphor_d3d::shader::compile;
use phosphor_win::log;

use super::NAME;
use crate::lock;

/// A pixel shader of model 3.0 needs a vertex shader of model 3.0. The corners come ready to use.
const VERTEX_HLSL: &str = "
struct VSIn { float4 pos : POSITION; float2 uv : TEXCOORD0; };
struct VSOut { float4 pos : POSITION; float2 uv : TEXCOORD0; };
VSOut main(VSIn i) { VSOut o; o.pos = i.pos; o.uv = i.uv; return o; }
";

pub type Code = Arc<[u32]>;

/// The names are the shader sources' (`signal_sm3.hlsl`, `crt_sm3.hlsl`).
#[derive(Clone, Copy, PartialEq, Eq, Hash)]
pub enum Variant {
    Signal { decode: bool, nx: u32, ny: u32, radius: u32, ring: bool, ghost: bool, limited: bool, tate: bool },
    Crt(CrtVariant),
}
#[derive(Clone, Copy, PartialEq, Eq, Hash)]
pub struct CrtVariant {
    encode: bool,
    spot: bool,
    decimate_x: bool,
    glow: bool,
    bgr: bool,
    mask: i32,
    mask_w: i32,
    cylinder: bool,
    convergence: bool,
    bezel: i32,
    bezel_extended: bool,
    bezel_gray: bool,
    tate: bool,
    dither: bool,
    soft: bool,
    focus: bool,
}

impl Variant {
    pub fn signal(s: &Signal, decode: bool) -> Variant {
        let half_field = if s.transpose >> 1 != 0 { 0.5 } else { 1.0 };
        let cell = s.in_rect[2] * s.in_size[0] / s.grid[0];
        let line = s.in_rect[3] * s.in_size[1] / s.grid[1] * half_field;
        let ringing = s.rows[1][3] > 0.0;
        let ring = if ringing { (s.cable[0] * 1.5).max(1.0) } else { 0.0 };
        Variant::Signal {
            decode,
            nx: if cell > 2.0 { 2 } else { 1 },
            ny: if s.line_average != 0 && line > 2.0 { 2 } else { 1 },
            radius: (2.5 * s.cable[0].max(s.cable[1]).max(ring)).ceil().clamp(0.0, 6.0) as u32,
            ring: ringing,
            ghost: s.cable[3] > 0.0,
            limited: s.limited != 0,
            tate: s.transpose & 1 != 0,
        }
    }

    pub fn crt(c: &Crt) -> Variant {
        let mask = c.mask_type & 3;
        Variant::Crt(CrtVariant {
            encode: c.encode != 0,
            spot: true,
            decimate_x: c.decimate_x != 0,
            glow: c.glow > 0.0,
            bgr: c.mask_size & 16 != 0,
            mask,
            mask_w: c.mask_size & 15,
            cylinder: c.curve_type != 0,
            convergence: c.convergence % 2.0 > 0.0,
            bezel: c.bezel_style & 7,
            bezel_extended: c.bezel_extended != 0,
            bezel_gray: c.bezel_style & 16 != 0,
            tate: c.transpose & 1 != 0,
            dither: c.encode != 0 && c.dither > 0.0,
            soft: c.mask_size & 32 != 0 && mask == 1,
            // Packed into the same number (core's `pack_convergence`).
            focus: c.convergence >= 2.0,
        })
    }

    fn defines(self) -> String {
        let on = i32::from;
        match self {
            Variant::Signal { decode, nx, ny, radius, ring, ghost, limited, tate } => format!(
                "#define DECODE {}\n#define NX {nx}\n#define NY {ny}\n#define RADIUS {radius}\n#define RING {}\n\
                 #define GHOST {}\n#define LIMITED {}\n#define TATE {}\n",
                on(decode),
                on(ring),
                on(ghost),
                on(limited),
                on(tate)
            ),
            Variant::Crt(v) => [
                ("ENCODE", on(v.encode)),
                ("SPOT", on(v.spot)),
                ("DECIMATE_X", on(v.decimate_x)),
                ("GLOW", on(v.glow)),
                ("BGR", on(v.bgr)),
                ("MASK", v.mask),
                ("MASK_W", v.mask_w),
                ("CYL", on(v.cylinder)),
                ("CONV", on(v.convergence)),
                ("BEZEL", v.bezel),
                ("BEZEL_EXT", on(v.bezel_extended)),
                ("TATE", on(v.tate)),
                ("DITHER", on(v.dither)),
                ("BEZEL_GRAY", on(v.bezel_gray)),
                ("SOFT", on(v.soft)),
                ("FOCUS", on(v.focus)),
            ]
            .map(|(name, value)| format!("#define {name} {value}\n"))
            .concat(),
        }
    }

    /// The next one to try when this one is too long for the compiler: what shows least goes first. The signal pass gets
    /// a narrower cable filter, then reads fewer pixels per cell. The CRT pass loses the dither (it only hides banding),
    /// the soft stripes, the corner focus, the misconvergence, the glow, the bezel (black in its place), then the
    /// electron beam's spot (plain pixels).
    fn simpler(self) -> Option<Variant> {
        match self {
            Variant::Signal { decode, nx, ny, radius, ring, ghost, limited, tate } => {
                let (nx, ny, radius) = match (nx, ny, radius) {
                    (_, _, 1..) => (nx, ny, radius - 1),
                    (_, 2.., _) => (nx, 1, 0),
                    (2.., _, _) => (1, 1, 0),
                    _ => return None,
                };
                Some(Variant::Signal { decode, nx, ny, radius, ring, ghost, limited, tate })
            }
            Variant::Crt(mut v) => {
                if let Some(part) =
                    [&mut v.dither, &mut v.soft, &mut v.focus, &mut v.convergence, &mut v.glow].into_iter().find(|p| **p)
                {
                    *part = false;
                } else if v.bezel != 0 {
                    (v.bezel, v.bezel_extended) = (0, false);
                } else if v.spot {
                    v.spot = false;
                } else {
                    return None;
                }
                Some(Variant::Crt(v))
            }
        }
    }

    fn source(self) -> &'static str {
        match self {
            Variant::Signal { .. } => SIGNAL_HLSL30,
            Variant::Crt(_) => CRT_HLSL30,
        }
    }
}

fn code(source: &str, target: &CStr) -> Option<Code> {
    let bytes = compile(NAME, source, target, 0)?;
    Some(bytes.as_chunks().0.iter().map(|word| u32::from_le_bytes(*word)).collect())
}

pub fn vertex() -> Option<Code> {
    static CODE: OnceLock<Option<Code>> = OnceLock::new();
    CODE.get_or_init(|| code(VERTEX_HLSL, c"vs_3_0")).clone()
}

/// The shader for this variant, or the closest simpler one that this computer's compiler can make.
pub fn pixel(variant: Variant) -> Option<Code> {
    static CODES: LazyLock<Mutex<HashMap<Variant, Option<Code>>>> = LazyLock::new(Default::default);
    if let Some(known) = lock(&CODES).get(&variant) {
        return known.clone();
    }
    let made = std::iter::successors(Some(variant), |v| v.simpler()).find_map(|v| {
        let code = code(&(v.defines() + v.source()), c"ps_3_0").filter(|c| fits_registers(c))?;
        static LOGGED: [AtomicBool; 2] = [const { AtomicBool::new(false) }; 2];
        let (pass, logged) = match v {
            Variant::Signal { .. } => ("signal", &LOGGED[0]),
            Variant::Crt(_) => ("CRT", &LOGGED[1]),
        };
        if v != variant && !logged.swap(true, Relaxed) {
            log!("{NAME}: this computer's shader compiler needs a simpler {pass} pass for some looks.");
        }
        Some(code)
    });
    lock(&CODES).insert(variant, made.clone());
    made
}

/// A pixel shader of model 3.0 has constant registers c0 to c223 and temporary registers r0 to r31. Some compilers
/// (Wine's) go past those without failing, and such a shader draws garbage.
fn fits_registers(code: &[u32]) -> bool {
    const END: u32 = 0xFFFF;
    const COMMENT: u32 = 0xFFFE;
    const DCL: u32 = 31;
    const DEF: u32 = 81;
    let mut rest = code.get(1..).unwrap_or_default();
    while let Some((token, after)) = rest.split_first() {
        let operation = token & 0xFFFF;
        if *token == END {
            break;
        }
        let length = if operation == COMMENT { token >> 16 & 0x7FFF } else { token >> 24 & 15 } as usize;
        let operands = &after[..length.min(after.len())];
        let fits = match operation {
            COMMENT | DCL => true,
            // The first is the register, the others its value.
            DEF => operands.first().is_none_or(|to| to & 0x7FF < 224),
            _ => operands.iter().all(|o| (o >> 28 & 7 | o >> 8 & 0x18) != 0 || o & 0x7FF < 32),
        };
        if !fits {
            return false;
        }
        rest = &after[operands.len()..];
    }
    true
}
