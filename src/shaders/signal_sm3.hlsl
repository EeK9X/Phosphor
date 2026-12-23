// Phosphor signal pass for Direct3D 9 (pixel shader model 3.0).
//
// The same math as signal.frag, written out by hand for the same reasons as crt_sm3.hlsl (plain float math, no
// loops, no comparisons). What varies comes in as #defines, one variant per combination:
//   DECODE 0/1         decode sRGB on read (formats the hardware can't decode)
//   NX, NY 1..2        bilinear taps per cell across and down (2 x 2 covers up to 4 x 4 frame pixels)
//   RADIUS 0..6        cells on each side the cable filter reads (as signal.frag)
//   RING, GHOST 0/1
//   LIMITED 0/1        limited-range video (16..235) stretched to full range
//   TATE 0/1           vertical game: the grid is the frame's transpose
// Registers: c0..c2 color matrix rows (w: tube gamma, ringing, noise), c3 inRect, c4 inSize.xy srcSize.xy,
// c5 cable (luma sigma, chroma sigma, ghost offset, ghost strength), c6.x frame, c6.y black level, c6.zw 480i: where this
// field's line starts in its cell and how much of the cell it is (0 and 1 without 480i). All of c0..c6 stay in use: the
// compiler places its own constants right after the last register used. Keep in step with signal.frag.

#ifndef LIMITED
#define LIMITED 0
#endif
#ifndef TATE
#define TATE 0
#endif
#ifndef PIXEL_OUT
#define PIXEL_OUT COLOR0
#endif

float4 c0 : register(c0);
float4 c1 : register(c1);
float4 c2 : register(c2);
float4 c3 : register(c3);
float4 c4 : register(c4);
float4 c5 : register(c5);
float4 c6 : register(c6);
sampler2D uImage : register(s0);

#define IN_RECT c3
#define IN_SIZE c4.xy
#define SRC_SIZE c4.zw

float3 toLinear(float3 c) {
#if DECODE
    float3 lo = c / 12.92;
    float3 hi = pow((c + 0.055) / 1.055, 2.4);
    return lerp(lo, hi, saturate((c - 0.04045) * 1e5));
#else
    return c;
#endif
}

float3 cellLight(float cx, float cy) {
    float2 d = IN_RECT.zw / SRC_SIZE;
    float2 corner = IN_RECT.xy + float2(cx, cy + c6.z) * d;
    d.y *= c6.w;
    // Taps written out: Wine's compiler has no loops.
#if TATE
#define TAP_AT(i, j) toLinear(tex2Dlod(uImage, float4((corner + d * float2((i + 0.5) / NX, (j + 0.5) / NY)).yx, 0.0, 0.0)).rgb)
#else
#define TAP_AT(i, j) toLinear(tex2Dlod(uImage, float4(corner + d * float2((i + 0.5) / NX, (j + 0.5) / NY), 0.0, 0.0)).rgb)
#endif
    float3 sum = TAP_AT(0.0, 0.0);
#if NX == 2
    sum += TAP_AT(1.0, 0.0);
#endif
#if NY == 2
    sum += TAP_AT(0.0, 1.0);
#if NX == 2
    sum += TAP_AT(1.0, 1.0);
#endif
#endif
#undef TAP_AT
    return sum / (NX * NY);
}

float3 signalYiq(float cx, float cy) {
    float3 e = pow(max(cellLight(clamp(cx, 0.0, SRC_SIZE.x - 1.0), cy), 0.0), 1.0 / 2.2);
#if LIMITED
    e = saturate((e - 16.0 / 255.0) * (255.0 / 219.0));
#endif
    return float3(dot(e, float3(0.299, 0.587, 0.114)), dot(e, float3(0.5959, -0.2746, -0.3213)),
                  dot(e, float3(0.2115, -0.5227, 0.3112)));
}

// Gaussian weight; a sigma of (near) zero leaves only the center.
float weight(float k, float sigma) {
    float s = max(sigma, 0.01);
    return exp(-k * k / (2.0 * s * s));
}

float hash(float2 p) {
    float3 q = frac(p.xyx * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return frac((q.x + q.y) * q.z);
}

float4 main(float2 uv : TEXCOORD0) : PIXEL_OUT {
    float2 cell = floor(uv * SRC_SIZE);
    float sy = c5.x, sc = c5.y;
    float ring = c1.w;
    float sr = max(1.0, sy * 1.5);
    float ySum = 0.0, yW = 0.0, rSum = 0.0, rW = 0.0, cW = 0.0;
    float2 cSum = 0.0;
    // The taps written out (Wine's compiler has no loops): TAP(k) adds the cell k pixels away.
#define TAP(k) { float3 s = signalYiq(cell.x + (k), cell.y); float wy = weight(k, sy); float wc = weight(k, sc); \
                 float wr = weight(k, sr); ySum += s.x * wy; yW += wy; cSum += s.yz * wc; cW += wc; rSum += s.x * wr; rW += wr; }
    TAP(0.0)
#if RADIUS >= 1
    TAP(-1.0) TAP(1.0)
#endif
#if RADIUS >= 2
    TAP(-2.0) TAP(2.0)
#endif
#if RADIUS >= 3
    TAP(-3.0) TAP(3.0)
#endif
#if RADIUS >= 4
    TAP(-4.0) TAP(4.0)
#endif
#if RADIUS >= 5
    TAP(-5.0) TAP(5.0)
#endif
#if RADIUS >= 6
    TAP(-6.0) TAP(6.0)
#endif
#undef TAP
    float y = ySum / yW;
    float2 iq = cSum / cW;
#if RING
    y += ring * (y - rSum / rW);
#endif
#if GHOST
    y = lerp(y, signalYiq(cell.x - c5.z, cell.y).x, c5.w);
#endif
    y += c2.w * (hash(cell + float2(c6.x * 7.13, 0.0)) - 0.5);   // RF snow (c2.w is 0 otherwise; keeps c6 in use)
    float3 e = float3(y + 0.956 * iq.x + 0.619 * iq.y, y - 0.272 * iq.x - 0.647 * iq.y, y - 1.106 * iq.x + 1.703 * iq.y);
    float3 light = pow(c6.y + (1.0 - c6.y) * max(e, 0.0), c0.w);   // black level, then the tube's gamma
    float3 col = float3(dot(c0.xyz, light), dot(c1.xyz, light), dot(c2.xyz, light));
    return float4(max(col, 0.0), 1.0);
}
