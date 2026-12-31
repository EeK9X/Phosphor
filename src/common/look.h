#pragma once
// The CRT look's numbers that more than one part of Phosphor needs: the filter (runtime.cpp) and the mpv shader
// export (mpv_shader.cpp).
#include "settings.h"

namespace phosphor {

// Phosphors: 0 modern (sRGB), 1 SMPTE-C (US TVs), 2 EBU (European TVs), 3 NTSC-J (Japanese TVs, 0.24).
constexpr int kPhosphorsCount = 4;
constexpr int kPhosphorsNtscJ = 3;
constexpr float kNtscJKelvin = 9300.0f;

// The tube's light (in its phosphors' RGB) -> the screen's linear Rec.709 RGB, with white point and saturation.
// Row-major.
// 3x3 matrices, row-major.
struct M3 { double m[3][3]; };
inline M3 Mul(const M3& a, const M3& b) {
    M3 r{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k) r.m[i][j] += a.m[i][k] * b.m[k][j];
    return r;
}

void TubeColorMatrix(const Settings& st, double out[3][3]);

// One color channel under the mask (crt.frag, per channel): light c (0..1 before the brightness gain), the mask's
// value m at this pixel for this channel (0 or 1), mask strength and "mask in highlights", and avg, the share of
// pixels the channel is lit on. The mask's strength is limited per channel so the lit stripe never passes white
// (spatial redistribution): over one mask period the channel always averages c.
float MaskedChannel(float c, float m, float strength, float highlights, float avg);
// The same with soft stripes (0.35, aperture grille): mSoft is the channel's stripes blurred across by 1/4, 1/2, 1/4 at
// this pixel and softPeak their highest value (below 1). A channel that would pass white first swaps its hard stripe
// for the soft one, just enough to stay under white (less with "mask in highlights"), then the strength is limited.
// softPeak 1 (mSoft = m) is the hard mask: MaskedChannel.
float MaskedChannelSoft(float c, float m, float mSoft, float softPeak, float strength, float highlights, float avg);

// Real composite (signal.frag compositeYiq, 0.26): decodes cell x of one line the way a TV takes the
// composite signal apart. `row(k)` gives the console's Y, I, Q of cell k of this line (k may be out of range: clamp
// it); `columns` is the original grid's width; timing 1 most consoles, 2 NES/SNES, 3 Mega Drive. out: Y, I, Q.
using YiqAt = void (*)(const void* ctx, int k, float yiq[3]);
void CompositeDecode(YiqAt row, const void* ctx, int x, int line, int frame, int timing, double columns, float out[3]);

// Dither blending (signal.frag blendedLight, 0.53): the light of dot x, y with checkerboards and every-other-dot columns
// blended. `at` gives the linear light of a dot (outside the picture: clamp it).
using LightAt = void (*)(const void* ctx, int x, int y, float rgb[3]);
void BlendDither(LightAt at, const void* ctx, int x, int y, float out[3]);

// Corner misconvergence 0..1 and corner focus 0..1 in one value: the CRT pass's 128 bytes are full.
inline float PackConvergence(float convergence, float focus) {
    auto unit = [](float v) { return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f; };
    return unit(convergence) + 2.0f * (float)(int)(unit(focus) * 100.0f + 0.5f);
}

}  // namespace phosphor
