#version 450
#extension GL_GOOGLE_include_directive : require
#include "digits.h"
// Phosphor CRT pass (pass 2 of 2, SDR), drawn at the screen's resolution from the signal texture (signal.frag).
//
// 1. Beam: every line is drawn as a beam whose width follows its own brightness, per color channel. The beam
//    profile is normalized and integrated over each screen pixel, so a flat field keeps its brightness:
//    dark lines become thin with deep gaps, bright lines widen until they merge.
//    Along the line the beam is a round spot of the same width: every source pixel is drawn as a soft spot
//    (a smooth bell, the Gaussian's width without its long tails) integrated over the pixel's width, so edges are crisp but never blocky, and bright pixels bloom sideways a
//    little more than dark ones. The amplifier blur widens the spot.
// 2. Mask: an aperture grille, slot mask or shadow (dot) mask drawn on the screen's own pixels, 2 to 6 pixels per
//    color group. Its average is 1 (light is redistributed, not removed). Whole-pixel colors only, so it works
//    on any subpixel layout (QD-OLED, WOLED, LCD).
// 3. Glow: light spreading around bright areas inside the tube glass, which also softens the mask there.
// 4. Brightness with a soft roll-off near white instead of a hard clip.
// 5. Tube and bezel (all off by default): the screen curve bulges the picture like curved glass and rounds its corners,
//    spherical (most TVs) or cylindrical (Trinitron: curved across, flat top to bottom); corner misconvergence moves
//    red and blue a little apart toward the corners; corner focus (0.44) widens the beam toward the corners, where a
//    tube's beam lands at a slant and focuses less well; the bezel is a plastic frame around the glass that reflects the
//    picture on its bevel, with a soft glow of the picture's edge on the dark border inside it.
//    The mask stays on the screen's own pixels; it starts at the picture's top-left pixel, so it moves with the
//    picture when the OLED pixel shift moves it (runtime.cpp). The bezel moves with the picture too.
// 6. Vertical games (TATE): everything above runs on the screen turned on its side (the picture's rectangle, the
//    pixel positions and the mask are transposed), so the lines run up and down and the mask turns with the tube.
// 7. Dither: a fixed, invisible noise of about one output step in dark and mid tones, so slow gradients (glow,
//    curve, bezel, dark scenes) do not band on 8-bit screens. Pure black and white stay exact. HDR output: one
//    10-bit PQ step, as the display receives it (0.29).
// All math runs in linear light.

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

layout(binding = 0) uniform sampler2D uSignal;   // signal texture: the picture on the original grid, linear light

layout(push_constant) uniform Params {
    vec4  outRect;        // where the picture is drawn, in screen pixels: x, y, width, height
    vec2  outSize;        // swapchain size in pixels
    vec2  srcSize;        // original grid (pixels x lines)
    vec2  texSize;        // size of the signal texture; the picture fills its first srcSize texels
    float scanStrength;   // 0 = no scanlines, 1 = full beam model
    float beamMin;        // beam sigma for black, in line heights
    float beamMax;        // beam sigma for white, in line heights
    float maskStrength;   // 0..1
    float maskHighlights; // 0 = the mask fades out where it would clip, 1 = full mask in highlights
    float blur;           // amplifier blur 0..1 (widens the horizontal spot)
    float glow;           // 0..1
    float brightness;     // overall gain
    float curve;          // screen curve 0..1
    int   maskType;       // 0 off, 1 aperture grille, 2 slot mask, 3 shadow (dot) mask
    int   maskSize;       // pixels per color group: 2, 3, 4, 6 or 8; +16 = BGR order; +32 = soft grille stripes (0.35)
    int   decimateX;      // 1 = pixel art: a narrower horizontal spot; + 2 * the lines to show as a number, 0 = none (0.56)
    int   encodeSrgb;     // 1 = output is a UNORM swapchain holding sRGB values: encode on write. 2 and up (0.25):
                          // HDR output, linear scRGB, paper white = encodeSrgb - 2 nits, headroom in ditherStep.
                          // + 1024 / + 2048 (0.44): the game's own HDR, written back as scRGB / as HDR10
    float convergence;    // corner misconvergence 0..1, + 2 * the corner focus in percent (0.44; the parameters are full)
    float bezelSize;      // bezel width in screen pixels (0 = no bezel)
    float bezelReflect;   // reflection of the picture on the bezel, 0..2 (1 = 100 %)
    float bezelGlow;      // inner glow 0..1
    int   curveType;      // 0 spherical, 1 cylindrical
    int   bezelStyle;     // 0 none, 1 home TV, 2 PVM, 3 slim, 4 rounded; + 16 = dark gray plastic (0.31; else black)
    int   bezelExtended;  // 1 = the bezel reaches the screen's edges (side bars filled)
    int   transpose;      // 1 = vertical game: the rectangles above are given for the transposed screen (x <-> y);
                          // + 2 / + 4 = 480i (0.45): this frame is the first / second field, see fieldShift
    float ditherStep;     // one step of the output format (1/255 for 8 bits), 0 = no dither; HDR output: the headroom
} P;

