//! The filter on a Direct3D 12 swap chain. The work goes on the game's own command queue ahead of the present, so nothing
//! has to wait: a copy of the back buffer, the signal pass (the frame on the original grid, into the signal texture) and
//! the CRT pass (the signal texture into the back buffer).

use std::ffi::c_void;
use std::mem::ManuallyDrop;
use std::os::windows::io::{FromRawHandle, OwnedHandle};
use std::sync::atomic::{AtomicBool, Ordering::*};
use std::sync::{Mutex, OnceLock};
use std::time::{Duration, Instant};

use phosphor_core::params::{Params, SIGNAL_H, SIGNAL_W};
use phosphor_core::shaders::{CRT_HLSL50, SIGNAL_HLSL50};
use phosphor_core::status::Output;
use phosphor_d3d::format::{self, Color};
use phosphor_d3d::hdr;
use phosphor_d3d::shader::{self, Shaders};
use phosphor_win::game::game;
use phosphor_win::{guard, handle, log};
use windows::Win32::Foundation::{RECT, TRUE, WAIT_OBJECT_0};
use windows::Win32::Graphics::Direct3D::{D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, ID3DBlob};
use windows::Win32::Graphics::Direct3D12::*;
use windows::Win32::Graphics::Dxgi::Common::*;
use windows::Win32::Graphics::Dxgi::{IDXGISwapChain, IDXGISwapChain3};
use windows::Win32::System::LibraryLoader::{GetModuleHandleW, GetProcAddress};
use windows::Win32::System::Threading::{CreateEventW, WaitForSingleObject};
use windows::core::{HRESULT, Interface, Result, s, w};

use crate::hook::Hook;
use crate::lock;

pub type Target = hdr::Target<ID3D12Resource>;

const NAME: &str = "Direct3D 12";
/// Half floats hold linear light without banding.
const SIGNAL_FORMAT: DXGI_FORMAT = DXGI_FORMAT_R16G16B16A16_FLOAT;
/// Both passes' numbers, as 32-bit words.
const WORDS: u32 = 32;

pub static EXECUTE: Hook<1> = Hook::new("ExecuteCommandLists");
type Execute = unsafe extern "system" fn(*mut c_void, u32, *const *mut c_void);

/// A swap chain made before Phosphor came doesn't say which queue it is on, so while one waits, the last direct queue the
/// game submits work on is kept here.
static QUEUE_WANTED: AtomicBool = AtomicBool::new(false);
static LAST_QUEUE: Mutex<Option<ID3D12CommandQueue>> = Mutex::new(None);

pub unsafe extern "system" fn execute(queue: *mut c_void, count: u32, lists: *const *mut c_void) {
    if QUEUE_WANTED.load(Relaxed) {
        guard("Direct3D 12 queue", (), || {
            // SAFETY: the game's queue, for this call.
            let last = unsafe {
                let Some(queue) = ID3D12CommandQueue::from_raw_borrowed(&queue) else { return };
                if queue.GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT {
                    return;
                }
                lock(&LAST_QUEUE).replace(queue.clone())
            };
            drop(last); // not while the lock is held
        });
    }
    // SAFETY: the game's own call, with its own arguments.
    unsafe { EXECUTE.original::<Execute>(0)(queue, count, lists) }
}

/// Shader model 5.0. Compiled once, on first use.
pub fn shaders() -> Option<&'static Shaders> {
    static SHADERS: OnceLock<Option<Shaders>> = OnceLock::new();
    let make = |source, target| shader::compile(NAME, source, target, 0);
    SHADERS
        .get_or_init(|| {
            let vertex = make(shader::VERTEX_HLSL, c"vs_5_0")?;
            Some(Shaders { vertex, crt: make(CRT_HLSL50, c"ps_5_0")?, signal: make(SIGNAL_HLSL50, c"ps_5_0")? })
        })
        .as_ref()
}

fn pass_through_shader() -> Option<&'static Vec<u8>> {
    static SHADER: OnceLock<Option<Vec<u8>>> = OnceLock::new();
    SHADER.get_or_init(|| shader::compile(NAME, hdr::PASS_THROUGH_HLSL, c"ps_5_0", 0)).as_ref()
}

