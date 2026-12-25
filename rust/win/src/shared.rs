//! Named shared memory that holds one of `phosphor_core`'s blocks, which are made of atomic numbers only.

use std::ops::Deref;
use std::ptr::NonNull;

use phosphor_core::control::ControlBlock;
use phosphor_core::status::StatusBlock;
use windows::Win32::Foundation::{CloseHandle, HANDLE, INVALID_HANDLE_VALUE};
use windows::Win32::System::Memory::{
    CreateFileMappingW, FILE_MAP_READ, FILE_MAP_WRITE, MEMORY_MAPPED_VIEW_ADDRESS, MapViewOfFile, OpenFileMappingW,
    PAGE_READWRITE, UnmapViewOfFile,
};
use windows::core::PCWSTR;

use crate::wide;

mod sealed {
    pub trait Block {}
}
/// Blocks that may be shared with another program: any bytes are valid, and every part is atomic.
pub trait Block: sealed::Block + Sync {}
impl sealed::Block for ControlBlock {}
impl sealed::Block for StatusBlock {}
impl Block for ControlBlock {}
impl Block for StatusBlock {}

/// The handle stays open with the view: the name goes with the last handle, and a view alone would keep the memory under
/// no name.
pub struct Shared<T: Block> {
    handle: HANDLE,
    block: NonNull<T>,
}
// SAFETY: a mapping belongs to the process, not to a thread, and `T` is atomics only (`Block`).
unsafe impl<T: Block> Send for Shared<T> {}
unsafe impl<T: Block> Sync for Shared<T> {}

impl<T: Block> Shared<T> {
    /// Opens or makes the block, for writing.
    pub fn create(name: &str) -> Option<Self> {
        let name = wide(name);
        // SAFETY: `name` ends with a zero and outlives the call.
        let handle = unsafe {
            CreateFileMappingW(INVALID_HANDLE_VALUE, None, PAGE_READWRITE, 0, size_of::<T>() as u32, PCWSTR(name.as_ptr()))
        };
        Self::view(handle.ok()?, true)
    }
    /// Opens a block that exists, for reading: storing to it would crash.
    pub fn open(name: &str) -> Option<Self> {
        let name = wide(name);
        // SAFETY: as above.
        let handle = unsafe { OpenFileMappingW(FILE_MAP_READ.0, false, PCWSTR(name.as_ptr())) };
        Self::view(handle.ok()?, false)
    }
    fn view(handle: HANDLE, write: bool) -> Option<Self> {
        let access = if write { FILE_MAP_WRITE } else { FILE_MAP_READ };
        // SAFETY: asks for all of `T`; Windows refuses when the memory behind the name is smaller.
        let view = unsafe { MapViewOfFile(handle, access, 0, 0, size_of::<T>()) };
        match NonNull::new(view.Value.cast()) {
            Some(block) => Some(Shared { handle, block }),
            None => {
                // SAFETY: the handle is ours and used no more.
                let _ = unsafe { CloseHandle(handle) };
                None
            }
        }
    }
}

impl<T: Block> Deref for Shared<T> {
    type Target = T;
    fn deref(&self) -> &T {
        // SAFETY: the view is as large as `T`, page aligned, and lives until drop.
        unsafe { self.block.as_ref() }
    }
}

impl<T: Block> Drop for Shared<T> {
    fn drop(&mut self) {
        // SAFETY: both were made by `view` and nothing borrows from them any more.
        unsafe {
            let _ = UnmapViewOfFile(MEMORY_MAPPED_VIEW_ADDRESS { Value: self.block.as_ptr().cast() });
            let _ = CloseHandle(self.handle);
        }
    }
}
