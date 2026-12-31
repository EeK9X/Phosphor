// Phosphor CRT pass for Direct3D 9 (pixel shader model 3.0).
//
// The same math as crt.frag, written out by hand: shader model 3.0 compilers (and Wine's) handle loops, branches and
// integers poorly (Wine's has no comparisons, step, sign or fmod either: everything below is plain float math),
// so the settings that switch parts of the pass on and off come in as #defines instead, and the app compiles one
// variant per combination it meets:
//   ENCODE, SPOT, DECIMATE_X, GLOW, BGR: 0 or 1 (SPOT 0 is the fallback without the horizontal spot: plain bilinear,
//   or nearest pixel for pixel art)
//   MASK: 0 off, 1 aperture grille, 2 slot mask, 3 shadow mask;  MASK_W: 2, 3, 4, 6 or 8 pixels per color group
//   CYL: 1 = cylindrical screen curve;  CONV: 1 = corner misconvergence;  FOCUS: 1 = corner focus (0.44);  BEZEL: 0 none, 1..4 the bezel style;
//   BEZEL_EXT: 1 = the bezel reaches the screen's edges;  BEZEL_GRAY: 1 = dark gray plastic (0.31; else black);  TATE: 1 = vertical game (positions transposed, see crt.frag)
//   DITHER: 1 = dither the encoded output (only with ENCODE; c7.w is the output step)
//   SOFT: 1 = soft stripes in highlights (0.35, only with MASK 1)
// Keep it in step with crt.frag: tests compare the two pictures.
// Registers (crt.frag's push constants, in order): c0 outRect, c1 outSize.xy srcSize.xy, c2 texSize.xy scanStrength
// beamMin, c3 beamMax maskStrength maskHighlights blur, c4 glow brightness curve convergence, c5 c6 fixed numbers
// (below), c7 bezelSize bezelReflect bezelGlow ditherStep. They must all stay in use: the compiler places its own constants right
// after the last register used (c7.w also goes into the alpha written, which saturates to 1).

// Shader model 3.0 semantics. tests/sm3check.cpp compiles this file at shader model 4.0 too, to compare it with crt.frag.
#ifndef PIXEL_POS
#define PIXEL_POS VPOS
#define PIXEL_POS_TYPE float2
#define PIXEL_OUT COLOR0
#endif

float4 c0 : register(c0);
float4 c1 : register(c1);
float4 c2 : register(c2);
float4 c3 : register(c3);
float4 c4 : register(c4);
float4 c5 : register(c5);
float4 c6 : register(c6);
float4 c7 : register(c7);
sampler2D uSignal : register(s0);

#define OUT_RECT c0
#define OUT_SIZE c1.xy
#define SRC_SIZE c1.zw
#define TEX_SIZE c2.xy
#define SCAN_STRENGTH c2.z
#define BEAM_MIN c2.w
#define BEAM_MAX c3.x
#define MASK_STRENGTH c3.y
#define MASK_HIGHLIGHTS c3.z
#define BLUR_AMOUNT c3.w
#define GLOW_AMOUNT c4.x
#define BRIGHTNESS c4.y
#define CURVE c4.z
// Two values in one, see crt.frag.
#define CORNER_FOCUS (floor(c4.w * 0.5) * 0.01)
#define CONVERGENCE (c4.w - 2.0 * floor(c4.w * 0.5))
#define BEZEL_SIZE c7.x
#define BEZEL_REFLECT c7.y
#define BEZEL_GLOW c7.z
#ifndef CYL
#define CYL 0
#endif
#ifndef CONV
#define CONV 0
#endif
#ifndef FOCUS
#define FOCUS 0
#endif
#ifndef BEZEL
#define BEZEL 0
#endif
#ifndef BEZEL_GRAY
#define BEZEL_GRAY 0
#endif
#ifndef BEZEL_EXT
#define BEZEL_EXT 0
#endif
#ifndef TATE
#define TATE 0
#endif
#ifndef DITHER
#define DITHER 0
#endif
// Fixed numbers sent as constants (Wine's compiler gives every literal a register of its own, and there are only 224):
// c5 = erf coefficients 0.3275911, 1.061405429, -1.453152027, 1.421413741; c6 = -0.284496736, 0.254829592, 480i's line shift (rt::FieldShift), 5040.
#define ERF_A c5
#define ERF_B c6
#define FIELD_SHIFT c6.z

