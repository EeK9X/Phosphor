//! Loads Phosphor's 32-bit module into a 32-bit game for the 64-bit app:
//! `phosphor_rust_load32.exe <process number> <path of phosphor_rust_dx32.dll>`
//! The exit code is 0, or one of Windows' error numbers. No window, no console.
#![windows_subsystem = "windows"]

#[cfg(windows)]
fn main() {
    let args: Vec<_> = std::env::args_os().skip(1).collect();
    let result = phosphor_win::inject::helper(args.first().map(|a| a.as_os_str()), args.get(1).map(|a| a.as_os_str()));
    std::process::exit(result.cast_signed());
}

#[cfg(not(windows))]
fn main() {}
