//! HDR output for normal Direct3D 11 and 12 games.
//!
//! With the game's HDR switch on, its swap chain turns 16-bit float (scRGB) the next time the game makes or resizes it: a
//! swap chain in use can't change. The game goes on drawing into a picture of its own 8-bit format, a stand-in it gets in
//! place of the real back buffer. On every present the filter draws that picture into the real one with the screen's HDR
//! headroom, so mask and scanlines no longer have to dim the picture. With the filter off the picture is copied over at
//! Windows' SDR content brightness.
//!
//! It never comes on top of another HDR conversion, and with the switch off the game's own format is back at the next
//! resize.
//!
//! The game sees its own format everywhere: from the swap chain, from the stand-ins, and in views made with no format or
//! the typeless one. A game may view its back buffer as UNORM or as UNORM_SRGB, so the stand-ins are typeless. Direct3D
//! 11 games get one (they only see buffer 0), Direct3D 12 games one per back buffer.

use std::cell::Cell;
use std::ffi::c_void;
use std::sync::atomic::{AtomicBool, Ordering::*};
use std::sync::{Mutex, RwLock, RwLockReadGuard, RwLockWriteGuard};

use phosphor_d3d::{d3d11, hdr::Screen};
use phosphor_win::game::game;
use phosphor_win::{guard, log};
use windows::Win32::Foundation::{E_FAIL, HMODULE};
use windows::Win32::Graphics::Direct3D::{D3D_FEATURE_LEVEL_10_0, D3D_SRV_DIMENSION_TEXTURE2D};
use windows::Win32::Graphics::Direct3D11::*;
use windows::Win32::Graphics::Direct3D12::*;
use windows::Win32::Graphics::Dxgi::Common::*;
use windows::Win32::Graphics::Dxgi::*;
use windows::Win32::System::ProcessStatus::{K32EnumProcessModules, K32GetModuleBaseNameW};
use windows::Win32::System::Threading::GetCurrentProcess;
use windows::core::{GUID, HRESULT, IUnknown, IUnknown_Vtbl, Interface};

use crate::hook::{self, Hook, Inside};
use crate::{attached, d3d12, lock, others, present, screen};

const HDR_FORMAT: DXGI_FORMAT = DXGI_FORMAT_R16G16B16A16_FLOAT;
const NORMAL_SPACE: DXGI_COLOR_SPACE_TYPE = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
const LINEAR_SPACE: DXGI_COLOR_SPACE_TYPE = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
/// Flatline's key for the swap chains its SDR to HDR converted.
const FLATLINE_KEY: GUID = GUID::from_u128(0x6b3f2c1e_7a44_4c2b_9e61_0f1a3d5c8b72);
/// Holds what runs when a converted swap chain goes.
const KEY: GUID = GUID::from_u128(0x9d2e7a41_3c5b_4f18_a60d_712be4953fc8);

thread_local! {
    static OWN: Cell<u32> = const { Cell::new(0) };
}

/// This thread is inside one of Phosphor's own calls to a swap chain: the hooks here pass it straight through.
pub struct Own(());
impl Own {
    fn enter() -> Own {
        OWN.set(OWN.get() + 1);
        Own(())
    }
    pub fn now() -> bool {
        OWN.get() > 0
    }
}
impl Drop for Own {
    fn drop(&mut self) {
        OWN.set(OWN.get() - 1);
    }
}

/// A converted swap chain.
struct Record {
    swap: usize,
    pictures: StandIns,
    /// The game's own format.
    typed: DXGI_FORMAT,
    screen: Screen,
    /// The last color space the game asked for.
    space: DXGI_COLOR_SPACE_TYPE,
}
/// What the game draws into.
enum StandIns {
    /// During a resize.
    None,
    D3D11(ID3D11Texture2D),
    D3D12(Vec<ID3D12Resource>),
}

impl StandIns {
    fn has(&self, object: usize) -> bool {
        match self {
            StandIns::None => false,
            StandIns::D3D11(picture) => picture.as_raw() as usize == object,
            StandIns::D3D12(pictures) => pictures.iter().any(|p| p.as_raw() as usize == object),
        }
    }
    /// The game still holds one.
    fn in_use(&self) -> bool {
        match self {
            StandIns::None => false,
            StandIns::D3D11(picture) => references(picture) > 1,
            StandIns::D3D12(pictures) => pictures.iter().any(|p| references(p) > 1),
        }
    }
}

