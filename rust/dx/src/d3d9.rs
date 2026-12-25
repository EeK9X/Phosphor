//! Direct3D 9 games, 32-bit and 64-bit. Hooks the device's `Present`, 9Ex's `PresentEx` and the swap chain's `Present`.
//!
//! Direct3D 9 needs two things the newer APIs don't:
//! - `Reset` fails while the device has objects in video memory, so all of ours go first and are made again on the next
//!   present.
//! - Every object holds a reference to its device, so ours would keep the device alive after the game lets go of it. The
//!   device's `Release` is hooked: once only our references are left, our objects go, and the device with them.

mod pass;
mod probe;
mod shaders;

use std::collections::HashMap;
use std::ffi::c_void;
use std::ptr::null_mut;
use std::sync::atomic::{AtomicU32, Ordering::Relaxed};
use std::sync::{Arc, LazyLock, Mutex, MutexGuard, TryLockError};

use phosphor_core::status::Api;
use phosphor_win::game::game;
use phosphor_win::{guard, log};
use windows::Win32::Foundation::{HWND, RECT};
use windows::Win32::Graphics::Direct3D9::*;
use windows::Win32::Graphics::Gdi::RGNDATA;
use windows::Win32::System::LibraryLoader::{GetModuleHandleW, GetProcAddress};
use windows::Win32::UI::WindowsAndMessaging::{CreateWindowExW, DestroyWindow, WS_OVERLAPPEDWINDOW};
use windows::core::{HRESULT, Interface, s, w};

use crate::hook::{Hook, Inside};
use crate::{lock, opengl, others};
use pass::Pass;

const NAME: &str = "Direct3D 9";

/// What Phosphor has in one device.
#[derive(Default)]
struct Entry {
    /// The references to the device that `pass`'s objects hold.
    references: AtomicU32,
    pass: Mutex<Pass>,
}

/// By the device's address. It has no reference of its own (see the top).
static DEVICES: LazyLock<Mutex<HashMap<usize, Arc<Entry>>>> = LazyLock::new(Default::default);

/// For calls a game may make while its process ends, when a thread that held the lock is gone: never waits.
pub fn lock_if_free<T>(m: &Mutex<T>) -> Option<MutexGuard<'_, T>> {
    match m.try_lock() {
        Ok(guard) => Some(guard),
        Err(TryLockError::Poisoned(e)) => Some(e.into_inner()),
        Err(TryLockError::WouldBlock) => None,
    }
}

/// The device's reference count. Called inside a hook, or the `Release` here would count as the game's.
fn references(device: &IDirect3DDevice9) -> u32 {
    let (table, raw) = (Interface::vtable(device), Interface::as_raw(device));
    // SAFETY: the count goes up and down again, and `device` holds one reference meanwhile.
    unsafe {
        (table.base__.AddRef)(raw);
        (table.base__.Release)(raw)
    }
}

/// Runs what makes or frees objects of ours, and keeps count of the references they hold.
fn counted<T>(held: &AtomicU32, device: &IDirect3DDevice9, run: impl FnOnce() -> T) -> T {
    let before = references(device);
    let done = run();
    held.store(held.load(Relaxed).wrapping_add(references(device)).wrapping_sub(before), Relaxed);
    done
}

fn on_present(device: &IDirect3DDevice9, swap: Option<&IDirect3DSwapChain9>) {
    if opengl::recently_presented() || others::stand_aside() {
        return;
    }
    game().before_frame(Api::D3D9);
    let drawn = game().enabled().then(|| draw(device, swap)).flatten();
    game().after_frame(drawn.is_some(), drawn.flatten());
}

/// `None` when nothing was drawn, otherwise what the filter cost a few frames ago, when known.
fn draw(device: &IDirect3DDevice9, swap: Option<&IDirect3DSwapChain9>) -> Option<Option<f64>> {
    // Our own calls into the device are not the game's.
    let _inside = Inside::enter();
    // SAFETY: gives the back buffer or fails.
    let back = unsafe {
        match swap {
            Some(swap) => swap.GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO),
            None => device.GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO),
        }
    }
    .ok()?;
    let entry = lock(&DEVICES).entry(device.as_raw() as usize).or_default().clone();
    lock(&entry.pass).draw(&entry.references, device, &back)
}

/// Frees what Phosphor has in this device, before `Reset`.
fn drop_objects(device: *mut c_void) {
    let _inside = Inside::enter();
    let entry = lock(&DEVICES).remove(&(device as usize));
    if let Some(entry) = entry {
        *lock(&entry.pass) = Pass::default();
    }
}

/// After the game let go of a reference: whether only ours were left. They are gone then.
fn dropped_last(device: *mut c_void, left: u32) -> bool {
    let Some(mut devices) = lock_if_free(&DEVICES) else { return false };
    let key = device as usize;
    let Some(entry) = devices.get(&key).filter(|e| e.references.load(Relaxed) == left).cloned() else { return false };
    let Some(mut pass) = lock_if_free(&entry.pass) else { return false };
    devices.remove(&key);
    drop(devices);
    *pass = Pass::default();
    true
}

