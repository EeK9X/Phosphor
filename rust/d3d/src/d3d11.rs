//! The filter on a Direct3D 11 swap chain, on the game's immediate context just before its present: a copy of the back
//! buffer (resolved if it is multisampled), the signal pass (the frame on the original grid, into the signal texture) and
//! the CRT pass (the signal texture into the back buffer). All pipeline state it touches is read first and put back after,
//! so the game's next frame starts where it left off.

use phosphor_core::params::{PROBE_LINES, Params, SIGNAL_H, SIGNAL_W, level_float, level8, level10, probe_pos};
use phosphor_core::status::Output;
use phosphor_win::game::{Retry, game};
use phosphor_win::log;
use windows::Win32::Foundation::{S_OK, TRUE};
use windows::Win32::Graphics::Direct3D::{
    D3D_FEATURE_LEVEL_10_0, D3D_PRIMITIVE_TOPOLOGY, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, D3D_SRV_DIMENSION_TEXTURE2D,
};
use windows::Win32::Graphics::Direct3D11::*;
use windows::Win32::Graphics::Dxgi::Common::{
    DXGI_FORMAT, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_SAMPLE_DESC,
};
use windows::Win32::Graphics::Dxgi::IDXGISwapChain;
use windows::core::{BOOL, IUnknown, Interface, Result};

use crate::format::{self, Color};
use crate::hdr;
use crate::shader;

/// What HDR output draws into instead of the back buffer.
pub type Target = hdr::Target<ID3D11Texture2D>;

const NAME: &str = "Direct3D 11";
/// Class instances per shader stage; Direct3D allows 253.
const INSTANCES: usize = 256;
/// Unordered access views of the output stage in Direct3D 11.0.
const VIEWS: usize = 8;
/// Frames of GPU timing, and probes for black bars, in flight.
const TIMERS: usize = 4;
const PROBES: usize = 3;

/// One swap chain's pass. It lives as long as the swap chain.
pub struct Pass {
    device: ID3D11Device,
    context: ID3D11DeviceContext,
    context1: Option<ID3D11DeviceContext1>,
    /// Shaders or states failed: never tried again.
    broken: bool,
    /// The frame copy failed: tried again when `retry` is ready.
    failed: bool,
    retry: Retry,
    unsupported: bool,
    tools: Option<Tools>,
    timers: [Option<Timer>; TIMERS],
    picture: Option<Picture>,
    pass_through: Option<PassThrough>,
    pass_through_broken: bool,
    pass_through_logged: bool,
    frame: usize,
    next_probe: usize,
    levels: [Vec<u8>; 2],
    /// About 10 KB, so not on the game's stack.
    saved: Box<Saved>,
}

/// Made once.
struct Tools {
    vertex: ID3D11VertexShader,
    signal: ID3D11PixelShader,
    crt: ID3D11PixelShader,
    signal_numbers: ID3D11Buffer,
    crt_numbers: ID3D11Buffer,
    signal_target: ID3D11RenderTargetView,
    signal_view: ID3D11ShaderResourceView,
    sampler: ID3D11SamplerState,
    raster: ID3D11RasterizerState,
}

/// For HDR output with the filter off, made on first use.
struct PassThrough {
    vertex: ID3D11VertexShader,
    pixel: ID3D11PixelShader,
    numbers: ID3D11Buffer,
    raster: ID3D11RasterizerState,
}

/// Made for the back buffer's size and format.
struct Picture {
    shape: Shape,
    shader_srgb: bool,
    copy: ID3D11Texture2D,
    view: ID3D11ShaderResourceView,
    probes: [Option<Probe>; PROBES],
}
#[derive(Clone, Copy, PartialEq)]
struct Shape {
    width: u32,
    height: u32,
    format: DXGI_FORMAT,
    samples: u32,
}

struct Timer {
    disjoint: ID3D11Query,
    begin: ID3D11Query,
    end: ID3D11Query,
    issued: bool,
}

/// One-pixel columns and rows of the frame, in memory the CPU reads a few frames later.
struct Probe {
    cols: ID3D11Texture2D,
    rows: ID3D11Texture2D,
    issued: bool,
}

/// The object a Direct3D call makes.
fn made<T>(make: impl FnOnce(Option<*mut Option<T>>) -> Result<()>) -> Option<T> {
    let mut out = None;
    make(Some(&mut out)).ok()?;
    out
}

