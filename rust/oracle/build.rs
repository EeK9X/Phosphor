//! Compiles the C++ version's sources, unchanged, with `shim.cpp` in front of them.
use std::path::{Path, PathBuf};
use std::process::Command;

fn main() {
    let out = PathBuf::from(std::env::var("OUT_DIR").expect("set by Cargo"));
    let src = Path::new("../../src");
    println!("cargo:rerun-if-changed=build.rs");
    println!("cargo:rerun-if-changed=shim.cpp");
    println!("cargo:rerun-if-changed={}", src.display());
    // The headers build.sh makes from the shaders.
    for (name, text) in [("signal", phosphor_core::shaders::SIGNAL_GLSL), ("crt", phosphor_core::shaders::CRT_GLSL)] {
        let lines: String = text.lines().map(|l| format!("{:?}\n", format!("{l}\n"))).collect();
        std::fs::write(out.join(format!("{name}_frag_glsl.h")), format!("static const char {name}_frag_glsl[] =\n{lines};\n"))
            .expect("the build folder can be written");
    }
    let files = [
        "common/settings",
        "common/look",
        "common/edit",
        "common/preset",
        "common/library",
        "common/suggest",
        "common/mpv_shader",
        "common/sample",
        "layer/runtime",
        "layer/status",
        "linux/keys",
        "linux/game_info",
        "linux/link",
        "app/anticheat",
        "app/game_filter",
    ];
    let compile = |from: &Path, to: &Path| {
        Command::new("g++")
            .args(["-O1", "-std=c++17", "-DPHOSPHOR_EXPERIMENTAL", "-fPIC", "-I"])
            .arg(&out)
            .arg("-c")
            .arg(from)
            .arg("-o")
            .arg(to)
            .spawn()
            .expect("g++ is installed")
    };
    let mut jobs = vec![(out.join("shim.o"), compile(Path::new("shim.cpp"), &out.join("shim.o")))];
    for f in files {
        let to = out.join(format!("{}.o", f.replace('/', "_")));
        jobs.push((to.clone(), compile(&src.join(format!("{f}.cpp")), &to)));
    }
    let lib = out.join("libphosphor_oracle.a");
    let _ = std::fs::remove_file(&lib);
    let mut ar = Command::new("ar");
    ar.arg("rcs").arg(&lib);
    for (object, mut job) in jobs {
        assert!(job.wait().expect("g++ ran").success(), "{} failed", object.display());
        ar.arg(object);
    }
    assert!(ar.status().expect("ar is installed").success());
    println!("cargo:rustc-link-search=native={}", out.display());
    println!("cargo:rustc-link-lib=static=phosphor_oracle");
    println!("cargo:rustc-link-lib=stdc++");
}
