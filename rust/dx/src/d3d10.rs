//! The filter on a Direct3D 10 swap chain: the steps of the Direct3D 11 pass through the Direct3D 10 device, which is also
//! its own context. No HDR, and no search for black bars.

use phosphor_core::params::{Params, SIGNAL_H, SIGNAL_W};
use phosphor_core::status::Output;
use phosphor_d3d::format::{self, Color};
use phosphor_d3d::shader;
use phosphor_win::game::{Retry, game};
use phosphor_win::log;
use windows::Win32::Foundation::{S_OK, TRUE};
use windows::Win32::Graphics::Direct3D::{D3D_PRIMITIVE_TOPOLOGY, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST};
use windows::Win32::Graphics::Direct3D10::*;
use windows::Win32::Graphics::Dxgi::Common::{DXGI_FORMAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_SAMPLE_DESC};
use windows::Win32::Graphics::Dxgi::IDXGISwapChain;
use windows::core::{BOOL, IUnknown, Interface, Result};

const NAME: &str = "Direct3D 10";
/// Frames of GPU timing in flight.
const TIMERS: usize = 4;

/// One swap chain's pass. It lives as long as the swap chain.
pub struct Pass {
    device: ID3D10Device,
    /// Shaders or states failed: never tried again.
    broken: bool,
    /// The frame copy failed: tried again when `retry` is ready.
    failed: bool,
    retry: Retry,
    unsupported: bool,
    tools: Option<Tools>,
    timers: [Option<Timer>; TIMERS],
    picture: Option<Picture>,
    frame: usize,
}

/// Made once.
struct Tools {
    vertex: ID3D10VertexShader,
    signal: ID3D10PixelShader,
    crt: ID3D10PixelShader,
    signal_numbers: ID3D10Buffer,
    crt_numbers: ID3D10Buffer,
    signal_target: ID3D10RenderTargetView,
    signal_view: ID3D10ShaderResourceView,
    sampler: ID3D10SamplerState,
    raster: ID3D10RasterizerState,
}

/// Made for the back buffer's size and format.
struct Picture {
    shape: Shape,
    shader_srgb: bool,
    copy: ID3D10Texture2D,
    view: ID3D10ShaderResourceView,
}
#[derive(Clone, Copy, PartialEq)]
struct Shape {
    width: u32,
    height: u32,
    format: DXGI_FORMAT,
    samples: u32,
}

struct Timer {
    disjoint: ID3D10Query,
    begin: ID3D10Query,
    end: ID3D10Query,
    issued: bool,
}

/// The object a Direct3D call makes.
fn made<T>(make: impl FnOnce(Option<*mut Option<T>>) -> Result<()>) -> Option<T> {
    let mut out = None;
    make(Some(&mut out)).ok()?;
    out
}

fn numbers_buffer(device: &ID3D10Device, bytes: usize) -> Option<ID3D10Buffer> {
    let desc = D3D10_BUFFER_DESC {
        ByteWidth: bytes as u32,
        Usage: D3D10_USAGE_DYNAMIC,
        BindFlags: D3D10_BIND_CONSTANT_BUFFER.0 as u32,
        CPUAccessFlags: D3D10_CPU_ACCESS_WRITE.0 as u32,
        MiscFlags: 0,
    };
    // SAFETY: `desc` outlives the call.
    made(|out| unsafe { device.CreateBuffer(&desc, None, out) })
}

fn texture(device: &ID3D10Device, width: u32, height: u32, format: DXGI_FORMAT, bind: i32) -> Option<ID3D10Texture2D> {
    let desc = D3D10_TEXTURE2D_DESC {
        Width: width,
        Height: height,
        MipLevels: 1,
        ArraySize: 1,
        Format: format,
        SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
        Usage: D3D10_USAGE_DEFAULT,
        BindFlags: bind as u32,
        ..Default::default()
    };
    // SAFETY: `desc` outlives the call.
    unsafe { device.CreateTexture2D(&desc, None) }.ok()
}

