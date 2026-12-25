//! The filter on a Direct3D 9 back buffer: a copy of it, the signal pass (the frame on the original grid, into the signal
//! texture) and the CRT pass (the signal texture into the back buffer). The game's state is put back afterward: a state
//! block holds it, except for the render targets and the depth buffer.

use std::collections::HashMap;
use std::ptr::{null, null_mut};
use std::sync::atomic::AtomicU32;

use phosphor_core::params::{Frame, Params, SIGNAL_H, SIGNAL_W, field_shift};
use phosphor_core::status::Output;
use phosphor_win::game::{Retry, game};
use phosphor_win::log;
use windows::Win32::Graphics::Direct3D9::*;

use super::probe::{Probe, answer};
use super::shaders::{self, Variant};
use super::{NAME, counted};

const TIMERS: usize = 4;
/// Looks whose shaders are kept in the device.
const KEPT_SHADERS: usize = 32;
/// A copy for a window that hasn't shown a picture for this many presents goes.
const IDLE: u64 = 240;

/// Phosphor in one device.
#[derive(Default)]
pub struct Pass {
    retry: Retry,
    failed: bool,
    logged_format: bool,
    logged_shader: bool,
    presents: u64,
    objects: Option<Objects>,
    /// `None`: can't be made.
    shaders: HashMap<Variant, Option<IDirect3DPixelShader9>>,
    /// One per size and format: a game may show several windows.
    copies: Vec<Copy>,
}
// SAFETY: a game that uses its device from several threads tells Direct3D so, and one thread at a time gets here.
unsafe impl Send for Pass {}

struct Objects {
    vertex: IDirect3DVertexShader9,
    layout: IDirect3DVertexDeclaration9,
    signal: Picture,
    timers: [Option<Timer>; TIMERS],
    /// How many pictures the game can draw into at once, up to 4.
    targets: u32,
}

/// A texture that can be drawn into.
struct Picture {
    texture: IDirect3DTexture9,
    surface: IDirect3DSurface9,
}

/// The frame as the game drew it.
struct Copy {
    size: [u32; 2],
    format: D3DFORMAT,
    picture: Picture,
    /// The graphics card turns sRGB into light when it reads this format, and back when it writes.
    srgb_read: bool,
    srgb_write: bool,
    probe: Option<Probe>,
    no_probe: bool,
    last: u64,
}

struct Timer {
    disjoint: IDirect3DQuery9,
    begin: IDirect3DQuery9,
    end: IDirect3DQuery9,
    frequency: IDirect3DQuery9,
    running: bool,
}

#[repr(C)]
struct Vertex {
    at: [f32; 4],
    uv: [f32; 2],
}

/// Bits per color, `None` for formats that aren't filtered: floating point (HDR) and anything unusual.
fn bits(format: D3DFORMAT) -> Option<u32> {
    match format {
        D3DFMT_X8R8G8B8 | D3DFMT_A8R8G8B8 | D3DFMT_R5G6B5 | D3DFMT_X1R5G5B5 | D3DFMT_A1R5G5B5 => Some(8),
        D3DFMT_A2R10G10B10 | D3DFMT_A2B10G10R10 => Some(10),
        _ => None,
    }
}

impl Picture {
    fn new(device: &IDirect3DDevice9, [w, h]: [u32; 2], format: D3DFORMAT) -> Option<Picture> {
        let mut texture: Option<IDirect3DTexture9> = None;
        // SAFETY: gives the objects or fails.
        unsafe {
            let (usage, pool) = (D3DUSAGE_RENDERTARGET as u32, D3DPOOL_DEFAULT);
            device.CreateTexture(w, h, 1, usage, format, pool, &mut texture, null_mut()).ok()?;
            let texture = texture?;
            Some(Picture { surface: texture.GetSurfaceLevel(0).ok()?, texture })
        }
    }
}

