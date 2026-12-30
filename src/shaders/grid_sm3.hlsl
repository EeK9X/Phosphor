// Phosphor's first passes for Direct3D 9 (pixel shader model 3.0), one texel per dot of the original grid.
//
// signal.frag does all of this and the cable in one shader. Shader model 3.0 is too small for that, so here it is in
// steps, each in plain float math with everything written out: Wine's compiler has no loops, and neither compiler has bits.
//   PASS 0  dots: the middle of each cell, as signal.frag's dotAt
//   PASS 1  squares: the complete 2 x 2 squares of a checkerboard joined to the dot, on the rows above or below
//   PASS 2  columns: how many rows above or below go on like the dot's own, and how far it alternates to the left or right
//   PASS 3  cells: the average light of each cell, blended where the squares or columns say so, as Y, I and Q
// Passes 0 to 2 run for dither blending only. 1 and 2 run once for each neighbor (left, right) and direction (up, down), into
// one color channel each: left/up, left/down, right/up, right/down. signal_sm3.hlsl then reads the cells.
// #defines: DECODE 0/1 (decode sRGB on read), TATE 0/1 (vertical game), NX, NY 1..4 (bilinear taps per cell),
// LIMITED 0/1 (limited-range video), BLEND 0/1 (pass 3: dither blending).
// Registers, passes 0 and 3: c0 inRect, c1 srcSize.xy and 480i's part of a cell (where this field's line starts, its height: 0
// and 1 without 480i), c2 one dot in the grid's uv (xy) and a large number. Passes 1 and 2: c0 as c2 above, c1 the step to the
// neighbor, c2 the step up or down, c3 the step left or right for the width. The steps are registers, not numbers in the
// code, because Wine's compiler gives each of those a register of its own and runs out. Each pass uses its registers without a
// gap from c0, because Wine's compiler counts them to find room for its own. Keep in step with signal.frag.

#ifndef PIXEL_OUT
#define PIXEL_OUT COLOR0
#endif

float4 c0 : register(c0);
float4 c1 : register(c1);
float4 c2 : register(c2);
float4 c3 : register(c3);
sampler2D uImage : register(s0);     // the frame (0, 3) or the dots (1, 2)
sampler2D uDots : register(s1);
sampler2D uSquares : register(s2);
sampler2D uColumns : register(s3);

#if PASS == 1 || PASS == 2
#define ONE_DOT c0
#define NEIGHBOR c1
#define ROW_STEP c2
#define ALONG_STEP c3
#else
#define SRC_SIZE c1.xy
#define ONE_DOT c2
#endif

#if PASS == 0 || PASS == 3
float3 frameLight(float2 uv) {
#if TATE
    float3 c = tex2Dlod(uImage, float4(uv.yx, 0.0, 0.0)).rgb;
#else
    float3 c = tex2Dlod(uImage, float4(uv, 0.0, 0.0)).rgb;
#endif
#if DECODE
    float3 lo = c / 12.92;
    float3 hi = pow((c + 0.055) / 1.055, 2.4);
    return lerp(lo, hi, saturate((c - 0.04045) * 1e5));
#else
    return c;
#endif
}
#endif

// 1 where a is above b, else 0 (Wine's compiler has no step for shader model 3.0).
float above(float a, float b) { return saturate((a - b) * ONE_DOT.z); }

// 1 where the two are alike: less than half as far apart as the two colors of the pattern.
float alike(float3 a, float3 b, float limit) {
    float3 d = a - b;
    return above(limit, dot(d, d));
}

#if PASS == 1 || PASS == 2
float3 dotAt(float4 at) { return tex2Dlod(uImage, at).rgb; }
#endif

#if PASS == 0

float4 main(float2 uv : TEXCOORD0) : PIXEL_OUT {
    float2 d = c0.zw / SRC_SIZE;
    float2 corner = c0.xy + (floor(uv * SRC_SIZE) + float2(0.0, c1.z)) * d;
    return float4(sqrt(max(frameLight(corner + 0.5 * d * float2(1.0, c1.w)), 0.0)), 1.0);
}