float3 toEncoded(float3 c) {
#if ENCODE
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
    return lerp(lo, hi, saturate((c - 0.0031308) * 1e6));
#else
    return c;
#endif
}

float3 fetch(float x, float row) {
    float2 t = float2(clamp(x, 0.5, SRC_SIZE.x - 0.5), row + 0.5);
    return tex2Dlod(uSignal, float4(t / TEX_SIZE, 0.0, 0.0)).rgb;
}

// erf, Abramowitz & Stegun 7.1.26 (max error 1.5e-7), per channel.
float3 erf3(float3 x) {
    float3 s = saturate(x * 1e8) * 2.0 - 1.0;   // sign; erf(0) is 0 either way
    float3 a = abs(x);
    float3 t = 1.0 / (1.0 + ERF_A.x * a);
    float3 y = 1.0 - (((((ERF_A.y * t + ERF_A.z) * t) + ERF_A.w) * t + ERF_B.x) * t + ERF_B.y) * t *
                         exp(-a * a);
    return s * y;
}

// smoothstep(-1, 1, t) per component: the share of a spot left of t (see crt.frag).
float4 spotCdf(float4 t) {
    float4 u = saturate(t * 0.5 + 0.5);
    return u * u * (3.0 - 2.0 * u);
}

// The beam's sigma, wider toward the corners with FOCUS (crt.frag's beamSigma).
#if FOCUS
static float gSpread;
float4 beamSigma(float4 c) {
    float4 s = lerp(BEAM_MIN, BEAM_MAX, saturate(c));
    return min(s * gSpread, max(s, 0.6));
}
#else
float4 beamSigma(float4 c) { return lerp(BEAM_MIN, BEAM_MAX, saturate(c)); }
#endif

// What the four taps of the horizontal spot share on all three lines (worked out once per pixel in main). Kept
// small: shader model 3.0 has 32 temporary registers and Wine's compiler reuses few of them.
struct Taps {
    float4 left;    // j - x for each of the four source pixels j (their right edges are one further)
    float2 xs;      // x: the position in source pixels; y: the spot's line-height-to-source-pixel scale
};

Taps spotTaps(float u) {
    Taps t;
    float x = u * SRC_SIZE.x;
    t.left = floor(x - 0.5) - x + float4(-1.0, 0.0, 1.0, 2.0);
    t.xs = float2(x, (OUT_RECT.w / SRC_SIZE.y) / (OUT_RECT.z / SRC_SIZE.x));
#if DECIMATE_X
    t.xs.y *= 0.6;
#endif
    return t;
}

float3 lineColor(float row, float u, Taps t) {
#if SPOT
    // The four nearest source pixels, each a spot integrated over its own width (see crt.frag).
    float v = (row + 0.5) / TEX_SIZE.y;
    float4 tu = clamp(t.left + t.xs.x + 0.5, 0.5, SRC_SIZE.x - 0.5) / TEX_SIZE.x;
    float3 a0 = tex2Dlod(uSignal, float4(tu.x, v, 0.0, 0.0)).rgb;
    float3 a1 = tex2Dlod(uSignal, float4(tu.y, v, 0.0, 0.0)).rgb;
    float3 a2 = tex2Dlod(uSignal, float4(tu.z, v, 0.0, 0.0)).rgb;
    float3 a3 = tex2Dlod(uSignal, float4(tu.w, v, 0.0, 0.0)).rgb;
    float4 pk = float4(max(max(a0.r, a0.g), a0.b), max(max(a1.r, a1.g), a1.b), max(max(a2.r, a2.g), a2.b),
                       max(max(a3.r, a3.g), a3.b));
    float4 sg = beamSigma(pk) * t.xs.y;
    sg = clamp(sqrt(sg * sg + 0.5 * BLUR_AMOUNT), 0.04, 0.6);
    float4 kk = 0.4472136 / sg;
    float4 w = spotCdf((t.left + 1.0) * kk) - spotCdf(t.left * kk);
    return a0 * w.x + a1 * w.y + a2 * w.z + a3 * w.w;
#else
    float x = u * SRC_SIZE.x;
#if DECIMATE_X
    x = floor(x) + 0.5;
#endif
    return fetch(x, row);
#endif
}

