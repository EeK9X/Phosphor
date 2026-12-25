//! Hooks on other libraries' functions, with MinHook, and the note of being inside one.

use std::cell::Cell;
use std::ffi::c_void;
use std::ptr::null_mut;
use std::sync::atomic::{AtomicPtr, Ordering::*};

use phosphor_win::log;

/// MinHook.h, the part used here.
mod minhook {
    use std::ffi::c_void;
    pub const OK: i32 = 0;
    pub const ALREADY_INITIALIZED: i32 = 1;
    unsafe extern "system" {
        pub fn MH_Initialize() -> i32;
        pub fn MH_CreateHook(target: *mut c_void, detour: *mut c_void, original: *mut *mut c_void) -> i32;
        pub fn MH_EnableHook(target: *mut c_void) -> i32;
    }
}

pub fn initialize() -> bool {
    // SAFETY: has no conditions.
    let status = unsafe { minhook::MH_Initialize() };
    let ready = matches!(status, minhook::OK | minhook::ALREADY_INITIALIZED);
    if !ready {
        log!("Hook library failed to start (MinHook {status}).");
    }
    ready
}

/// Switches on every hook that was added.
pub fn enable() -> bool {
    // SAFETY: null is "all of them".
    let status = unsafe { minhook::MH_EnableHook(null_mut()) };
    if status != minhook::OK {
        log!("Could not switch the hooks on (MinHook {status}).");
    }
    status == minhook::OK
}

/// A hooked function. Libraries may have different code for the same function (DXGI hands out other swap chains for each
/// API), so it can be hooked in `N` places, each with a detour and an original of its own.
pub struct Hook<const N: usize> {
    name: &'static str,
    places: [Place; N],
}
struct Place {
    target: AtomicPtr<c_void>,
    original: AtomicPtr<c_void>,
}

impl<const N: usize> Hook<N> {
    pub const fn new(name: &'static str) -> Self {
        const EMPTY: Place = Place { target: AtomicPtr::new(null_mut()), original: AtomicPtr::new(null_mut()) };
        Hook { name, places: [EMPTY; N] }
    }

    pub fn has(&self, target: *const c_void) -> bool {
        self.places.iter().any(|p| p.target.load(Acquire).cast_const() == target)
    }

    /// Hooks `target` with the next free detour; `enable` switches it on. The same address twice is one hook. One thread
    /// at a time.
    /// # Safety
    /// `target` is the function this hook is for, and `detours[n]` has its type and calls `original(n)`.
    pub unsafe fn add(&self, target: *const c_void, detours: [*const c_void; N]) -> bool {
        if self.has(target) {
            return true;
        }
        let name = self.name;
        let free = self.places.iter().zip(detours).find(|(p, _)| p.target.load(Relaxed).is_null());
        let Some((place, detour)) = free else {
            log!("Could not hook {name}: too many versions.");
            return false;
        };
        let mut original = null_mut();
        // SAFETY: as this function's; `original` is known before the hook can run.
        let status = unsafe { minhook::MH_CreateHook(target.cast_mut(), detour.cast_mut(), &mut original) };
        if status != minhook::OK {
            log!("Could not hook {name} (MinHook {status}).");
            return false;
        }
        place.original.store(original, Release);
        place.target.store(target.cast_mut(), Release);
        true
    }

    /// The function behind detour `n`.
    /// # Safety
    /// Called from that detour, and `F` is the function's type.
    pub unsafe fn original<F: Copy>(&self, n: usize) -> F {
        const { assert!(size_of::<F>() == size_of::<*mut c_void>()) };
        let original = self.places[n].original.load(Acquire);
        // SAFETY: a detour runs only once its original is known, and `F` is a function pointer of the same size.
        unsafe { std::mem::transmute_copy(&original) }
    }
}

thread_local! {
    static INSIDE: Cell<u32> = const { Cell::new(0) };
}

/// This thread is inside one of our hooks. Graphics runtimes call their own hooked functions (OpenGL drivers that present
/// through DXGI, `Present` from `Present1`), and those calls are not the game's.
pub struct Inside(());
impl Inside {
    pub fn enter() -> Inside {
        INSIDE.set(INSIDE.get() + 1);
        Inside(())
    }
    pub fn now() -> bool {
        INSIDE.get() > 0
    }
}
impl Drop for Inside {
    fn drop(&mut self) {
        INSIDE.set(INSIDE.get() - 1);
    }
}