#elif PASS == 1

// Seven dots of a row, three on each side: 1 where the odd ones look like `odd` and the even ones like `even`.
float4 rowLeft(float4 at, float4 one, float3 odd, float3 even, float limit) {
    float4 a = at - one, b = a - one;
    return float4(alike(dotAt(b - one), odd, limit), alike(dotAt(b), even, limit), alike(dotAt(a), odd, limit),
                  alike(dotAt(at), even, limit));
}
float3 rowRight(float4 at, float4 one, float3 odd, float3 even, float limit) {
    float4 a = at + one, b = a + one;
    return float3(alike(dotAt(a), odd, limit), alike(dotAt(b), even, limit), alike(dotAt(b + one), odd, limit));
}

float4 main(float2 uv : TEXCOORD0) : PIXEL_OUT {
    float4 at = float4(uv, 0.0, 0.0), one = float4(ONE_DOT.x, 0.0, 0.0, 0.0);
    float3 own = dotAt(at), other = dotAt(at + NEIGHBOR), diff = own - other;
    float limit = 0.25 * dot(diff, diff);
    float4 left = rowLeft(at, one, other, own, limit);
    float3 right = rowRight(at, one, other, own, limit);
    // Three dots in a row with this one.
    float three = max(left.z * right.x, max(right.x * right.y, left.y * left.z)) * above(limit, 1e-4);
    // The six squares between this row and the next; the seed is the two that hold this dot.
    float3 seedL = float3(0.0, 0.0, 1.0), seedR = float3(1.0, 0.0, 0.0);
    float squares = 0.0;
    // Only squares joined to those of the row before count: along the row to the right, then to the left.
#define ROW(odd, even) { at += ROW_STEP; \
        float4 l = rowLeft(at, one, odd, even, limit); float3 r = rowRight(at, one, odd, even, limit); \
        float4 bl = l * left; float3 br = r * right; \
        float3 sl = bl.xyz * bl.yzw, sr = float3(bl.w, br.xy) * br.xyz; \
        float3 a = sl * seedL, b = sr * seedR; \
        a.y = max(a.y, sl.y * a.x); a.z = max(a.z, sl.z * a.y); \
        b.x = max(b.x, sr.x * a.z); b.y = max(b.y, sr.y * b.x); b.z = max(b.z, sr.z * b.y); \
        b.y = max(b.y, sr.y * b.z); b.x = max(b.x, sr.x * b.y); \
        a.z = max(a.z, sl.z * b.x); a.y = max(a.y, sl.y * a.z); a.x = max(a.x, sl.x * a.y); \
        squares += dot(a, 1.0) + dot(b, 1.0); seedL = a; seedR = b; left = l; right = r; }
    ROW(own, other)
    ROW(other, own)
    ROW(own, other)
    ROW(other, own)
#undef ROW
    return squares * three;
}

#elif PASS == 2

float4 main(float2 uv : TEXCOORD0) : PIXEL_OUT {
    float4 at = float4(uv, 0.0, 0.0), one = float4(ONE_DOT.x, 0.0, 0.0, 0.0);
    float3 own = dotAt(at), other = dotAt(at + NEIGHBOR), diff = own - other;
    float limit = 0.25 * dot(diff, diff);
    float l1 = alike(dotAt(at - one), other, limit), l2 = alike(dotAt(at - one - one), own, limit);
    float r1 = alike(dotAt(at + one), other, limit), r2 = alike(dotAt(at + one + one), own, limit);
    // The three dots to follow: this one in the middle, else at the left, else at the right.
    float middle = l1 * r1, first = r1 * r2, last = l2 * l1;
    float shift = (1.0 - middle) * (first - (1.0 - first) * last);
    float three = max(middle, max(first, last)) * above(limit, 1e-4);
    float3 center = lerp(own, other, abs(shift)), side = lerp(other, own, abs(shift));
    float4 p = at + shift * one;
    float go = 1.0, tall = 0.0, wide = 0.0;
#define ROW p += ROW_STEP; go *= alike(dotAt(p - one), side, limit) * alike(dotAt(p), center, limit) * alike(dotAt(p + one), side, limit); tall += go;
    ROW ROW ROW ROW ROW ROW ROW ROW ROW ROW ROW ROW
#undef ROW
    p = at;
    go = 1.0;
#define ALONG(color) p += ALONG_STEP; go *= alike(dotAt(p), color, limit); wide += go;
    ALONG(other) ALONG(own) ALONG(other) ALONG(own) ALONG(other)
#undef ALONG
    return (tall + 16.0 * wide) * three;
}