impl Timer {
    fn new(device: &IDirect3DDevice9) -> Option<Timer> {
        // SAFETY: gives a query or fails.
        let query = |kind| unsafe { device.CreateQuery(kind) }.ok();
        Some(Timer {
            disjoint: query(D3DQUERYTYPE_TIMESTAMPDISJOINT)?,
            begin: query(D3DQUERYTYPE_TIMESTAMP)?,
            end: query(D3DQUERYTYPE_TIMESTAMP)?,
            frequency: query(D3DQUERYTYPE_TIMESTAMPFREQ)?,
            running: false,
        })
    }
    fn start(&self) {
        // SAFETY: has no conditions.
        let _ = unsafe { self.disjoint.Issue(D3DISSUE_BEGIN).and_then(|()| self.begin.Issue(D3DISSUE_END)) };
    }
    fn stop(&mut self) {
        for query in [&self.end, &self.frequency, &self.disjoint] {
            // SAFETY: has no conditions.
            let _ = unsafe { query.Issue(D3DISSUE_END) };
        }
        self.running = true;
    }
    /// Milliseconds, once the graphics card is done.
    fn read(&mut self) -> Option<f64> {
        if !self.running {
            return None;
        }
        let disjoint: i32 = answer(&self.disjoint)?;
        let [begin, end, frequency]: [u64; 3] = [answer(&self.begin)?, answer(&self.end)?, answer(&self.frequency)?];
        self.running = false;
        (disjoint == 0 && frequency != 0).then_some(())?;
        Some(end.checked_sub(begin)? as f64 * 1000.0 / frequency as f64)
    }
}

impl Objects {
    fn new(device: &IDirect3DDevice9) -> Option<Objects> {
        let element = |offset, kind: D3DDECLTYPE, usage: D3DDECLUSAGE| D3DVERTEXELEMENT9 {
            Offset: offset,
            Type: kind.0 as u8,
            Usage: usage.0 as u8,
            ..Default::default()
        };
        let layout = [
            element(0, D3DDECLTYPE_FLOAT4, D3DDECLUSAGE_POSITION),
            element(16, D3DDECLTYPE_FLOAT2, D3DDECLUSAGE_TEXCOORD),
            D3DVERTEXELEMENT9 { Stream: 0xFF, Type: D3DDECLTYPE_UNUSED.0 as u8, ..Default::default() }, // the end
        ];
        let code = shaders::vertex()?;
        // SAFETY: the code and the layout are complete and outlive the calls.
        let (vertex, layout) =
            unsafe { (device.CreateVertexShader(code.as_ptr()).ok()?, device.CreateVertexDeclaration(layout.as_ptr()).ok()?) };
        // Half floats where the card can draw to and filter them (every card of the Direct3D 10 class), else 10 bits.
        let signal = [D3DFMT_A16B16G16R16F, D3DFMT_A2B10G10R10, D3DFMT_A8R8G8B8].into_iter().find_map(|format| {
            let picture = Picture::new(device, [SIGNAL_W, SIGNAL_H], format)?;
            if format != D3DFMT_A16B16G16R16F {
                log!("{NAME}: no half-float render targets; the signal texture is {}.", format.0);
            }
            Some(picture)
        })?;
        let mut caps = D3DCAPS9::default();
        // SAFETY: `caps` outlives the call.
        let _ = unsafe { device.GetDeviceCaps(&mut caps) };
        Some(Objects {
            vertex,
            layout,
            signal,
            timers: std::array::from_fn(|_| Timer::new(device)),
            targets: caps.NumSimultaneousRTs.clamp(1, 4),
        })
    }
}

/// Whether the graphics card reads and writes this format as sRGB, which keeps the shaders short. It can't for 10-bit and
/// 16-bit formats.
fn srgb(device: &IDirect3DDevice9, format: D3DFORMAT) -> [bool; 2] {
    // Tests: 0 does sRGB in the shader always, 1 in hardware always.
    if let Some(forced) = std::env::var_os("PHOSPHOR_TEST_D3D9_SRGB") {
        return [forced == "1"; 2];
    }
    let (mut made, mut mode) = (D3DDEVICE_CREATION_PARAMETERS::default(), D3DDISPLAYMODE::default());
    // SAFETY: the structures outlive the calls.
    unsafe {
        let known = device.GetDirect3D().and_then(|d3d| {
            device.GetCreationParameters(&mut made)?;
            d3d.GetAdapterDisplayMode(made.AdapterOrdinal, &mut mode)?;
            Ok(d3d)
        });
        let Ok(d3d) = known else { return [false; 2] };
        let (adapter, kind) = (made.AdapterOrdinal, made.DeviceType);
        let can = |usage: i32, what| d3d.CheckDeviceFormat(adapter, kind, mode.Format, usage as u32, what, format).is_ok();
        [
            can(D3DUSAGE_QUERY_SRGBREAD | D3DUSAGE_QUERY_FILTER, D3DRTYPE_TEXTURE),
            can(D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_SRGBWRITE, D3DRTYPE_SURFACE),
        ]
    }
}