fn references<T: Interface>(object: &T) -> u32 {
    // SAFETY: every interface starts with IUnknown's functions.
    let table = unsafe { &**object.as_raw().cast::<*const IUnknown_Vtbl>() };
    // SAFETY: adds one and takes it back; the result is the count that is left.
    unsafe {
        (table.AddRef)(object.as_raw());
        (table.Release)(object.as_raw())
    }
}

/// Few swap chains, so a list. No graphics call that could come back here runs while it is locked, and nothing is released
/// for good.
static RECORDS: RwLock<Vec<Record>> = RwLock::new(Vec::new());
/// Nothing to look up while no swap chain is converted, which is nearly always.
static ANY: AtomicBool = AtomicBool::new(false);

fn records() -> RwLockReadGuard<'static, Vec<Record>> {
    RECORDS.read().unwrap_or_else(|e| e.into_inner())
}
fn records_mut() -> RwLockWriteGuard<'static, Vec<Record>> {
    RECORDS.write().unwrap_or_else(|e| e.into_inner())
}

/// What `find` says about the swap chain at this address, if it is converted.
fn record<T>(swap: *mut c_void, find: impl FnOnce(&Record) -> T) -> Option<T> {
    if !ANY.load(Acquire) {
        return None;
    }
    records().iter().find(|r| r.swap == swap as usize).map(find)
}

/// The game's format, if this texture is a stand-in.
fn stand_in_format(object: *mut c_void) -> Option<DXGI_FORMAT> {
    if !ANY.load(Acquire) {
        return None;
    }
    records().iter().find(|r| r.pictures.has(object as usize)).map(|r| r.typed)
}

fn forget(swap: usize) {
    present::settle(swap);
    let mut records = records_mut();
    let found = records.iter().position(|r| r.swap == swap).map(|i| records.swap_remove(i));
    ANY.store(!records.is_empty(), Release);
    drop(records);
    drop(found); // the textures go without the lock
}

/// Whether the swap chain is 16-bit float while the game draws into stand-ins.
pub fn converted(swap: &IDXGISwapChain) -> bool {
    game_format(swap).is_some()
}

fn game_format(swap: &IDXGISwapChain) -> Option<DXGI_FORMAT> {
    record(swap.as_raw(), |r| r.typed)
}

/// Direct3D 11's real back buffer and the game's picture.
pub fn target11(swap: &IDXGISwapChain) -> Option<d3d11::Target> {
    let (game, screen) = record(swap.as_raw(), |r| match &r.pictures {
        StandIns::D3D11(picture) => Some((picture.clone(), r.screen)),
        _ => None,
    })??;
    let _own = Own::enter();
    // SAFETY: gives the real buffer, or fails.
    let real = unsafe { swap.GetBuffer(0) }.ok()?;
    Some(d3d11::Target { real, game, screen })
}

/// The same for Direct3D 12's back buffer `index`.
pub fn target12(swap: &IDXGISwapChain, index: u32) -> Option<d3d12::Target> {
    let (game, screen) = record(swap.as_raw(), |r| match &r.pictures {
        StandIns::D3D12(pictures) => pictures.get(index as usize).map(|p| (p.clone(), r.screen)),
        _ => None,
    })??;
    let _own = Own::enter();
    // SAFETY: as above.
    let real = unsafe { swap.GetBuffer(index) }.ok()?;
    Some(d3d12::Target { real, game, screen })
}

/// Whether the game's own color space must not go through, because the swap chain is converted. It is kept for when the
/// game's own format comes back.
pub fn hold_color_space(swap: *mut c_void, space: DXGI_COLOR_SPACE_TYPE) -> bool {
    if Own::now() || !ANY.load(Acquire) {
        return false;
    }
    let mut records = records_mut();
    let found = records.iter_mut().find(|r| r.swap == swap as usize);
    found.map(|r| r.space = space).is_some()
}

/// The typeless twin of the formats HDR output takes. Others are the game's own HDR or 10-bit pictures, or unusual.
fn typeless(format: DXGI_FORMAT) -> Option<DXGI_FORMAT> {
    match format {
        DXGI_FORMAT_R8G8B8A8_UNORM => Some(DXGI_FORMAT_R8G8B8A8_TYPELESS),
        DXGI_FORMAT_B8G8R8A8_UNORM => Some(DXGI_FORMAT_B8G8R8A8_TYPELESS),
        _ => None,
    }
}

