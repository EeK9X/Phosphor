//! Code that runs when a swap chain goes: a COM object that only the swap chain holds.

use std::ffi::c_void;
use std::sync::atomic::{AtomicU32, Ordering::*};

use phosphor_win::guard;
use windows::Win32::Foundation::{E_NOINTERFACE, E_POINTER, S_OK};
use windows::Win32::Graphics::Dxgi::IDXGISwapChain;
use windows::core::{GUID, HRESULT, IUnknown, IUnknown_Vtbl, Interface, Result};

#[repr(C)]
struct Attached {
    table: &'static IUnknown_Vtbl,
    references: AtomicU32,
    gone: Option<Box<dyn FnOnce() + Send>>,
}

static TABLE: IUnknown_Vtbl = IUnknown_Vtbl { QueryInterface: query, AddRef: add, Release: release };

unsafe extern "system" fn query(this: *mut c_void, iid: *const GUID, out: *mut *mut c_void) -> HRESULT {
    if out.is_null() {
        return E_POINTER;
    }
    // SAFETY: COM's rules: `iid` can be read, `out` written, and `this` is an `Attached`.
    unsafe {
        if *iid == IUnknown::IID {
            add(this);
            *out = this;
            return S_OK;
        }
        *out = std::ptr::null_mut();
    }
    E_NOINTERFACE
}

unsafe extern "system" fn add(this: *mut c_void) -> u32 {
    // SAFETY: `this` is an `Attached` that someone holds.
    unsafe { &(*this.cast::<Attached>()).references }.fetch_add(1, Relaxed) + 1
}

unsafe extern "system" fn release(this: *mut c_void) -> u32 {
    // SAFETY: as above.
    let left = unsafe { &(*this.cast::<Attached>()).references }.fetch_sub(1, AcqRel) - 1;
    if left == 0 {
        // SAFETY: made by `when_gone` with `Box`, and nobody holds it any more.
        let mut object = unsafe { Box::from_raw(this.cast::<Attached>()) };
        if let Some(gone) = object.gone.take() {
            guard("Swap chain end", (), gone);
        }
    }
    left
}

/// Runs `gone` when the swap chain is destroyed, when something else is attached under the same key, or right away when
/// attaching fails.
pub fn when_gone(swap: &IDXGISwapChain, key: &GUID, gone: impl FnOnce() + Send + 'static) -> Result<()> {
    let object = Box::new(Attached { table: &TABLE, references: AtomicU32::new(1), gone: Some(Box::new(gone)) });
    // SAFETY: the object starts with IUnknown's functions and has one reference, which is dropped here.
    unsafe {
        let object = IUnknown::from_raw(Box::into_raw(object).cast());
        swap.SetPrivateDataInterface(key, &object)
    }
}