float3 beam(float3 c, float d, float h) {
    float3 k = 1.0 / (beamSigma(c.rgbb).rgb * 1.41421356);
    return c * (erf3((d + h) * k) - erf3((d - h) * k)) / (4.0 * h);
}

// a mod b for whole numbers a >= 0, b > 0.
float wrap(float a, float b) { return a - b * floor((a + 0.5) / b); }

#if MASK
// The color group at index i (0 .. MASK_W - 1).
float3 stripes(float i) {
#if MASK_W == 2
    return lerp(float3(1.0, 0.0, 1.0), float3(0.0, 1.0, 0.0), i);
#elif MASK_W == 3
    return saturate(1.0 - abs(i - float3(0.0, 1.0, 2.0)));
#elif MASK_W == 4
    return saturate(2.0 - 2.0 * abs(i - float3(0.5, 1.5, 2.5)));   // red, yellow, cyan, blue
#elif MASK_W == 8
    return saturate(2.0 - 2.0 * abs(floor(i * 0.5 + 0.25) - float3(0.5, 1.5, 2.5)));   // the same, each stripe twice as wide
#else
    return saturate(1.0 - abs(floor(i * 0.5 + 0.25) - float3(0.0, 1.0, 2.0)));   // RRGGBB
#endif
}
#endif

// smoothstep, written out (see the note at the top).
float sstep(float a, float b, float x) {
    float t = saturate((x - a) / (b - a));
    return t * t * (3.0 - 2.0 * t);
}

// Curved glass (see crt.frag's warp).
float2 warp(float2 p) {
    float2 cc = p * 2.0 - 1.0;
#if CYL
    cc *= float2(1.0 + cc.x * cc.x * CURVE / 24.0, 1.0 + cc.x * cc.x * CURVE / 12.0);
#else
    cc *= float2(1.0 + cc.y * cc.y * CURVE / 16.0, 1.0 + cc.x * cc.x * CURVE / 12.0);
#endif
    return cc * 0.5 + 0.5;
}

float roundRect(float2 q, float2 b, float r) {
    float2 d = abs(q) - (b - r);
    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - r;
}

// The beam picture before the mask at picture position p (see crt.frag's scanAt).
float3 scanAt(float2 p, float h) {
    p = saturate(p);
    float u = p.x;
    float ys = min(max(p.y * SRC_SIZE.y - FIELD_SHIFT, 0.0), SRC_SIZE.y - 0.001);
    float li = floor(ys);
    float f = ys - li - 0.5;
    Taps taps = spotTaps(u);
    float3 base = lineColor(li, u, taps);
    float above = saturate(li);
    float below = saturate(SRC_SIZE.y - 1.0 - li);
    float3 scan = beam(base, f, h);
    scan += above * beam(lineColor(li - 1.0, u, taps), f + 1.0, h);
    scan += below * beam(lineColor(li + 1.0, u, taps), f - 1.0, h);
    return lerp(base, scan, SCAN_STRENGTH);
}