impl Tools {
    fn new(device: &ID3D10Device) -> Option<Tools> {
        let code = shader::model4()?;
        let light = D3D10_BIND_RENDER_TARGET.0 | D3D10_BIND_SHADER_RESOURCE.0;
        // Half floats hold linear light without banding.
        let signal = texture(device, SIGNAL_W, SIGNAL_H, DXGI_FORMAT_R16G16B16A16_FLOAT, light)?;
        let linear = D3D10_SAMPLER_DESC {
            Filter: D3D10_FILTER_MIN_MAG_MIP_LINEAR,
            AddressU: D3D10_TEXTURE_ADDRESS_CLAMP,
            AddressV: D3D10_TEXTURE_ADDRESS_CLAMP,
            AddressW: D3D10_TEXTURE_ADDRESS_CLAMP,
            ComparisonFunc: D3D10_COMPARISON_NEVER,
            MaxLOD: D3D10_FLOAT32_MAX,
            ..Default::default()
        };
        let raster = D3D10_RASTERIZER_DESC {
            FillMode: D3D10_FILL_SOLID,
            CullMode: D3D10_CULL_NONE,
            DepthClipEnable: TRUE,
            ..Default::default()
        };
        // SAFETY: everything the calls point to outlives them.
        unsafe {
            Some(Tools {
                vertex: made(|out| device.CreateVertexShader(&code.vertex, out))?,
                signal: made(|out| device.CreatePixelShader(&code.signal, out))?,
                crt: made(|out| device.CreatePixelShader(&code.crt, out))?,
                signal_numbers: numbers_buffer(device, size_of::<phosphor_core::params::Signal>())?,
                crt_numbers: numbers_buffer(device, size_of::<phosphor_core::params::Crt>())?,
                signal_target: made(|out| device.CreateRenderTargetView(&signal, None, out))?,
                signal_view: made(|out| device.CreateShaderResourceView(&signal, None, out))?,
                sampler: made(|out| device.CreateSamplerState(&linear, out))?,
                raster: made(|out| device.CreateRasterizerState(&raster, out))?,
            })
        }
    }

    /// Both passes: the copy to the picture's part of the signal texture, and that to all of `target`.
    /// # Safety
    /// The objects belong to the device.
    unsafe fn draw(&self, d: &ID3D10Device, picture: &Picture, params: &Params, target: ID3D10RenderTargetView) {
        write(&self.crt_numbers, params.crt.words());
        write(&self.signal_numbers, params.signal.words());
        let fill = |pixel, numbers: &ID3D10Buffer, view: &ID3D10ShaderResourceView, target, [width, height]: [u32; 2]| {
            let all = D3D10_VIEWPORT { TopLeftX: 0, TopLeftY: 0, Width: width, Height: height, MinDepth: 0.0, MaxDepth: 1.0 };
            // SAFETY: as this function's.
            unsafe {
                // The target first, so a texture is no longer bound as one when it is read.
                d.OMSetRenderTargets(Some(&[Some(target)]), None);
                d.PSSetShader(pixel);
                d.PSSetShaderResources(0, Some(&[Some(view.clone())]));
                d.PSSetConstantBuffers(0, Some(&[Some(numbers.clone())]));
                d.RSSetViewports(Some(&[all]));
                d.Draw(3, 0);
            }
        };
        // SAFETY: as this function's.
        unsafe {
            d.SetPredication(None, false);
            d.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            d.IASetInputLayout(None);
            d.VSSetShader(&self.vertex);
            d.GSSetShader(None);
            d.PSSetSamplers(0, Some(&[Some(self.sampler.clone())]));
            d.RSSetState(&self.raster);
            d.OMSetBlendState(None, &[1.0; 4], u32::MAX);
            d.OMSetDepthStencilState(None, 0);
        }
        fill(&self.signal, &self.signal_numbers, &picture.view, self.signal_target.clone(), params.grid);
        let size = [picture.shape.width, picture.shape.height];
        fill(&self.crt, &self.crt_numbers, &self.signal_view, target, size);
    }
}

fn write<const N: usize>(buffer: &ID3D10Buffer, numbers: [u32; N]) {
    let mut to = std::ptr::null_mut();
    // SAFETY: the buffers here are as large as what is written to them.
    unsafe {
        if buffer.Map(D3D10_MAP_WRITE_DISCARD, 0, &mut to).is_ok() {
            to.cast::<[u32; N]>().write(numbers);
            buffer.Unmap();
        }
    }
}

impl Picture {
    fn new(device: &ID3D10Device, shape: Shape, shader_srgb: bool) -> Option<Picture> {
        let copy = texture(device, shape.width, shape.height, shape.format, D3D10_BIND_SHADER_RESOURCE.0)?;
        // SAFETY: a view of the whole texture just made.
        let view = made(|out| unsafe { device.CreateShaderResourceView(&copy, None, out) })?;
        Some(Picture { shape, shader_srgb, copy, view })
    }
}