/// Only the flip model can show 16-bit float, and it can't be combined with these.
fn can_be_float(desc: &DXGI_SWAP_CHAIN_DESC) -> bool {
    matches!(desc.SwapEffect, DXGI_SWAP_EFFECT_FLIP_DISCARD | DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL)
        && desc.SampleDesc.Count == 1
        && desc.Flags & DXGI_SWAP_CHAIN_FLAG_GDI_COMPATIBLE.0 as u32 == 0
        && desc.BufferUsage.0 & DXGI_USAGE_UNORDERED_ACCESS.0 == 0
}

/// Whether HDR output can take this swap chain at its next resize.
pub fn can_convert(desc: &DXGI_SWAP_CHAIN_DESC) -> bool {
    typeless(desc.BufferDesc.Format).is_some() && can_be_float(desc)
}

/// Another HDR conversion in the game, by its file's name.
fn other_hdr_tool() -> bool {
    const TOOLS: [&str; 4] = ["renodx", "luma", "specialk", "autohdr"];
    let mut modules = [HMODULE::default(); 1024];
    let mut bytes = 0;
    // SAFETY: Windows writes at most the size given.
    let known = unsafe {
        K32EnumProcessModules(GetCurrentProcess(), modules.as_mut_ptr(), size_of_val(&modules) as u32, &mut bytes).as_bool()
    };
    known
        && modules.iter().take(bytes as usize / size_of::<HMODULE>()).any(|module| {
            let mut name = [0; 260];
            // SAFETY: as above.
            let length = unsafe { K32GetModuleBaseNameW(GetCurrentProcess(), Some(*module), &mut name) };
            let name = String::from_utf16_lossy(&name[..name.len().min(length as usize)]).to_lowercase();
            TOOLS.iter().any(|tool| name.contains(tool))
        })
}

fn has_attached(swap: &IDXGISwapChain, key: &GUID) -> bool {
    let (mut object, mut size) = (None::<IUnknown>, size_of::<usize>() as u32);
    // SAFETY: room for one pointer, to an object that comes with a reference. Whoever uses this key puts an object there.
    unsafe { swap.GetPrivateData(key, &mut size, (&raw mut object).cast()) }.is_ok() && object.is_some()
}

fn d3d11_device(swap: &IDXGISwapChain) -> Option<ID3D11Device> {
    // SAFETY: gives the device, or fails.
    unsafe { swap.GetDevice() }.ok()
}
/// Direct3D 12 swap chains are made on a queue: some runtimes hand out that rather than the device.
fn d3d12_device(swap: &IDXGISwapChain) -> Option<ID3D12Device> {
    // SAFETY: as above.
    unsafe { swap.GetDevice().ok().or_else(|| d3d12::device_of(&swap.GetDevice::<IUnknown>().ok()?.cast().ok()?)) }
}

fn real_desc(swap: &IDXGISwapChain) -> Option<DXGI_SWAP_CHAIN_DESC> {
    let _own = Own::enter();
    // SAFETY: gives a structure.
    unsafe { swap.GetDesc() }.ok()
}

fn set_color_space(swap: &IDXGISwapChain, space: DXGI_COLOR_SPACE_TYPE) {
    let _own = Own::enter();
    if let Ok(swap) = swap.cast::<IDXGISwapChain3>() {
        // SAFETY: a number.
        let _ = unsafe { swap.SetColorSpace1(space) };
    }
}

/// One resize as the game asked for it.
struct Resize {
    count: u32,
    width: u32,
    height: u32,
    format: DXGI_FORMAT,
    flags: u32,
    /// ResizeBuffers1's nodes and Direct3D 12 queues.
    queues: Option<(*const u32, *const *mut c_void)>,
}

impl Resize {
    /// The real thing, in this format.
    fn run(&self, swap: &IDXGISwapChain, format: DXGI_FORMAT) -> HRESULT {
        let _own = Own::enter();
        let &Resize { count, width, height, flags, .. } = self;
        // SAFETY: the game's own arguments, during its call.
        unsafe {
            match self.queues {
                None => (swap.vtable().ResizeBuffers)(swap.as_raw(), count, width, height, format, flags),
                Some((nodes, queues)) => match swap.cast::<IDXGISwapChain3>() {
                    Ok(s) => (s.vtable().ResizeBuffers1)(s.as_raw(), count, width, height, format, flags, nodes, queues),
                    Err(_) => E_FAIL,
                },
            }
        }
    }
}