#if DITHER || BEZEL
// Fixed per-pixel noise 0..1 (see crt.frag's pixelHash): the dither, and the turn of the bezel reflection's taps.
float pixelHash(float2 p) {
    float3 q = frac(p.xyx * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return frac((q.x + q.y) * q.z);
}
#endif

#if GLOW || BEZEL
// A wide soft blur of the picture: 4 x 4 taps, written out (see crt.frag's blurAt).
float3 blurAt(float2 cp, float scale) {
    float3 g = 0.0;
    float gw = 0.0;
#define GTAP(dx, dy, w) { float2 t = clamp(cp + float2(dx, dy) * scale, 0.5, SRC_SIZE - 0.5); \
                          g += w * tex2Dlod(uSignal, float4(t / TEX_SIZE, 0.0, 0.0)).rgb; gw += w; }
#define GROW(dy, wn, wf) GTAP(-3.0, dy, wf) GTAP(-1.0, dy, wn) GTAP(1.0, dy, wn) GTAP(3.0, dy, wf)
    GROW(-3.0, 0.4345982, 0.2231302) GROW(-1.0, 0.8464817, 0.4345982)
    GROW(1.0, 0.8464817, 0.4345982) GROW(3.0, 0.4345982, 0.2231302)
#undef GROW
#undef GTAP
    return g / gw;
}
#endif

#if BEZEL
// The bezel's reflection (crt.frag's reflBlurAt): 32 taps on a spiral disk turned a different way at every screen
// pixel, so bright details blur smoothly instead of showing as blocky copies.
float3 reflBlurAt(float2 cp, float scale, float2 px) {
    float sigma = 2.45 * scale;
    float R = 2.0 * sigma;
    float a0 = 6.2831853 * pixelHash(px);
    float3 g = 0.0;
    float gw = 0.0;
    [loop] for (int i = 0; i < 32; ++i) {
        float r = R * sqrt((float(i) + 0.5) / 32.0);
        float a = a0 + float(i) * 2.3999632;
        float2 off = r * float2(cos(a), sin(a));
        float w = exp(-0.5 * dot(off, off) / (sigma * sigma));
        float2 t = clamp(cp + off, 0.5, SRC_SIZE - 0.5);
        g += w * tex2Dlod(uSignal, float4(t / TEX_SIZE, 0.0, 0.0)).rgb;
        gw += w;
    }
    return g / gw;
}
#endif

#if BEZEL
// Bezel styles (crt.frag's bezelShape): tube corner radius, bevel, plastic light, outer corner radius.
#if BEZEL == 2
#define BZ float4(0.012, 0.18, 0.0016, 0.15)
#elif BEZEL == 3
#define BZ float4(0.020, 0.40, 0.0020, 0.30)
#elif BEZEL == 4
#define BZ float4(0.070, 0.45, 0.0030, 0.60)
#else
#define BZ float4(0.035, 0.35, 0.0025, 0.25)
#endif

// Light of the bezel (crt.frag's bezelAt); cover: how much of the pixel the frame covers.
float3 bezelAt(float2 rel, float dOpen, float dPic, float2 px, out float cover) {
    float2 hf = 0.5 * OUT_RECT.zw;
    float T = BEZEL_SIZE;
    float tubeR = max(BZ.x * OUT_RECT.w, 0.06 * CURVE * OUT_RECT.w);
    float dOuter = roundRect(rel, hf + T, tubeR + BZ.w * T);
#if BEZEL_EXT
    cover = 1.0;
#else
    cover = saturate(0.5 - dOuter);
#endif
    float2 toCell = SRC_SIZE / OUT_RECT.zw;
    float2 shift = float2(0.0, FIELD_SHIFT);
    float3 edgeLight = blurAt((clamp(rel, -hf, hf) + hf) * toCell - shift, 2.0) * BRIGHTNESS;
    float3 col = BEZEL_GLOW * 0.25 * edgeLight * exp(-max(dPic, 0.0) / (0.012 * OUT_RECT.w));
    float onBezel = saturate(dOpen + 0.5);
    float t = saturate(dOpen / T);
    float2 o = max(abs(rel) - hf, 0.0);
    float2 sg = saturate(rel * 1e8) * 2.0 - 1.0;
    float2 out_ = saturate(o * 1e8);
    float2 m = lerp(rel, sg * max(hf - 1.6 * o, -hf), out_);
    float spreadCells = 1.5 + 0.8 * length(o) * toCell.y;
    float3 refl = reflBlurAt((m + hf) * toCell - shift, clamp(spreadCells, 2.0, 3.0), px) * BRIGHTNESS;
    float bevel = 1.0 - sstep(BZ.y * 0.6, BZ.y, t);
    float k = BEZEL_REFLECT * lerp(0.010, 0.06, bevel) * exp(-max(0.0, dOpen - BZ.y * T) / (0.3 * T));
    float corner = sstep(0.0, 0.35 * T, min(o.x, o.y));
    k *= 1.0 - 0.55 * corner;
#if BEZEL_GRAY
    float lit = 1.0;
#else
    // black plastic: only a thin band at the bevel's inner edge reflects; the rest is pure black (crt.frag)
    float lit = (1.0 - sstep(0.2, 0.45, t)) * (1.0 - sstep(0.004, 0.010, dOpen / OUT_RECT.w));
#endif
    float3 b = BZ.z * BEZEL_GRAY + (0.012 * BEZEL_GRAY * edgeLight * exp(-dOpen / (0.4 * T)) + k * refl) * lit;
    float seam = (1.0 - sstep(0.0, 1.5, abs(o.x - o.y))) * sstep(0.5, 1.5, min(o.x, o.y)) * bevel;
    b += seam * 0.06 * BEZEL_REFLECT * refl * lit;
#if BEZEL == 2
    b += (1.0 - out_.x) * (sstep(0.5, 1.5, o.y) - sstep(2.0, 3.5, o.y)) * 0.08 * edgeLight;
#endif
#if !BEZEL_EXT
    b += (sstep(-3.0, -1.0, dOuter) - sstep(-1.0, 0.0, dOuter)) * BEZEL_GRAY * (BZ.z + 0.006 * edgeLight);
#endif
    return lerp(col, b, onBezel);
}
#endif