/// Why nothing was drawn.
pub enum Failed {
    /// Only this frame.
    Frame,
    /// Something couldn't be made: worth another try later.
    SetUp(&'static str),
}
impl From<windows::core::Error> for Failed {
    fn from(_: windows::core::Error) -> Self {
        Failed::Frame
    }
}

/// One swap chain's pass. It lives as long as the swap chain.
pub struct Pass {
    device: ID3D12Device,
    /// The one the swap chain presents on, `None` until the game shows it.
    queue: Option<ID3D12CommandQueue>,
    fence: Option<ID3D12Fence>,
    /// The fence's value after our last submit.
    submitted: u64,
    event: OwnedHandle,
    /// Milliseconds per timestamp step.
    step_ms: Option<f64>,
    unsupported: bool,
    /// The set-up failed: not tried again before `reset`.
    refused: bool,
    objects: Option<Objects>,
}

/// Made for the swap chain's size and format.
struct Objects {
    shape: Shape,
    formats: Formats,
    /// What the CRT pass draws in.
    target_format: DXGI_FORMAT,
    root: ID3D12RootSignature,
    signal: ID3D12PipelineState,
    crt: ID3D12PipelineState,
    /// HDR output with the filter off.
    pass_through: Option<ID3D12PipelineState>,
    /// Back buffer `i`, then signal texture `i`.
    targets: Views,
    /// Copy `i`, signal texture `i`, then the game's picture `i` for the pass-through.
    pictures: Views,
    timing: Option<Timing>,
    /// One per back buffer, so frames in flight never share one.
    slots: Vec<Slot>,
}

#[derive(Clone, Copy, PartialEq)]
struct Shape {
    width: u32,
    height: u32,
    format: DXGI_FORMAT,
    buffers: u32,
    /// HDR output: the passes draw into the real 16-bit float buffer.
    hdr: bool,
}

#[derive(Clone, Copy)]
struct Formats {
    /// Of the frame copy, and of views of it and of the back buffer: the sRGB twin of 8-bit formats.
    copy: DXGI_FORMAT,
    view: DXGI_FORMAT,
    srgb_views: bool,
}

struct Slot {
    copy: ID3D12Resource,
    signal: ID3D12Resource,
    allocator: ID3D12CommandAllocator,
    list: ID3D12GraphicsCommandList,
    /// The fence's value once the GPU is done with it.
    fence_value: u64,
    /// Both textures were read by the last frame's shaders, which decides the state they are in.
    used: bool,
    timed: bool,
}

struct Timing {
    queries: ID3D12QueryHeap,
    results: ID3D12Resource,
    /// Mapped as long as `results` lives: two timestamps per slot.
    data: *const u64,
}
// SAFETY: the mapping belongs to the device, not to a thread.
unsafe impl Send for Timing {}

struct Views {
    heap: ID3D12DescriptorHeap,
    step: u32,
}

/// The object a Direct3D call makes.
fn made<T>(make: impl FnOnce(*mut Option<T>) -> Result<()>) -> Option<T> {
    let mut out = None;
    make(&mut out).ok()?;
    out
}

/// A reference for a structure that is only read during a call.
fn lend<T: Interface>(object: &T) -> ManuallyDrop<Option<T>> {
    // SAFETY: an interface is one pointer. Without a drop the reference count stays as it is.
    unsafe { std::mem::transmute_copy(object) }
}

fn texture(
    device: &ID3D12Device,
    [width, height]: [u32; 2],
    format: DXGI_FORMAT,
    flags: D3D12_RESOURCE_FLAGS,
    state: D3D12_RESOURCE_STATES,
) -> Option<ID3D12Resource> {
    let heap = D3D12_HEAP_PROPERTIES { Type: D3D12_HEAP_TYPE_DEFAULT, ..Default::default() };
    let desc = D3D12_RESOURCE_DESC {
        Dimension: D3D12_RESOURCE_DIMENSION_TEXTURE2D,
        Width: width.into(),
        Height: height,
        DepthOrArraySize: 1,
        MipLevels: 1,
        Format: format,
        SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
        Flags: flags,
        ..Default::default()
    };
    // SAFETY: both structures outlive the call.
    made(|out| unsafe { device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, None, out) })
}

/// The same for the pictures HDR output hands the game.
pub fn stand_in(device: &ID3D12Device, size: [u32; 2], format: DXGI_FORMAT) -> Option<ID3D12Resource> {
    // COMMON is PRESENT: the state the game expects a back buffer in.
    texture(device, size, format, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON)
}

impl Views {
    fn new(device: &ID3D12Device, kind: D3D12_DESCRIPTOR_HEAP_TYPE, count: u32) -> Result<Views> {
        let shaders = kind == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        let desc = D3D12_DESCRIPTOR_HEAP_DESC {
            Type: kind,
            NumDescriptors: count,
            Flags: if shaders { D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE } else { D3D12_DESCRIPTOR_HEAP_FLAG_NONE },
            NodeMask: 0,
        };
        // SAFETY: `desc` outlives the call.
        unsafe { Ok(Views { heap: device.CreateDescriptorHeap(&desc)?, step: device.GetDescriptorHandleIncrementSize(kind) }) }
    }
    fn cpu(&self, i: u32) -> D3D12_CPU_DESCRIPTOR_HANDLE {
        // SAFETY: gives a number.
        let first = unsafe { self.heap.GetCPUDescriptorHandleForHeapStart() };
        D3D12_CPU_DESCRIPTOR_HANDLE { ptr: first.ptr + i as usize * self.step as usize }
    }
    fn gpu(&self, i: u32) -> D3D12_GPU_DESCRIPTOR_HANDLE {
        // SAFETY: gives a number.
        let first = unsafe { self.heap.GetGPUDescriptorHandleForHeapStart() };
        D3D12_GPU_DESCRIPTOR_HANDLE { ptr: first.ptr + u64::from(i) * u64::from(self.step) }
    }