fn numbers_buffer(device: &ID3D11Device, bytes: usize) -> Option<ID3D11Buffer> {
    let desc = D3D11_BUFFER_DESC {
        ByteWidth: bytes as u32,
        Usage: D3D11_USAGE_DYNAMIC,
        BindFlags: D3D11_BIND_CONSTANT_BUFFER.0 as u32,
        CPUAccessFlags: D3D11_CPU_ACCESS_WRITE.0 as u32,
        ..Default::default()
    };
    // SAFETY: `desc` outlives the call.
    made(|out| unsafe { device.CreateBuffer(&desc, None, out) })
}

fn texture(device: &ID3D11Device, width: u32, height: u32, format: DXGI_FORMAT, bind: i32) -> Option<ID3D11Texture2D> {
    let staging = bind == 0;
    let desc = D3D11_TEXTURE2D_DESC {
        Width: width,
        Height: height,
        MipLevels: 1,
        ArraySize: 1,
        Format: format,
        SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
        Usage: if staging { D3D11_USAGE_STAGING } else { D3D11_USAGE_DEFAULT },
        BindFlags: bind as u32,
        CPUAccessFlags: if staging { D3D11_CPU_ACCESS_READ.0 as u32 } else { 0 },
        ..Default::default()
    };
    // SAFETY: `desc` outlives the call.
    made(|out| unsafe { device.CreateTexture2D(&desc, None, out) })
}

fn raster(device: &ID3D11Device) -> Option<ID3D11RasterizerState> {
    let desc = D3D11_RASTERIZER_DESC {
        FillMode: D3D11_FILL_SOLID,
        CullMode: D3D11_CULL_NONE,
        DepthClipEnable: TRUE,
        ..Default::default()
    };
    // SAFETY: `desc` outlives the call.
    made(|out| unsafe { device.CreateRasterizerState(&desc, out) })
}

impl Tools {
    fn new(device: &ID3D11Device) -> Option<Tools> {
        let code = shader::model4()?;
        let light = D3D11_BIND_RENDER_TARGET.0 | D3D11_BIND_SHADER_RESOURCE.0;
        // Half floats hold linear light without banding.
        let signal = texture(device, SIGNAL_W, SIGNAL_H, DXGI_FORMAT_R16G16B16A16_FLOAT, light)?;
        let linear = D3D11_SAMPLER_DESC {
            Filter: D3D11_FILTER_MIN_MAG_MIP_LINEAR,
            AddressU: D3D11_TEXTURE_ADDRESS_CLAMP,
            AddressV: D3D11_TEXTURE_ADDRESS_CLAMP,
            AddressW: D3D11_TEXTURE_ADDRESS_CLAMP,
            ComparisonFunc: D3D11_COMPARISON_NEVER,
            MaxLOD: D3D11_FLOAT32_MAX,
            ..Default::default()
        };
        // SAFETY: everything the calls point to outlives them.
        unsafe {
            Some(Tools {
                vertex: made(|out| device.CreateVertexShader(&code.vertex, None, out))?,
                signal: made(|out| device.CreatePixelShader(&code.signal, None, out))?,
                crt: made(|out| device.CreatePixelShader(&code.crt, None, out))?,
                signal_numbers: numbers_buffer(device, size_of::<phosphor_core::params::Signal>())?,
                crt_numbers: numbers_buffer(device, size_of::<phosphor_core::params::Crt>())?,
                signal_target: made(|out| device.CreateRenderTargetView(&signal, None, out))?,
                signal_view: made(|out| device.CreateShaderResourceView(&signal, None, out))?,
                sampler: made(|out| device.CreateSamplerState(&linear, out))?,
                raster: raster(device)?,
            })
        }
    }
}

impl PassThrough {
    fn new(device: &ID3D11Device) -> Option<PassThrough> {
        let code = shader::model4()?;
        let pixel = shader::compile(NAME, hdr::PASS_THROUGH_HLSL, c"ps_4_0", 0)?;
        // SAFETY: the shaders' code outlives the calls.
        unsafe {
            Some(PassThrough {
                vertex: made(|out| device.CreateVertexShader(&code.vertex, None, out))?,
                pixel: made(|out| device.CreatePixelShader(&pixel, None, out))?,
                numbers: numbers_buffer(device, 16)?,
                raster: raster(device)?,
            })
        }
    }
}

