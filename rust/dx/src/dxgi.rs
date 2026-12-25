//! The hooks on DXGI, which Direct3D 10, 11 and 12 all present through. The functions are found with a throwaway swap
//! chain on a hidden window. DXGI may hand out swap chains with other code for each API, so each function can be hooked in
//! three places.

use std::ffi::c_void;
use std::mem::transmute;
use std::sync::atomic::Ordering::Relaxed;

use phosphor_win::{guard, log};
use windows::Win32::Foundation::{HINSTANCE, HMODULE, HWND, S_OK, TRUE};
use windows::Win32::Graphics::Direct3D::{
    D3D_DRIVER_TYPE, D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP, D3D_FEATURE_LEVEL, D3D_FEATURE_LEVEL_11_0,
};
use windows::Win32::Graphics::Direct3D11::{D3D11_SDK_VERSION, ID3D11Device};
use windows::Win32::Graphics::Direct3D12::{
    D3D12_COMMAND_LIST_TYPE_DIRECT, D3D12_COMMAND_QUEUE_DESC, ID3D12CommandQueue, ID3D12Device,
};
use windows::Win32::Graphics::Dxgi::Common::{
    DXGI_COLOR_SPACE_TYPE, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_MODE_DESC, DXGI_SAMPLE_DESC,
};
use windows::Win32::Graphics::Dxgi::{
    DXGI_PRESENT, DXGI_PRESENT_PARAMETERS, DXGI_SWAP_CHAIN_DESC, DXGI_SWAP_CHAIN_DESC1, DXGI_SWAP_CHAIN_FULLSCREEN_DESC,
    DXGI_SWAP_EFFECT_DISCARD, DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_USAGE_RENDER_TARGET_OUTPUT, IDXGIFactory1, IDXGIFactory2,
    IDXGISwapChain, IDXGISwapChain1, IDXGISwapChain3,
};
use windows::Win32::System::LibraryLoader::{GetModuleHandleW, GetProcAddress, LoadLibraryW};
use windows::Win32::UI::WindowsAndMessaging::{
    CreateWindowExW, DefWindowProcW, DestroyWindow, RegisterClassW, UnregisterClassW, WNDCLASSW, WS_OVERLAPPEDWINDOW,
};
use windows::core::{GUID, HRESULT, IUnknown, Interface, PCWSTR, s, w};

use crate::hook::{Hook, Inside};
use crate::{MODULE, d3d12, hdr, present};

static PRESENT: Hook<3> = Hook::new("Present");
static PRESENT1: Hook<3> = Hook::new("Present1");
static SET_COLOR_SPACE: Hook<3> = Hook::new("SetColorSpace1");

type Present = unsafe extern "system" fn(*mut c_void, u32, DXGI_PRESENT) -> HRESULT;
type Present1 = unsafe extern "system" fn(*mut c_void, u32, DXGI_PRESENT, *const DXGI_PRESENT_PARAMETERS) -> HRESULT;
type SetColorSpace = unsafe extern "system" fn(*mut c_void, DXGI_COLOR_SPACE_TYPE) -> HRESULT;

/// One detour per place.
macro_rules! places {
    ($detour:ident) => {
        [$detour::<0> as *const c_void, $detour::<1> as *const c_void, $detour::<2> as *const c_void]
    };
}

/// Phosphor's part of a present, before the game's own.
fn before_present(swap: *mut c_void, flags: DXGI_PRESENT) {
    if Inside::now() {
        return;
    }
    guard("Present", (), || {
        // SAFETY: the swap chain the game presents, valid during its call.
        if let Some(swap) = unsafe { IDXGISwapChain::from_raw_borrowed(&swap) } {
            present::on_present(swap, flags);
        }
    });
}

unsafe extern "system" fn present<const N: usize>(swap: *mut c_void, sync: u32, flags: DXGI_PRESENT) -> HRESULT {
    before_present(swap, flags);
    let _inside = Inside::enter();
    // SAFETY: the game's own call, with its own arguments.
    unsafe { PRESENT.original::<Present>(N)(swap, sync, flags) }
}

unsafe extern "system" fn present1<const N: usize>(
    swap: *mut c_void,
    sync: u32,
    flags: DXGI_PRESENT,
    parameters: *const DXGI_PRESENT_PARAMETERS,
) -> HRESULT {
    before_present(swap, flags);
    let _inside = Inside::enter();
    // SAFETY: as above.
    unsafe { PRESENT1.original::<Present1>(N)(swap, sync, flags, parameters) }
}