/// Whether to make this swap chain HDR now, with this format of the game's, and for which screen.
fn wanted(swap: &IDXGISwapChain, format: DXGI_FORMAT) -> Option<Screen> {
    if !game().hdr().on || typeless(format).is_none() {
        return None;
    }
    match d3d11_device(swap) {
        // SAFETY: gives a number.
        Some(d) if unsafe { d.GetFeatureLevel() }.0 < D3D_FEATURE_LEVEL_10_0.0 => return None,
        Some(_) => {}
        None => drop(d3d12_device(swap)?),
    }
    let desc = real_desc(swap)?;
    if !can_be_float(&desc) {
        log!("HDR output: not this swap chain (it needs the flip model, no multisampling).");
    } else if has_attached(swap, &FLATLINE_KEY) {
        log!("HDR output: Flatline's SDR to HDR already runs on this swap chain; Phosphor stays SDR.");
    } else if others::stand_aside() || other_hdr_tool() {
        log!("HDR output: another HDR tool runs in this game; Phosphor stays SDR.");
    } else {
        let screen = screen::hdr(desc.OutputWindow);
        if screen.is_none() {
            log!("HDR output: Windows HDR is off on this display.");
        }
        return screen;
    }
    None
}

/// The swap chain is 16-bit float now: makes the pictures the game gets instead.
fn make_stand_ins(swap: &IDXGISwapChain, typed: DXGI_FORMAT, screen: Screen) -> Option<()> {
    let desc = real_desc(swap)?;
    let (width, height, format) = (desc.BufferDesc.Width, desc.BufferDesc.Height, typeless(typed)?);
    if width == 0 || height == 0 {
        return None;
    }
    let pictures = if let Some(device) = d3d11_device(swap) {
        let desc = D3D11_TEXTURE2D_DESC {
            Width: width,
            Height: height,
            MipLevels: 1,
            ArraySize: 1,
            Format: format,
            SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
            Usage: D3D11_USAGE_DEFAULT,
            BindFlags: (D3D11_BIND_RENDER_TARGET.0 | D3D11_BIND_SHADER_RESOURCE.0) as u32,
            ..Default::default()
        };
        let mut picture = None;
        // SAFETY: `desc` outlives the call.
        unsafe { device.CreateTexture2D(&desc, None, Some(&mut picture)) }.ok()?;
        StandIns::D3D11(picture?)
    } else {
        let device = d3d12_device(swap)?;
        let picture = |_| d3d12::stand_in(&device, [width, height], format);
        StandIns::D3D12((0..desc.BufferCount).map(picture).collect::<Option<_>>()?)
    };
    let address = swap.as_raw() as usize;
    let mut records = records_mut();
    let old = match records.iter_mut().find(|r| r.swap == address) {
        Some(r) => {
            (r.typed, r.screen) = (typed, screen);
            std::mem::replace(&mut r.pictures, pictures)
        }
        None => {
            records.push(Record { swap: address, pictures, typed, screen, space: NORMAL_SPACE });
            StandIns::None
        }
    };
    ANY.store(true, Release);
    drop(records);
    drop(old);
    if !has_attached(swap, &KEY) {
        attached::when_gone(swap, &KEY, move || forget(address)).ok()?;
    }
    Some(())
}

/// Drops the stand-ins before a resize. `false`: the game still holds one, so the resize must fail, as DXGI's own would.
fn drop_stand_ins(swap: &IDXGISwapChain) -> bool {
    let mut records = records_mut();
    let Some(r) = records.iter_mut().find(|r| r.swap == swap.as_raw() as usize) else { return true };
    if r.pictures.in_use() {
        return false;
    }
    let old = std::mem::replace(&mut r.pictures, StandIns::None);
    drop(records);
    drop(old);
    true
}