    /// # Safety
    /// The GPU uses view `i` no more.
    unsafe fn read(&self, device: &ID3D12Device, i: u32, texture: &ID3D12Resource, format: DXGI_FORMAT) {
        let mut desc = D3D12_SHADER_RESOURCE_VIEW_DESC {
            Format: format,
            ViewDimension: D3D12_SRV_DIMENSION_TEXTURE2D,
            Shader4ComponentMapping: D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING,
            ..Default::default()
        };
        desc.Anonymous.Texture2D.MipLevels = 1;
        // SAFETY: `desc` outlives the call; the rest as this function's.
        unsafe { device.CreateShaderResourceView(texture, Some(&desc), self.cpu(i)) };
    }
    fn draw_into(&self, device: &ID3D12Device, i: u32, texture: &ID3D12Resource, format: DXGI_FORMAT) {
        let desc =
            D3D12_RENDER_TARGET_VIEW_DESC { Format: format, ViewDimension: D3D12_RTV_DIMENSION_TEXTURE2D, ..Default::default() };
        // SAFETY: `desc` outlives the call. The GPU doesn't read these: they are copied when a command is recorded.
        unsafe { device.CreateRenderTargetView(texture, Some(&desc), self.cpu(i)) };
    }
}

impl Timing {
    fn new(device: &ID3D12Device, slots: u32) -> Option<Timing> {
        let queries = D3D12_QUERY_HEAP_DESC { Type: D3D12_QUERY_HEAP_TYPE_TIMESTAMP, Count: 2 * slots, NodeMask: 0 };
        let heap = D3D12_HEAP_PROPERTIES { Type: D3D12_HEAP_TYPE_READBACK, ..Default::default() };
        let buffer = D3D12_RESOURCE_DESC {
            Dimension: D3D12_RESOURCE_DIMENSION_BUFFER,
            Width: 16 * u64::from(slots),
            Height: 1,
            DepthOrArraySize: 1,
            MipLevels: 1,
            SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
            Layout: D3D12_TEXTURE_LAYOUT_ROW_MAJOR,
            ..Default::default()
        };
        let state = D3D12_RESOURCE_STATE_COPY_DEST;
        let mut data = std::ptr::null_mut();
        // SAFETY: every structure outlives its call.
        unsafe {
            let queries = made(|out| device.CreateQueryHeap(&queries, out))?;
            let results: ID3D12Resource =
                made(|out| device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, state, None, out))?;
            results.Map(0, None, Some(&mut data)).ok()?;
            Some(Timing { queries, results, data: data.cast() })
        }
    }
}
impl Drop for Timing {
    fn drop(&mut self) {
        // SAFETY: it was mapped once, and `data` is used no more.
        unsafe { self.results.Unmap(0, None) };
    }
}

