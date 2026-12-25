//! The version resource Windows shows in the file's properties.
use std::path::PathBuf;
use std::process::Command;

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    let var = |name: &str| std::env::var(name).expect("set by Cargo");
    if var("CARGO_CFG_TARGET_OS") != "windows" {
        return;
    }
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
            VALUE "FileDescription", "Phosphor CRT filter (Vulkan layer)"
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
    let out = PathBuf::from(var("OUT_DIR"));
    let (source, resource) = (out.join("layer.rc"), out.join("layer.res"));
    std::fs::write(&source, rc).expect("the build folder can be written");
    let done = Command::new("x86_64-w64-mingw32-windres").arg(&source).args(["-O", "coff", "-o"]).arg(&resource).status();
    assert!(done.is_ok_and(|s| s.success()), "x86_64-w64-mingw32-windres failed (is MinGW-w64 installed?)");
    println!("cargo:rustc-link-arg-cdylib={}", resource.display());
}