/// A resize of the game's. Converts the swap chain, keeps it converted, or puts the game's own format back.
fn resize(swap: &IDXGISwapChain, call: &Resize) -> HRESULT {
    let was = game_format(swap);
    present::settle(swap.as_raw() as usize);
    if was.is_some() && !drop_stand_ins(swap) {
        return DXGI_ERROR_INVALID_CALL;
    }
    let mut format = call.format;
    if format == DXGI_FORMAT_UNKNOWN {
        format = was.or_else(|| Some(real_desc(swap)?.BufferDesc.Format)).unwrap_or(format);
    }
    let address = swap.as_raw() as usize;
    if let Some(screen) = wanted(swap, format) {
        let result = call.run(swap, HDR_FORMAT);
        if result.is_ok() {
            if make_stand_ins(swap, format, screen).is_some() {
                set_color_space(swap, LINEAR_SPACE);
                log!("HDR output on (paper white {:.0} nits, peak {:.0} nits).", screen.paper, screen.peak);
                return result;
            }
            log!("HDR output: could not make the game's picture; back to SDR.");
        }
        forget(address);
        let result = call.run(swap, format);
        set_color_space(swap, NORMAL_SPACE);
        return result;
    }
    if was.is_none() {
        return call.run(swap, call.format);
    }
    // Switched off, or the game turned its own HDR on.
    let space = record(swap.as_raw(), |r| r.space).unwrap_or(NORMAL_SPACE);
    let space = if format == HDR_FORMAT && space == NORMAL_SPACE { LINEAR_SPACE } else { space };
    forget(address);
    let result = call.run(swap, format);
    set_color_space(swap, space);
    log!("HDR output off: the game's own format again.");
    result
}

/// A swap chain made after Phosphor loaded has no buffers out yet, so it can be converted right away, by a resize to the
/// same size.
pub fn on_new_swap_chain(swap: &IDXGISwapChain) {
    let Some(desc) = real_desc(swap).filter(|_| !Own::now()) else { return };
    if wanted(swap, desc.BufferDesc.Format).is_some() {
        let same = Resize { count: 0, width: 0, height: 0, format: DXGI_FORMAT_UNKNOWN, flags: desc.Flags, queues: None };
        let _ = resize(swap, &same);
    }
}

// The swap chain's functions. Direct3D 11 and 12 swap chains may have different code, hence two places.

static GET_BUFFER: Hook<2> = Hook::new("GetBuffer");
static GET_DESC: Hook<2> = Hook::new("GetDesc");
static GET_DESC1: Hook<2> = Hook::new("GetDesc1");
static RESIZE: Hook<2> = Hook::new("ResizeBuffers");
static RESIZE1: Hook<2> = Hook::new("ResizeBuffers1");

type GetBuffer = unsafe extern "system" fn(*mut c_void, u32, *const GUID, *mut *mut c_void) -> HRESULT;
type GetDesc = unsafe extern "system" fn(*mut c_void, *mut DXGI_SWAP_CHAIN_DESC) -> HRESULT;
type GetDesc1 = unsafe extern "system" fn(*mut c_void, *mut DXGI_SWAP_CHAIN_DESC1) -> HRESULT;
type ResizeBuffers = unsafe extern "system" fn(*mut c_void, u32, u32, u32, DXGI_FORMAT, u32) -> HRESULT;
type ResizeBuffers1 =
    unsafe extern "system" fn(*mut c_void, u32, u32, u32, DXGI_FORMAT, u32, *const u32, *const *mut c_void) -> HRESULT;

/// One detour per place.
macro_rules! places {
    ($detour:ident) => {
        [$detour::<0> as *const c_void, $detour::<1> as *const c_void]
    };
}

unsafe extern "system" fn get_buffer<const N: usize>(
    swap: *mut c_void,
    index: u32,
    iid: *const GUID,
    out: *mut *mut c_void,
) -> HRESULT {
    let picture = guard("GetBuffer", None, || {
        if Own::now() || out.is_null() {
            return None;
        }
        record(swap, |r| match &r.pictures {
            StandIns::None => None,
            StandIns::D3D11(picture) => picture.cast::<IUnknown>().ok(),
            StandIns::D3D12(pictures) => pictures.get(index as usize)?.cast::<IUnknown>().ok(),
        })
    });
    // SAFETY: the game's own call, with its own arguments. `out` isn't null where it is used.
    unsafe {
        match picture {
            None => GET_BUFFER.original::<GetBuffer>(N)(swap, index, iid, out),
            Some(Some(picture)) => (picture.vtable().QueryInterface)(picture.as_raw(), iid, out),
            // An index past the buffers: what DXGI says.
            Some(None) => {
                *out = std::ptr::null_mut();
                DXGI_ERROR_INVALID_CALL
            }
        }
    }
}

