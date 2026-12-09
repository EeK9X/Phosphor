#pragma once
// "Export for mpv" (0.17): Phosphor's two passes as an mpv user shader, so mpv draws the CRT look itself, with no
// module loaded into it. mpv knows the video's own size, so the line grid always fits the picture (no black bars to
// find). The file is plain text in mpv's user shader format (--glsl-shaders), made from the same shader sources as
// the filter (signal.frag and crt.frag, translated to GLSL by the build) and the settings given.
#include <string>

#include "settings.h"

namespace phosphor {

// The whole shader file. version: Phosphor's version, for the header comment.
std::string MpvShader(const Settings& st, const char* version);

// The file name Phosphor suggests, and the line that loads it from mpv.conf when it's in mpv's shaders folder.
constexpr const char* kMpvShaderFile = "phosphor-crt.glsl";
constexpr const char* kMpvConfLine = "glsl-shaders-append=\"~~/shaders/phosphor-crt.glsl\"";

}  // namespace phosphor
