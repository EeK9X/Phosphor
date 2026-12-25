//! Windows' own DLLs, always from its system folder. Those a file next to the program could stand in for are never linked
//! to: Windows would look for them before `system_dlls_only` runs.

use std::ffi::c_void;
use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};

use windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
use windows::Win32::Foundation::{HANDLE, HMODULE, HWND, RECT};
use windows::Win32::Graphics::Direct3D::{
    D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_UNKNOWN, D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_11_0,
};
use windows::Win32::Graphics::Direct3D11::{
    D3D11_CREATE_DEVICE_BGRA_SUPPORT, D3D11_SDK_VERSION, ID3D11Device, ID3D11DeviceContext,
};
use windows::Win32::Graphics::DirectComposition::IDCompositionDevice;
use windows::Win32::Graphics::Dwm::DWMWA_EXTENDED_FRAME_BOUNDS;
use windows::Win32::Graphics::Dxgi::{IDXGIAdapter1, IDXGIDevice, IDXGIFactory1};
use windows::Win32::System::LibraryLoader::{
    GetProcAddress, LOAD_LIBRARY_SEARCH_SYSTEM32, LoadLibraryExW, SetDefaultDllDirectories,
};
use windows::Win32::System::Threading::{CreateEventW, SetEvent, WaitForSingleObject};
use windows::core::{Error, GUID, HRESULT, IInspectable, Interface, PCSTR, PCWSTR, Result, s, w};

/// From here on DLLs come from the system folder only.
pub fn system_dlls_only() {
    // SAFETY: sets a flag of this process.
    let _ = unsafe { SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32) };
}

type Function = unsafe extern "system" fn() -> isize;
fn find(dll: PCWSTR, name: PCSTR) -> Result<Function> {
    // SAFETY: both texts end with a zero. The DLL stays loaded, so the function stays valid.
    unsafe {
        let dll = LoadLibraryExW(dll, None, LOAD_LIBRARY_SEARCH_SYSTEM32)?;
        GetProcAddress(dll, name).ok_or_else(Error::from_thread)
    }
}

/// `f` filled in an object, or failed.
fn made<T: Interface>(f: impl FnOnce(*mut *mut c_void) -> HRESULT) -> Result<T> {
    let mut out = std::ptr::null_mut();
    f(&mut out).ok()?;
    // SAFETY: the functions below give an owned `T`, or null.
    (!out.is_null()).then(|| unsafe { T::from_raw(out) }).ok_or_else(Error::empty)
}

pub fn dxgi_factory() -> Result<IDXGIFactory1> {
    type Create = unsafe extern "system" fn(*const GUID, *mut *mut c_void) -> HRESULT;
    // SAFETY: the function's type.
    let create = unsafe { std::mem::transmute::<Function, Create>(find(w!("dxgi.dll"), s!("CreateDXGIFactory1"))?) };
    // SAFETY: asks for the type that `made` gives.
    made(|out| unsafe { create(&IDXGIFactory1::IID, out) })
}

/// A device on the graphics card of a screen, or on the first one.
pub fn d3d11_device(adapter: Option<&IDXGIAdapter1>) -> Result<(ID3D11Device, ID3D11DeviceContext)> {
    type Create = unsafe extern "system" fn(
        adapter: *mut c_void,
        kind: i32,
        software: HMODULE,
        flags: u32,
        levels: *const i32,
        level_count: u32,
        sdk: u32,
        device: *mut Option<ID3D11Device>,
        level: *mut i32,
        context: *mut Option<ID3D11DeviceContext>,
    ) -> HRESULT;
    let levels = [D3D_FEATURE_LEVEL_11_0.0, D3D_FEATURE_LEVEL_10_1.0, D3D_FEATURE_LEVEL_10_0.0];
    let kind = if adapter.is_some() { D3D_DRIVER_TYPE_UNKNOWN } else { D3D_DRIVER_TYPE_HARDWARE };
    let adapter = adapter.map_or(std::ptr::null_mut(), Interface::as_raw);
    let (mut device, mut context) = (None, None);
    let flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT.0;
    // SAFETY: the function's type, and pointers that outlive the call.
    unsafe {
        let create = std::mem::transmute::<Function, Create>(find(w!("d3d11.dll"), s!("D3D11CreateDevice"))?);
        let (list, count, no_level) = (levels.as_ptr(), levels.len() as u32, std::ptr::null_mut());
        create(adapter, kind.0, HMODULE::default(), flags, list, count, D3D11_SDK_VERSION, &mut device, no_level, &mut context)
            .ok()?;
    }
    device.zip(context).ok_or_else(Error::empty)
}

/// The device as Windows' screen copy takes it.
pub fn capture_device(device: &IDXGIDevice) -> Result<IDirect3DDevice> {
    type Create = unsafe extern "system" fn(*mut c_void, *mut *mut c_void) -> HRESULT;
    let function = find(w!("d3d11.dll"), s!("CreateDirect3D11DeviceFromDXGIDevice"))?;
    // SAFETY: the function's type.
    let create = unsafe { std::mem::transmute::<Function, Create>(function) };
    // SAFETY: a device that outlives the call; what comes back is an IInspectable.
    made::<IInspectable>(|out| unsafe { create(device.as_raw(), out) })?.cast()
}

pub fn composition(device: &IDXGIDevice) -> Result<IDCompositionDevice> {
    type Create = unsafe extern "system" fn(*mut c_void, *const GUID, *mut *mut c_void) -> HRESULT;
    let function = find(w!("dcomp.dll"), s!("DCompositionCreateDevice"))?;
    // SAFETY: the function's type.
    let create = unsafe { std::mem::transmute::<Function, Create>(function) };
    // SAFETY: a device that outlives the call, and the type that `made` gives.
    made(|out| unsafe { create(device.as_raw(), &IDCompositionDevice::IID, out) })
}

/// A window's picture on the screen, without the invisible border for resizing.
pub fn frame_bounds(window: HWND) -> Option<RECT> {
    type Get = unsafe extern "system" fn(HWND, u32, *mut c_void, u32) -> HRESULT;
    let mut rect = RECT::default();
    // SAFETY: the function's type; Windows writes at most the size given.
    unsafe {
        let get = std::mem::transmute::<Function, Get>(find(w!("dwmapi.dll"), s!("DwmGetWindowAttribute")).ok()?);
        let (which, size) = (DWMWA_EXTENDED_FRAME_BOUNDS.0 as u32, size_of::<RECT>() as u32);
        get(window, which, (&raw mut rect).cast(), size).is_ok().then_some(rect)
    }
}

/// Wakes one waiting thread per `set`.
pub struct Event(OwnedHandle);
impl Event {
    pub fn new() -> Result<Event> {
        // SAFETY: a new event without a name, owned from here on.
        unsafe { Ok(Event(OwnedHandle::from_raw_handle(CreateEventW(None, false, false, None)?.0))) }
    }
    fn handle(&self) -> HANDLE {
        HANDLE(self.0.as_raw_handle())
    }
    pub fn set(&self) {
        // SAFETY: the handle is open as long as `self`.
        let _ = unsafe { SetEvent(self.handle()) };
    }
    pub fn wait(&self, milliseconds: u32) {
        // SAFETY: as above.
        unsafe { WaitForSingleObject(self.handle(), milliseconds) };
    }
}