impl Slot {
    fn new(device: &ID3D12Device, size: [u32; 2], format: DXGI_FORMAT) -> Option<Slot> {
        let (none, target) = (D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        let copy = texture(device, size, format, none, D3D12_RESOURCE_STATE_COPY_DEST)?;
        let signal = texture(device, [SIGNAL_W, SIGNAL_H], SIGNAL_FORMAT, target, D3D12_RESOURCE_STATE_RENDER_TARGET)?;
        // SAFETY: the list is made with the allocator it is reset with later.
        unsafe {
            let kind = D3D12_COMMAND_LIST_TYPE_DIRECT;
            let allocator: ID3D12CommandAllocator = device.CreateCommandAllocator(kind).ok()?;
            let list: ID3D12GraphicsCommandList = device.CreateCommandList(0, kind, &allocator, None).ok()?;
            let _ = list.Close();
            Some(Slot { copy, signal, allocator, list, fence_value: 0, used: false, timed: false })
        }
    }
}

/// Numbers for the shader, one texture and a linear sampler.
fn root_signature(device: &ID3D12Device) -> Option<ID3D12RootSignature> {
    type Serialize = unsafe extern "system" fn(
        *const D3D12_ROOT_SIGNATURE_DESC,
        D3D_ROOT_SIGNATURE_VERSION,
        *mut Option<ID3DBlob>,
        *mut Option<ID3DBlob>,
    ) -> HRESULT;
    let texture = D3D12_DESCRIPTOR_RANGE { RangeType: D3D12_DESCRIPTOR_RANGE_TYPE_SRV, NumDescriptors: 1, ..Default::default() };
    let pixel = D3D12_SHADER_VISIBILITY_PIXEL;
    let numbers = D3D12_ROOT_PARAMETER {
        ParameterType: D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS,
        Anonymous: D3D12_ROOT_PARAMETER_0 { Constants: D3D12_ROOT_CONSTANTS { Num32BitValues: WORDS, ..Default::default() } },
        ShaderVisibility: pixel,
    };
    let table = D3D12_ROOT_PARAMETER {
        ParameterType: D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE,
        Anonymous: D3D12_ROOT_PARAMETER_0 {
            DescriptorTable: D3D12_ROOT_DESCRIPTOR_TABLE { NumDescriptorRanges: 1, pDescriptorRanges: &texture },
        },
        ShaderVisibility: pixel,
    };
    let sampler = D3D12_STATIC_SAMPLER_DESC {
        Filter: D3D12_FILTER_MIN_MAG_MIP_LINEAR,
        AddressU: D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
        AddressV: D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
        AddressW: D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
        ShaderVisibility: pixel,
        ..Default::default()
    };
    let parameters = [numbers, table];
    let desc = D3D12_ROOT_SIGNATURE_DESC {
        NumParameters: parameters.len() as u32,
        pParameters: parameters.as_ptr(),
        NumStaticSamplers: 1,
        pStaticSamplers: &sampler,
        Flags: D3D12_ROOT_SIGNATURE_FLAG_DENY_VERTEX_SHADER_ROOT_ACCESS
            | D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS
            | D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS
            | D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS,
    };
    let (mut code, mut errors) = (None, None);
    // SAFETY: d3d12.dll's function has this type, `desc` and what it points to outlive the call, and a blob has as many
    // bytes as it says.
    unsafe {
        let f = GetProcAddress(GetModuleHandleW(w!("d3d12.dll")).ok()?, s!("D3D12SerializeRootSignature"))?;
        let serialize = std::mem::transmute::<unsafe extern "system" fn() -> isize, Serialize>(f);
        serialize(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &mut code, &mut errors).ok().ok()?;
        let code = code?;
        let bytes = std::slice::from_raw_parts(code.GetBufferPointer().cast(), code.GetBufferSize());
        device.CreateRootSignature(0, bytes).ok()
    }
}

fn pipeline(
    device: &ID3D12Device,
    root: &ID3D12RootSignature,
    vertex: &[u8],
    pixel: &[u8],
    target: DXGI_FORMAT,
    what: &str,
) -> Option<ID3D12PipelineState> {
    let code = |code: &[u8]| D3D12_SHADER_BYTECODE { pShaderBytecode: code.as_ptr().cast(), BytecodeLength: code.len() };
    let mut desc = D3D12_GRAPHICS_PIPELINE_STATE_DESC {
        pRootSignature: lend(root),
        VS: code(vertex),
        PS: code(pixel),
        SampleMask: u32::MAX,
        RasterizerState: D3D12_RASTERIZER_DESC {
            FillMode: D3D12_FILL_MODE_SOLID,
            CullMode: D3D12_CULL_MODE_NONE,
            DepthClipEnable: TRUE,
            ..Default::default()
        },
        PrimitiveTopologyType: D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE,
        NumRenderTargets: 1,
        SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
        ..Default::default()
    };
    desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL.0 as u8;
    desc.RTVFormats[0] = target;
    // SAFETY: `desc` and what it points to outlive the call.
    unsafe { device.CreateGraphicsPipelineState(&desc) }
        .inspect_err(|e| log!("{NAME}: {what} not created (0x{:08x}).", e.code().0))
        .ok()
}

/// How to filter a back buffer. `None`: HDR, or a format this doesn't know.
fn plan(format: DXGI_FORMAT, color: &Color) -> Option<Formats> {
    let eight_bit = |copy, view| Some(Formats { copy, view, srgb_views: true });
    match format {
        DXGI_FORMAT_R8G8B8A8_UNORM | DXGI_FORMAT_R8G8B8A8_UNORM_SRGB => {
            eight_bit(DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)
        }
        DXGI_FORMAT_B8G8R8A8_UNORM | DXGI_FORMAT_B8G8R8A8_UNORM_SRGB => {
            eight_bit(DXGI_FORMAT_B8G8R8A8_TYPELESS, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB)
        }
        DXGI_FORMAT_R10G10B10A2_UNORM | DXGI_FORMAT_R16G16B16A16_FLOAT => {
            format::plan(format, color).map(|_| Formats { copy: format, view: format, srgb_views: false })
        }
        _ => None,
    }
}

impl Objects {
    fn new(device: &ID3D12Device, shape: Shape, formats: Formats, timed: bool) -> Option<Objects> {
        let code = shaders()?;
        let root = root_signature(device)?;
        let target_format = if shape.hdr { DXGI_FORMAT_R16G16B16A16_FLOAT } else { formats.view };
        let make = |pixel: &[u8], target, what| pipeline(device, &root, &code.vertex, pixel, target, what);
        let crt = make(&code.crt, target_format, "pipeline")?;
        let pass_through = match shape.hdr {
            true => Some(make(pass_through_shader()?, target_format, "HDR pass-through pipeline")?),
            false => None,
        };
        let signal = make(&code.signal, SIGNAL_FORMAT, "signal pipeline")?;
        let n = shape.buffers;
        let targets = Views::new(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2 * n).ok()?;
        let pictures = Views::new(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 3 * n).ok()?;
        let slots = (0..n)
            .map(|i| {
                let slot = Slot::new(device, [shape.width, shape.height], formats.copy)?;
                // SAFETY: no GPU work uses these views yet.
                unsafe {
                    pictures.read(device, i, &slot.copy, formats.view);
                    pictures.read(device, n + i, &slot.signal, SIGNAL_FORMAT);
                }
                targets.draw_into(device, n + i, &slot.signal, SIGNAL_FORMAT);
                Some(slot)
            })
            .collect::<Option<Vec<_>>>()?;
        log!(
            "{NAME} swap chain {}x{} ready (format {}, {n} buffers, {}{}).",
            shape.width,
            shape.height,
            shape.format.0,
            if formats.srgb_views { "sRGB views" } else { "encoded by the shader" },
            if shape.hdr { ", HDR output" } else { "" }
        );
        let timing = if timed { Timing::new(device, n) } else { None };
        Some(Objects { shape, formats, target_format, root, signal, crt, pass_through, targets, pictures, timing, slots })
    }