// HDR output (0.25): the picture keeps paper white at 1.0, and highlights may reach the display's headroom
// (peak / paper white) instead of 1.0, so the mask and scanlines don't have to dim the picture to stay under white.
bool hdrOut() { return P.encodeSrgb >= 2; }
// A game running in its own HDR (0.44): the signal texture holds BT.2020 light with the game's normal white at 1.0 and
// highlights above it, and the picture goes back in the game's own format.
bool hdrGame() { return P.encodeSrgb >= 1024; }
float paperNits() { return float((P.encodeSrgb & 1023) - 2); }
float headroom() { return hdrOut() ? max(P.ditherStep, 1.0) : 1.0; }

vec3 toEncoded(vec3 c) {
    if (hdrGame()) return max(c, vec3(0.0)) * (paperNits() / 80.0);   // the game's light as it is
    if (hdrOut()) {
        // scRGB (1.0 = 80 nits) with paper white at Windows' SDR content brightness. The signal pass decoded the
        // game's sRGB values; re-encoding them and decoding with gamma 2.2 shows the game as the gamma 2.2 displays
        // it was made on would (keeps dark scenes from lifting).
        c = max(c, vec3(0.0));
        vec3 e = mix(1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, c * 12.92, lessThanEqual(c, vec3(0.0031308)));
        return pow(e, vec3(2.2)) * (paperNits() / 80.0);
    }
    if (P.encodeSrgb == 0) return c;
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055;
    return mix(hi, lo, lessThanEqual(c, vec3(0.0031308)));
}

vec3 srgbEncode(vec3 c) {
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055;
    return mix(hi, lo, lessThanEqual(c, vec3(0.0031308)));
}
vec3 srgbDecode(vec3 c) {
    vec3 lo = c / 12.92;
    vec3 hi = pow((c + 0.055) / 1.055, vec3(2.4));
    return mix(hi, lo, lessThanEqual(c, vec3(0.04045)));
}

// Fixed noise per screen pixel, -1..1 with a triangle-shaped spread (two uniform values added): noise that hides the
// steps between output values without a visible pattern. It never changes from frame to frame, so it cannot shimmer.
float pixelHash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
float ditherNoise(vec2 px) { return pixelHash(px) + pixelHash(px + vec2(57.0, 113.0)) - 1.0; }

// Dither of an encoded output color: about one output step, fading to none at black and white so they stay exact.
vec3 dither(vec3 enc, vec2 px) {
    vec3 room = clamp(min(enc, 1.0 - enc) / P.ditherStep, 0.0, 1.0);
    return enc + ditherNoise(px) * P.ditherStep * room;
}