impl Pass {
    /// Draws the filter over `back`. `None` when nothing was drawn, otherwise what it cost a few frames ago, when known.
    /// `held` counts the device's references that the objects here hold.
    pub fn draw(&mut self, held: &AtomicU32, device: &IDirect3DDevice9, back: &IDirect3DSurface9) -> Option<Option<f64>> {
        if self.failed {
            self.failed = !self.retry.ready();
        }
        if self.failed {
            return None;
        }
        let mut desc = D3DSURFACE_DESC::default();
        // SAFETY: `desc` outlives the call.
        unsafe { back.GetDesc(&mut desc) }.ok()?;
        let Some(bits) = bits(desc.Format) else {
            if !self.logged_format {
                log!("{NAME} back buffer not filtered (format {}): this version handles SDR only.", desc.Format.0);
            }
            self.logged_format = true;
            game().set_output(Output::NotSupported);
            return None;
        };
        self.presents += 1;
        let copy = match self.prepare(held, device, &desc) {
            Ok(copy) => copy,
            Err(what) => {
                self.failed = true;
                self.retry.failed(what);
                return None;
            }
        };
        let (srgb_read, srgb_write) = (self.copies[copy].srgb_read, self.copies[copy].srgb_write);
        let frame = Frame { width: desc.Width, height: desc.Height, decode_srgb: !srgb_read, encode_srgb: !srgb_write, bits };
        let params = game().params(frame);
        let signal = self.shader(held, device, Variant::signal(&params.signal, !srgb_read));
        let shaders = signal.zip(self.shader(held, device, Variant::crt(&params.crt)));
        let Some((signal, crt)) = shaders else {
            if !self.logged_shader {
                log!("{NAME}: the filter's shader could not be made for these settings; frames pass through.");
            }
            self.logged_shader = true;
            return None;
        };
        let cost = self.render(held, device, back, copy, &params, [&signal, &crt])?;
        self.retry = Retry::default(); // it works: a later failure gets all its tries
        game().set_output(Output::Filtered);
        Some(cost)
    }