impl Picture {
    fn new(device: &ID3D11Device, shape: Shape, shader_srgb: bool) -> Option<Picture> {
        let copy = texture(device, shape.width, shape.height, shape.format, D3D11_BIND_SHADER_RESOURCE.0)?;
        // SAFETY: a view of the whole texture just made.
        let view = made(|out| unsafe { device.CreateShaderResourceView(&copy, None, out) })?;
        Some(Picture { shape, shader_srgb, copy, view, probes: Default::default() })
    }
}

impl Timer {
    fn new(device: &ID3D11Device) -> Option<Timer> {
        let query = |kind| {
            let desc = D3D11_QUERY_DESC { Query: kind, MiscFlags: 0 };
            // SAFETY: `desc` outlives the call.
            made(|out| unsafe { device.CreateQuery(&desc, out) })
        };
        Some(Timer {
            disjoint: query(D3D11_QUERY_TIMESTAMP_DISJOINT)?,
            begin: query(D3D11_QUERY_TIMESTAMP)?,
            end: query(D3D11_QUERY_TIMESTAMP)?,
            issued: false,
        })
    }
    /// Milliseconds of a few frames ago, if the GPU is done with it.
    fn read(&mut self, context: &ID3D11DeviceContext) -> Option<f64> {
        if !self.issued {
            return None;
        }
        let clock: D3D11_QUERY_DATA_TIMESTAMP_DISJOINT = query_data(context, &self.disjoint)?;
        let begin: u64 = query_data(context, &self.begin)?;
        let end: u64 = query_data(context, &self.end)?;
        self.issued = false;
        let steps = end.checked_sub(begin).filter(|_| !clock.Disjoint.as_bool() && clock.Frequency != 0)?;
        Some(steps as f64 * 1000.0 / clock.Frequency as f64)
    }
}

/// `T` is what the query's kind gives: plain numbers.
fn query_data<T: Default>(context: &ID3D11DeviceContext, query: &ID3D11Query) -> Option<T> {
    let mut data = T::default();
    let (size, flags) = (size_of::<T>() as u32, D3D11_ASYNC_GETDATA_DONOTFLUSH.0 as u32);
    // SAFETY: Direct3D writes `size` bytes. The method's own form would hide S_FALSE, "not ready yet".
    let r = unsafe { (context.vtable().GetData)(context.as_raw(), query.as_raw(), (&raw mut data).cast(), size, flags) };
    (r == S_OK).then_some(data)
}

fn write<const N: usize>(context: &ID3D11DeviceContext, buffer: &ID3D11Buffer, numbers: [u32; N]) {
    let mut to = D3D11_MAPPED_SUBRESOURCE::default();
    // SAFETY: the buffers here are as large as what is written to them.
    unsafe {
        if context.Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, Some(&mut to)).is_ok() {
            to.pData.cast::<[u32; N]>().write(numbers);
            context.Unmap(buffer, 0);
        }
    }
}

impl Pass {
    /// `None`: not a Direct3D 11 device.
    pub fn new(device: &IUnknown) -> Option<Pass> {
        let device: ID3D11Device = device.cast().ok()?;
        // SAFETY: every device has one.
        let context = unsafe { device.GetImmediateContext() }.ok()?;
        Some(Pass {
            context1: context.cast().ok(),
            device,
            context,
            broken: false,
            failed: false,
            retry: Retry::default(),
            unsupported: false,
            tools: None,
            timers: Default::default(),
            picture: None,
            pass_through: None,
            pass_through_broken: false,
            pass_through_logged: false,
            frame: 0,
            next_probe: 0,
            levels: Default::default(),
            saved: Default::default(),
        })
    }

    /// Decide anew what to do with the format at the next present: the color space changed.
    pub fn reset(&mut self) {
        self.picture = None;
        self.unsupported = false;
    }

    /// Filters the back buffer and reports the frame, whatever happens. With HDR output `to` has the game's picture and
    /// the real back buffer.
    pub fn draw(&mut self, swap: &IDXGISwapChain, color: &Color, to: Option<&Target>) {
        if self.run(swap, color, to).is_none() {
            if let Some(to) = to {
                self.pass_through(to); // never leave an HDR swap chain's picture empty
            }
            game().after_frame(false, None);
        }
    }

