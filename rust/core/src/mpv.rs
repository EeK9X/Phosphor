//! "Export for mpv": Phosphor's two passes as an mpv user shader, so mpv draws the look itself with nothing loaded into
//! it. The file is text, made from the filter's own shaders and the settings given.

use crate::look::{bezel_width, cable_blur, pack_convergence, tube_color_matrix};
use crate::settings::Settings;
use crate::shaders::{CRT_GLSL, SIGNAL_GLSL};
use crate::text::general9;

pub const FILE: &str = "phosphor-crt.glsl";
/// Loads the file when it is in mpv's shaders folder.
pub const CONF_LINE: &str = "glsl-shaders-append=\"~~/shaders/phosphor-crt.glsl\"";

/// A float for GLSL.
fn f(v: impl Into<f64>) -> String {
    let s = general9(v.into());
    if s.contains(['.', 'e', 'E', 'n']) { s } else { s + ".0" }
}

/// `from`, a whole word, becomes `to`.
fn replace_word(text: &str, from: &str, to: &str) -> String {
    let word = |c: char| c.is_ascii_alphanumeric() || c == '_';
    let mut out = String::with_capacity(text.len());
    let mut last = 0;
    for (at, _) in text.match_indices(from) {
        let after = &text[at + from.len()..];
        let starts = !text[..at].ends_with(word);
        let ends = !from.ends_with(word) || !after.starts_with(word);
        if at >= last && starts && ends {
            out += &text[last..at];
            out += to;
            last = at + from.len();
        }
    }
    out + &text[last..]
}

/// One pass made fit for mpv: its parameter block becomes a struct the hook fills in, the texture is mpv's, and main()
/// becomes a function the hook calls.
fn adapt(source: &str, sampler: &str, mpv_sampler: &str) -> String {
    let mut s = source.to_string();
    for (from, to) in [
        ("#version 330\n", String::new()),
        ("layout(std140) uniform Params\n", "struct PhosphorParams\n".into()),
        ("} P;\n", "};\nPhosphorParams phosphor_P;\n".into()),
        (&format!("uniform sampler2D {sampler};\n"), format!("#define {sampler} {mpv_sampler}\n")),
        ("in vec2 vUv;\n", "vec2 phosphor_uv;\n".into()),
        ("layout(location = 0) out vec4 outColor;\n", "vec4 phosphor_out;\n".into()),
        ("void main()\n", "void phosphor_main()\n".into()),
    ] {
        s = s.replacen(from, &to, 1);
    }
    for (from, to) in [("P.", "phosphor_P."), ("vUv", "phosphor_uv"), ("outColor", "phosphor_out")] {
        s = replace_word(&s, from, to);
    }
    s
}

/// The smaller of two sizes in mpv's reverse Polish notation: b + (a - b) * (a < b).
fn rpn_min(a: &str, b: &str) -> String {
    format!("{b} {a} {b} - {a} {b} < * +")
}

