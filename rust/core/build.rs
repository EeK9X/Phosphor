//! Translates the shaders, the same way `build.sh` does: GLSL to SPIR-V, then to HLSL and to GLSL 3.30.
use std::path::{Path, PathBuf};
use std::process::Command;

fn run(program: &str, args: &[&str]) {
    let status = Command::new(program).args(args).status().unwrap_or_else(|e| panic!("{program}: {e} (is it installed?)"));
    assert!(status.success(), "{program} {args:?} failed");
}

fn main() {
    let out = PathBuf::from(std::env::var("OUT_DIR").expect("set by Cargo"));
    let src = Path::new("../../src/shaders");
    println!("cargo:rerun-if-changed=build.rs");
    println!("cargo:rerun-if-changed={}", src.display());
    let path = |name: &str| out.join(name).display().to_string();
    let shader = |name: &str| src.join(name).display().to_string();
    run("glslangValidator", &["-V", "--quiet", &shader("fullscreen.vert"), "-o", &path("fullscreen.spv")]);
    for name in ["signal", "crt"] {
        let spv = path(&format!("{name}.spv"));
        run("glslangValidator", &["-V", "--quiet", &shader(&format!("{name}.frag")), "-o", &spv]);
        for model in ["50", "40"] {
            run("spirv-cross", &[&spv, "--hlsl", "--shader-model", model, "--output", &path(&format!("{name}{model}.hlsl"))]);
        }
        // In OpenGL the parameters are a uniform block with the push constants' layout. GLSL 3.30 has no binding
        // qualifier: the sampler is on unit 0 and the block on binding 0, set by the OpenGL pass.
        let glsl = path(&format!("{name}.glsl"));
        run("spirv-cross", &[&spv, "--version", "330", "--no-es", "--glsl-emit-push-constant-as-ubo", "--output", &glsl]);
        let text = std::fs::read_to_string(&glsl).expect("just written");
        let text: String = text
            .lines()
            .filter(|l| !l.contains("GL_ARB_shading_language_420pack") && *l != "#endif")
            .map(|l| {
                l.replace("layout(binding = 0) uniform", "uniform")
                    .replace("layout(binding = 0, std140) uniform", "layout(std140) uniform")
                    + "\n"
            })
            .collect();
        std::fs::write(&glsl, text).expect("the build folder can be written");
    }
}