    /// Makes what is missing for this back buffer. Gives its place in `copies`.
    fn prepare(&mut self, held: &AtomicU32, device: &IDirect3DDevice9, desc: &D3DSURFACE_DESC) -> Result<usize, &'static str> {
        if self.objects.is_none() {
            self.objects = counted(held, device, || Objects::new(device));
            self.objects.as_ref().ok_or("Direct3D 9: could not set up the filter")?;
        }
        // Here and not when a new one comes: then the frame's other shader is in use, and would go uncounted.
        if self.shaders.len() >= KEPT_SHADERS {
            counted(held, device, || self.shaders.clear());
        }
        let now = self.presents;
        if self.copies.iter().any(|c| c.last + IDLE < now) {
            counted(held, device, || self.copies.retain(|c| c.last + IDLE >= now));
        }
        let size = [desc.Width, desc.Height];
        let at = match self.copies.iter().position(|c| c.size == size && c.format == desc.Format) {
            Some(at) => at,
            None => {
                let picture = counted(held, device, || Picture::new(device, size, desc.Format));
                let picture = picture.ok_or("Direct3D 9: could not make the frame copy")?;
                let [srgb_read, srgb_write] = srgb(device, desc.Format);
                log!(
                    "{NAME} back buffer {}x{} ready (format {}, {} samples, sRGB in hardware: read {}, write {}).",
                    desc.Width,
                    desc.Height,
                    desc.Format.0,
                    desc.MultiSampleType.0,
                    i32::from(srgb_read),
                    i32::from(srgb_write)
                );
                self.copies.push(Copy {
                    size,
                    format: desc.Format,
                    picture,
                    srgb_read,
                    srgb_write,
                    probe: None,
                    no_probe: false,
                    last: now,
                });
                self.copies.len() - 1
            }
        };
        self.copies[at].last = now;
        Ok(at)
    }

    fn shader(&mut self, held: &AtomicU32, device: &IDirect3DDevice9, variant: Variant) -> Option<IDirect3DPixelShader9> {
        if let Some(known) = self.shaders.get(&variant) {
            return known.clone();
        }
        let made = counted(held, device, || {
            let code = shaders::pixel(variant)?;
            // SAFETY: the code is complete and outlives the call.
            unsafe { device.CreatePixelShader(code.as_ptr()) }.ok()
        });
        self.shaders.insert(variant, made.clone());
        made
    }

    fn render(
        &mut self,
        held: &AtomicU32,
        device: &IDirect3DDevice9,
        back: &IDirect3DSurface9,
        copy: usize,
        params: &Params,
        [signal_shader, crt_shader]: [&IDirect3DPixelShader9; 2],
    ) -> Option<Option<f64>> {
        let copy = &mut self.copies[copy];
        let objects = self.objects.as_mut()?;
        let timer = &mut objects.timers[self.presents as usize % TIMERS];
        let cost = timer.as_mut().and_then(Timer::read);

        // SAFETY: gives objects or fails, which leaves the game's state alone.
        let (state, targets, depth) = unsafe {
            // Made and freed every frame: a kept one would keep what the game has bound, and through it the device.
            let state = device.CreateStateBlock(D3DSBT_ALL).ok()?;
            let targets: [_; 4] =
                std::array::from_fn(|i| ((i as u32) < objects.targets).then(|| device.GetRenderTarget(i as u32).ok()).flatten());
            device.StretchRect(back, null(), &copy.picture.surface, null(), D3DTEXF_NONE).ok()?;
            (state, targets, device.GetDepthStencilSurface().ok())
        };
        if game().wants_probe() {
            if copy.probe.is_none() && !copy.no_probe {
                copy.probe = counted(held, device, || Probe::new(device, copy.size, copy.format));
                if copy.probe.is_none() {
                    copy.no_probe = true;
                    game().no_probe(NAME);
                }
            }
            if let Some(probe) = &mut copy.probe {
                probe.run(device, &copy.picture.surface);
            }
        }

        if let Some(timer) = timer {
            timer.start();
        }
        // SAFETY: every object belongs to this device, and the numbers outlive their calls. A call that fails leaves
        // this one frame without the filter; the game's state comes back in any case.
        unsafe {
            let scene = device.BeginScene().is_ok();
            for i in 1..objects.targets {
                let _ = device.SetRenderTarget(i, None);
            }
            let _ = device.SetDepthStencilSurface(None);
            for (what, value) in [
                (D3DRS_ZENABLE, 0),
                (D3DRS_ZWRITEENABLE, 0),
                (D3DRS_ALPHABLENDENABLE, 0),
                (D3DRS_ALPHATESTENABLE, 0),
                (D3DRS_STENCILENABLE, 0),
                (D3DRS_CULLMODE, D3DCULL_NONE.0 as u32),
                (D3DRS_SCISSORTESTENABLE, 0),
                (D3DRS_COLORWRITEENABLE, 0xF),
                (D3DRS_FOGENABLE, 0),
                (D3DRS_CLIPPLANEENABLE, 0),
                (D3DRS_FILLMODE, D3DFILL_SOLID.0 as u32),
                (D3DRS_MULTISAMPLEANTIALIAS, 0),
                // The game's texture coordinates may wrap around; ours go straight from edge to edge.
                (D3DRS_WRAP0, 0),
            ] {
                let _ = device.SetRenderState(what, value);
            }
            for (what, value) in [
                (D3DSAMP_MINFILTER, D3DTEXF_LINEAR.0),
                (D3DSAMP_MAGFILTER, D3DTEXF_LINEAR.0),
                (D3DSAMP_MIPFILTER, D3DTEXF_NONE.0),
                (D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP.0),
                (D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP.0),
            ] {
                let _ = device.SetSamplerState(0, what, value as u32);
            }
            let _ = device.SetVertexShader(&objects.vertex);
            let _ = device.SetVertexDeclaration(&objects.layout);

            // The signal texture holds linear light, so nothing is converted there.
            let step = Step {
                to: &objects.signal.surface,
                size: params.grid,
                from: &copy.picture.texture,
                srgb: [copy.srgb_read, false],
                shader: signal_shader,
            };
            step.draw(device, &signal_numbers(params));
            let step = Step {
                to: back,
                size: copy.size,
                from: &objects.signal.texture,
                srgb: [false, copy.srgb_write],
                shader: crt_shader,
            };
            step.draw(device, &crt_numbers(params));

            if scene {
                let _ = device.EndScene();
            }
            if let Some(timer) = timer {
                timer.stop();
            }
            for (i, target) in (0..objects.targets).zip(&targets) {
                // The first can't be nothing.
                if i > 0 || target.is_some() {
                    let _ = device.SetRenderTarget(i, target.as_ref());
                }
            }
            let _ = device.SetDepthStencilSurface(depth.as_ref());
            // Last: a new render target changes the viewport.
            let _ = state.Apply();
        }
        Some(cost)
    }
}