    fn not_supported(&mut self, format: DXGI_FORMAT, why: &str) {
        if !std::mem::replace(&mut self.unsupported, true) {
            log!("{NAME} swap chain not filtered (format {}): {why}", format.0);
        }
        game().set_output(Output::NotSupported);
    }

    fn run(&mut self, swap: &IDXGISwapChain, color: &Color, to: Option<&Target>) -> Option<()> {
        if self.failed {
            if self.broken || !self.retry.ready() {
                return None;
            }
            self.failed = false;
        }
        // SAFETY: gives a number.
        if unsafe { self.device.GetFeatureLevel() }.0 < D3D_FEATURE_LEVEL_10_0.0 {
            self.not_supported(DXGI_FORMAT(0), "the game uses a Direct3D 9-class feature level.");
            return None;
        }
        // Borrowed for this frame only, so the game can resize.
        // SAFETY: Direct3D fills in `desc`.
        let (back, desc) = unsafe {
            let back: ID3D11Texture2D = swap.GetBuffer(0).ok()?;
            let mut desc = D3D11_TEXTURE2D_DESC::default();
            back.GetDesc(&mut desc);
            (back, desc)
        };
        if desc.BindFlags & D3D11_BIND_RENDER_TARGET.0 as u32 == 0 || desc.ArraySize != 1 {
            self.not_supported(desc.Format, "the back buffer can't be drawn to.");
            return None;
        }
        let shape = Shape { width: desc.Width, height: desc.Height, format: desc.Format, samples: desc.SampleDesc.Count };
        if self.picture.as_ref().is_some_and(|p| p.shape != shape) {
            self.picture = None;
        }
        if self.picture.is_none() {
            self.prepare(shape, color)?;
        }
        let (tools, picture) = (self.tools.as_ref()?, self.picture.as_mut()?);

        let multisampled = shape.samples > 1;
        let (target, format) = to.map_or((&back, shape.format), |to| (&to.real, DXGI_FORMAT_R16G16B16A16_FLOAT));
        let target = target_view(&self.device, target, format, multisampled)?;

        let slot = self.frame % TIMERS;
        self.frame = self.frame.wrapping_add(1);
        let mut timer = self.timers.get_mut(slot).and_then(Option::as_mut);
        let c = &self.context;
        let gpu_ms = timer.as_mut().and_then(|t| t.read(c));

        self.saved.save(c, self.context1.as_ref());
        // SAFETY: the textures have the same size and format.
        unsafe {
            if multisampled {
                c.ResolveSubresource(&picture.copy, 0, &back, 0, shape.format);
            } else {
                c.CopyResource(&picture.copy, &back);
            }
        }
        if game().wants_probe() {
            picture.probe(&self.device, c, &mut self.next_probe, &mut self.levels);
        }
        let mut params = format::params(shape.format, shape.width, shape.height, picture.shader_srgb, color);
        if let Some(to) = to {
            params.hdr_output(to.screen.paper, to.screen.peak);
        }
        // SAFETY: all objects are this device's and outlive the calls.
        unsafe {
            if let Some(t) = &timer {
                c.Begin(&t.disjoint);
                c.End(&t.begin);
            }
            tools.draw(c, picture, &params, target);
            if let Some(t) = &mut timer {
                c.End(&t.end);
                c.End(&t.disjoint);
                t.issued = true;
            }
        }
        self.saved.restore(c, self.context1.as_ref());
        game().set_output(Output::Filtered);
        game().after_frame(true, gpu_ms);
        Some(())
    }

    /// Makes what a frame of this shape needs.
    fn prepare(&mut self, shape: Shape, color: &Color) -> Option<()> {
        let Some(shader_srgb) = format::plan(shape.format, color) else {
            self.not_supported(shape.format, "HDR that isn't filtered, or an unusual format.");
            return None;
        };
        if self.tools.is_none() {
            self.tools = Tools::new(&self.device);
            if self.tools.is_none() {
                log!("{NAME}: could not set up the filter; frames pass through.");
                (self.failed, self.broken) = (true, true);
                return None;
            }
            // Without them the app shows no cost.
            self.timers = std::array::from_fn(|_| Timer::new(&self.device));
        }
        self.picture = Picture::new(&self.device, shape, shader_srgb);
        if self.picture.is_none() {
            self.failed = true;
            self.retry.failed("Direct3D 11: could not make the frame copy");
            return None;
        }
        let (Shape { width, height, format, samples }, format_kind) = (shape, how(shader_srgb));
        log!("{NAME} swap chain {width}x{height} ready (format {}, {samples} samples, {format_kind}).", format.0);
        Some(())
    }