impl Timer {
    fn new(device: &ID3D10Device) -> Option<Timer> {
        let query = |kind| {
            let desc = D3D10_QUERY_DESC { Query: kind, MiscFlags: 0 };
            // SAFETY: `desc` outlives the call.
            made(|out| unsafe { device.CreateQuery(&desc, out) })
        };
        Some(Timer {
            disjoint: query(D3D10_QUERY_TIMESTAMP_DISJOINT)?,
            begin: query(D3D10_QUERY_TIMESTAMP)?,
            end: query(D3D10_QUERY_TIMESTAMP)?,
            issued: false,
        })
    }
    /// Milliseconds of a few frames ago, if the GPU is done with it.
    fn read(&mut self) -> Option<f64> {
        if !self.issued {
            return None;
        }
        let clock: D3D10_QUERY_DATA_TIMESTAMP_DISJOINT = query_data(&self.disjoint)?;
        let begin: u64 = query_data(&self.begin)?;
        let end: u64 = query_data(&self.end)?;
        self.issued = false;
        let steps = end.checked_sub(begin).filter(|_| !clock.Disjoint.as_bool() && clock.Frequency != 0)?;
        Some(steps as f64 * 1000.0 / clock.Frequency as f64)
    }
}

/// `T` is what the query's kind gives: plain numbers.
fn query_data<T: Default>(query: &ID3D10Query) -> Option<T> {
    let mut data = T::default();
    let (size, flags) = (size_of::<T>() as u32, D3D10_ASYNC_GETDATA_DONOTFLUSH.0 as u32);
    // SAFETY: Direct3D writes `size` bytes. The method's own form would hide S_FALSE, "not ready yet".
    let r = unsafe { (query.vtable().base__.GetData)(query.as_raw(), (&raw mut data).cast(), size, flags) };
    (r == S_OK).then_some(data)
}

impl Pass {
    /// `None`: not a Direct3D 10 device.
    pub fn new(device: &IUnknown) -> Option<Pass> {
        Some(Pass {
            device: device.cast().ok()?,
            broken: false,
            failed: false,
            retry: Retry::default(),
            unsupported: false,
            tools: None,
            timers: Default::default(),
            picture: None,
            frame: 0,
        })
    }

    /// Decide anew what to do with the format at the next present: the color space changed.
    pub fn reset(&mut self) {
        self.picture = None;
        self.unsupported = false;
    }

    /// Filters the back buffer and reports the frame, whatever happens.
    pub fn draw(&mut self, swap: &IDXGISwapChain, color: &Color) {
        if self.run(swap, color).is_none() {
            game().after_frame(false, None);
        }
    }

    fn not_supported(&mut self, format: DXGI_FORMAT, why: &str) {
        if !std::mem::replace(&mut self.unsupported, true) {
            log!("{NAME} swap chain not filtered (format {}): {why}", format.0);
        }
        game().set_output(Output::NotSupported);
    }