/// One full-size draw.
struct Step<'a> {
    to: &'a IDirect3DSurface9,
    size: [u32; 2],
    from: &'a IDirect3DTexture9,
    /// Converted by the graphics card on reading and on writing.
    srgb: [bool; 2],
    shader: &'a IDirect3DPixelShader9,
}
impl Step<'_> {
    /// # Safety
    /// Everything belongs to `device`, which is ready for the filter's draws.
    unsafe fn draw(&self, device: &IDirect3DDevice9, numbers: &[[f32; 4]]) {
        let [w, h] = self.size;
        // Pixel centers sit on whole numbers in Direct3D 9, so everything moves by half a pixel.
        let (dx, dy) = (1.0 / w as f32, 1.0 / h as f32);
        let corners = [[0.0, 0.0], [1.0, 0.0], [0.0, 1.0], [1.0, 1.0]]
            .map(|[u, v]| Vertex { at: [u * 2.0 - 1.0 - dx, 1.0 - v * 2.0 + dy, 0.0, 1.0], uv: [u, v] });
        let viewport = D3DVIEWPORT9 { X: 0, Y: 0, Width: w, Height: h, MinZ: 0.0, MaxZ: 1.0 };
        let [read, write] = self.srgb.map(u32::from);
        // SAFETY: as this function's; the structures outlive the calls.
        unsafe {
            let _ = device.SetRenderTarget(0, self.to);
            let _ = device.SetViewport(&viewport);
            let _ = device.SetRenderState(D3DRS_SRGBWRITEENABLE, write);
            let _ = device.SetTexture(0, self.from);
            let _ = device.SetSamplerState(0, D3DSAMP_SRGBTEXTURE, read);
            let _ = device.SetPixelShader(self.shader);
            let _ = device.SetPixelShaderConstantF(0, numbers.as_ptr().cast(), numbers.len() as u32);
            let _ = device.DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, corners.as_ptr().cast(), size_of::<Vertex>() as u32);
        }
    }
}

/// c0 to c6 of signal_sm3.hlsl.
fn signal_numbers(params: &Params) -> [[f32; 4]; 7] {
    let s = &params.signal;
    let field = s.transpose >> 1;
    let line = [if field == 2 { 0.5 } else { 0.0 }, if field != 0 { 0.5 } else { 1.0 }];
    [
        s.rows[0],
        s.rows[1],
        s.rows[2],
        s.in_rect,
        [s.in_size[0], s.in_size[1], s.grid[0], s.grid[1]],
        s.cable,
        [(s.frame % 1024) as f32, s.black, line[0], line[1]],
    ]
}

/// c0 to c7 of crt_sm3.hlsl. c5 and half of c6 are its fixed numbers.
fn crt_numbers(params: &Params) -> [[f32; 4]; 8] {
    let c = &params.crt;
    [
        c.out_rect,
        [c.out_size[0], c.out_size[1], c.grid[0], c.grid[1]],
        [c.texture[0], c.texture[1], c.scan_strength, c.beam_min],
        [c.beam_max, c.mask_strength, c.mask_highlights, c.blur],
        [c.glow, c.brightness, c.curve, c.convergence],
        [0.327_591_1, 1.061_405_4, -1.453_152, 1.421_413_8],
        [-0.284_496_74, 0.254_829_6, field_shift(c.transpose), 5040.0],
        [c.bezel_size, c.bezel_reflect, c.bezel_glow, c.dither],
    ]
}