    /// HDR output with the filter off: the game's picture into the real back buffer, unfiltered.
    pub fn pass_through(&mut self, to: &Target) {
        if self.copy_through(to).is_none() && !std::mem::replace(&mut self.pass_through_logged, true) {
            log!("HDR output: could not copy the game's picture (the screen may stay dark until the next resize).");
        }
    }

    fn copy_through(&mut self, to: &Target) -> Option<()> {
        if self.pass_through.is_none() && !self.pass_through_broken {
            self.pass_through = PassThrough::new(&self.device);
            self.pass_through_broken = self.pass_through.is_none();
        }
        let tools = self.pass_through.as_ref()?;
        let mut desc = [D3D11_TEXTURE2D_DESC::default(); 2];
        // SAFETY: Direct3D fills in both. The game's picture says the game's own format (see the hook on GetDesc).
        unsafe {
            to.real.GetDesc(&mut desc[0]);
            to.game.GetDesc(&mut desc[1]);
        }
        let mut how = D3D11_SHADER_RESOURCE_VIEW_DESC {
            Format: desc[1].Format,
            ViewDimension: D3D_SRV_DIMENSION_TEXTURE2D,
            ..Default::default()
        };
        how.Anonymous.Texture2D.MipLevels = 1;
        // SAFETY: `how` outlives the call.
        let view = made(|out| unsafe { self.device.CreateShaderResourceView(&to.game, Some(&how), out) })?;
        let target = target_view(&self.device, &to.real, desc[0].Format, false)?;
        let c = &self.context;
        write(c, &tools.numbers, hdr::pass_through_scale(to.screen).map(f32::to_bits));
        self.saved.save(c, self.context1.as_ref());
        // SAFETY: all objects are this device's and outlive the calls.
        unsafe {
            start(c, &tools.vertex, &tools.raster);
            draw(c, &tools.pixel, &tools.numbers, view, target, [desc[0].Width, desc[0].Height]);
        }
        self.saved.restore(c, self.context1.as_ref());
        Some(())
    }
}

fn how(shader_srgb: bool) -> &'static str {
    if shader_srgb { "encoded by the shader" } else { "sRGB views" }
}

fn target_view(
    device: &ID3D11Device,
    texture: &ID3D11Texture2D,
    format: DXGI_FORMAT,
    multisampled: bool,
) -> Option<ID3D11RenderTargetView> {
    let dimension = if multisampled { D3D11_RTV_DIMENSION_TEXTURE2DMS } else { D3D11_RTV_DIMENSION_TEXTURE2D };
    let desc = D3D11_RENDER_TARGET_VIEW_DESC { Format: format, ViewDimension: dimension, ..Default::default() };
    // SAFETY: `desc` outlives the call.
    made(|out| unsafe { device.CreateRenderTargetView(texture, Some(&desc), out) })
}

/// The state every draw here uses.
/// # Safety
/// The objects belong to the context's device.
unsafe fn start(c: &ID3D11DeviceContext, vertex: &ID3D11VertexShader, raster: &ID3D11RasterizerState) {
    // SAFETY: as this function's.
    unsafe {
        c.SetPredication(None, false);
        c.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c.IASetInputLayout(None);
        c.VSSetShader(vertex, None);
        c.HSSetShader(None, None);
        c.DSSetShader(None, None);
        c.GSSetShader(None, None);
        c.RSSetState(raster);
        c.OMSetBlendState(None, Some(&[1.0; 4]), u32::MAX);
        c.OMSetDepthStencilState(None, 0);
    }
}