/// The game's format in what a function told the game.
/// # Safety
/// `desc` is null or was filled in.
unsafe fn tell_game<T>(
    desc: *mut T,
    format: impl FnOnce(&mut T) -> &mut DXGI_FORMAT,
    find: impl FnOnce() -> Option<DXGI_FORMAT>,
) {
    guard("GetDesc", (), || {
        // SAFETY: as this function's.
        if let (Some(desc), Some(games)) = (unsafe { desc.as_mut() }, find()) {
            *format(desc) = games;
        }
    });
}
fn swap_format(swap: *mut c_void) -> Option<DXGI_FORMAT> {
    if Own::now() { None } else { record(swap, |r| r.typed) }
}

unsafe extern "system" fn get_desc<const N: usize>(swap: *mut c_void, desc: *mut DXGI_SWAP_CHAIN_DESC) -> HRESULT {
    // SAFETY: the game's own call, with its own arguments, and what it filled in.
    unsafe {
        let result = GET_DESC.original::<GetDesc>(N)(swap, desc);
        if result.is_ok() {
            tell_game(desc, |d| &mut d.BufferDesc.Format, || swap_format(swap));
        }
        result
    }
}

unsafe extern "system" fn get_desc1<const N: usize>(swap: *mut c_void, desc: *mut DXGI_SWAP_CHAIN_DESC1) -> HRESULT {
    // SAFETY: as above.
    unsafe {
        let result = GET_DESC1.original::<GetDesc1>(N)(swap, desc);
        if result.is_ok() {
            tell_game(desc, |d| &mut d.Format, || swap_format(swap));
        }
        result
    }
}

/// Phosphor's way of doing a resize, or `None` to leave it alone.
fn games_resize(swap: *mut c_void, call: &Resize) -> Option<HRESULT> {
    if Own::now() || Inside::now() {
        return None;
    }
    guard("Resize", None, || {
        // SAFETY: the game's swap chain, valid during its call.
        let swap = unsafe { IDXGISwapChain::from_raw_borrowed(&swap) }?;
        if !converted(swap) && !game().hdr().on {
            return None;
        }
        let _inside = Inside::enter();
        Some(resize(swap, call))
    })
}

unsafe extern "system" fn resize_buffers<const N: usize>(
    swap: *mut c_void,
    count: u32,
    width: u32,
    height: u32,
    format: DXGI_FORMAT,
    flags: u32,
) -> HRESULT {
    games_resize(swap, &Resize { count, width, height, format, flags, queues: None })
        // SAFETY: the game's own call, with its own arguments.
        .unwrap_or_else(|| unsafe { RESIZE.original::<ResizeBuffers>(N)(swap, count, width, height, format, flags) })
}

unsafe extern "system" fn resize_buffers1<const N: usize>(
    swap: *mut c_void,
    count: u32,
    width: u32,
    height: u32,
    format: DXGI_FORMAT,
    flags: u32,
    nodes: *const u32,
    queues: *const *mut c_void,
) -> HRESULT {
    games_resize(swap, &Resize { count, width, height, format, flags, queues: Some((nodes, queues)) }).unwrap_or_else(|| {
        // SAFETY: as above.
        unsafe { RESIZE1.original::<ResizeBuffers1>(N)(swap, count, width, height, format, flags, nodes, queues) }
    })
}

fn hook_swap_chain(swap: &IDXGISwapChain) -> bool {
    let table = swap.vtable();
    // SAFETY: every function is the one its hook is for, by the interface's own table.
    unsafe {
        GET_BUFFER.add(table.GetBuffer as *const c_void, places!(get_buffer))
            && GET_DESC.add(table.GetDesc as *const c_void, places!(get_desc))
            && RESIZE.add(table.ResizeBuffers as *const c_void, places!(resize_buffers))
            && swap
                .cast::<IDXGISwapChain1>()
                .map_or(true, |s| GET_DESC1.add(s.vtable().GetDesc1 as *const c_void, places!(get_desc1)))
            && swap
                .cast::<IDXGISwapChain3>()
                .map_or(true, |s| RESIZE1.add(s.vtable().ResizeBuffers1 as *const c_void, places!(resize_buffers1)))
    }
}

