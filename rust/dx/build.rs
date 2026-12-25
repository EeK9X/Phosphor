//! The version resource Windows shows in the file's properties, and MinHook, which is C.
use std::path::{Path, PathBuf};
use std::process::Command;

fn run(program: &str, args: &[&str]) {
    let done = Command::new(program).args(args).status();
    assert!(done.is_ok_and(|s| s.success()), "{program} {args:?} failed (is MinGW-w64 installed?)");
}

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    let var = |name: &str| std::env::var(name).expect("set by Cargo");
    if var("CARGO_CFG_TARGET_OS") != "windows" {
        return;
    }
    let out = PathBuf::from(var("OUT_DIR"));
    let path = |name: &str| out.join(name).display().to_string();
    let (arch, hde, format) = match var("CARGO_CFG_TARGET_ARCH").as_str() {
        "x86" => ("i686", "hde32", "pe-i386"),
        _ => ("x86_64", "hde64", "pe-x86-64"),
    };

    let numbers = ["MAJOR", "MINOR", "PATCH"].map(|part| var(&format!("CARGO_PKG_VERSION_{part}"))).join(",");
    let version = var("CARGO_PKG_VERSION");
    let rc = format!(
        r#"#include <windows.h>
VS_VERSION_INFO VERSIONINFO
FILEVERSION {numbers},0
PRODUCTVERSION {numbers},0
FILEOS VOS_NT_WINDOWS32
FILETYPE VFT_DLL
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904b0"
        BEGIN
            VALUE "FileDescription", "Phosphor CRT filter (Direct3D 9-12, OpenGL)"
            VALUE "FileVersion", "{version}"
            VALUE "ProductName", "Phosphor (Rust preview)"
            VALUE "ProductVersion", "{version}"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x409, 1200
    END
END
"#
    );
    let (source, resource) = (path("dx.rc"), path("dx.res"));
    std::fs::write(&source, rc).expect("the build folder can be written");
    run("x86_64-w64-mingw32-windres", &["-F", format, &source, "-O", "coff", "-o", &resource]);
    println!("cargo:rustc-link-arg-cdylib={resource}");

    let minhook = Path::new("../../third_party/minhook");
    println!("cargo:rerun-if-changed={}", minhook.display());
    let include = format!("-I{}", minhook.join("include").display());
    let library = path("libminhook.a");
    // The library is made anew: `ar` would keep what an older build left in it.
    let _ = std::fs::remove_file(&library);
    let objects = ["buffer", "hook", "trampoline", &format!("hde/{hde}")].map(|name| {
        let object = path(&format!("{}.o", name.replace('/', "-")));
        let source = minhook.join("src").join(format!("{name}.c")).display().to_string();
        run(&format!("{arch}-w64-mingw32-gcc"), &["-O2", "-w", &include, "-c", &source, "-o", &object]);
        object
    });
    let args: Vec<&str> = ["crs", &library].into_iter().chain(objects.iter().map(String::as_str)).collect();
    run(&format!("{arch}-w64-mingw32-ar"), &args);
    println!("cargo:rustc-link-search=native={}", out.display());
    println!("cargo:rustc-link-lib=static=minhook");
}