    /// Milliseconds the slot's last frame took on the GPU.
    fn time_taken(&self, index: u32, step_ms: Option<f64>) -> Option<f64> {
        let (timing, step_ms) = (self.timing.as_ref()?, step_ms?);
        // SAFETY: two timestamps per slot, written by a frame that has finished.
        let [begin, end] = unsafe { timing.data.cast::<[u64; 2]>().add(index as usize).read_volatile() };
        Some(end.checked_sub(begin)? as f64 * step_ms)
    }
}

fn barrier(list: &ID3D12GraphicsCommandList, r: &ID3D12Resource, from: D3D12_RESOURCE_STATES, to: D3D12_RESOURCE_STATES) {
    let transition = D3D12_RESOURCE_TRANSITION_BARRIER {
        pResource: lend(r),
        Subresource: D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
        StateBefore: from,
        StateAfter: to,
    };
    let barrier = D3D12_RESOURCE_BARRIER {
        Type: D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
        Flags: D3D12_RESOURCE_BARRIER_FLAG_NONE,
        Anonymous: D3D12_RESOURCE_BARRIER_0 { Transition: ManuallyDrop::new(transition) },
    };
    // SAFETY: `barrier` outlives the call; the list is being recorded.
    unsafe { list.ResourceBarrier(&[barrier]) };
}

/// Fills `size` pixels of a target from a picture.
/// # Safety
/// The list is being recorded, with the root signature and the views' heap set, and `numbers` has `count` words.
unsafe fn draw(
    list: &ID3D12GraphicsCommandList,
    pipeline: &ID3D12PipelineState,
    (numbers, count): (*const u32, u32),
    picture: D3D12_GPU_DESCRIPTOR_HANDLE,
    target: D3D12_CPU_DESCRIPTOR_HANDLE,
    [width, height]: [u32; 2],
) {
    let viewport = D3D12_VIEWPORT { Width: width as f32, Height: height as f32, MaxDepth: 1.0, ..Default::default() };
    let all = RECT { left: 0, top: 0, right: width.cast_signed(), bottom: height.cast_signed() };
    // SAFETY: as this function's.
    unsafe {
        list.SetPipelineState(pipeline);
        list.SetGraphicsRoot32BitConstants(0, count, numbers.cast(), 0);
        list.SetGraphicsRootDescriptorTable(1, picture);
        list.RSSetViewports(&[viewport]);
        list.RSSetScissorRects(&[all]);
        list.OMSetRenderTargets(1, Some(&target), false, None);
        list.DrawInstanced(3, 1, 0, 0);
    }
}

const PRESENT: D3D12_RESOURCE_STATES = D3D12_RESOURCE_STATE_PRESENT;
const DRAWN: D3D12_RESOURCE_STATES = D3D12_RESOURCE_STATE_RENDER_TARGET;
const COPIED: D3D12_RESOURCE_STATES = D3D12_RESOURCE_STATE_COPY_SOURCE;
const COPIED_INTO: D3D12_RESOURCE_STATES = D3D12_RESOURCE_STATE_COPY_DEST;
const READ: D3D12_RESOURCE_STATES = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

impl Pass {
    pub fn new(device: ID3D12Device, queue: Option<ID3D12CommandQueue>) -> Option<Pass> {
        // SAFETY: a new event that `OwnedHandle` closes.
        let event = unsafe { OwnedHandle::from_raw_handle(CreateEventW(None, false, false, None).ok()?.0) };
        let (fence, step_ms, objects) = (None, None, None);
        Some(Pass { device, queue, fence, submitted: 0, event, step_ms, unsupported: false, refused: false, objects })
    }