unsafe extern "system" fn set_color_space<const N: usize>(swap: *mut c_void, space: DXGI_COLOR_SPACE_TYPE) -> HRESULT {
    // Whatever the game chooses is noted for when its own format comes back.
    let note = || {
        guard("Color space", (), || {
            // SAFETY: the game's swap chain, valid during its call.
            if let Some(swap) = unsafe { IDXGISwapChain::from_raw_borrowed(&swap) } {
                present::color_space(swap, space);
            }
        });
    };
    if guard("Color space", false, || hdr::hold_color_space(swap, space)) {
        note(); // HDR output keeps scRGB
        return S_OK;
    }
    // SAFETY: the game's own call, with its own arguments.
    let result = unsafe { SET_COLOR_SPACE.original::<SetColorSpace>(N)(swap, space) };
    if result.is_ok() && !hdr::Own::now() {
        note();
    }
    result
}

/// A swap chain the game just made on `device`, which in Direct3D 12 is the queue it presents on.
/// # Safety
/// The arguments and result of a successful or failed call that makes one.
unsafe fn made(result: HRESULT, device: *mut c_void, out: *mut *mut c_void) {
    if result.is_err() || out.is_null() || Inside::now() {
        return;
    }
    guard("New swap chain", (), || {
        // SAFETY: both are valid during the game's call.
        unsafe {
            let (device, swap) = (IUnknown::from_raw_borrowed(&device), IUnknown::from_raw_borrowed(&*out));
            if let (Some(device), Some(Ok(swap))) = (device, swap.map(|s| s.cast::<IDXGISwapChain>())) {
                present::new_swap_chain(device, &swap);
            }
        }
    });
}

macro_rules! makes_swap_chain {
    ($hook:ident, $detour:ident, $name:literal, $($middle:ident: $kind:ty),*) => {
        static $hook: Hook<3> = Hook::new($name);
        unsafe extern "system" fn $detour<const N: usize>(
            factory: *mut c_void, device: *mut c_void, $($middle: $kind,)* out: *mut *mut c_void,
        ) -> HRESULT {
            type Make = unsafe extern "system" fn(*mut c_void, *mut c_void, $($kind,)* *mut *mut c_void) -> HRESULT;
            let inside = Inside::enter();
            // SAFETY: the game's own call, with its own arguments.
            let result = unsafe { $hook.original::<Make>(N)(factory, device, $($middle,)* out) };
            drop(inside);
            // SAFETY: that call's.
            unsafe { made(result, device, out) };
            result
        }
    };
}
makes_swap_chain!(CREATE, create, "CreateSwapChain", desc: *mut DXGI_SWAP_CHAIN_DESC);
makes_swap_chain!(
    CREATE_FOR_WINDOW, create_for_window, "CreateSwapChainForHwnd",
    window: HWND, desc: *const DXGI_SWAP_CHAIN_DESC1, full: *const DXGI_SWAP_CHAIN_FULLSCREEN_DESC, screen: *mut c_void
);
makes_swap_chain!(
    CREATE_FOR_CORE, create_for_core, "CreateSwapChainForCoreWindow",
    window: *mut c_void, desc: *const DXGI_SWAP_CHAIN_DESC1, screen: *mut c_void
);
makes_swap_chain!(
    CREATE_FOR_COMPOSITION, create_for_composition, "CreateSwapChainForComposition",
    desc: *const DXGI_SWAP_CHAIN_DESC1, screen: *mut c_void
);

/// Hooks the code behind this swap chain and factory.
fn hook_dxgi(swap: &IDXGISwapChain, factory: Option<&IDXGIFactory1>) -> bool {
    // SAFETY: every function is the one its hook is for, by the interface's own table.
    unsafe {
        if !PRESENT.add(swap.vtable().Present as *const c_void, places!(present)) {
            return false;
        }
        if let Ok(swap) = swap.cast::<IDXGISwapChain1>() {
            PRESENT1.add(swap.vtable().Present1 as *const c_void, places!(present1));
        }
        if let Ok(swap) = swap.cast::<IDXGISwapChain3>() {
            SET_COLOR_SPACE.add(swap.vtable().SetColorSpace1 as *const c_void, places!(set_color_space));
        }
        if let Some(factory) = factory {
            CREATE.add(factory.vtable().base__.CreateSwapChain as *const c_void, places!(create));
            if let Ok(factory) = factory.cast::<IDXGIFactory2>() {
                let f = factory.vtable();
                CREATE_FOR_WINDOW.add(f.CreateSwapChainForHwnd as *const c_void, places!(create_for_window));
                CREATE_FOR_CORE.add(f.CreateSwapChainForCoreWindow as *const c_void, places!(create_for_core));
                let composition = f.CreateSwapChainForComposition as *const c_void;
                CREATE_FOR_COMPOSITION.add(composition, places!(create_for_composition));
            }
        }
    }
    true
}