// Views of the stand-ins, and what the stand-ins say about themselves. Their function tables can't be swapped for others:
// the runtimes check them.

/// The format a view of this texture needs, if the game's own choice doesn't work: on the real back buffer, no format or
/// the typeless one means the buffer's.
fn view_format(texture: *mut c_void, games: Option<DXGI_FORMAT>) -> Option<DXGI_FORMAT> {
    let typed = guard("View", None, || stand_in_format(texture))?;
    let games = games.unwrap_or(DXGI_FORMAT_UNKNOWN);
    (games == DXGI_FORMAT_UNKNOWN || Some(games) == typeless(typed)).then_some(typed)
}

macro_rules! view_hook {
    ($hook:ident, $detour:ident, $name:literal, $desc:ty, $out:ty, $result:ty, $whole:expr) => {
        static $hook: Hook<1> = Hook::new($name);
        unsafe extern "system" fn $detour(device: *mut c_void, texture: *mut c_void, desc: *const $desc, out: $out) -> $result {
            type View = unsafe extern "system" fn(*mut c_void, *mut c_void, *const $desc, $out) -> $result;
            // SAFETY: the game's own call, with its own arguments; `desc` is null or can be read.
            unsafe {
                let view = $hook.original::<View>(0);
                let Some(format) = view_format(texture, desc.as_ref().map(|d| d.Format)) else {
                    return view(device, texture, desc, out);
                };
                let mut changed = desc.as_ref().copied().unwrap_or_else($whole);
                changed.Format = format;
                view(device, texture, &changed, out)
            }
        }
    };
}
view_hook!(READ11, read11, "CreateShaderResourceView", D3D11_SHADER_RESOURCE_VIEW_DESC, *mut *mut c_void, HRESULT, || {
    let mut whole = D3D11_SHADER_RESOURCE_VIEW_DESC { ViewDimension: D3D_SRV_DIMENSION_TEXTURE2D, ..Default::default() };
    whole.Anonymous.Texture2D.MipLevels = 1;
    whole
});
view_hook!(DRAW11, draw11, "CreateRenderTargetView", D3D11_RENDER_TARGET_VIEW_DESC, *mut *mut c_void, HRESULT, || {
    D3D11_RENDER_TARGET_VIEW_DESC { ViewDimension: D3D11_RTV_DIMENSION_TEXTURE2D, ..Default::default() }
});
view_hook!(
    READ12,
    read12,
    "CreateShaderResourceView (12)",
    D3D12_SHADER_RESOURCE_VIEW_DESC,
    D3D12_CPU_DESCRIPTOR_HANDLE,
    (),
    || {
        let mut whole = D3D12_SHADER_RESOURCE_VIEW_DESC {
            ViewDimension: D3D12_SRV_DIMENSION_TEXTURE2D,
            Shader4ComponentMapping: D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING,
            ..Default::default()
        };
        whole.Anonymous.Texture2D.MipLevels = 1;
        whole
    }
);
view_hook!(DRAW12, draw12, "CreateRenderTargetView (12)", D3D12_RENDER_TARGET_VIEW_DESC, D3D12_CPU_DESCRIPTOR_HANDLE, (), || {
    D3D12_RENDER_TARGET_VIEW_DESC { ViewDimension: D3D12_RTV_DIMENSION_TEXTURE2D, ..Default::default() }
});

/// `GetDesc` of a texture. Direct3D 12's give back the pointer they fill in, as Microsoft's compiler does for functions
/// that return a structure; for Direct3D 11's, which return nothing, that does no harm.
macro_rules! desc_hook {
    ($hook:ident, $detour:ident, $name:literal, $desc:ty) => {
        static $hook: Hook<1> = Hook::new($name);
        unsafe extern "system" fn $detour(texture: *mut c_void, desc: *mut $desc) -> *mut $desc {
            type GetDesc = unsafe extern "system" fn(*mut c_void, *mut $desc) -> *mut $desc;
            // SAFETY: the game's own call, with its own arguments, and what it filled in.
            unsafe {
                $hook.original::<GetDesc>(0)(texture, desc);
                tell_game(desc, |d| &mut d.Format, || stand_in_format(texture));
            }
            desc
        }
    };
}
desc_hook!(DESC11, desc11, "ID3D11Texture2D::GetDesc", D3D11_TEXTURE2D_DESC);
desc_hook!(DESC11_1, desc11_1, "ID3D11Texture2D1::GetDesc1", D3D11_TEXTURE2D_DESC1);
desc_hook!(DESC12, desc12, "ID3D12Resource::GetDesc", D3D12_RESOURCE_DESC);
desc_hook!(DESC12_1, desc12_1, "ID3D12Resource2::GetDesc1", D3D12_RESOURCE_DESC1);