    fn run(&mut self, swap: &IDXGISwapChain, color: &Color) -> Option<()> {
        if self.failed {
            if self.broken || !self.retry.ready() {
                return None;
            }
            self.failed = false;
        }
        // SAFETY: gives a number.
        let level9 =
            self.device.cast::<ID3D10Device1>().is_ok_and(|d| unsafe { d.GetFeatureLevel() }.0 < D3D10_FEATURE_LEVEL_10_0.0);
        if level9 {
            self.not_supported(DXGI_FORMAT(0), "the game uses a Direct3D 9-class feature level.");
            return None;
        }
        // Borrowed for this frame only, so the game can resize.
        // SAFETY: Direct3D fills in `desc`.
        let (back, desc) = unsafe {
            let back: ID3D10Texture2D = swap.GetBuffer(0).ok()?;
            let mut desc = D3D10_TEXTURE2D_DESC::default();
            back.GetDesc(&mut desc);
            (back, desc)
        };
        if desc.BindFlags & D3D10_BIND_RENDER_TARGET.0 as u32 == 0 || desc.ArraySize != 1 {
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
        let (tools, picture) = (self.tools.as_ref()?, self.picture.as_ref()?);
        let d = &self.device;

        let multisampled = shape.samples > 1;
        let dimension = if multisampled { D3D10_RTV_DIMENSION_TEXTURE2DMS } else { D3D10_RTV_DIMENSION_TEXTURE2D };
        let view = D3D10_RENDER_TARGET_VIEW_DESC { Format: shape.format, ViewDimension: dimension, ..Default::default() };
        // SAFETY: `view` outlives the call.
        let target = made(|out| unsafe { d.CreateRenderTargetView(&back, Some(&view), out) })?;

        let slot = self.frame % TIMERS;
        self.frame = self.frame.wrapping_add(1);
        let mut timer = self.timers.get_mut(slot).and_then(Option::as_mut);
        let gpu_ms = timer.as_mut().and_then(|t| t.read());

        let saved = Saved::of(d);
        if game().wants_probe() {
            game().no_probe(NAME);
        }
        let params = format::params(shape.format, shape.width, shape.height, picture.shader_srgb, color);
        // SAFETY: all objects are this device's and outlive the calls. The textures have the same size and format.
        unsafe {
            if multisampled {
                d.ResolveSubresource(&picture.copy, 0, &back, 0, shape.format);
            } else {
                d.CopyResource(&picture.copy, &back);
            }
            if let Some(t) = &timer {
                t.disjoint.Begin();
                t.begin.End();
            }
            tools.draw(d, picture, &params, target);
            if let Some(t) = &mut timer {
                t.end.End();
                t.disjoint.End();
                t.issued = true;
            }
        }
        saved.restore(d);
        game().set_output(Output::Filtered);
        game().after_frame(true, gpu_ms);
        Some(())
    }

    /// Makes what a frame of this shape needs.
    fn prepare(&mut self, shape: Shape, color: &Color) -> Option<()> {
        let Some(shader_srgb) = format::plan(shape.format, color) else {
            self.not_supported(shape.format, "this version handles SDR only.");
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
            self.retry.failed("Direct3D 10: could not make the frame copy");
            return None;
        }
        let Shape { width, height, format, samples } = shape;
        let how = if shader_srgb { "encoded by the shader" } else { "sRGB views" };
        log!("{NAME} swap chain {width}x{height} ready (format {}, {samples} samples, {how}).", format.0);
        Some(())
    }
}

/// The pipeline state the pass changes.
#[derive(Default)]
struct Saved {
    topology: D3D_PRIMITIVE_TOPOLOGY,
    layout: Option<ID3D10InputLayout>,
    vertex: Option<ID3D10VertexShader>,
    geometry: Option<ID3D10GeometryShader>,
    pixel: Option<ID3D10PixelShader>,
    view: Option<ID3D10ShaderResourceView>,
    sampler: Option<ID3D10SamplerState>,
    numbers: Option<ID3D10Buffer>,
    raster: Option<ID3D10RasterizerState>,
    viewports: [D3D10_VIEWPORT; D3D10_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE as usize],
    viewport_count: u32,
    targets: [Option<ID3D10RenderTargetView>; D3D10_SIMULTANEOUS_RENDER_TARGET_COUNT as usize],
    depth_view: Option<ID3D10DepthStencilView>,
    blend: Option<ID3D10BlendState>,
    blend_factor: [f32; 4],
    sample_mask: u32,
    depth: Option<ID3D10DepthStencilState>,
    stencil: u32,
    predicate: Option<ID3D10Predicate>,
    predicate_value: BOOL,
}

impl Saved {
    fn of(d: &ID3D10Device) -> Saved {
        let mut s = Saved::default();
        // SAFETY: Direct3D fills in as much as there is room for.
        unsafe {
            s.topology = d.IAGetPrimitiveTopology();
            s.layout = d.IAGetInputLayout().ok();
            s.vertex = d.VSGetShader().ok();
            s.geometry = d.GSGetShader().ok();
            s.pixel = d.PSGetShader().ok();
            d.PSGetShaderResources(0, Some(std::slice::from_mut(&mut s.view)));
            d.PSGetSamplers(0, Some(std::slice::from_mut(&mut s.sampler)));
            d.PSGetConstantBuffers(0, Some(std::slice::from_mut(&mut s.numbers)));
            s.raster = d.RSGetState().ok();
            s.viewport_count = s.viewports.len() as u32;
            d.RSGetViewports(&mut s.viewport_count, Some(s.viewports.as_mut_ptr()));
            d.OMGetRenderTargets(Some(&mut s.targets), Some(&mut s.depth_view));
            d.OMGetBlendState(Some(&mut s.blend), Some(&mut s.blend_factor), Some(&mut s.sample_mask));
            d.OMGetDepthStencilState(Some(&mut s.depth), Some(&mut s.stencil));
            d.GetPredication(Some(&mut s.predicate), Some(&mut s.predicate_value));
        }
        s
    }

    fn restore(self, d: &ID3D10Device) {
        // SAFETY: the device's own state, read by `of`.
        unsafe {
            d.IASetPrimitiveTopology(self.topology);
            d.IASetInputLayout(self.layout.as_ref());
            d.VSSetShader(self.vertex.as_ref());
            d.GSSetShader(self.geometry.as_ref());
            d.PSSetShader(self.pixel.as_ref());
            d.PSSetShaderResources(0, Some(&[self.view]));
            d.PSSetSamplers(0, Some(&[self.sampler]));
            d.PSSetConstantBuffers(0, Some(&[self.numbers]));
            d.RSSetState(self.raster.as_ref());
            let used = self.viewports.len().min(self.viewport_count as usize);
            d.RSSetViewports(Some(&self.viewports[..used]));
            d.OMSetRenderTargets(Some(&self.targets), self.depth_view.as_ref());
            d.OMSetBlendState(self.blend.as_ref(), &self.blend_factor, self.sample_mask);
            d.OMSetDepthStencilState(self.depth.as_ref(), self.stencil);
            d.SetPredication(self.predicate.as_ref(), self.predicate_value.as_bool());
        }
    }
}
