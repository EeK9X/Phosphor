#version 450
// Phosphor signal pass (pass 1 of 2), drawn at the original console's resolution into the signal texture.
//
// 1. Downsample: every cell of the original grid (one source pixel of one line) is the average of the part of the
//    game's frame it covers, in linear light. A 3D game rendered at 4K is read back on its real line and pixel
//    grid, so it neither shimmers nor looks sharper sideways than a tube could show. For a vertical game (TATE) the
//    grid is the frame turned on its side, so the lines run up and down the screen as on a rotated arcade monitor.
// 2. Cable: the picture is turned into the video signal (gamma encoded, luma and chroma) and band-limited the way
//    RGB, component, S-Video, composite or RF carried it, with optional ringing, RF ghost and noise. Real composite
//    puts the color on a subcarrier and decodes it like a TV instead: rainbows, dot crawl, and
//    dithering that blends into see-through or new colors.
// 3. Tube: the signal is decoded with the tube's own gamma, then the color matrix (phosphor colors, color
//    temperature, saturation) gives the light the tube emits. Limited-range video (16..235) is stretched to full
//    range first, and the black level lifts black like a tube's brightness knob.
// The CRT pass (crt.frag) then draws this texture as scanlines and a mask at the screen's resolution.

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

layout(binding = 0) uniform sampler2D uImage;   // the game's finished frame

layout(push_constant) uniform Params {
    vec4  row0;      // color matrix row 0 (xyz); w: tube gamma
    vec4  row1;      // color matrix row 1 (xyz); w: ringing 0..1
    vec4  row2;      // color matrix row 2 (xyz); w: noise 0..1
    vec4  inRect;    // where the picture sits in the frame, in uv: x, y, width, height
    vec2  inSize;    // frame size in pixels
    vec2  srcSize;   // original grid: pixels x lines
    vec4  cable;     // x: luma blur, y: chroma blur (sigma in source pixels, 0 = none), z: ghost offset, w: ghost strength
    int   decodeSrgb;   // 1 = the frame copy is UNORM holding sRGB values: decode on read (10-bit formats)
                        // 2, 3 (0.44) = the game's own HDR: HDR10 (PQ) or linear scRGB, both read as BT.2020 light
    int   lineAverage;  // 1 = average all rows of a line, 0 = read its center row
    int   frame;        // frame counter, for noise
    float black;        // black level 0..0.1: the tube's brightness knob lifts black (0 = true black)
    int   limited;      // 1 = the game sends limited-range video (16..235): stretch it to full range
    int   transpose;    // 1 = vertical game (TATE): lines run up and down; the grid is the frame's transpose;
                        // + 2 / + 4 = 480i: this frame is the first / second field (crt.frag's fieldShift)
    int   composite;    // real composite: 0 off, 1 most consoles, 2 NES/SNES, 3 Mega Drive
    int   whiteNits;    // HDR games: the brightness of the game's normal white, 1.0 from here on
} P;

vec3 toLinear(vec3 c) {
    if (P.decodeSrgb == 0) return c;
    if (P.decodeSrgb == 2) {
        vec3 p = pow(clamp(c, 0.0, 1.0), vec3(1.0 / 78.84375));
        return pow(max(p - 0.8359375, 0.0) / (18.8515625 - 18.6875 * p), vec3(1.0 / 0.1593017578125)) * (10000.0 / float(P.whiteNits));
    }
    if (P.decodeSrgb == 3)
        return vec3(dot(c, vec3(0.627404, 0.329283, 0.043313)), dot(c, vec3(0.069097, 0.919540, 0.011362)),
                    dot(c, vec3(0.016391, 0.088013, 0.895595))) * (80.0 / float(P.whiteNits));
    vec3 lo = c / 12.92;
    vec3 hi = pow((c + 0.055) / 1.055, vec3(2.4));
    return mix(hi, lo, lessThanEqual(c, vec3(0.04045)));
}