type Function = unsafe extern "system" fn() -> isize;

/// `create`: dxgi.dll's CreateDXGIFactory1.
pub fn new_factory(create: Option<Function>) -> Option<IDXGIFactory1> {
    type Create = unsafe extern "system" fn(*const GUID, *mut *mut c_void) -> HRESULT;
    let mut factory = None::<IDXGIFactory1>;
    // SAFETY: the function has this type, and gives the interface asked for.
    unsafe { transmute::<Function, Create>(create?)(&IDXGIFactory1::IID, (&raw mut factory).cast()) }.ok().ok()?;
    factory
}

fn load_factory() -> Option<IDXGIFactory1> {
    // SAFETY: a part of Windows, by name.
    unsafe { new_factory(GetProcAddress(LoadLibraryW(w!("dxgi.dll")).ok()?, s!("CreateDXGIFactory1"))) }
}

/// A hidden window for the throwaway swap chain.
struct ProbeWindow(HWND);
const PROBE_CLASS: PCWSTR = w!("PhosphorDxProbe");

fn module() -> HINSTANCE {
    HINSTANCE(MODULE.load(Relaxed))
}

impl ProbeWindow {
    fn new() -> Option<ProbeWindow> {
        unsafe extern "system" fn window(
            w: HWND,
            message: u32,
            a: windows::Win32::Foundation::WPARAM,
            b: windows::Win32::Foundation::LPARAM,
        ) -> windows::Win32::Foundation::LRESULT {
            // SAFETY: a window procedure's own arguments.
            unsafe { DefWindowProcW(w, message, a, b) }
        }
        let class =
            WNDCLASSW { lpfnWndProc: Some(window), hInstance: module(), lpszClassName: PROBE_CLASS, ..Default::default() };
        // SAFETY: `class` outlives the call; the window is closed on drop, on this thread.
        unsafe {
            RegisterClassW(&class);
            let (style, title, size) = (WS_OVERLAPPEDWINDOW, w!(""), 64);
            let made = CreateWindowExW(
                Default::default(),
                PROBE_CLASS,
                title,
                style,
                0,
                0,
                size,
                size,
                None,
                None,
                Some(module()),
                None,
            );
            made.ok().map(ProbeWindow)
        }
    }
}
impl Drop for ProbeWindow {
    fn drop(&mut self) {
        // SAFETY: the window made above.
        unsafe {
            let _ = DestroyWindow(self.0);
            let _ = UnregisterClassW(PROBE_CLASS, Some(module()));
        }
    }
}

const ONE_SAMPLE: DXGI_SAMPLE_DESC = DXGI_SAMPLE_DESC { Count: 1, Quality: 0 };