/// The whole shader file for these settings.
pub fn shader(st: &Settings, version: &str) -> String {
    let st = st.tidy();
    let lines = st.source_lines.clamp(16, 1080);
    let fixed_width = (st.source_width > 0).then(|| st.source_width.clamp(16, 1920));
    let cable = st.cable.clamp(0, 4);
    let rf = cable == 4;
    let b = i32::from;

    // Pass 1: the video, before scaling, read on the TV's line grid.
    let m = tube_color_matrix(&st);
    let row = |i: usize, w: String| format!("        vec4({}, {}, {}, {w}),\n", f(m[i][0]), f(m[i][1]), f(m[i][2]));
    let blur = cable_blur(cable, 1.0).map(|k| if k > 0.0 { format!("({} * srcW)", f(k)) } else { "0.0".into() });
    let mut out = String::from("//!HOOK MAIN\n//!BIND HOOKED\n//!SAVE PHOSPHOR_SIGNAL\n");
    out += &match fixed_width {
        Some(w) => format!("//!WIDTH {w}\n"),
        None => format!("//!WIDTH HOOKED.w HOOKED.h / {lines} * 0.5 +\n"),
    };
    out += &format!("//!HEIGHT {lines}\n//!COMPONENTS 4\n//!DESC Phosphor CRT: signal\n\n");
    out += &format!(
        "// Phosphor {version}: the CRT look for mpv, exported from Phosphor's video look. To use it, save it as\n\
         // %APPDATA%\\mpv\\shaders\\phosphor-crt.glsl and add this line to %APPDATA%\\mpv\\mpv.conf:\n//   {CONF_LINE}\n\
         // Export again from Phosphor after changing the look. (c) 2026 EeK9X, GPL-3.0 License, https://github.com/EeK9X/Phosphor\n\n"
    );
    out += &adapt(SIGNAL_GLSL, "uImage", "HOOKED_raw");
    out += &format!("\nvec4 hook()\n{{\n    float srcH = {};\n", f(lines));
    out += &match fixed_width {
        Some(w) => format!("    float srcW = {};\n", f(w)),
        None => "    float srcW = floor(srcH * HOOKED_size.x / HOOKED_size.y + 0.5);\n".into(),
    };
    out += "    phosphor_P = PhosphorParams(\n";
    out += &row(0, f(st.gamma.clamp(1.8, 2.8)));
    out += &row(1, f(st.ringing.clamp(0.0, 1.0)));
    out += &row(2, f(if rf { 0.03 } else { 0.0 }));
    out += "        vec4(0.0, 0.0, 1.0, 1.0), HOOKED_size, vec2(srcW, srcH),\n";
    out += &format!(
        "        vec4({}, {}, {}, {}),\n",
        blur[0],
        blur[1],
        if rf { "max(2.0, floor(0.015 * srcW + 0.5))" } else { "0.0" },
        f(if rf { 0.12 } else { 0.0 })
    );
    // mpv hands over full-range video, and has no vertical games.
    out += &format!(
        "        1, {}, int(frame), {}, 0, 0, {}, 0);\n",
        b(st.line_average),
        f(st.black_level.clamp(0.0, 0.1)),
        if cable >= 3 { st.composite.clamp(0, 3) } else { 0 }
    );
    out += "    phosphor_uv = HOOKED_pos;\n    phosphor_main();\n    return phosphor_out;\n}\n\n";

    // Pass 2: drawn at the size the video has on screen, so the mask lands on whole screen pixels.
    let bezel = st.bezel.clamp(0, 4);
    let bezel_k = bezel_width(&st);
    let mask_size = if matches!(st.mask_size, 2 | 3 | 4 | 6) { st.mask_size } else { 3 };
    out += &format!(
        "//!HOOK MAIN\n//!BIND PHOSPHOR_SIGNAL\n//!WIDTH {}\n//!HEIGHT {}\n//!COMPONENTS 4\n//!DESC Phosphor CRT: tube\n\n",
        rpn_min("OUTPUT.w", "OUTPUT.h MAIN.w * MAIN.h /"),
        rpn_min("OUTPUT.h", "OUTPUT.w MAIN.h * MAIN.w /")
    );
    out += &adapt(CRT_GLSL, "uSignal", "PHOSPHOR_SIGNAL_raw");
    out += "\nvec4 hook()\n{\n    vec2 outSize = target_size;\n    vec2 src = PHOSPHOR_SIGNAL_size;\n    vec4 r = vec4(0.0, 0.0, outSize);\n";
    if bezel != 0 {
        // mpv draws this pass at the video's own size, so the frame always needs its room.
        out += &format!(
            "    float f = min(1.0, min(outSize.x / (r.z + {} * r.w), outSize.y / (r.w * {})));\n    \
             vec2 c = r.xy + r.zw * 0.5;\n    r.zw *= f;\n    r.xy = c - r.zw * 0.5;\n",
            f(2.0 * bezel_k),
            f(1.0 + 2.0 * bezel_k)
        );
    }
    if st.even_lines {
        out += "    float k = floor(r.w / src.y);\n    if (k >= 1.0 && k * src.y < r.w) {\n        \
                float nh = k * src.y, nw = floor(r.z * nh / r.w + 0.5);\n        \
                r.xy = floor(r.xy + (r.zw - vec2(nw, nh)) * 0.5);\n        r.zw = vec2(nw, nh);\n    }\n";
    }
    let looks = [
        st.scan_strength,
        st.beam_min,
        st.beam_max,
        st.mask_strength,
        st.mask_highlights,
        st.blur,
        st.glow.clamp(0.0, 0.5),
        st.brightness,
        st.curve.clamp(0.0, 1.0),
    ];
    out += &format!("    phosphor_P = PhosphorParams(r, outSize, src, src,\n        {},\n", looks.map(f).join(", "));
    out += &format!(
        "        {}, {}, {}, 1,\n",
        st.mask.clamp(0, 3),
        mask_size | b(st.mask_bgr) << 4 | b(st.mask_soft) << 5,
        b(st.decimate_x)
    );
    out += &format!(
        "        {}, {} * r.w, {}, {},\n",
        f(pack_convergence(st.convergence, st.corner_focus)),
        f(bezel_k),
        f(st.bezel_reflect.clamp(0.0, 2.0)),
        f(st.bezel_glow.clamp(0.0, 1.0))
    );
    // mpv dithers its own picture, so Phosphor's dither stays off.
    out += &format!(
        "        {}, {}, {}, 0, 0.0);\n",
        b(st.curve_type == 1),
        if bezel != 0 && st.bezel_color == 1 { bezel | 16 } else { bezel },
        b(bezel != 0 && st.bezel_extended)
    );
    out += "    phosphor_uv = PHOSPHOR_SIGNAL_pos;\n    phosphor_main();\n    return phosphor_out;\n}\n";
    out
}