float4 main(float2 uvIn : TEXCOORD0, PIXEL_POS_TYPE vposIn : PIXEL_POS) : PIXEL_OUT {
#if TATE
    float2 uv = uvIn.yx;
    float2 vpos = vposIn.yx;
#else
    float2 uv = uvIn;
    float2 vpos = vposIn;
#endif
    float2 spos = uv * OUT_SIZE;
    float2 p = warp((spos - OUT_RECT.xy) / OUT_RECT.zw);
    // Half a screen pixel in line heights, from how fast the line position changes here (see crt.frag).
    float ys0 = p.y * SRC_SIZE.y;
    float h = 0.5 * max(SRC_SIZE.y / OUT_RECT.w, length(float2(ddx(ys0), ddy(ys0))));
#if CYL
    float radius = 0.03 * CURVE * OUT_RECT.w;
#else
    float radius = 0.06 * CURVE * OUT_RECT.w;
#endif
    float2 q = abs(p - 0.5) * OUT_RECT.zw - (0.5 * OUT_RECT.zw - radius);
    float edgeDist = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
    // How much of this pixel the picture covers: a soft one-pixel edge all round (see crt.frag).
    float inside = saturate(0.5 - edgeDist);
#if BEZEL
    float2 rel = spos - OUT_RECT.xy - 0.5 * OUT_RECT.zw;
    float dOpen = roundRect(rel, 0.5 * OUT_RECT.zw, max(BZ.x * OUT_RECT.w, radius));
    inside = min(inside, saturate(0.5 - dOpen));
#endif
#if CONV || FOCUS
    float2 ccv = p * 2.0 - 1.0;
#endif
#if FOCUS
    gSpread = 1.0 + 0.25 * CORNER_FOCUS * dot(ccv, ccv);
#endif
    float3 col = scanAt(p, h);
#if CONV
    // Corner misconvergence (see crt.frag).
    float2 cvOff = CONVERGENCE * 0.375 * ccv * dot(ccv, ccv) / SRC_SIZE;
    col.r = scanAt(p + cvOff, h).r;
    col.b = scanAt(p - cvOff, h).b;
#endif
    p = saturate(p);
    float top = BRIGHTNESS;
#if MASK
    // From the picture's top-left pixel; + 5040 (a multiple of every mask period) keeps it positive.
    float x = floor(vpos.x) - floor(OUT_RECT.x) + ERF_B.w;
    float y = floor(vpos.y) - floor(OUT_RECT.y) + ERF_B.w;
#if MASK_W == 2 || MASK_W == 4 || MASK_W == 8
    float avg = 0.5;
#else
    float avg = 1.0 / 3.0;
#endif
#if MASK == 3 && MASK_W <= 3
    x += wrap(y, 2.0) * floor(MASK_W / 2.0);
#elif MASK == 3 && MASK_W == 8
    x += wrap(floor((y + 0.5) / 3.0), 2.0) * 4.0;
#elif MASK == 3
    x += wrap(floor(y / 2.0), 2.0) * floor(MASK_W / 2.0);
#endif
    float i = wrap(x, MASK_W);
#if BGR
    i = MASK_W - 1.0 - i;
#endif
    float3 m = stripes(i);
#if SOFT
#if MASK_W == 8
    const float stripe = 2.0;
#else
    const float stripe = 1.0;
#endif
    float3 mSoft = 0.5 * m + 0.25 * (stripes(wrap(i + MASK_W - stripe, MASK_W)) + stripes(wrap(i + stripe, MASK_W)));
#endif
#if MASK == 2
    float hh = max(4.0, MASK_W + 1.0);
    float off = wrap(floor(x / MASK_W), 2.0) * floor(hh / 2.0);
    m *= 1.0 - saturate(wrap(y + off, hh) - (hh - 2.0));
    avg *= (hh - 1.0) / hh;
#endif
    // Per color (spatial redistribution, see crt.frag).
#if SOFT
    // Soft stripes (see crt.frag): swap the hard stripe for the soft one just enough to keep the lit stripe under white.
#if MASK_W >= 4
    const float pb = 0.75;
#else
    const float pb = 0.5;
#endif
    float ms = max(MASK_STRENGTH, 1e-4);
    float3 pNeed = ((1.0 - ms + ms * avg) / max(col, 1e-4) - (1.0 - ms)) / ms;
    float3 k = saturate((1.0 - pNeed) / (1.0 - pb)) * (1.0 - MASK_HIGHLIGHTS);
    m = lerp(m, mSoft, k);
    float3 mPeak = lerp(1.0, pb, k);
    float3 sFit = min(MASK_STRENGTH, max(0.0, (1.0 - col) / max(1e-4, 1.0 - avg - col * (1.0 - mPeak))));
#else
    float3 sFit = min(MASK_STRENGTH, max(0.0, (1.0 - col) / max(1e-4, 1.0 - avg)));
#endif
    float3 s = lerp(sFit, MASK_STRENGTH, MASK_HIGHLIGHTS);
    col *= lerp(1.0, m, s) / (1.0 - s + s * avg);
    float sHigh = MASK_STRENGTH * MASK_HIGHLIGHTS;
    top *= 1.0 / (1.0 - sHigh + sHigh * avg);
#endif

#if GLOW
    col = lerp(col, blurAt(p * SRC_SIZE - float2(0.0, FIELD_SHIFT), 1.0), GLOW_AMOUNT);
#endif

    col *= BRIGHTNESS;
    // Soft roll-off (see crt.frag); the identity when nothing can pass white.
    top = max(top, 1.0);
    float pk = max(max(col.r, col.g), col.b);
    float n = (top - 0.7) / 0.3;
    float t2 = saturate((pk - 0.7) / (top - 0.7 + 1e-6));
    float rolled = (0.7 + 0.3 * (1.0 - pow(1.0 - t2, n))) / max(pk, 1e-4);
    col *= lerp(1.0, rolled, saturate((pk - 0.7) * 1e5) * saturate((top - 1.0001) * 1e5));
    float3 enc = toEncoded(saturate(col)) * inside;
#if BEZEL
    float cover;
    float3 bz = bezelAt(rel, dOpen, edgeDist, vpos, cover);
    enc += toEncoded(saturate(bz)) * (1.0 - inside) * cover;
#endif
#if DITHER && ENCODE
    float3 room = saturate(min(enc, 1.0 - enc) / c7.w);
    enc += (pixelHash(vpos) + pixelHash(vpos + float2(57.0, 113.0)) - 1.0) * c7.w * room;
#endif
    return float4(enc, 1.0 + c7.w);
}