/// Direct3D 11's functions, the texture's through a small one of Phosphor's own.
fn hook_d3d11(swap: &IDXGISwapChain) -> Option<bool> {
    let device = d3d11_device(swap)?;
    let desc = D3D11_TEXTURE2D_DESC {
        Width: 1,
        Height: 1,
        MipLevels: 1,
        ArraySize: 1,
        Format: DXGI_FORMAT_R8G8B8A8_UNORM,
        SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
        Usage: D3D11_USAGE_DEFAULT,
        BindFlags: D3D11_BIND_SHADER_RESOURCE.0 as u32,
        ..Default::default()
    };
    // SAFETY: `desc` outlives the call. Every function is the one its hook is for.
    unsafe {
        let mut probe = None;
        device.CreateTexture2D(&desc, None, Some(&mut probe)).ok()?;
        let probe = probe?;
        Some(
            READ11.add(device.vtable().CreateShaderResourceView as *const c_void, [read11 as *const c_void])
                && DRAW11.add(device.vtable().CreateRenderTargetView as *const c_void, [draw11 as *const c_void])
                && DESC11.add(probe.vtable().GetDesc as *const c_void, [desc11 as *const c_void])
                && probe
                    .cast::<ID3D11Texture2D1>()
                    .map_or(true, |p| DESC11_1.add(p.vtable().GetDesc1 as *const c_void, [desc11_1 as *const c_void])),
        )
    }
}

/// The same for Direct3D 12.
fn hook_d3d12(swap: &IDXGISwapChain) -> Option<bool> {
    let device = d3d12_device(swap)?;
    let probe = d3d12::stand_in(&device, [1, 1], DXGI_FORMAT_R8G8B8A8_UNORM)?;
    // SAFETY: every function is the one its hook is for.
    unsafe {
        Some(
            READ12.add(device.vtable().CreateShaderResourceView as *const c_void, [read12 as *const c_void])
                && DRAW12.add(device.vtable().CreateRenderTargetView as *const c_void, [draw12 as *const c_void])
                && DESC12.add(probe.vtable().GetDesc as *const c_void, [desc12 as *const c_void])
                && probe
                    .cast::<ID3D12Resource2>()
                    .map_or(true, |p| DESC12_1.add(p.vtable().GetDesc1 as *const c_void, [desc12_1 as *const c_void])),
        )
    }
}

/// Hooks what HDR output needs for a swap chain of this API, once. `false` if it can't.
pub fn install(swap: &IDXGISwapChain, d3d12: bool) -> bool {
    struct Installed {
        failed: bool,
        d3d11: bool,
        d3d12: bool,
    }
    static INSTALLED: Mutex<Installed> = Mutex::new(Installed { failed: false, d3d11: false, d3d12: false });
    let mut installed = lock(&INSTALLED);
    let new_chain = !GET_BUFFER.has(swap.vtable().GetBuffer as *const c_void);
    let new_api = if d3d12 { !installed.d3d12 } else { !installed.d3d11 };
    if installed.failed || !(new_chain || new_api) {
        return !installed.failed;
    }
    let mut ready = !new_chain || hook_swap_chain(swap);
    if ready && new_api {
        ready = if d3d12 { hook_d3d12(swap) } else { hook_d3d11(swap) } == Some(true);
    }
    ready = ready && hook::enable();
    if ready {
        *if d3d12 { &mut installed.d3d12 } else { &mut installed.d3d11 } = true;
    } else {
        // The hooks that did go in stay harmless: nothing is converted.
        installed.failed = true;
        log!("HDR output: could not hook Direct3D {}; it stays off in this game.", if d3d12 { 12 } else { 11 });
    }
    ready
}