/// Fills `size` pixels of `target` from `view`.
/// # Safety
/// As `start`.
unsafe fn draw(
    c: &ID3D11DeviceContext,
    pixel: &ID3D11PixelShader,
    numbers: &ID3D11Buffer,
    view: ID3D11ShaderResourceView,
    target: ID3D11RenderTargetView,
    size: [u32; 2],
) {
    let [width, height] = size.map(|n| n as f32);
    let viewport = D3D11_VIEWPORT { TopLeftX: 0.0, TopLeftY: 0.0, Width: width, Height: height, MinDepth: 0.0, MaxDepth: 1.0 };
    // SAFETY: as this function's.
    unsafe {
        // The target first, so a texture is no longer bound as one when it is read.
        c.OMSetRenderTargets(Some(&[Some(target)]), None);
        c.PSSetShader(pixel, None);
        c.PSSetShaderResources(0, Some(&[Some(view)]));
        c.PSSetConstantBuffers(0, Some(&[Some(numbers.clone())]));
        c.RSSetViewports(Some(&[viewport]));
        c.Draw(3, 0);
    }
}

impl Tools {
    /// Both passes: the copy to the picture's part of the signal texture, and that to all of `target`.
    /// # Safety
    /// As `start`.
    unsafe fn draw(&self, c: &ID3D11DeviceContext, picture: &Picture, params: &Params, target: ID3D11RenderTargetView) {
        write(c, &self.crt_numbers, params.crt.words());
        write(c, &self.signal_numbers, params.signal.words());
        // SAFETY: as this function's.
        unsafe {
            start(c, &self.vertex, &self.raster);
            c.PSSetSamplers(0, Some(&[Some(self.sampler.clone())]));
            draw(c, &self.signal, &self.signal_numbers, picture.view.clone(), self.signal_target.clone(), params.grid);
            let size = [picture.shape.width, picture.shape.height];
            draw(c, &self.crt, &self.crt_numbers, self.signal_view.clone(), target, size);
        }
    }
}

impl Picture {
    /// Reads finished probes, which never waits, and starts a new one from the frame copy.
    fn probe(&mut self, device: &ID3D11Device, c: &ID3D11DeviceContext, next: &mut usize, levels: &mut [Vec<u8>; 2]) {
        for probe in self.probes.iter_mut().flatten().filter(|p| p.issued) {
            probe.read(c, self.shape, levels);
        }
        let Some(slot) = self.probes.get_mut(*next % PROBES) else { return };
        if slot.as_ref().is_some_and(|p| p.issued) {
            return; // the GPU hasn't caught up: skip this one
        }
        let Shape { width, height, format, .. } = self.shape;
        let lines = PROBE_LINES as u32;
        if slot.is_none() {
            let cols = texture(device, lines, height, format, 0);
            let rows = texture(device, width, lines, format, 0);
            *slot = cols.zip(rows).map(|(cols, rows)| Probe { cols, rows, issued: false });
        }
        let Some(probe) = slot else { return };
        for i in 0..PROBE_LINES {
            let (x, y) = (probe_pos(i, width), probe_pos(i, height));
            let col = D3D11_BOX { left: x, top: 0, front: 0, right: x + 1, bottom: height, back: 1 };
            let row = D3D11_BOX { left: 0, top: y, front: 0, right: width, bottom: y + 1, back: 1 };
            // SAFETY: both boxes are inside the copy, and fit where they go.
            unsafe {
                c.CopySubresourceRegion(&probe.cols, 0, i as u32, 0, 0, &self.copy, 0, Some(&col));
                c.CopySubresourceRegion(&probe.rows, 0, 0, i as u32, 0, &self.copy, 0, Some(&row));
            }
        }
        probe.issued = true;
        *next = next.wrapping_add(1);
        game().probe_started(NAME);
    }
}

impl Probe {
    fn read(&mut self, c: &ID3D11DeviceContext, shape: Shape, levels: &mut [Vec<u8>; 2]) {
        let map = |texture: &ID3D11Texture2D| {
            let mut m = D3D11_MAPPED_SUBRESOURCE::default();
            // SAFETY: `m` outlives the call, which fails while the GPU still writes.
            unsafe { c.Map(texture, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT.0 as u32, Some(&mut m)) }.ok().map(|()| m)
        };
        let Some(cols) = map(&self.cols) else { return };
        let rows = map(&self.rows);
        if let Some(rows) = &rows {
            let [col_levels, row_levels] = levels;
            col_levels.clear();
            row_levels.clear();
            // SAFETY: the textures are this large, and mapped until below.
            unsafe {
                for i in 0..PROBE_LINES {
                    col_levels.extend((0..shape.height as usize).map(|y| level(&cols, shape.format, i, y)));
                    row_levels.extend((0..shape.width as usize).map(|x| level(rows, shape.format, x, i)));
                }
            }
            self.issued = false;
        }
        // SAFETY: both were mapped above.
        unsafe {
            if rows.is_some() {
                c.Unmap(&self.rows, 0);
            }
            c.Unmap(&self.cols, 0);
        }
        if rows.is_some() {
            game().feed_probe(shape.width, shape.height, &levels[0], &levels[1]);
        }
    }
}