// HDR output (0.29): the display gets 10-bit PQ, so dim gradients (corner dimming, a curved tube's edges, glow)
// can show steps there. Dither by about one 10-bit PQ step: encode to PQ, add the noise, decode again.
vec3 pqEncode(vec3 nits) {
    vec3 y = pow(clamp(nits / 10000.0, 0.0, 1.0), vec3(0.1593017578125));
    return pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), vec3(78.84375));
}
vec3 pqDecode(vec3 e) {
    vec3 p = pow(clamp(e, 0.0, 1.0), vec3(1.0 / 78.84375));
    return 10000.0 * pow(max(p - 0.8359375, 0.0) / (18.8515625 - 18.6875 * p), vec3(1.0 / 0.1593017578125));
}
// The result is in the format the output has: HDR10 (PQ) for an HDR10 game, else linear scRGB.
vec3 ditherHdr(vec3 scrgb, vec2 px) {
    const float step10 = 1.0 / 1023.0;
    vec3 e = pqEncode(max(scrgb, vec3(0.0)) * 80.0);
    vec3 room = clamp(min(e, 1.0 - e) / step10, 0.0, 1.0);
    e += ditherNoise(px) * step10 * room;
    if (P.encodeSrgb >= 2048) return e;
    vec3 c = pqDecode(e) / 80.0;
    if (!hdrGame()) return c;
    // BT.2020 to scRGB's BT.709: colors outside BT.709 come out negative, as scRGB wants them.
    return vec3(dot(c, vec3(1.660491, -0.587641, -0.072850)), dot(c, vec3(-0.124550, 1.132900, -0.008349)),
                dot(c, vec3(-0.018151, -0.100579, 1.118730)));
}

// 480i (0.45): the grid is one field, every other line of the picture. The two fields' lines sit a quarter of a line height
// above and below the grid's place, so they fall between each other. The signal pass reads the picture there too.
float fieldShift() { int f = P.transpose >> 1; return f == 0 ? 0.0 : 0.5 * float(f) - 0.75; }

// The signal at a position in cells (x continuous, line = line index).
vec3 fetch(float x, float line) {
    vec2 t = vec2(clamp(x, 0.5, P.srcSize.x - 0.5), line + 0.5);
    return textureLod(uSignal, t / P.texSize, 0.0).rgb;
}

// erf, Abramowitz & Stegun 7.1.26 (max error 1.5e-7), per channel.
vec3 erf3(vec3 x) {
    vec3 s = sign(x);
    vec3 a = abs(x);
    vec3 t = 1.0 / (1.0 + 0.3275911 * a);
    vec3 y = 1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * exp(-a * a);
    return s * y;
}

// Corner focus (0.44): how much wider the beam is at this pixel, 1 = none, up to 1.5 in the corners at 100 %.
float gSpread = 1.0;
float cornerFocus() { return floor(P.convergence * 0.5) * 0.01; }
float misconvergence() { return P.convergence - 2.0 * floor(P.convergence * 0.5); }
// The beam's sigma with that. It stops at 0.6 line heights: the picture adds up the light of three lines, and wider beams
// would lose some of it.
vec3 beamSigma(vec3 c) {
    vec3 s = mix(vec3(P.beamMin), vec3(P.beamMax), clamp(c, 0.0, 1.0));
    return min(s * gSpread, max(s, vec3(0.6)));
}

// Width (sigma, in source pixels) of the spot that draws a pixel of this color. The beam is round: across the line
// it is as wide as the line's own beam (beamMin for black .. beamMax for white, in line heights), converted to source
// pixels; pixel art draws it at 60 % so pixels stay crisp. The amplifier blur adds its own spread.
float spotSigma(vec3 c) {
    float lineToPixel = (P.outRect.w / P.srcSize.y) / (P.outRect.z / P.srcSize.x);
    float s = beamSigma(vec3(max(max(c.r, c.g), c.b))).x * lineToPixel;
    if ((P.decimateX & 1) != 0) s *= 0.6;
    return clamp(sqrt(s * s + 0.5 * P.blur), 0.04, 0.6);
}

// Share of a spot (an Epanechnikov bell reaching t = -1..1) that lies left of t: smoothstep is its integral.
float spotCdf(float t) { return smoothstep(-1.0, 1.0, t); }

// Color of source line `line` at horizontal position u (0..1 across the picture): the four nearest source pixels,
// each a spot integrated over its own width [j, j + 1]. The bell reaches sqrt(5) sigma each way, at most 1.35 pixels,
// so the four pixels hold all of it: over a flat field the weights add up to exactly 1.
vec3 lineColor(float line, float u) {
    float x = u * P.srcSize.x;
    float j0 = floor(x - 0.5) - 1.0;
    vec3 sum = vec3(0.0);
    for (int k = 0; k < 4; ++k) {
        float j = j0 + float(k);
        vec3 c = fetch(j + 0.5, line);
        float kk = 0.4472136 / spotSigma(c);   // 1 / (sqrt(5) sigma)
        sum += c * (spotCdf((j + 1.0 - x) * kk) - spotCdf((j - x) * kk));
    }
    return sum;
}

