// Phosphor signal pass for Direct3D 9 (pixel shader model 3.0): the cable and the tube of signal.frag.
//
// grid_sm3.hlsl has already turned the frame into the dots of the original grid, as Y, I and Q. Everything the cable does to
// them (blur, ringing, real composite) is a sum over the dots nearby, and signal_taps.h works out each one's share, so what is
// left is that sum, the RF echo and snow, the tube's gamma and the colors. Written out like crt_sm3.hlsl, with #defines:
//   REACH 0..12        dots read on each side
//   COMPOSITE 0/1      real composite: two registers per distance, and the carrier's phase
//   GHOST 0/1          the RF echo
// Registers: c0..c2 color matrix rows (w: tube gamma, unused, noise), c3 one dot in the cells' uv (xy), frame, black level,
// c4 grid size (xy), echo offset in dots, echo strength, c5 the carrier's phase (turns per line, first line, turns per dot),
// c6 and up the shares. They are one array that starts right after registers in use: Wine's compiler puts an array there
// wherever it's told to. The cells' texture is as large as the grid, so its edge clamps as signal.frag does.

#ifndef PIXEL_OUT
#define PIXEL_OUT COLOR0
#endif

float4 c0 : register(c0);
float4 c1 : register(c1);
float4 c2 : register(c2);
float4 c3 : register(c3);
float4 c4 : register(c4);
float4 taps[1 + (COMPOSITE + 1) * (REACH + 1)] : register(c5);
sampler2D uCells : register(s0);

float hash(float2 p) {
    float3 q = frac(p.xyx * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return frac((q.x + q.y) * q.z);
}

float4 main(float2 uv : TEXCOORD0) : PIXEL_OUT {
    float2 cell = floor(uv * c4.xy);
    float4 at = float4(uv, 0.0, 0.0), one = float4(c3.x, 0.0, 0.0, 0.0), left = at, right = at;
    float3 luma = 0.0;                        // Y: the brightness window, the color window's cosine and sine
    float2 plain = 0.0;                       // I and Q, smoothed
    float4 inPhase = 0.0, quadrature = 0.0;   // I and Q: the brightness window's cosine and sine, the color window's at twice the carrier
// The dots a distance to the left and right share a register, or two: the cosines go with their sum, the sines with their
// difference.
#if COMPOSITE
#define SUM(k, sum, dif) luma += float3(sum.xx, dif.x) * taps[2 * k + 1].xyz; plain += sum.yz * taps[2 * k + 1].w; \
                         inPhase += float4(sum.y, dif.y, sum.y, dif.y) * taps[2 * k + 2]; \
                         quadrature += float4(sum.z, dif.z, sum.z, dif.z) * taps[2 * k + 2];
#else
#define SUM(k, sum, dif) luma.x += sum.x * taps[k + 1].x; plain += sum.yz * taps[k + 1].w;
#endif
#define BOTH(k) { left -= one; right += one; float4 l = tex2Dlod(uCells, left), r = tex2Dlod(uCells, right), sum = l + r, dif = r - l; \
                  SUM(k, sum, dif) }
    float4 middle = tex2Dlod(uCells, at);
    SUM(0, middle, middle)
#if REACH >= 1
    BOTH(1)
#endif
#if REACH >= 2
    BOTH(2)
#endif
#if REACH >= 3
    BOTH(3)
#endif
#if REACH >= 4
    BOTH(4)
#endif
#if REACH >= 5
    BOTH(5)
#endif
#if REACH >= 6
    BOTH(6)
#endif
#if REACH >= 7
    BOTH(7)
#endif
#if REACH >= 8
    BOTH(8)
#endif
#if REACH >= 9
    BOTH(9)
#endif
#if REACH >= 10
    BOTH(10)
#endif
#if REACH >= 11
    BOTH(11)
#endif
#if REACH >= 12
    BOTH(12)
#endif
    float y = luma.x;
    float2 iq = plain;
#if COMPOSITE
    // The carrier's phase at this dot, as the cosine and sine of its angle, by series from half of it (Wine's compiler has
    // neither).
    float h = 3.14159265 * (frac((cell.x + 0.5) * taps[0].z + frac(taps[0].x * (cell.y + taps[0].y)) + 0.5) - 0.5), h2 = h * h;
    float sh = h * (1.0 + h2 * (-0.166666667 + h2 * (0.00833333333 + h2 * (-0.000198412698 + h2 * 2.75573192e-6))));
    float ch = 1.0 + h2 * (-0.5 + h2 * (0.0416666667 + h2 * (-0.00138888889 + h2 * (2.48015873e-5 - h2 * 2.75573192e-7))));
    float co = 1.0 - 2.0 * sh * sh, si = 2.0 * sh * ch, co2 = co * co - si * si, si2 = 2.0 * co * si;
    float2 even = float2(inPhase.x + quadrature.y, inPhase.z + quadrature.w);
    float2 odd = float2(quadrature.x - inPhase.y, quadrature.z - inPhase.w);
    y += co * even.x + si * odd.x;
    iq += float2(2.0 * (co * luma.y - si * luma.z) + co2 * even.y + si2 * odd.y,
                 2.0 * (si * luma.y + co * luma.z) + si2 * even.y - co2 * odd.y);
#endif
#if GHOST
    y = lerp(y, tex2Dlod(uCells, at - c4.z * one).x, c4.w);
#endif
    y += c2.w * (hash(cell + float2(c3.z * 7.13, 0.0)) - 0.5);   // RF snow (c2.w is 0 otherwise)
    float3 e = float3(y + 0.956 * iq.x + 0.619 * iq.y, y - 0.272 * iq.x - 0.647 * iq.y, y - 1.106 * iq.x + 1.703 * iq.y);
    float3 light = pow(c3.w + (1.0 - c3.w) * max(e, 0.0), c0.w);   // black level, then the tube's gamma
    float3 col = float3(dot(c0.xyz, light), dot(c1.xyz, light), dot(c2.xyz, light));
    return float4(max(col, 0.0), 1.0);
}