/// The brightness of a pixel.
/// # Safety
/// The mapped texture has a pixel of `format` there.
unsafe fn level(m: &D3D11_MAPPED_SUBRESOURCE, format: DXGI_FORMAT, x: usize, y: usize) -> u8 {
    // SAFETY: as this function's.
    unsafe {
        let line = m.pData.cast::<u8>().add(y * m.RowPitch as usize);
        match format {
            DXGI_FORMAT_R16G16B16A16_FLOAT => level_float(line.cast::<[u16; 4]>().add(x).read_unaligned()),
            DXGI_FORMAT_R10G10B10A2_UNORM => level10(line.cast::<u32>().add(x).read_unaligned()),
            _ => level8(line.cast::<[u8; 4]>().add(x).read_unaligned()),
        }
    }
}

/// The pipeline state the pass changes.
#[derive(Default)]
struct Saved {
    topology: D3D_PRIMITIVE_TOPOLOGY,
    layout: Option<ID3D11InputLayout>,
    vertex: Stage<ID3D11VertexShader>,
    hull: Stage<ID3D11HullShader>,
    domain: Stage<ID3D11DomainShader>,
    geometry: Stage<ID3D11GeometryShader>,
    pixel: Stage<ID3D11PixelShader>,
    view: Option<ID3D11ShaderResourceView>,
    sampler: Option<ID3D11SamplerState>,
    numbers: Option<ID3D11Buffer>,
    /// The part of the constant buffer, in Direct3D 11.1.
    numbers_first: u32,
    numbers_count: u32,
    raster: Option<ID3D11RasterizerState>,
    viewports: [D3D11_VIEWPORT; D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE as usize],
    viewport_count: u32,
    targets: [Option<ID3D11RenderTargetView>; D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT as usize],
    depth_view: Option<ID3D11DepthStencilView>,
    written: [Option<ID3D11UnorderedAccessView>; VIEWS],
    blend: Option<ID3D11BlendState>,
    blend_factor: [f32; 4],
    sample_mask: u32,
    depth: Option<ID3D11DepthStencilState>,
    stencil: u32,
    predicate: Option<ID3D11Predicate>,
    predicate_value: BOOL,
}

/// A shader and its class instances.
struct Stage<T> {
    shader: Option<T>,
    instances: [Option<ID3D11ClassInstance>; INSTANCES],
    count: u32,
}
impl<T> Default for Stage<T> {
    fn default() -> Self {
        Stage { shader: None, instances: [const { None }; INSTANCES], count: 0 }
    }
}

macro_rules! save {
    ($c:ident.$get:ident => $stage:expr) => {
        $stage.count = INSTANCES as u32;
        $c.$get(&mut $stage.shader, Some($stage.instances.as_mut_ptr()), Some(&mut $stage.count));
    };
}
macro_rules! restore {
    ($c:ident.$set:ident <= $stage:expr) => {
        let used = &mut $stage.instances[..INSTANCES.min($stage.count as usize)];
        $c.$set($stage.shader.take().as_ref(), Some(used));
        used.fill(None);
    };
}