    /// The exact queue, seen when the swap chain was made.
    pub fn set_queue(&mut self, queue: &ID3D12CommandQueue) {
        self.queue.get_or_insert_with(|| queue.clone());
    }

    /// Start over at the next frame: the color space changed, or something failed.
    pub fn reset(&mut self) {
        self.wait_idle();
        self.objects = None;
        (self.unsupported, self.refused) = (false, false);
    }

    /// Our last frame has long run when this is called; at most 2 seconds.
    pub fn wait_idle(&self) {
        if let Some(fence) = &self.fence {
            self.wait_for(fence, self.submitted);
        }
    }

    fn wait_for(&self, fence: &ID3D12Fence, value: u64) -> bool {
        let until = Instant::now() + Duration::from_secs(2);
        // SAFETY: the event is ours and stays open.
        unsafe {
            while fence.GetCompletedValue() < value {
                let left = until.saturating_duration_since(Instant::now()).as_millis() as u32;
                if fence.SetEventOnCompletion(value, handle(&self.event)).is_err()
                    || WaitForSingleObject(handle(&self.event), left) != WAIT_OBJECT_0
                {
                    return false;
                }
            }
        }
        true
    }

    /// Whether there is a queue to draw on. For a swap chain made before Phosphor came it shows up with the game's next
    /// submit.
    pub fn ready(&mut self) -> std::result::Result<bool, Failed> {
        if self.queue.is_none() {
            let last = lock(&LAST_QUEUE).take();
            let ours = |q: &ID3D12CommandQueue| device_of(q).is_some_and(|d| d.as_raw() == self.device.as_raw());
            self.queue = last.filter(ours);
            QUEUE_WANTED.store(self.queue.is_none(), Relaxed);
            if self.queue.is_some() {
                log!("{NAME}: using the game's direct queue for a swap chain made before Phosphor loaded.");
            }
        }
        let Some(queue) = &self.queue else { return Ok(false) };
        if self.fence.is_none() {
            // SAFETY: makes a fence, and asks for a number.
            unsafe {
                let fence = self.device.CreateFence(0, D3D12_FENCE_FLAG_NONE);
                self.fence = Some(fence.map_err(|_| Failed::SetUp("Direct3D 12: could not make a fence"))?);
                self.step_ms = queue.GetTimestampFrequency().ok().filter(|f| *f != 0).map(|f| 1000.0 / f as f64);
            }
        }
        Ok(true)
    }

    /// Filters the frame about to be presented; the result is what an earlier frame cost. With HDR output `to` has the
    /// game's picture and the real back buffer.
    pub fn filter(
        &mut self,
        swap: &IDXGISwapChain,
        index: u32,
        color: &Color,
        to: Option<&Target>,
    ) -> std::result::Result<Option<f64>, Failed> {
        // SAFETY: borrowed for this frame only, so the game can resize.
        let back: ID3D12Resource = unsafe { swap.GetBuffer(index)? };
        self.prepare(swap, &back, color, to.is_some())?;
        let Some(o) = &mut self.objects else { return Err(Failed::Frame) };
        let gpu_ms = o.slots.get(index as usize).filter(|s| s.timed).and_then(|_| o.time_taken(index, self.step_ms));
        if game().wants_probe() {
            game().no_probe(NAME);
        }
        let Shape { width, height, .. } = o.shape;
        let mut params = format::params(o.formats.view, width, height, !o.formats.srgb_views, color);
        if let Some(to) = to {
            params.hdr_output(to.screen.paper, to.screen.peak);
        }
        self.submit(index, |device, o, slot| {
            // SAFETY: the slot's last frame has finished, and the back buffer is presentable now.
            unsafe { o.record(device, slot, index, &back, to.map(|to| &to.real), &params) }
        })?;
        if let Some(o) = &mut self.objects
            && let Some(slot) = o.slots.get_mut(index as usize)
        {
            slot.used = true;
            slot.timed = o.timing.is_some();
        }
        Ok(gpu_ms)
    }

    /// HDR output with the filter off: the game's picture into the real back buffer, unfiltered.
    pub fn pass_through(
        &mut self,
        swap: &IDXGISwapChain,
        index: u32,
        color: &Color,
        to: &Target,
    ) -> std::result::Result<(), Failed> {
        self.prepare(swap, &to.game, color, true)?;
        self.submit(index, |device, o, slot| {
            // SAFETY: as in `filter`.
            unsafe { o.record_pass_through(device, slot, index, to) }
        })?;
        if let Some(slot) = self.objects.as_mut().and_then(|o| o.slots.get_mut(index as usize)) {
            slot.timed = false;
        }
        Ok(())
    }