const PLACES: usize = 3;
static RELEASE: Hook<PLACES> = Hook::new("IDirect3DDevice9::Release");
static RESET: Hook<PLACES> = Hook::new("IDirect3DDevice9::Reset");
static PRESENT: Hook<PLACES> = Hook::new("IDirect3DDevice9::Present");
static PRESENT_EX: Hook<PLACES> = Hook::new("IDirect3DDevice9Ex::PresentEx");
static RESET_EX: Hook<PLACES> = Hook::new("IDirect3DDevice9Ex::ResetEx");
static SWAP_PRESENT: Hook<PLACES> = Hook::new("IDirect3DSwapChain9::Present");

type Count = unsafe extern "system" fn(*mut c_void) -> u32;
type Reset = unsafe extern "system" fn(*mut c_void, *mut D3DPRESENT_PARAMETERS) -> HRESULT;
type ResetEx = unsafe extern "system" fn(*mut c_void, *mut D3DPRESENT_PARAMETERS, *mut D3DDISPLAYMODEEX) -> HRESULT;
type Present = unsafe extern "system" fn(*mut c_void, *const RECT, *const RECT, HWND, *const RGNDATA) -> HRESULT;
/// `PresentEx`'s and the swap chain's.
type PresentWith = unsafe extern "system" fn(*mut c_void, *const RECT, *const RECT, HWND, *const RGNDATA, u32) -> HRESULT;

unsafe extern "system" fn release<const N: usize>(device: *mut c_void) -> u32 {
    // SAFETY: the game's own call, with its own arguments.
    let original = unsafe { RELEASE.original::<Count>(N) };
    // SAFETY: as above.
    let left = unsafe { original(device) };
    if Inside::now() {
        return left;
    }
    if left == 0 {
        // Our objects would have kept it. If they didn't, they went with it.
        guard(NAME, (), || {
            let gone = lock_if_free(&DEVICES).and_then(|mut devices| devices.remove(&(device as usize)));
            std::mem::forget(gone);
        });
        return left;
    }
    guard(NAME, left, || {
        let _inside = Inside::enter();
        // SAFETY: with references left the device is there, and this one keeps it until its count can be told.
        unsafe {
            let Some(kept) = IDirect3DDevice9::from_raw_borrowed(&device).cloned() else { return left };
            // One more than the game left, for `kept`.
            dropped_last(device, left);
            original(kept.into_raw())
        }
    })
}

unsafe extern "system" fn reset<const N: usize>(device: *mut c_void, how: *mut D3DPRESENT_PARAMETERS) -> HRESULT {
    guard(NAME, (), || drop_objects(device));
    let _inside = Inside::enter();
    // SAFETY: the game's own call, with its own arguments.
    unsafe { RESET.original::<Reset>(N)(device, how) }
}

unsafe extern "system" fn reset_ex<const N: usize>(
    device: *mut c_void,
    how: *mut D3DPRESENT_PARAMETERS,
    mode: *mut D3DDISPLAYMODEEX,
) -> HRESULT {
    guard(NAME, (), || drop_objects(device));
    let _inside = Inside::enter();
    // SAFETY: the game's own call, with its own arguments.
    unsafe { RESET_EX.original::<ResetEx>(N)(device, how, mode) }
}

/// The game presents through its device.
fn device_presents(device: *mut c_void) {
    if !Inside::now() {
        guard(NAME, (), || {
            // SAFETY: the game's device, for this call.
            if let Some(device) = unsafe { IDirect3DDevice9::from_raw_borrowed(&device) } {
                on_present(device, None);
            }
        });
    }
}

unsafe extern "system" fn present<const N: usize>(
    device: *mut c_void,
    from: *const RECT,
    to: *const RECT,
    window: HWND,
    dirty: *const RGNDATA,
) -> HRESULT {
    device_presents(device);
    let _inside = Inside::enter();
    // SAFETY: the game's own call, with its own arguments.
    unsafe { PRESENT.original::<Present>(N)(device, from, to, window, dirty) }
}

unsafe extern "system" fn present_ex<const N: usize>(
    device: *mut c_void,
    from: *const RECT,
    to: *const RECT,
    window: HWND,
    dirty: *const RGNDATA,
    flags: u32,
) -> HRESULT {
    // The same picture once more.
    if flags & D3DPRESENT_DONOTFLIP as u32 == 0 {
        device_presents(device);
    }
    let _inside = Inside::enter();
    // SAFETY: the game's own call, with its own arguments.
    unsafe { PRESENT_EX.original::<PresentWith>(N)(device, from, to, window, dirty, flags) }
}