impl Saved {
    fn save(&mut self, c: &ID3D11DeviceContext, c1: Option<&ID3D11DeviceContext1>) {
        // SAFETY: Direct3D fills in as much as there is room for. Everything it adds a reference to is empty here.
        unsafe {
            self.topology = c.IAGetPrimitiveTopology();
            self.layout = c.IAGetInputLayout().ok();
            save!(c.VSGetShader => self.vertex);
            save!(c.HSGetShader => self.hull);
            save!(c.DSGetShader => self.domain);
            save!(c.GSGetShader => self.geometry);
            save!(c.PSGetShader => self.pixel);
            c.PSGetShaderResources(0, Some(std::slice::from_mut(&mut self.view)));
            c.PSGetSamplers(0, Some(std::slice::from_mut(&mut self.sampler)));
            (self.numbers_first, self.numbers_count) = (0, 0);
            match c1 {
                Some(c1) => {
                    let part = (Some(&raw mut self.numbers_first), Some(&raw mut self.numbers_count));
                    c1.PSGetConstantBuffers1(0, 1, Some(&mut self.numbers), part.0, part.1);
                }
                None => c.PSGetConstantBuffers(0, Some(std::slice::from_mut(&mut self.numbers))),
            }
            self.raster = c.RSGetState().ok();
            self.viewport_count = self.viewports.len() as u32;
            c.RSGetViewports(&mut self.viewport_count, Some(self.viewports.as_mut_ptr()));
            let depth_view = Some(&raw mut self.depth_view);
            c.OMGetRenderTargetsAndUnorderedAccessViews(Some(&mut self.targets), depth_view, 0, Some(&mut self.written));
            c.OMGetBlendState(Some(&mut self.blend), Some(&mut self.blend_factor), Some(&mut self.sample_mask));
            c.OMGetDepthStencilState(Some(&mut self.depth), Some(&mut self.stencil));
            c.GetPredication(Some(&mut self.predicate), Some(&mut self.predicate_value));
        }
    }

    /// Puts it all back and lets go of it.
    fn restore(&mut self, c: &ID3D11DeviceContext, c1: Option<&ID3D11DeviceContext1>) {
        // SAFETY: the context's own state, read by `save`.
        unsafe {
            c.IASetPrimitiveTopology(self.topology);
            c.IASetInputLayout(self.layout.take().as_ref());
            restore!(c.VSSetShader <= self.vertex);
            restore!(c.HSSetShader <= self.hull);
            restore!(c.DSSetShader <= self.domain);
            restore!(c.GSSetShader <= self.geometry);
            restore!(c.PSSetShader <= self.pixel);
            c.PSSetShaderResources(0, Some(&[self.view.take()]));
            c.PSSetSamplers(0, Some(&[self.sampler.take()]));
            let numbers = [self.numbers.take()];
            match c1 {
                Some(c1) if numbers[0].is_some() && self.numbers_count != 0 => {
                    let part = (Some(&raw const self.numbers_first), Some(&raw const self.numbers_count));
                    c1.PSSetConstantBuffers1(0, 1, Some(numbers.as_ptr()), part.0, part.1);
                }
                _ => c.PSSetConstantBuffers(0, Some(&numbers)),
            }
            c.RSSetState(self.raster.take().as_ref());
            let used = self.viewports.len().min(self.viewport_count as usize);
            c.RSSetViewports(Some(&self.viewports[..used]));
            self.restore_targets(c);
            c.OMSetBlendState(self.blend.take().as_ref(), Some(&self.blend_factor), self.sample_mask);
            c.OMSetDepthStencilState(self.depth.take().as_ref(), self.stencil);
            c.SetPredication(self.predicate.take().as_ref(), self.predicate_value.as_bool());
        }
    }

    /// Setting only render targets would unbind the views pixel shaders write to, which share the slots after them.
    /// # Safety
    /// As `restore`.
    unsafe fn restore_targets(&mut self, c: &ID3D11DeviceContext) {
        let targets = std::mem::take(&mut self.targets);
        let written = std::mem::take(&mut self.written);
        let depth_view = self.depth_view.take();
        // SAFETY: as this function's.
        unsafe {
            if written.iter().all(Option::is_none) {
                return c.OMSetRenderTargets(Some(&targets), depth_view.as_ref());
            }
            let first = targets.iter().rposition(Option::is_some).map_or(0, |i| i + 1);
            let after = &written[first.min(VIEWS)..];
            let keep_counts = [u32::MAX; VIEWS];
            let (count, views, counts) = (after.len() as u32, Some(after.as_ptr()), Some(keep_counts.as_ptr()));
            let targets = Some(&targets[..first]);
            c.OMSetRenderTargetsAndUnorderedAccessViews(targets, depth_view.as_ref(), first as u32, count, views, counts);
        }
    }
}