#else

float3 cellLight(float2 cell) {
    float2 d = c0.zw / SRC_SIZE;
    float2 corner = c0.xy + (cell + float2(0.0, c1.z)) * d;
    d.y *= c1.w;
#define TAP(i, j) frameLight(corner + d * float2((i + 0.5) / NX, (j + 0.5) / NY))
#if NX == 1
#define TAPS(j) TAP(0.0, j)
#elif NX == 2
#define TAPS(j) (TAP(0.0, j) + TAP(1.0, j))
#elif NX == 3
#define TAPS(j) (TAP(0.0, j) + TAP(1.0, j) + TAP(2.0, j))
#else
#define TAPS(j) (TAP(0.0, j) + TAP(1.0, j) + TAP(2.0, j) + TAP(3.0, j))
#endif
    float3 sum = TAPS(0.0);
#if NY >= 2
    sum += TAPS(1.0);
#endif
#if NY >= 3
    sum += TAPS(2.0);
#endif
#if NY >= 4
    sum += TAPS(3.0);
#endif
    return sum / (NX * NY);
}

#if BLEND
float3 blend(float2 uv, float3 light) {
#define DOT(x, y) tex2Dlod(uDots, float4(uv + float2(x, y) * ONE_DOT.xy, 0.0, 0.0)).rgb
    float4 s = tex2Dlod(uSquares, float4(uv, 0.0, 0.0));
    float4 c = tex2Dlod(uColumns, float4(uv, 0.0, 0.0));
    float4 w = floor(c / 16.0 + 0.01);
    c -= 16.0 * w;
    // x: with the left neighbor's color, y: with the right one's.
    float2 squares = s.xz + s.yw, tall = 1.0 + c.xz + c.yw, wide = 1.0 + w.xz + w.yw;
    // Counts are whole numbers: checkers have more than 4 squares, columns at least 6 dots across.
    float2 checker = saturate(squares - 4.0);
    float2 sure = lerp(smoothstep(8.0, 16.0, tall) * saturate(wide - 5.0), smoothstep(4.0, 9.0, squares), checker);
    float useRight = above(sure.y, sure.x);
    float best = max(sure.x, sure.y), both = lerp(checker.x, checker.y, useRight);
    float3 own = DOT(0.0, 0.0), left = DOT(-1.0, 0.0), right = DOT(1.0, 0.0), up = DOT(0.0, -1.0), down = DOT(0.0, 1.0);
    float3 other = lerp(left, right, useRight), diff = own - other;
    float limit = 0.25 * dot(diff, diff);
    float4 use = float4(alike(left, other, limit), alike(right, other, limit), both * alike(up, other, limit),
                        both * alike(down, other, limit));
    float3 sum = left * left * use.x + right * right * use.y + up * up * use.z + down * down * use.w;
    return lerp(light, 0.5 * (own * own + sum / max(dot(use, 1.0), 1.0)), best);
}
#endif

float4 main(float2 uv : TEXCOORD0) : PIXEL_OUT {
    float2 cell = floor(uv * SRC_SIZE);
    float3 light = cellLight(cell);
#if BLEND
    light = blend(uv, light);
#endif
    float3 e = pow(max(light, 0.0), 1.0 / 2.2);
#if LIMITED
    e = saturate((e - 16.0 / 255.0) * (255.0 / 219.0));
#endif
    return float4(dot(e, float3(0.299, 0.587, 0.114)), dot(e, float3(0.5959, -0.2746, -0.3213)),
                  dot(e, float3(0.2115, -0.5227, 0.3112)), 1.0);
}

#endif