/// Direct3D 12: a throwaway device, queue and swap chain.
pub fn install_d3d12() -> bool {
    type Create = unsafe extern "system" fn(*mut c_void, D3D_FEATURE_LEVEL, *const GUID, *mut *mut c_void) -> HRESULT;
    if d3d12::shaders().is_none() {
        return false;
    }
    // SAFETY: only looks for a function.
    let create = unsafe { GetModuleHandleW(w!("d3d12.dll")).ok().and_then(|dll| GetProcAddress(dll, s!("D3D12CreateDevice"))) };
    let Some(create) = create else { return false };
    // Locals go in the reverse order: the device outlives the factory and the swap chain (Wine's DXGI otherwise unloads its
    // Vulkan driver while the device still uses it), and the window all of them.
    let window = ProbeWindow::new();
    let mut device = None::<ID3D12Device>;
    let mut queue = None::<ID3D12CommandQueue>;
    let factory;
    let swap = 'made: {
        let Some(window) = &window else { break 'made None };
        // SAFETY: the function has this type, and gives the interface asked for. The structures outlive their calls.
        unsafe {
            let create = transmute::<Function, Create>(create);
            let out = (&raw mut device).cast();
            if create(std::ptr::null_mut(), D3D_FEATURE_LEVEL_11_0, &ID3D12Device::IID, out).is_err() {
                break 'made None;
            }
            let Some(device) = &device else { break 'made None };
            factory = load_factory();
            let made = factory.as_ref().and_then(|f| f.cast::<IDXGIFactory2>().ok());
            let direct = D3D12_COMMAND_QUEUE_DESC { Type: D3D12_COMMAND_LIST_TYPE_DIRECT, ..Default::default() };
            queue = device.CreateCommandQueue(&direct).ok();
            let (Some(factory2), Some(queue)) = (made, &queue) else { break 'made None };
            let desc = DXGI_SWAP_CHAIN_DESC1 {
                Width: 64,
                Height: 64,
                Format: DXGI_FORMAT_R8G8B8A8_UNORM,
                SampleDesc: ONE_SAMPLE,
                BufferUsage: DXGI_USAGE_RENDER_TARGET_OUTPUT,
                BufferCount: 2,
                SwapEffect: DXGI_SWAP_EFFECT_FLIP_DISCARD,
                ..Default::default()
            };
            let swap = factory2.CreateSwapChainForHwnd(queue, window.0, &desc, None, None).ok();
            swap.zip(factory.as_ref()).and_then(|(swap, factory)| Some((swap.cast::<IDXGISwapChain>().ok()?, factory)))
        }
    };
    let (Some((swap, factory)), Some(queue)) = (swap, &queue) else {
        log!("Direct3D 12: could not create a probe swap chain; the filter stays off.");
        return false;
    };
    let execute = queue.vtable().ExecuteCommandLists as *const c_void;
    // SAFETY: the queue's own function, by its table.
    unsafe { d3d12::EXECUTE.add(execute, [d3d12::execute as *const c_void]) && hook_dxgi(&swap, Some(factory)) }
}

/// Direct3D 11 and 10, which use the same swap chains: a throwaway Direct3D 11 device and swap chain.
pub fn install_d3d11() -> bool {
    type Create = unsafe extern "system" fn(
        *mut c_void,
        D3D_DRIVER_TYPE,
        HMODULE,
        u32,
        *const D3D_FEATURE_LEVEL,
        u32,
        u32,
        *const DXGI_SWAP_CHAIN_DESC,
        *mut Option<IDXGISwapChain>,
        *mut Option<ID3D11Device>,
        *mut D3D_FEATURE_LEVEL,
        *mut Option<IUnknown>,
    ) -> HRESULT;
    // SAFETY: a part of Windows, by name. The function has this type.
    let create = unsafe {
        let dll = LoadLibraryW(w!("d3d11.dll")).ok();
        let f = dll.and_then(|dll| GetProcAddress(dll, s!("D3D11CreateDeviceAndSwapChain")));
        f.map(|f| transmute::<Function, Create>(f))
    };
    let (Some(create), Some(window)) = (create, ProbeWindow::new()) else { return false };
    let desc = DXGI_SWAP_CHAIN_DESC {
        BufferDesc: DXGI_MODE_DESC { Width: 64, Height: 64, Format: DXGI_FORMAT_R8G8B8A8_UNORM, ..Default::default() },
        SampleDesc: ONE_SAMPLE,
        BufferUsage: DXGI_USAGE_RENDER_TARGET_OUTPUT,
        BufferCount: 1,
        OutputWindow: window.0,
        Windowed: TRUE,
        SwapEffect: DXGI_SWAP_EFFECT_DISCARD,
        ..Default::default()
    };
    let mut result = S_OK;
    for driver in [D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP] {
        let (mut device, mut swap) = (None, None);
        let (null, level) = (std::ptr::null_mut(), std::ptr::null_mut());
        // SAFETY: `desc` and what is filled in outlive the call.
        result = unsafe {
            let (levels, none) = (std::ptr::null(), HMODULE::default());
            create(null, driver, none, 0, levels, 0, D3D11_SDK_VERSION, &desc, &mut swap, &mut device, level, null.cast())
        };
        if let (true, Some(swap)) = (result.is_ok(), &swap) {
            return hook_dxgi(swap, load_factory().as_ref());
        }
    }
    log!("Direct3D 11: could not create a probe swap chain (0x{:08x}); the filter stays off.", result.0);
    false
}