// Average light of one cell of the original grid. Bilinear taps two frame pixels apart cover it like a box filter.
vec3 cellLight(float cx, float cy) {
    vec2 d = P.inRect.zw / P.srcSize;              // cell size in uv
    vec2 corner = P.inRect.xy + vec2(cx, cy) * d;
    // 480i: a cell of the grid holds two lines of the picture, and this field draws only the first or the second.
    int field = P.transpose >> 1;
    if (field != 0) {
        d.y *= 0.5;
        corner.y += float(field - 1) * d.y;
    }
    vec2 pixels = d * P.inSize;                     // frame pixels per cell
    int nx = clamp(int(ceil(pixels.x * 0.5)), 1, 4);
    int ny = P.lineAverage != 0 ? clamp(int(ceil(pixels.y * 0.5)), 1, 4) : 1;
    vec3 sum = vec3(0.0);
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            vec2 uv = corner + d * vec2((float(i) + 0.5) / float(nx), (float(j) + 0.5) / float(ny));
            sum += toLinear(textureLod(uImage, (P.transpose & 1) != 0 ? uv.yx : uv, 0.0).rgb);
        }
    }
    return sum / float(nx * ny);
}

// The video signal of a cell: gamma-encoded RGB as the console sent it, as Y (luma), I and Q (chroma).
vec3 signalYiq(float cx, float cy) {
    vec3 e = pow(max(cellLight(clamp(cx, 0.0, P.srcSize.x - 1.0), cy), vec3(0.0)), vec3(1.0 / 2.2));
    if (P.limited != 0) e = clamp((e - 16.0 / 255.0) * (255.0 / 219.0), 0.0, 1.0);
    return vec3(dot(e, vec3(0.299, 0.587, 0.114)),
                dot(e, vec3(0.5959, -0.2746, -0.3213)),
                dot(e, vec3(0.2115, -0.5227, 0.3112)));
}

// Real composite (0.26). The console adds the color to the brightness as a 3.58 MHz subcarrier:
// signal(t) = Y + I cos(theta) + Q sin(theta), with each source pixel held for its whole width. The TV takes it apart
// again: brightness through a filter one subcarrier cycle wide (a notch that removes the carrier but also softens fine
// detail and blends 1-pixel dithering), color by multiplying with the carrier and smoothing over about two cycles.
// Fine brightness detail near the carrier's frequency is read as color (rainbows), and color edges leave the carrier
// in the brightness (dot crawl). Brightness is integrated exactly; color is sampled eight times a cycle. Consoles
// differ in how the carrier's phase moves on from one line and one frame to the next: half a cycle (most consoles:
// a checkerboard that crawls), a third (NES and SNES: diagonal stripes), none (Mega Drive: still vertical stripes).
const float kCarrierCycles = 170.667;   // subcarrier cycles across a 4:3 console picture (NES 256 / 1.5, MD 320 / 1.875)
const int kCompositeReach = 12;         // source pixels each way, at most