unsafe extern "system" fn swap_present<const N: usize>(
    swap: *mut c_void,
    from: *const RECT,
    to: *const RECT,
    window: HWND,
    dirty: *const RGNDATA,
    flags: u32,
) -> HRESULT {
    if !Inside::now() {
        guard(NAME, (), || {
            // SAFETY: the game's swap chain, for this call.
            let Some(swap) = (unsafe { IDirect3DSwapChain9::from_raw_borrowed(&swap) }) else { return };
            let of = Inside::enter();
            // SAFETY: gives the device or fails.
            let device = unsafe { swap.GetDevice() };
            drop(of);
            if let Ok(device) = device {
                on_present(&device, Some(swap));
                let _inside = Inside::enter();
                drop(device);
            }
        });
    }
    let _inside = Inside::enter();
    // SAFETY: the game's own call, with its own arguments.
    unsafe { SWAP_PRESENT.original::<PresentWith>(N)(swap, from, to, window, dirty, flags) }
}

/// The three detours of a hook.
macro_rules! detours {
    ($detour:ident: $type:ty) => {
        [$detour::<0> as $type as *const c_void, $detour::<1> as $type as _, $detour::<2> as $type as _]
    };
}

fn hook_device(device: &IDirect3DDevice9) {
    let table = Interface::vtable(device);
    // SAFETY: each function is the one its hook is for, and the detours have its type.
    unsafe {
        RELEASE.add(table.base__.Release as _, detours!(release: Count));
        RESET.add(table.Reset as _, detours!(reset: Reset));
        PRESENT.add(table.Present as _, detours!(present: Present));
        if let Ok(swap) = device.GetSwapChain(0) {
            SWAP_PRESENT.add(Interface::vtable(&swap).Present as _, detours!(swap_present: PresentWith));
        }
    }
}

fn hook_device_ex(device: &IDirect3DDevice9Ex) {
    hook_device(device);
    let table = Interface::vtable(device);
    // SAFETY: as above.
    unsafe {
        PRESENT_EX.add(table.PresentEx as _, detours!(present_ex: PresentWith));
        RESET_EX.add(table.ResetEx as _, detours!(reset_ex: ResetEx));
    }
}

/// A window nobody sees, for a device that is thrown away.
struct Hidden(HWND);
impl Hidden {
    fn new() -> Option<Hidden> {
        // SAFETY: a plain window of a class Windows has.
        let window = unsafe {
            let (class, title) = (w!("Static"), w!(""));
            CreateWindowExW(Default::default(), class, title, WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, None, None, None, None)
        };
        window.ok().map(Hidden)
    }
}
impl Drop for Hidden {
    fn drop(&mut self) {
        // SAFETY: made by this thread.
        let _ = unsafe { DestroyWindow(self.0) };
    }
}

/// Hooks how Direct3D 9 presents, once d3d9.dll is in the game: from a throwaway device, and one of Direct3D 9Ex.
pub fn install() -> bool {
    type Create = unsafe extern "system" fn(u32) -> Option<IDirect3D9>;
    type CreateEx = unsafe extern "system" fn(u32, *mut Option<IDirect3D9Ex>) -> HRESULT;
    type Any = unsafe extern "system" fn() -> isize;
    // SAFETY: both functions have these types.
    let (create, create_ex) = unsafe {
        let Ok(dll) = GetModuleHandleW(w!("d3d9.dll")) else { return false };
        let Some(create) = GetProcAddress(dll, s!("Direct3DCreate9")) else { return false };
        let create_ex = GetProcAddress(dll, s!("Direct3DCreate9Ex"));
        (std::mem::transmute::<Any, Create>(create), create_ex.map(|f| std::mem::transmute::<Any, CreateEx>(f)))
    };
    let Some(window) = Hidden::new() else { return false };
    let how = D3DPRESENT_PARAMETERS {
        BackBufferWidth: 64,
        BackBufferHeight: 64,
        BackBufferCount: 1,
        SwapEffect: D3DSWAPEFFECT_DISCARD,
        hDeviceWindow: window.0,
        Windowed: true.into(),
        ..Default::default()
    };
    let flags = (D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE) as u32;
    let _inside = Inside::enter();
    let mut ready = false;
    // SAFETY: the structures outlive the calls, and the window outlives the devices.
    unsafe {
        if let Some(d3d) = create(D3D_SDK_VERSION) {
            let device = [D3DDEVTYPE_HAL, D3DDEVTYPE_NULLREF].into_iter().find_map(|kind| {
                let mut device = None;
                let _ = d3d.CreateDevice(D3DADAPTER_DEFAULT, kind, window.0, flags, &mut how.clone(), &mut device);
                device
            });
            if let Some(device) = device {
                hook_device(&device);
                ready = true;
            }
        }
        let mut d3d = None;
        if create_ex.is_some_and(|create| create(D3D_SDK_VERSION, &mut d3d).is_ok())
            && let Some(d3d) = d3d
        {
            let (kind, mut device) = (D3DDEVTYPE_HAL, None);
            let mode = null_mut();
            let _ = d3d.CreateDeviceEx(D3DADAPTER_DEFAULT, kind, window.0, flags, &mut how.clone(), mode, &mut device);
            if let Some(device) = device {
                hook_device_ex(&device);
                ready = true;
            }
        }
    }
    if !ready {
        log!("{NAME}: could not create a probe device; the filter stays off.");
    }
    ready
}