    /// Makes what the back buffer needs, anew when the game resized its swap chain.
    fn prepare(
        &mut self,
        swap: &IDXGISwapChain,
        back: &ID3D12Resource,
        color: &Color,
        hdr: bool,
    ) -> std::result::Result<(), Failed> {
        // SAFETY: both give a structure.
        let (desc, chain) = unsafe { (back.GetDesc(), swap.GetDesc()?) };
        let (width, height, format, buffers) = (desc.Width as u32, desc.Height, desc.Format, chain.BufferCount);
        let shape = Shape { width, height, format, buffers, hdr };
        if self.objects.as_ref().is_some_and(|o| o.shape != shape) {
            self.wait_idle();
            self.objects = None;
        }
        if self.objects.is_some() {
            return Ok(());
        }
        if self.refused {
            return Err(Failed::Frame);
        }
        if !desc.Flags.contains(D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) || desc.SampleDesc.Count != 1 {
            game().set_output(Output::NotSupported);
            return Err(Failed::Frame);
        }
        let Some(formats) = plan(format, color) else {
            if !std::mem::replace(&mut self.unsupported, true) {
                let format = format.0;
                log!("{NAME} swap chain not filtered (format {format}): HDR that isn't filtered, or an unusual format.");
            }
            game().set_output(Output::NotSupported);
            return Err(Failed::Frame);
        };
        self.objects = Objects::new(&self.device, shape, formats, self.step_ms.is_some());
        self.refused = self.objects.is_none();
        if self.refused {
            return Err(Failed::SetUp("Direct3D 12: could not set up the filter for this swap chain"));
        }
        Ok(())
    }

    /// Records a frame and runs it on the game's queue: after the game's frame, before it is shown.
    fn submit(
        &mut self,
        index: u32,
        record: impl FnOnce(&ID3D12Device, &Objects, &Slot) -> Result<()>,
    ) -> std::result::Result<(), Failed> {
        let (Some(o), Some(queue), Some(fence)) = (&self.objects, &self.queue, &self.fence) else {
            return Err(Failed::Frame);
        };
        let slot = o.slots.get(index as usize).ok_or(Failed::Frame)?;
        // Normally long finished: this back buffer was presented and came round again since.
        if !self.wait_for(fence, slot.fence_value) {
            return Err(Failed::Frame);
        }
        // SAFETY: the slot's last frame has finished, so its commands can be recorded anew. `execute` is behind this hook.
        unsafe {
            slot.allocator.Reset()?;
            slot.list.Reset(&slot.allocator, None)?;
            slot.list.SetGraphicsRootSignature(&o.root);
            slot.list.SetDescriptorHeaps(&[Some(o.pictures.heap.clone())]);
            slot.list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            let recorded = record(&self.device, o, slot);
            slot.list.Close()?;
            recorded?;
            EXECUTE.original::<Execute>(0)(queue.as_raw(), 1, &slot.list.as_raw());
            self.submitted += 1;
            let _ = queue.Signal(fence, self.submitted);
        }
        let submitted = self.submitted;
        if let Some(slot) = self.objects.as_mut().and_then(|o| o.slots.get_mut(index as usize)) {
            slot.fence_value = submitted;
        }
        Ok(())
    }
}

impl Drop for Pass {
    fn drop(&mut self) {
        if self.queue.is_none() {
            QUEUE_WANTED.store(false, Relaxed); // another swap chain that waits asks again
            let last = lock(&LAST_QUEUE).take();
            drop(last);
        }
        // The game is done with the swap chain, so its queue has run our last frame too. To be sure.
        self.wait_idle();
    }
}

impl Objects {
    /// # Safety
    /// The slot's list is being recorded, the GPU uses nothing of the slot, and `back` is slot `index`'s back buffer.
    unsafe fn record(
        &self,
        device: &ID3D12Device,
        slot: &Slot,
        index: u32,
        back: &ID3D12Resource,
        real: Option<&ID3D12Resource>,
        params: &Params,
    ) -> Result<()> {
        let (l, n, first_query) = (&slot.list, self.shape.buffers, 2 * index);
        // SAFETY: as this function's.
        unsafe {
            if let Some(t) = &self.timing {
                l.EndQuery(&t.queries, D3D12_QUERY_TYPE_TIMESTAMP, first_query);
            }
            barrier(l, back, PRESENT, COPIED);
            if slot.used {
                barrier(l, &slot.copy, READ, COPIED_INTO);
                barrier(l, &slot.signal, READ, DRAWN);
            }
            l.CopyResource(&slot.copy, back);
            barrier(l, &slot.copy, COPIED_INTO, READ);
            // With HDR output the game's picture goes back as it came, and the pass draws into the real back buffer.
            let target = match real {
                Some(real) => {
                    barrier(l, back, COPIED, PRESENT);
                    barrier(l, real, PRESENT, DRAWN);
                    real
                }
                None => {
                    barrier(l, back, COPIED, DRAWN);
                    back
                }
            };
            self.targets.draw_into(device, index, target, self.target_format);

            // The signal pass fills the picture's part of its texture, the CRT pass the whole back buffer.
            let (signal, crt) = (params.signal.words(), params.crt.words());
            let (copy, texture) = (self.pictures.gpu(index), self.targets.cpu(n + index));
            draw(l, &self.signal, (signal.as_ptr(), WORDS), copy, texture, params.grid);
            barrier(l, &slot.signal, DRAWN, READ);
            let (texture, screen) = (self.pictures.gpu(n + index), self.targets.cpu(index));
            draw(l, &self.crt, (crt.as_ptr(), WORDS), texture, screen, [self.shape.width, self.shape.height]);
            barrier(l, target, DRAWN, PRESENT);

            if let Some(t) = &self.timing {
                l.EndQuery(&t.queries, D3D12_QUERY_TYPE_TIMESTAMP, first_query + 1);
                let at = 16 * u64::from(index);
                l.ResolveQueryData(&t.queries, D3D12_QUERY_TYPE_TIMESTAMP, first_query, 2, &t.results, at);
            }
        }
        Ok(())
    }