vec3 compositeYiq(vec2 cell) {
    float pc = P.srcSize.x / kCarrierCycles;    // source pixels per carrier cycle
    float step = P.composite == 2 ? 1.0 / 3.0 : P.composite == 3 ? 0.0 : 0.5;
    float phase0 = fract(step * (cell.y + float(P.frame % 6)));
    int reach = min(int(ceil(2.5 * pc)) + 1, kCompositeReach);
    vec3 px[2 * kCompositeReach + 1];
    for (int k = -reach; k <= reach; ++k) px[k + kCompositeReach] = signalYiq(cell.x + float(k), cell.y);
    float x0 = cell.x + 0.5;
    // Brightness: the signal averaged over exactly one carrier cycle, integrated pixel by pixel (a notch at the carrier).
    float lo = x0 - 0.5 * pc, hi = x0 + 0.5 * pc, k2 = pc / 6.28318531;
    float ySum = 0.0;
    for (float q = floor(lo); q <= floor(hi); q += 1.0) {
        float a = max(lo, q), b = min(hi, q + 1.0);
        if (b <= a) continue;
        vec3 c = px[clamp(int(q - cell.x), -reach, reach) + kCompositeReach];
        float ta = 6.28318531 * (a / pc + phase0), tb = 6.28318531 * (b / pc + phase0);
        ySum += c.x * (b - a) + c.y * k2 * (sin(tb) - sin(ta)) - c.z * k2 * (cos(tb) - cos(ta));
    }
    float yW = pc;
    // Color: the signal times the carrier, smoothed over about two cycles, sampled eight times a cycle.
    float h = pc / 8.0;
    float cW = 0.0;
    vec2 cSum = vec2(0.0);
    for (int k = -20; k <= 20; ++k) {
        float d = float(k) * h;
        int p = clamp(int(floor(x0 + d)) - int(cell.x), -reach, reach);
        vec3 c = px[p + kCompositeReach];
        float theta = 6.28318531 * ((x0 + d) / pc + phase0);
        float ct = cos(theta), st = sin(theta);
        float s = c.x + c.y * ct + c.z * st;     // the composite signal
        float wc = exp(-0.5 * (d / pc) * (d / pc));
        cSum += s * 2.0 * vec2(ct, st) * wc; cW += wc;
    }
    return vec3(ySum / yW, cSum / cW);
}

float weight(float k, float sigma) {
    if (sigma < 0.01) return k == 0.0 ? 1.0 : 0.0;
    return exp(-k * k / (2.0 * sigma * sigma));
}

float hash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

void main() {
    vec2 cell = floor(vUv * P.srcSize);
    float sy = P.cable.x;
    float sc = P.cable.y;
    float ring = P.row1.w;
    float sr = ring > 0.0 ? max(1.0, sy * 1.5) : 0.0;   // width of the blur the ringing overshoots against
    int r = min(int(ceil(2.5 * max(max(sy, sc), sr))), 6);

    float ySum = 0.0, yW = 0.0, rSum = 0.0, rW = 0.0, cW = 0.0;
    vec2 cSum = vec2(0.0);
    for (int k = -r; k <= r; ++k) {
        float fk = float(k);
        vec3 s = signalYiq(cell.x + fk, cell.y);
        float wy = weight(fk, sy);
        float wc = weight(fk, sc);
        float wr = weight(fk, sr);
        ySum += s.x * wy; yW += wy;
        cSum += s.yz * wc; cW += wc;
        rSum += s.x * wr; rW += wr;
    }
    float y = ySum / yW;
    vec2 iq = cSum / cW;
    if (P.composite != 0) {   // real composite: the TV's own decoding replaces the cable's blur
        vec3 c = compositeYiq(cell);
        y = c.x;
        iq = c.yz;
    }
    if (ring > 0.0) y += ring * (y - rSum / rW);              // overshoot on both sides of an edge
    if (P.cable.w > 0.0) y = mix(y, signalYiq(cell.x - P.cable.z, cell.y).x, P.cable.w);   // RF echo
    if (P.row2.w > 0.0) y += P.row2.w * (hash(cell + vec2(float(P.frame % 1024) * 7.13, 0.0)) - 0.5);

    vec3 e = vec3(y + 0.956 * iq.x + 0.619 * iq.y,
                  y - 0.272 * iq.x - 0.647 * iq.y,
                  y - 1.106 * iq.x + 1.703 * iq.y);
    // The tube's brightness knob: black sits a little above zero and the rest of the range is lifted with it.
    e = P.black + (1.0 - P.black) * max(e, vec3(0.0));
    vec3 light = pow(e, vec3(P.row0.w));                     // the tube's gamma
    // An HDR game's highlights (above normal white) keep the brightness the game gave them.
    if (P.decodeSrgb >= 2) light = mix(light, pow(e, vec3(2.2)), greaterThan(e, vec3(1.0)));
    vec3 col = vec3(dot(P.row0.xyz, light), dot(P.row1.xyz, light), dot(P.row2.xyz, light));
    outColor = vec4(max(col, vec3(0.0)), 1.0);
}