// Light of one beam landing on this pixel. The normalized Gaussian beam profile is integrated over the
// pixel's own height (h = half a pixel, in line heights), so thin beams on few pixels per line neither
// alias into bands nor lose brightness: over a flat field the lines always add up to the source color.
vec3 beam(vec3 c, float d, float h) {
    vec3 k = 1.0 / (beamSigma(c) * 1.41421356);
    return c * (erf3((d + h) * k) - erf3((d - h) * k)) / (4.0 * h);
}

// One color group of an aperture grille, w pixels wide: 2 magenta/green, 3 RGB, 4 red/yellow/cyan/blue, 6 RRGGBB,
// 8 the same as 4 with every stripe twice as wide.
vec3 stripes(int i, int w) {
    if (w == 8) { i /= 2; w = 4; }
    if (w == 2) return i == 0 ? vec3(1.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
    if (w == 3) return vec3(i == 0, i == 1, i == 2);
    if (w == 4) return i == 0 ? vec3(1.0, 0.0, 0.0) : i == 1 ? vec3(1.0, 1.0, 0.0) : i == 2 ? vec3(0.0, 1.0, 1.0) : vec3(0.0, 0.0, 1.0);
    return vec3(i < 2, i >= 2 && i < 4, i >= 4);
}

// The mask at screen pixel (x, y). average: its mean over one period (the same for every channel).
// soft (0.35, aperture grille only, else the mask itself): the stripes blurred across by 1/4, 1/2, 1/4, so a lit
// stripe's light falls off into its neighbors. Same mean; its peak is softPeak().
vec3 maskPattern(ivec2 px, out float average, out vec3 soft) {
    int w = P.maskSize & 15;
    bool bgr = (P.maskSize & 16) != 0;
    int x = px.x;
    int y = px.y;
    average = (w == 2 || w == 4 || w == 8) ? 0.5 : 1.0 / 3.0;
    if (P.maskType == 3) {
        // Shadow mask: rows of color dots, every other row shifted by half a group.
        int dh = w <= 3 ? 1 : w == 8 ? 3 : 2;
        x += ((y / dh) & 1) * (w / 2);
    }
    int i = x % w;
    if (bgr) i = w - 1 - i;
    vec3 m = stripes(i, w);
    soft = m;
    if (P.maskType == 1 && (P.maskSize & 32) != 0) {
        int stripe = w == 8 ? 2 : 1;
        soft = 0.5 * m + 0.25 * (stripes((i + w - stripe) % w, w) + stripes((i + stripe) % w, w));
    }
    if (P.maskType == 2) {
        // Slot mask: the grille cut into slots by a dark row; neighboring groups are offset by half a slot.
        int hh = max(4, w + 1);
        int off = ((x / w) & 1) * (hh / 2);
        if ((y + off) % hh == hh - 1) m = vec3(0.0);
        average *= float(hh - 1) / float(hh);
    }
    return m;
}

// The highest value of maskPattern's soft stripes: 2 and 3 pixel groups spread evenly, 4, 6 and 8 keep a soft peak.
float softPeak() { return (P.maskSize & 15) >= 4 ? 0.75 : 0.5; }

// A wide soft blur of the picture (4 x 4 bilinear taps, about 8 x 8 cells at scale 1). At scale 1 it is the light
// spread inside the glass (glow); the bezel uses it wider for its blurred reflection of the picture.
vec3 blurAt(vec2 cellPos, float scale) {
    vec3 sum = vec3(0.0);
    float wsum = 0.0;
    for (int j = 0; j < 4; ++j) {
        for (int i = 0; i < 4; ++i) {
            vec2 off = vec2(float(i * 2 - 3), float(j * 2 - 3));
            float w = exp(-dot(off, off) / 12.0);
            vec2 t = clamp(cellPos + off * scale, vec2(0.5), P.srcSize - 0.5);
            sum += w * textureLod(uSignal, t / P.texSize, 0.0).rgb;
            wsum += w;
        }
    }
    return sum / wsum;
}

// The bezel's reflection of the picture (0.31): a Gaussian blur with sigma about 2.45 * scale cells, from 32 taps on
// a spiral disk turned a different way at every screen pixel. A fixed grid of taps showed bright details (white text)
// as blocky copies; the turned disk spreads them into a smooth blur with fine grain at most.
vec3 reflBlurAt(vec2 cellPos, float scale, vec2 px) {
    const int N = 32;
    float sigma = 2.45 * scale;
    float R = 2.0 * sigma;
    float a0 = 6.2831853 * pixelHash(px);
    vec3 sum = vec3(0.0);
    float wsum = 0.0;
    for (int i = 0; i < N; ++i) {
        float r = R * sqrt((float(i) + 0.5) / float(N));
        float a = a0 + float(i) * 2.3999632;   // golden angle
        vec2 off = r * vec2(cos(a), sin(a));
        float w = exp(-0.5 * dot(off, off) / (sigma * sigma));
        vec2 t = clamp(cellPos + off, vec2(0.5), P.srcSize - 0.5);
        sum += w * textureLod(uSignal, t / P.texSize, 0.0).rgb;
        wsum += w;
    }
    return sum / wsum;
}

// Curved glass: screen position (0..1 across the picture) -> position on the picture. Positions are pushed
// outward more toward the edges, so the picture bulges. Spherical: both ways, the corners most. Cylindrical (a
// Trinitron tube, curved across and flat top to bottom): the sides stay straight and only the top and bottom edges bow.
vec2 warp(vec2 p) {
    vec2 cc = p * 2.0 - 1.0;
    if (P.curveType == 1) cc *= vec2(1.0 + cc.x * cc.x * P.curve / 24.0, 1.0 + cc.x * cc.x * P.curve / 12.0);
    else cc *= vec2(1.0 + cc.y * cc.y * P.curve / 16.0, 1.0 + cc.x * cc.x * P.curve / 12.0);
    return cc * 0.5 + 0.5;
}

// Signed distance (pixels) from a rounded rectangle centered at 0 with half size b and corner radius r.
float roundRect(vec2 q, vec2 b, float r) {
    vec2 d = abs(q) - (b - r);
    return length(max(d, vec2(0.0))) + min(max(d.x, d.y), 0.0) - r;
}

// The beam picture (before the mask) at picture position p (0..1); h = half a screen pixel, in line heights.
vec3 scanAt(vec2 p, float h) {
    p = clamp(p, 0.0, 1.0);
    float u = p.x;
    float ys = clamp(p.y * P.srcSize.y - fieldShift(), 0.0, P.srcSize.y - 0.001);
    float li = floor(ys);
    float f = ys - li - 0.5;           // distance from the center of line li, in line heights
    vec3 base = lineColor(li, u);
    vec3 scan = vec3(0.0);
    for (int k = -1; k <= 1; ++k) {
        float line = li + float(k);
        if (line < 0.0 || line > P.srcSize.y - 1.0) continue;   // nothing beyond the last line, like a tube
        vec3 c = (k == 0) ? base : lineColor(line, u);
        scan += beam(c, f - float(k), h);
    }
    return mix(base, scan, P.scanStrength);
}

// Bezel styles: tube corner radius (share of the picture height), bevel (share of the bezel width), the plastic's
// own faint light, outer corner radius (share of the bezel width).
vec4 bezelShape(int style) {
    if (style == 2) return vec4(0.012, 0.18, 0.0016, 0.15);   // PVM: square tube, a short steep bevel, dark gray
    if (style == 3) return vec4(0.020, 0.40, 0.0020, 0.30);   // Slim: a narrow frame
    if (style == 4) return vec4(0.070, 0.45, 0.0030, 0.60);   // Rounded: an older TV, round tube corners, deep bevel
    return vec4(0.035, 0.35, 0.0025, 0.25);                   // Home TV
}

// Light of the bezel at screen pixel s. rel: position from the picture's center (pixels); dOpen: distance outside the
// glass opening (pixels); dPic: distance outside the picture itself.
int bezelKind() { return P.bezelStyle & 15; }
// 0.31: the plastic is black (default; pure black on OLED away from the picture's light) or dark gray.
float bezelGray() { return float((P.bezelStyle >> 4) & 1); }

vec3 bezelAt(vec2 rel, float dOpen, float dPic, vec4 shape, vec2 px, out float cover) {
    vec2 half_ = 0.5 * P.outRect.zw;
    float T = P.bezelSize;
    float tubeR = max(shape.x * P.outRect.w, 0.06 * P.curve * P.outRect.w);
    float dOuter = roundRect(rel, half_ + T, tubeR + shape.w * T);
    cover = P.bezelExtended != 0 ? 1.0 : clamp(0.5 - dOuter, 0.0, 1.0);
    vec2 toCell = P.srcSize / P.outRect.zw;
    // The picture's light at the nearest point of its edge, softly blurred: it lights the bezel and the inner border.
    vec2 shift = vec2(0.0, fieldShift());
    vec3 edgeLight = blurAt((clamp(rel, -half_, half_) + half_) * toCell - shift, 2.0) * P.brightness;
    // Inner glow: the picture's edge lighting the dark border between the picture and the bezel.
    vec3 col = P.bezelGlow * 0.25 * edgeLight * exp(-max(dPic, 0.0) / (0.012 * P.outRect.w));
    float onBezel = clamp(dOpen + 0.5, 0.0, 1.0);
    if (onBezel <= 0.0) return col;
    float t = clamp(dOpen / T, 0.0, 1.0);
    // Mirror image: a point d pixels out on the bezel shows the picture about 1.6 d pixels in from the edge, blurred
    // more the farther it is. In a corner both directions mirror, so the corner shows the picture's corner.
    vec2 o = max(abs(rel) - half_, vec2(0.0));
    vec2 m = rel;
    if (o.x > 0.0) m.x = sign(rel.x) * max(half_.x - 1.6 * o.x, -half_.x);
    if (o.y > 0.0) m.y = sign(rel.y) * max(half_.y - 1.6 * o.y, -half_.y);
    float spreadCells = 1.5 + 0.8 * length(o) * toCell.y;
    vec3 refl = reflBlurAt((m + half_) * toCell - shift, clamp(spreadCells, 2.0, 3.0), px) * P.brightness;
    // Glossy bevel (steep, toward the glass) reflects most; the flat face a little, fading out across it.
    float bevel = 1.0 - smoothstep(shape.y * 0.6, shape.y, t);
    float k = P.bezelReflect * mix(0.010, 0.06, bevel) * exp(-max(0.0, dOpen - shape.y * T) / (0.3 * T));
    // Corner dimming: where two sides of the bevel meet, each sees less of the picture.
    float corner = smoothstep(0.0, 0.35 * T, min(o.x, o.y));
    k *= 1.0 - 0.55 * corner;
    // Black plastic: only the glossy bevel's inner edge reflects, a thin band ending by 1 % of the picture height (or
    // 45 % of the bezel width); the plastic itself catches no light, so everything past it, the corners of the screen
    // included, is pure black (0.31.1, EeK: gray corners showed on an OLED).
    float gray = bezelGray();
    float band = (1.0 - smoothstep(0.2, 0.45, t)) * (1.0 - smoothstep(0.004, 0.010, dOpen / P.outRect.w));
    float lit = mix(band, 1.0, gray);
    vec3 b = vec3(shape.z * gray) + (0.012 * gray * edgeLight * exp(-dOpen / (0.4 * T)) + k * refl) * lit;
    // Mitre: the bevel's corner seam catches a thin line of light.
    float seam = (1.0 - smoothstep(0.0, 1.5, abs(o.x - o.y))) * smoothstep(0.5, 1.5, min(o.x, o.y)) * bevel;
    b += seam * 0.06 * P.bezelReflect * refl * lit;
    // PVM: a thin highlight along the top and bottom inner edges.
    if (bezelKind() == 2 && o.x <= 0.0) b += (smoothstep(0.5, 1.5, o.y) - smoothstep(2.0, 3.5, o.y)) * 0.08 * edgeLight;
    // Outer rim: the frame's outer edge catches a little room light.
    if (P.bezelExtended == 0)
        b += (smoothstep(-3.0, -1.0, dOuter) - smoothstep(-1.0, 0.0, dOuter)) * gray * (shape.z + 0.006 * edgeLight);
    return mix(col, b, onBezel);
}

// The resolution's lines at the top left of the screen while a shortcut changes them: white digits on a black box.
// px: from the screen's top left, in pixels. 0 or 1 inside the box, -1 outside. NumberCell in digits.h is the same in C++.
const int kTop[10] = int[10](PHOSPHOR_DIGITS_TOP), kBottom[10] = int[10](PHOSPHOR_DIGITS_BOTTOM);
int numberCell(int number, vec2 px, float screenH) {
    ivec2 at = ivec2(floor(px / max(1.0, floor(screenH / 240.0)))) - 10;
    if (at.x < -2 || at.x > 18 || at.y < -2 || at.y > 8) return -1;
    if (at.x < 0 || at.x > 16 || at.y < 0 || at.y > 6 || at.x % 6 == 5) return 0;
    int place = at.x / 6;
    int digit = (place == 0 ? number / 100 : place == 1 ? number / 10 : number) % 10;
    int rows = at.y < 4 ? kTop[digit] >> (15 - 5 * at.y) : kBottom[digit] >> (30 - 5 * at.y);
    return (rows >> (4 - at.x % 6)) & 1;
}

void main() {
    // Vertical game: work on the transposed screen (see 6 at the top).
    vec2 uv = (P.transpose & 1) != 0 ? vUv.yx : vUv;
    vec2 frag = (P.transpose & 1) != 0 ? gl_FragCoord.yx : gl_FragCoord.xy;
    vec2 s = uv * P.outSize;
    vec2 p = warp((s - P.outRect.xy) / P.outRect.zw);   // position on the picture, 0..1
    // Half a screen pixel in line heights, from how fast the line position changes here: on a curved screen the lines
    // squeeze together toward the edges, and the beam is integrated over the larger step so they do not alias.
    // (Worked out before any branch: derivatives need every pixel of the quad.)
    float ys = p.y * P.srcSize.y;
    float h = 0.5 * max(P.srcSize.y / P.outRect.w, length(vec2(dFdx(ys), dFdy(ys))));
    // Rounded corners (radius 6 % of the picture height at full curve, half that on a cylinder), with a one-pixel soft edge.
    float radius = (P.curveType == 1 ? 0.03 : 0.06) * P.curve * P.outRect.w;
    vec2 q = abs(p - 0.5) * P.outRect.zw - (0.5 * P.outRect.zw - radius);
    float edgeDist = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - radius;
    // How much of this pixel the picture covers (edgeDist is in screen pixels): a soft one-pixel edge all round.
    float inside = clamp(0.5 - edgeDist, 0.0, 1.0);
    // The bezel's glass opening covers the picture's corners (its tube corner is rounder than the picture's).
    vec2 rel = s - P.outRect.xy - 0.5 * P.outRect.zw;
    vec4 shape = bezelShape(bezelKind());
    float dOpen = 0.0;
    if (bezelKind() != 0) {
        dOpen = roundRect(rel, 0.5 * P.outRect.zw, max(shape.x * P.outRect.w, radius));
        inside = min(inside, clamp(0.5 - dOpen, 0.0, 1.0));
    }
    vec3 outEnc = vec3(0.0);
    if (inside > 0.0) {
        vec2 fromCenter = p * 2.0 - 1.0;
        gSpread = 1.0 + 0.25 * cornerFocus() * dot(fromCenter, fromCenter);
        vec3 col = scanAt(p, h);
        // Corner misconvergence: the red and blue beams land a little off green, more toward the corners (up to
        // 0.75 of a source pixel each way at full strength).
        if (misconvergence() > 0.0) {
            vec2 off = misconvergence() * 0.375 * fromCenter * dot(fromCenter, fromCenter) / P.srcSize;
            col.r = scanAt(p + off, h).r;
            col.b = scanAt(p - off, h).b;
        }
        float u = clamp(p.x, 0.0, 1.0);

        // Highest value a highlight can reach: the brightness gain times the lit-stripe gain kept in highlights.
        float top = P.brightness;
        float H = headroom();   // the highest value the output can show (1 in SDR)
        if (hdrGame()) top *= H;   // an HDR game's highlights go up to the display's peak already
        if (P.maskType != 0 && P.maskStrength > 0.0) {
            float avg;
            vec3 mSoft;
            // From the picture's top-left pixel; + 5040 (a multiple of every mask period) keeps it positive.
            vec3 m = maskPattern(ivec2(floor(frag) - floor(P.outRect.xy)) + 5040, avg, mSoft);
            // A lit stripe gains 1/(1 - s + s*avg). Where that would push past white the strength is limited, so no
            // light is lost to clipping; maskHighlights keeps more of the mask there (the roll-off below then
            // brings what goes past white back under it). The limit is worked out per color: a channel near white spreads its
            // light into the neighboring stripes, while the dimmer channels keep their full mask, so a bright
            // colored area still shows the tube's pattern instead of going flat.
            // Soft stripes (0.35, grille only): before the strength is limited, a
            // channel that would pass white first swaps its hard stripe for the soft one (same light, lower peak), so
            // the light it spreads falls off from the lit stripe instead of filling the dark ones evenly. k is how
            // far it swaps: just enough to keep the lit stripe under white at full strength, less with
            // maskHighlights (which keeps the mask as it is in highlights).
            vec3 c = col / H;
            float s = P.maskStrength;
            vec3 pk = vec3(1.0);   // the stripes' peak after the swap
            if (P.maskType == 1 && (P.maskSize & 32) != 0) {
                float pb = softPeak();
                vec3 pNeed = ((1.0 - s + s * avg) / max(c, vec3(1e-4)) - (1.0 - s)) / s;
                vec3 k = clamp((1.0 - pNeed) / (1.0 - pb), 0.0, 1.0) * (1.0 - P.maskHighlights);
                m = mix(m, mSoft, k);
                pk = mix(vec3(1.0), vec3(pb), k);
            }
            vec3 sFit = min(vec3(s), max(vec3(0.0), (1.0 - c) / max(vec3(1e-4), 1.0 - avg - c * (1.0 - pk))));
            vec3 s2 = mix(sFit, vec3(s), P.maskHighlights);
            col *= mix(vec3(1.0), m, s2) / (1.0 - s2 + s2 * avg);
            float sHigh = P.maskStrength * P.maskHighlights;
            top *= 1.0 / (1.0 - sHigh + sHigh * avg);
        }

        if (P.glow > 0.0) col = mix(col, blurAt(vec2(u, clamp(p.y, 0.0, 1.0)) * P.srcSize - vec2(0.0, fieldShift()), 1.0), P.glow);

        col *= P.brightness;
        // Soft roll-off: values from 70 % up to the highest reachable value are eased into 70..100 % of what the
        // output can show (white, or the HDR headroom) instead of clipping (hue kept). The curve meets the straight
        // line with the same slope, and is the identity when nothing can pass it (top <= H).
        float peak = max(max(col.r, col.g), col.b);
        float knee = 0.7 * H;
        if (top > H * 1.0001 && peak > knee) {
            float n = (top - knee) / (H - knee);
            float t = clamp((peak - knee) / (top - knee), 0.0, 1.0);
            col *= (knee + (H - knee) * (1.0 - pow(1.0 - t, n))) / peak;
        } else if (hdrGame() && peak > H) {
            // Brighter than the screen: as bright as it goes in the same color, not clipped channel by channel.
            col *= H / peak;
        }
        outEnc = toEncoded(clamp(col, 0.0, H)) * inside;
    }
    if (bezelKind() != 0 && inside < 1.0) {
        float cover;
        vec3 b = bezelAt(rel, dOpen, edgeDist, shape, frag, cover);
        outEnc += toEncoded(clamp(b, 0.0, 1.0)) * (1.0 - inside) * cover;
    }
    if (P.decimateX > 1) {
        bool turned = (P.transpose & 1) != 0;   // a vertical game's number stands upright on the screen
        int cell = numberCell(P.decimateX >> 1, turned ? s.yx : s, turned ? P.outSize.x : P.outSize.y);
        if (cell >= 0) outEnc = toEncoded(vec3(float(cell)));
    }
    if (P.ditherStep > 0.0 && !hdrOut()) {
        // The shader writes encoded values itself, or the hardware encodes (sRGB format): dither in encoded steps.
        if (P.encodeSrgb != 0) outEnc = dither(outEnc, frag);
        else outEnc = srgbDecode(dither(srgbEncode(clamp(outEnc, 0.0, 1.0)), frag));
    }
    if (hdrOut()) outEnc = ditherHdr(outEnc, frag);
    outColor = vec4(outEnc, 1.0);
}
