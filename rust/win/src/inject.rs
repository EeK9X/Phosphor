//! Puts Phosphor's Direct3D and OpenGL module into a running game.

use std::ffi::OsStr;
use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};
use std::os::windows::process::CommandExt;
use std::path::Path;
use std::process::Command;

use windows::Win32::Foundation::{HANDLE, WAIT_OBJECT_0};
use windows::Win32::System::Diagnostics::Debug::WriteProcessMemory;
use windows::Win32::System::LibraryLoader::{GetModuleHandleW, GetProcAddress};
use windows::Win32::System::Memory::{MEM_COMMIT, MEM_RELEASE, MEM_RESERVE, PAGE_READWRITE, VirtualAllocEx, VirtualFreeEx};
use windows::Win32::System::Threading::{
    CREATE_NO_WINDOW, CreateRemoteThread, GetExitCodeThread, LPTHREAD_START_ROUTINE, OpenProcess, PROCESS_CREATE_THREAD,
    PROCESS_QUERY_INFORMATION, PROCESS_SYNCHRONIZE, PROCESS_VM_OPERATION, PROCESS_VM_READ, PROCESS_VM_WRITE, WaitForSingleObject,
};
use windows::core::{Error, s, w};

use crate::wide;

/// Windows' error numbers, which the helper also gives back as its exit code. 0 is success.
pub const MOD_NOT_FOUND: u32 = 126;
pub const INVALID_PARAMETER: u32 = 87;
pub const TIMEOUT: u32 = 258;

fn number(e: Error) -> u32 {
    // Win32 errors come wrapped as 0x8007nnnn.
    (e.code().0.cast_unsigned() & 0xFFFF).max(1)
}

pub fn handle(h: &OwnedHandle) -> HANDLE {
    HANDLE(h.as_raw_handle())
}

/// Has the game call `LoadLibraryW` for the module. Works for games of the same kind (64-bit or 32-bit) as the caller.
pub fn load(pid: u32, module: &Path) -> Result<(), u32> {
    let path = wide(module);
    let bytes = path.len() * 2;
    // SAFETY: every call gets the process opened here, a buffer of the length given, or memory reserved in that process
    // for exactly this text. The memory is freed unless the game may still be reading it. kernel32 sits at the same
    // address in every process of a session, so our `LoadLibraryW` is the game's too, and it takes one pointer as a
    // thread function does.
    unsafe {
        let access = PROCESS_CREATE_THREAD
            | PROCESS_QUERY_INFORMATION
            | PROCESS_VM_OPERATION
            | PROCESS_VM_WRITE
            | PROCESS_VM_READ
            | PROCESS_SYNCHRONIZE;
        let process = OwnedHandle::from_raw_handle(OpenProcess(access, false, pid).map_err(number)?.0);
        let process = handle(&process);
        let load_library = GetModuleHandleW(w!("kernel32.dll")).map_err(number)?;
        let load_library = GetProcAddress(load_library, s!("LoadLibraryW")).ok_or(MOD_NOT_FOUND)?;
        let start: LPTHREAD_START_ROUTINE = Some(std::mem::transmute::<
            unsafe extern "system" fn() -> isize,
            unsafe extern "system" fn(*mut core::ffi::c_void) -> u32,
        >(load_library));

        let remote = VirtualAllocEx(process, None, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if remote.is_null() {
            return Err(number(Error::from_thread()));
        }
        let run = || {
            WriteProcessMemory(process, remote, path.as_ptr().cast(), bytes, None).map_err(number)?;
            let thread = CreateRemoteThread(process, None, 0, start, Some(remote), 0, None).map_err(number)?;
            let thread = OwnedHandle::from_raw_handle(thread.0);
            // The module only starts a thread of its own, so this is quick unless the game holds its loader lock.
            if WaitForSingleObject(handle(&thread), 10_000) != WAIT_OBJECT_0 {
                return Err(TIMEOUT);
            }
            let mut code = 0;
            GetExitCodeThread(handle(&thread), &mut code).map_err(number)?;
            if code == 0 { Err(MOD_NOT_FOUND) } else { Ok(()) }
        };
        let result = run();
        if result != Err(TIMEOUT) {
            let _ = VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        }
        result
    }
}

/// A 64-bit program can't do that in a 32-bit game, so a small 32-bit helper does, and its exit code is the result.
pub fn load_through(helper: &Path, pid: u32, module: &Path) -> Result<(), u32> {
    let started = Command::new(helper).arg(pid.to_string()).arg(module).creation_flags(CREATE_NO_WINDOW.0).spawn();
    let mut child = started.map_err(|e| e.raw_os_error().unwrap_or(1).cast_unsigned())?;
    // SAFETY: waits for the process `child` keeps open.
    if unsafe { WaitForSingleObject(HANDLE(child.as_raw_handle()), 15_000) } != WAIT_OBJECT_0 {
        // It waits 10 seconds at most itself; one that hangs longer is of no use.
        let _ = child.kill();
        return Err(TIMEOUT);
    }
    match child.wait().ok().and_then(|s| s.code()) {
        Some(0) => Ok(()),
        code => Err(code.map_or(TIMEOUT, i32::cast_unsigned)),
    }
}

/// Loads in the background; `done` gets the result, on another thread. False when no thread could be started.
pub fn load_later(
    pid: u32,
    module: Box<Path>,
    helper: Option<Box<Path>>,
    done: impl FnOnce(Result<(), u32>) + Send + 'static,
) -> bool {
    let run = move || {
        done(match &helper {
            Some(helper) => load_through(helper, pid, &module),
            None => load(pid, &module),
        });
    };
    std::thread::Builder::new().spawn(run).is_ok()
}

/// What the 32-bit helper does with its command line: a process number and the module's path.
pub fn helper(pid: Option<&OsStr>, module: Option<&OsStr>) -> u32 {
    let pid = pid.and_then(OsStr::to_str).and_then(|p| p.parse().ok()).filter(|&p| p != 0);
    let (Some(pid), Some(module)) = (pid, module) else {
        return INVALID_PARAMETER;
    };
    load(pid, Path::new(module)).err().unwrap_or(0)
}
