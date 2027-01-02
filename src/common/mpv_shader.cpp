#include "mpv_shader.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <regex>
#include <string>

#include "look.h"
// GLSL 3.30 versions of the two passes, made by build.sh (spirv-cross) from src/shaders.
#include "crt_frag_glsl.h"
#include "signal_frag_glsl.h"

namespace phosphor {
namespace {

std::string F(double v) {   // a GLSL float literal
    char b[48];
    std::snprintf(b, sizeof(b), "%.9g", v);
    std::string s = b;
    if (s.find_first_of(".eEn") == std::string::npos) s += ".0";
    return s;
}
std::string I(long v) { return std::to_string(v); }

// One pass's GLSL, made fit for an mpv hook: the parameter block becomes a plain struct the hook fills in, the
// texture is mpv's, and main() becomes a function the hook calls.
std::string Adapt(std::string src, const char* sampler, const char* mpvSampler) {
    auto replace = [&](const std::string& from, const std::string& to) {
        const size_t at = src.find(from);
        if (at != std::string::npos) src.replace(at, from.size(), to);
    };
    replace("#version 330\n", "");
    replace("layout(std140) uniform Params\n", "struct PhosphorParams\n");
    replace("} P;\n", "};\nPhosphorParams phosphor_P;\n");
    replace(std::string("uniform sampler2D ") + sampler + ";\n", std::string("#define ") + sampler + " " + mpvSampler + "\n");
    replace("in vec2 vUv;\n", "vec2 phosphor_uv;\n");
    replace("layout(location = 0) out vec4 outColor;\n", "vec4 phosphor_out;\n");
    replace("void main()\n", "void phosphor_main()\n");
    src = std::regex_replace(src, std::regex("\\bP\\."), "phosphor_P.");
    src = std::regex_replace(src, std::regex("\\bvUv\\b"), "phosphor_uv");
    src = std::regex_replace(src, std::regex("\\boutColor\\b"), "phosphor_out");
    return src;
}

// mpv's size expressions are in reverse Polish notation. min(a, b) = b + (a - b) * (a < b).
std::string RpnMin(const std::string& a, const std::string& b) { return b + " " + a + " " + b + " - " + a + " " + b + " < * +"; }

}  // namespace

std::string MpvShader(const Settings& in, const char* version) {
    Settings st = in;
    if (st.beamMax < st.beamMin) st.beamMax = st.beamMin;
    const int lines = std::clamp(st.sourceLines, 16, 1080);
    const bool fixedWidth = st.sourceWidth > 0;
    const int width = std::clamp(st.sourceWidth, 16, 1920);

    // Pass 1, signal: the video (mpv's MAIN, before scaling) read on the TV's line grid.
    double cm[3][3];
    TubeColorMatrix(st, cm);
    static const double band[5][2] = {{0, 0}, {600, 300}, {440, 140}, {300, 110}, {240, 80}};
    const int cable = std::clamp(st.cable, 0, 4);
    auto sigma = [&](int i) { return band[cable][i] > 0 ? "(" + F(0.45 / band[cable][i]) + " * cableW)" : std::string("0.0"); };
    const bool rf = cable == 4;

    std::string out;
    out += "//!HOOK MAIN\n//!BIND HOOKED\n//!SAVE PHOSPHOR_SIGNAL\n";
    out += fixedWidth ? "//!WIDTH " + I(width) + "\n" : "//!WIDTH HOOKED.w HOOKED.h / " + I(lines) + " * 0.5 +\n";
    out += "//!HEIGHT " + I(lines) + "\n//!COMPONENTS 4\n//!DESC Phosphor CRT: signal\n\n";
    out += std::string("// Phosphor ") + version +
           ": the CRT look for mpv, exported from Phosphor's video look. To use it, save it as\n"
           "// %APPDATA%\\mpv\\shaders\\phosphor-crt.glsl and add this line to %APPDATA%\\mpv\\mpv.conf:\n//   " +
           kMpvConfLine + "\n// Export again from Phosphor after changing the look. (c) 2026 EeK9X, GPL-3.0 License, https://github.com/EeK9X/Phosphor\n\n";
    out += Adapt(signal_frag_glsl, "uImage", "HOOKED_raw");
    out += "\nvec4 hook()\n{\n";
    out += "    float srcH = " + F(lines) + ";\n";
    out += fixedWidth ? "    float srcW = " + F(width) + ";\n" : "    float srcW = floor(srcH * HOOKED_size.x / HOOKED_size.y + 0.5);\n";
    out += fixedWidth ? "    float cableW = srcW;\n" : "    float cableW = min(srcW, floor(srcH * 16.0 / 9.0 + 0.5));\n";   // CableWidth
    out += "    phosphor_P = PhosphorParams(\n";
    out += "        vec4(" + F(cm[0][0]) + ", " + F(cm[0][1]) + ", " + F(cm[0][2]) + ", " + F(std::clamp(st.gamma, 1.8f, 2.8f)) + "),\n";
    out += "        vec4(" + F(cm[1][0]) + ", " + F(cm[1][1]) + ", " + F(cm[1][2]) + ", " + F(std::clamp(st.ringing, 0.0f, 1.0f)) + "),\n";
    out += "        vec4(" + F(cm[2][0]) + ", " + F(cm[2][1]) + ", " + F(cm[2][2]) + ", " + F(rf ? 0.03 : 0.0) + "),\n";
    out += "        vec4(0.0, 0.0, 1.0, 1.0), HOOKED_size, vec2(srcW, srcH),\n";
    out += "        vec4(" + sigma(0) + ", " + sigma(1) + ", " + (rf ? "max(2.0, floor(0.015 * cableW + 0.5))" : "0.0") + ", " +
           F(rf ? 0.12 : 0.0) + "),\n";
    // mpv hands over full-range video, so no limited-range stretch; no vertical games.
    out += "        1, " + I(st.lineAverage ? 1 : 0) + ", int(frame), " + F(std::clamp(st.blackLevel, 0.0f, 0.1f)) + ", 0, 0, " +
           I(cable >= 3 ? std::clamp(st.composite, 0, 3) : 0) + ", 0);\n";   // real composite: composite and RF only
    out += "    phosphor_uv = HOOKED_pos;\n    phosphor_main();\n    return phosphor_out;\n}\n\n";

    // Pass 2, CRT: drawn at the size the video will have on screen (the window, keeping the video's shape), so the
    // mask lands on whole screen pixels.
    static const double kBezelWidth[5] = {0.0, 0.085, 0.05, 0.03, 0.10};
    const int bezel = std::clamp(st.bezel, 0, 4);
    const double bezelK = kBezelWidth[bezel] * std::clamp((double)st.bezelSize, 0.5, 1.5);
    int maskSize = st.maskSize;
    if (!ValidMaskSize(maskSize)) maskSize = 3;
    const std::string fitW = RpnMin("OUTPUT.w", "OUTPUT.h MAIN.w * MAIN.h /");
    const std::string fitH = RpnMin("OUTPUT.h", "OUTPUT.w MAIN.h * MAIN.w /");
    out += "//!HOOK MAIN\n//!BIND PHOSPHOR_SIGNAL\n//!WIDTH " + fitW + "\n//!HEIGHT " + fitH +
           "\n//!COMPONENTS 4\n//!DESC Phosphor CRT: tube\n\n";
    out += Adapt(crt_frag_glsl, "uSignal", "PHOSPHOR_SIGNAL_raw");
    out += "\nvec4 hook()\n{\n";
    out += "    vec2 outSize = target_size;\n    vec2 src = PHOSPHOR_SIGNAL_size;\n    vec4 r = vec4(0.0, 0.0, outSize);\n";
    if (bezel) {   // mpv draws this pass at the video's own size: the frame needs the room (always "Fit bezel")
        out += "    float f = min(1.0, min(outSize.x / (r.z + " + F(2.0 * bezelK) + " * r.w), outSize.y / (r.w * " +
               F(1.0 + 2.0 * bezelK) + ")));\n";
        out += "    vec2 c = r.xy + r.zw * 0.5;\n    r.zw *= f;\n    r.xy = c - r.zw * 0.5;\n";
    }
    if (st.evenLines) {
        out += "    float k = floor(r.w / src.y);\n    if (k >= 1.0 && k * src.y < r.w) {\n"
               "        float nh = k * src.y, nw = floor(r.z * nh / r.w + 0.5);\n"
               "        r.xy = floor(r.xy + (r.zw - vec2(nw, nh)) * 0.5);\n        r.zw = vec2(nw, nh);\n    }\n";
    }
    out += "    phosphor_P = PhosphorParams(r, outSize, src, src,\n";
    out += "        " + F(st.scanStrength) + ", " + F(st.beamMin) + ", " + F(st.beamMax) + ", " + F(st.maskStrength) + ", " +
           F(st.maskHighlights) + ", " + F(st.blur) + ", " + F(std::clamp(st.glow, 0.0f, 0.5f)) + ", " + F(st.brightness) +
           ", " + F(std::clamp(st.curve, 0.0f, 1.0f)) + ",\n";
    out += "        " + I(std::clamp(st.mask, 0, 3)) + ", " + I(maskSize | (st.maskBgr ? 16 : 0) | (st.maskSoft ? 32 : 0)) + ", " + I(st.decimateX ? 1 : 0) +
           ", 1,\n";
    out += "        " + F(PackConvergence(st.convergence, st.cornerFocus)) + ", " + F(bezelK) + " * r.w, " +
           F(std::clamp(st.bezelReflect, 0.0f, 2.0f)) + ", " + F(std::clamp(st.bezelGlow, 0.0f, 1.0f)) + ",\n";
    // No transpose; mpv dithers its own output, so Phosphor's dither stays off.
    out += "        " + I(st.curveType == 1 ? 1 : 0) + ", " + I(bezel | (bezel && st.bezelColor == 1 ? 16 : 0)) + ", " + I(bezel && st.bezelExtended ? 1 : 0) + ", 0, 0.0);\n";
    out += "    phosphor_uv = PHOSPHOR_SIGNAL_pos;\n    phosphor_main();\n    return phosphor_out;\n}\n";
    return out;
}

}  // namespace phosphor