    /// # Safety
    /// As `record`.
    unsafe fn record_pass_through(&self, device: &ID3D12Device, slot: &Slot, index: u32, to: &Target) -> Result<()> {
        let Some(pipeline) = &self.pass_through else { return Ok(()) };
        let (l, view) = (&slot.list, 2 * self.shape.buffers + index);
        let scale = hdr::pass_through_scale(to.screen).map(f32::to_bits);
        // SAFETY: as this function's.
        unsafe {
            // The game's own format: the values as it wrote them.
            self.pictures.read(device, view, &to.game, self.shape.format);
            self.targets.draw_into(device, index, &to.real, self.target_format);
            barrier(l, &to.game, PRESENT, READ);
            barrier(l, &to.real, PRESENT, DRAWN);
            let (picture, screen) = (self.pictures.gpu(view), self.targets.cpu(index));
            draw(l, pipeline, (scale.as_ptr(), 4), picture, screen, [self.shape.width, self.shape.height]);
            barrier(l, &to.real, DRAWN, PRESENT);
            barrier(l, &to.game, READ, PRESENT);
        }
        Ok(())
    }
}

pub fn device_of(queue: &ID3D12CommandQueue) -> Option<ID3D12Device> {
    // SAFETY: gives the device the queue was made with.
    made(|out| unsafe { queue.GetDevice(out) })
}

/// Which back buffer the next present shows.
pub fn back_buffer(swap: &IDXGISwapChain) -> Option<u32> {
    // SAFETY: gives a number.
    Some(unsafe { swap.cast::<IDXGISwapChain3>().ok()?.GetCurrentBackBufferIndex() })
}

#[cfg(test)]
mod tests {
    use super::*;
    use windows::Win32::Graphics::Direct3D::D3D_FEATURE_LEVEL_11_0;
    use windows::Win32::System::Threading::SetEvent;

    #[test]
    fn waiting_for_the_card() {
        type Create = unsafe extern "system" fn(*mut c_void, i32, *const windows::core::GUID, *mut *mut c_void) -> HRESULT;
        // SAFETY: Direct3D 12's own functions, with their types; everything outlives its calls.
        unsafe {
            let dll = windows::Win32::System::LibraryLoader::LoadLibraryW(w!("d3d12.dll")).unwrap();
            let create = GetProcAddress(dll, s!("D3D12CreateDevice")).unwrap();
            let create = std::mem::transmute::<unsafe extern "system" fn() -> isize, Create>(create);
            let mut device = None::<ID3D12Device>;
            let level = D3D_FEATURE_LEVEL_11_0.0;
            create(std::ptr::null_mut(), level, &ID3D12Device::IID, (&raw mut device).cast()).ok().unwrap();
            let device = device.unwrap();
            let fence: ID3D12Fence = device.CreateFence(0, D3D12_FENCE_FLAG_NONE).unwrap();
            let pass = Pass::new(device, None).unwrap();
            SetEvent(handle(&pass.event)).unwrap();
            let later = fence.clone();
            let card = std::thread::spawn(move || {
                std::thread::sleep(Duration::from_millis(200));
                later.Signal(1).unwrap();
            });
            assert!(pass.wait_for(&fence, 1));
            assert_eq!(fence.GetCompletedValue(), 1);
            card.join().unwrap();
            assert!(!pass.wait_for(&fence, 2)); // never comes: given up after 2 seconds
        }
    }
}
