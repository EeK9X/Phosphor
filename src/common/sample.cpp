// The CRT model sample picture. See sample.h. The math follows signal.frag and crt.frag line by line, without the
// screen curve, misconvergence and bezel (a flat close-up from the middle of the screen).

#include "sample.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "look.h"

namespace phosphor {
namespace {

struct V3 {
    float r = 0, g = 0, b = 0;
};
V3 operator+(V3 a, V3 b) { return {a.r + b.r, a.g + b.g, a.b + b.b}; }
V3 operator-(V3 a, V3 b) { return {a.r - b.r, a.g - b.g, a.b - b.b}; }
V3 operator*(V3 a, float k) { return {a.r * k, a.g * k, a.b * k}; }
V3 Mix(V3 a, V3 b, float t) { return a + (b - a) * t; }
float MaxC(V3 c) { return std::max(std::max(c.r, c.g), c.b); }

float SrgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
float LinearToSrgb(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f; }

// LinearToSrgb as a byte, the same values from a table. MinGW's pow and exp take 60 to 100 ns, and the sample needs
// hundreds of thousands of each: they were three quarters of its time.
class SrgbBytes {
public:
    SrgbBytes() {
        for (int i = 0; i <= kSize; ++i) near_[i] = (uint8_t)Exact((float)i / kSize);
        for (int v = 1; v < 256; ++v) {   // the lowest light that gives v
            float lo = 0.0f, hi = 1.0f;
            while (std::nextafter(lo, 1.0f) < hi) {
                const float mid = lo + (hi - lo) * 0.5f;
                (Exact(mid) >= v ? hi : lo) = mid;
            }
            from_[v] = hi;
        }
        from_[256] = 2.0f;   // never reached
    }
    uint32_t operator()(float c) const {
        c = std::clamp(c, 0.0f, 1.0f);
        int v = near_[(int)(c * kSize)];
        while (c >= from_[v + 1]) ++v;
        return (uint32_t)v;
    }

private:
    static constexpr int kSize = 4096;
    static long Exact(float c) { return std::lround(LinearToSrgb(c) * 255.0f); }
    uint8_t near_[kSize + 1];
    float from_[257] = {};
};

float ExpNegative(float x) {   // e^x for x <= 0, to float precision
    if (x < -80.0f) return 0.0f;
    const int n = (int)(x * 1.44269504f - 0.5f);
    const float r = x - (float)n * 0.693147181f;
    const uint32_t bits = (uint32_t)(127 + n) << 23;
    float power;
    std::memcpy(&power, &bits, sizeof(power));
    return power * (1.0f + r * (1.0f + r * (0.5f + r * (1.0f / 6 + r * (1.0f / 24 + r * (1.0f / 120 + r * (1.0f / 720)))))));
}

float Erf(float x) {   // Abramowitz & Stegun 7.1.26, as in crt.frag
    const float s = x < 0 ? -1.0f : 1.0f, a = std::fabs(x), t = 1.0f / (1.0f + 0.3275911f * a);
    const float y = 1.0f - (((((1.061405429f * t - 1.453152027f) * t) + 1.421413741f) * t - 0.284496736f) * t + 0.254829592f) * t *
                               ExpNegative(-a * a);
    return s * y;
}
float Smoothstep(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
float Hash(float x, float y) {   // signal.frag's hash
    float qx = x * 0.1031f, qy = y * 0.1031f, qz = x * 0.1031f;
    qx -= std::floor(qx); qy -= std::floor(qy); qz -= std::floor(qz);
    const float d = qx * (qy + 33.33f) + qy * (qz + 33.33f) + qz * (qx + 33.33f);
    qx += d; qy += d; qz += d;
    const float v = (qx + qy) * qz;
    return v - std::floor(v);
}

// The signal texture: one value per cell of the original grid, linear light after the cable and the tube.
struct Signal {
    int w = 0, h = 0;
    std::vector<V3> cells;
    V3 At(int x, int y) const { return cells[(size_t)std::clamp(y, 0, h - 1) * w + std::clamp(x, 0, w - 1)]; }
    // Bilinear read at a position in cells (texel centers at .5), like textureLod with linear filtering.
    V3 Linear(float x, float y) const {
        x -= 0.5f; y -= 0.5f;
        const int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
        const float fx = x - x0, fy = y - y0;
        return Mix(Mix(At(x0, y0), At(x0 + 1, y0), fx), Mix(At(x0, y0 + 1), At(x0 + 1, y0 + 1), fx), fy);
    }
};

const char* const kSprite[] = {"..HHHH..", ".HHHHHH.", ".HSSSSH.", ".SESSES.", ".SSSSSS.", "..SWWS..",
                               ".RRRRRR.", "SRRRRRRS", "S.RRRR.S", "..BBBB..", "..B..B.."};
constexpr int kSpriteW = 8, kSpriteH = 11;

// Where the sprite is drawn: k art pixels per sprite pixel, its corner at x, y.
struct SpriteBox { int split, k, x, y; };
SpriteBox SpritePlace(int cols, int rows) {
    const int split = std::max(1, cols * 62 / 100), areaW = cols - split;
    const int k = std::max(1, std::min(rows / (kSpriteH + 3), areaW / (kSpriteW + 4)));
    return {split, k, split + (areaW - kSpriteW * k) / 2, (rows - kSpriteH * k) / 2};
}
bool InSprite(const SpriteBox& b, int x, int y) {
    return x >= b.x && y >= b.y && x < b.x + kSpriteW * b.k && y < b.y + kSpriteH * b.k && kSprite[(y - b.y) / b.k][(x - b.x) / b.k] != '.';
}

}  // namespace

bool SampleMist(int x, int y, int cols, int rows) {
    const SpriteBox b = SpritePlace(cols, rows);
    const int feet = b.y + (kSpriteH - 1) * b.k;
    return y >= feet && y < feet + 3 * b.k && x >= b.x - b.k && x < b.x + (kSpriteW + 1) * b.k && !InSprite(b, x, y);
}

void SampleArt(int x, int y, int cols, int rows, float rgb[3]) {
    auto set = [&](float r, float g, float b) { rgb[0] = r; rgb[1] = g; rgb[2] = b; };
    set(0.06f, 0.08f, 0.22f);   // night-blue background
    const SpriteBox b = SpritePlace(cols, rows);
    const int split = b.split, k = b.k, sx = b.x, sy = b.y;
    if (x < split) {
        if (y < rows / 2) {   // color bars: white, yellow, cyan, green, magenta, red, blue
            static const float bars[7][3] = {{1, 1, 1}, {1, 1, 0}, {0, 1, 1}, {0, 1, 0}, {1, 0, 1}, {1, 0, 0}, {0, 0, 1}};
            const float* bar = bars[std::min(6, x * 7 / split)];
            set(bar[0], bar[1], bar[2]);
        } else {              // eight gray steps, black to white
            const float v = (float)std::min(7, x * 8 / split) / 7.0f;
            set(v, v, v);
        }
        return;
    }
    // Right side: a small made-up character, a one-pixel diagonal and a few stars.
    if (x >= sx && y >= sy && x < sx + kSpriteW * k && y < sy + kSpriteH * k) {
        switch (kSprite[(y - sy) / k][(x - sx) / k]) {
            case 'H': set(0.45f, 0.22f, 0.08f); return;
            case 'S': set(0.96f, 0.76f, 0.58f); return;
            case 'E': set(0.05f, 0.05f, 0.10f); return;
            case 'W': set(1.0f, 1.0f, 1.0f); return;
            case 'R': set(0.85f, 0.14f, 0.14f); return;   // shirt
            case 'B': set(0.16f, 0.28f, 0.78f); return;   // trousers
            default: break;
        }
    }
    if (x - split == rows - 1 - y && x < sx - 1) { set(1.0f, 1.0f, 1.0f); return; }   // one-pixel diagonal
    const int u = x - split, v = y;
    if ((u * 7 + v * 13) % 29 == 0 && (x < sx - 1 || x >= sx + kSpriteW * k + 1)) set(0.9f, 0.9f, 0.7f);   // stars
}

void RenderSample(const Settings& s, const SampleView& view, std::vector<uint32_t>& out) {
    const int W = std::max(1, view.width), H = std::max(1, view.height);
    out.assign((size_t)W * H, 0);
    const double ppl = std::max(0.5, view.pixelsPerLine);
    // The original grid in the sample: square cells of ppl screen pixels (the game's grid is square too).
    const float srcW = (float)(W / ppl), srcH = (float)(H / ppl);
    const int cellsW = (int)std::ceil(srcW), cellsH = (int)std::ceil(srcH);
    const int art = std::max(1, (int)std::lround(std::max(16, s.sourceLines) / 240.0));   // cells per art pixel
    const int artCols = (cellsW + art - 1) / art, artRows = (cellsH + art - 1) / art;

    // ---- signal pass (signal.frag): the cable and the tube
    Signal game;   // its linear light
    game.w = cellsW; game.h = cellsH;
    game.cells.resize((size_t)cellsW * cellsH);
    for (int y = 0; y < cellsH; ++y)
        for (int x = 0; x < cellsW; ++x) {
            float c[3];
            SampleArt(x / art, y / art, artCols, artRows, c);
            if (((x + y) & 1) && SampleMist(x / art, y / art, artCols, artRows)) c[0] = 0.55f, c[1] = 0.72f, c[2] = 0.92f;   // dot by dot
            game.cells[(size_t)y * cellsW + x] = {SrgbToLinear(c[0]), SrgbToLinear(c[1]), SrgbToLinear(c[2])};
        }
    std::vector<V3> yiq((size_t)cellsW * cellsH);
    for (int y = 0; y < cellsH; ++y)
        for (int x = 0; x < cellsW; ++x) {
            V3 e = game.At(x, y);   // encoded with gamma 2.2 as the console sent it
            if (s.ditherBlend) {
                float c[3];
                BlendDither([](const void* g, int gx, int gy, float rgb[3]) {
                    const V3 v = ((const Signal*)g)->At(gx, gy);
                    rgb[0] = v.r; rgb[1] = v.g; rgb[2] = v.b;
                }, &game, x, y, c);
                e = {c[0], c[1], c[2]};
            }
            e = {std::pow(e.r, 1.0f / 2.2f), std::pow(e.g, 1.0f / 2.2f), std::pow(e.b, 1.0f / 2.2f)};
            yiq[(size_t)y * cellsW + x] = {0.299f * e.r + 0.587f * e.g + 0.114f * e.b, 0.5959f * e.r - 0.2746f * e.g - 0.3213f * e.b,
                                           0.2115f * e.r - 0.5227f * e.g + 0.3112f * e.b};
        }
    auto sig = [&](int x, int y) { return yiq[(size_t)y * cellsW + std::clamp(x, 0, cellsW - 1)]; };
    // Cable bandwidth (runtime.cpp MakeParams): blur sigma 0.45 source pixels per sample of the active line.
    static const double band[5][2] = {{0, 0}, {600, 300}, {440, 140}, {300, 110}, {240, 80}};
    const int cable = std::clamp(s.cable, 0, 4);
    const double cols = std::max(16.0, CableWidth(s, view.gameColumns, s.sourceLines));
    const float sy = band[cable][0] > 0 ? (float)(0.45 * cols / band[cable][0]) : 0.0f;
    const float sc = band[cable][1] > 0 ? (float)(0.45 * cols / band[cable][1]) : 0.0f;
    const float ghost = cable == 4 ? (float)std::max(2.0, std::floor(0.015 * cols + 0.5)) : 0.0f, ghostK = cable == 4 ? 0.12f : 0.0f;
    const float noise = cable == 4 ? 0.03f : 0.0f;
    const int composite = cable >= 3 ? std::clamp(s.composite, 0, 3) : 0;   // as runtime.cpp
    const float ring = std::clamp(s.ringing, 0.0f, 1.0f), gamma = std::clamp(s.gamma, 1.8f, 2.8f);
    const float black = std::clamp(s.blackLevel, 0.0f, 0.1f);
    double cm[3][3];
    TubeColorMatrix(s, cm);
    auto weight = [](float k, float sigma) { return sigma < 0.01f ? (k == 0.0f ? 1.0f : 0.0f) : std::exp(-k * k / (2.0f * sigma * sigma)); };
    const float sr = ring > 0.0f ? std::max(1.0f, sy * 1.5f) : 0.0f;
    const int r = std::min((int)std::ceil(2.5f * std::max(std::max(sy, sc), sr)), 6);
    Signal S;
    S.w = cellsW; S.h = cellsH;
    S.cells.resize((size_t)cellsW * cellsH);
    for (int y = 0; y < cellsH; ++y)
        for (int x = 0; x < cellsW; ++x) {
            float ySum = 0, yW = 0, rSum = 0, rW = 0, iSum = 0, qSum = 0, cW = 0;
            for (int k = -r; k <= r; ++k) {
                const V3 v = sig(x + k, y);
                const float wy = weight((float)k, sy), wc = weight((float)k, sc), wr = weight((float)k, sr);
                ySum += v.r * wy; yW += wy;
                iSum += v.g * wc; qSum += v.b * wc; cW += wc;
                rSum += v.r * wr; rW += wr;
            }
            float Y = ySum / yW;
            float I = iSum / cW, Q = qSum / cW;
            if (composite) {   // real composite: the TV's decoding replaces the cable's blur
                struct Row { const std::vector<V3>* yiq; int w, y; } ctx{&yiq, cellsW, y};
                float c[3];
                CompositeDecode([](const void* p, int k, float out[3]) {
                    const Row& r = *(const Row*)p;
                    const V3 v = (*r.yiq)[(size_t)r.y * r.w + std::clamp(k, 0, r.w - 1)];
                    out[0] = v.r; out[1] = v.g; out[2] = v.b;
                }, &ctx, x, y, 0, composite, cols, c);
                Y = c[0]; I = c[1]; Q = c[2];
            }
            if (ring > 0.0f) Y += ring * (Y - rSum / rW);
            if (ghostK > 0.0f) Y = Y + (sig(x - (int)ghost, y).r - Y) * ghostK;
            if (noise > 0.0f) Y += noise * (Hash((float)x, (float)y) - 0.5f);
            const float e[3] = {Y + 0.956f * I + 0.619f * Q, Y - 0.272f * I - 0.647f * Q, Y - 1.106f * I + 1.703f * Q};
            float light[3];
            for (int i = 0; i < 3; ++i) light[i] = std::pow(black + (1.0f - black) * std::max(e[i], 0.0f), gamma);
            float o[3];
            for (int i = 0; i < 3; ++i)
                o[i] = std::max(0.0f, (float)(cm[i][0] * light[0] + cm[i][1] * light[1] + cm[i][2] * light[2]));
            S.cells[(size_t)y * cellsW + x] = {o[0], o[1], o[2]};
        }

    // ---- CRT pass (crt.frag)
    const float scanStrength = s.scanStrength, beamMin = s.beamMin, beamMax = std::max(s.beamMax, s.beamMin);
    const float blur = s.blur, glow = std::clamp(s.glow, 0.0f, 0.5f), brightness = s.brightness;
    const float maskStrength = s.maskStrength, maskHighlights = s.maskHighlights;
    const bool maskSoft = s.maskSoft && s.mask == 1;
    const int maskType = std::clamp(s.mask, 0, 3);
    int maskW = s.maskSize;
    if (!ValidMaskSize(maskW)) maskW = 3;
    const bool bgr = s.maskBgr, decimate = s.decimateX;
    const float lineToPixel = 1.0f;   // square cells: (outH / srcH) / (outW / srcW)
    auto fetch = [&](float x, int line) { return S.At((int)std::floor(std::clamp(x, 0.5f, srcW - 0.5f)), line); };
    auto spotSigma = [&](V3 c) {
        float sg = (beamMin + (beamMax - beamMin) * std::clamp(MaxC(c), 0.0f, 1.0f)) * lineToPixel;
        if (decimate) sg *= 0.6f;
        return std::clamp(std::sqrt(sg * sg + 0.5f * blur), 0.04f, 0.6f);
    };
    auto lineColor = [&](int line, float u) {
        const float x = u * srcW, j0 = std::floor(x - 0.5f) - 1.0f;
        V3 sum;
        for (int k = 0; k < 4; ++k) {
            const float j = j0 + (float)k;
            const V3 c = fetch(j + 0.5f, line);
            const float kk = 0.4472136f / spotSigma(c);
            sum = sum + c * (Smoothstep(-1, 1, (j + 1.0f - x) * kk) - Smoothstep(-1, 1, (j - x) * kk));
        }
        return sum;
    };
    auto beam1 = [&](float c, float d, float h) {
        const float sigma = beamMin + (beamMax - beamMin) * std::clamp(c, 0.0f, 1.0f), k = 1.0f / (sigma * 1.41421356f);
        return c * (Erf((d + h) * k) - Erf((d - h) * k)) / (4.0f * h);
    };
    const float h = 0.5f * srcH / (float)H;
    const int stripe = maskW == 8 ? 2 : 1;   // 8 is the 4 pixel group drawn twice as wide (crt.frag)
    auto stripes = [&](int i) -> V3 {
        if (maskW == 8) i /= 2;
        if (maskW == 2) return i == 0 ? V3{1, 0, 1} : V3{0, 1, 0};
        if (maskW == 3) return {(float)(i == 0), (float)(i == 1), (float)(i == 2)};
        if (maskW == 4 || maskW == 8) return i == 0 ? V3{1, 0, 0} : i == 1 ? V3{1, 1, 0} : i == 2 ? V3{0, 1, 1} : V3{0, 0, 1};
        return {(float)(i < 2), (float)(i >= 2 && i < 4), (float)(i >= 4)};
    };
    auto blurAt = [&](float cx, float cy) {
        V3 sum;
        float wsum = 0;
        for (int j = 0; j < 4; ++j)
            for (int i = 0; i < 4; ++i) {
                const float ox = (float)(i * 2 - 3), oy = (float)(j * 2 - 3), w = std::exp(-(ox * ox + oy * oy) / 12.0f);
                sum = sum + S.Linear(std::clamp(cx + ox, 0.5f, srcW - 0.5f), std::clamp(cy + oy, 0.5f, srcH - 0.5f)) * w;
                wsum += w;
            }
        return sum * (1.0f / wsum);
    };

    // Work done once, not per pixel: every line's color at every screen column, the beam's light by color (a table
    // per screen row and neighbor line), and the glow at every cell (read back bilinearly).
    std::vector<V3> lineCols((size_t)cellsH * W);
    for (int line = 0; line < cellsH; ++line)
        for (int px = 0; px < W; ++px) lineCols[(size_t)line * W + px] = lineColor(line, ((float)px + 0.5f) / (float)W);
    Signal G;
    if (glow > 0.0f) {
        G.w = cellsW; G.h = cellsH;
        G.cells.resize(S.cells.size());
        for (int y = 0; y < cellsH; ++y)
            for (int x = 0; x < cellsW; ++x) G.cells[(size_t)y * cellsW + x] = blurAt((float)x + 0.5f, (float)y + 0.5f);
    }
    constexpr int kSteps = 256;   // beam table: light of a line of level c (0..1 in kSteps steps) at this row
    std::vector<float> beamTable(3 * (kSteps + 1));
    auto beamLookup = [&](const float* t, float c) {
        if (c >= 1.0f) return t[kSteps] * c;   // levels above white: the beam stops widening (as in beam()), light scales
        const float x = std::max(0.0f, c) * kSteps;
        const int i = std::min(kSteps - 1, (int)x);
        return t[i] + (t[i + 1] - t[i]) * (x - (float)i);
    };

    static const SrgbBytes enc;
    for (int py = 0; py < H; ++py) {
        const float p_y = ((float)py + 0.5f) / (float)H, ys = p_y * srcH;
        const int li = (int)std::floor(ys);
        const float f = ys - (float)li - 0.5f;
        for (int k = -1; k <= 1; ++k)
            for (int i = 0; i <= kSteps; ++i) beamTable[(size_t)(k + 1) * (kSteps + 1) + i] = beam1((float)i / kSteps, f - (float)k, h);
        for (int px = 0; px < W; ++px) {
            const float u = ((float)px + 0.5f) / (float)W;
            const V3 b0 = lineCols[(size_t)li * W + px];
            V3 scan;
            for (int k = -1; k <= 1; ++k) {
                const int line = li + k;
                if (line < 0 || (float)line > srcH - 1.0f) continue;
                const V3 c = lineCols[(size_t)line * W + px];
                const float* t = &beamTable[(size_t)(k + 1) * (kSteps + 1)];
                scan = scan + V3{beamLookup(t, c.r), beamLookup(t, c.g), beamLookup(t, c.b)};
            }
            V3 col = Mix(b0, scan, scanStrength);

            float top = brightness;
            if (maskType != 0 && maskStrength > 0.0f) {
                int mx = px + 5040;
                const int my = py + 5040;
                float avg = (maskW == 2 || maskW == 4 || maskW == 8) ? 0.5f : 1.0f / 3.0f;
                if (maskType == 3) {
                    const int dh = maskW <= 3 ? 1 : maskW == 8 ? 3 : 2;
                    mx += ((my / dh) & 1) * (maskW / 2);
                }
                int i = mx % maskW;
                if (bgr) i = maskW - 1 - i;
                V3 m = stripes(i);
                V3 mSoft = m;
                if (maskSoft) mSoft = m * 0.5f + (stripes((i + maskW - stripe) % maskW) + stripes((i + stripe) % maskW)) * 0.25f;
                if (maskType == 2) {
                    const int hh = std::max(4, maskW + 1), off = ((mx / maskW) & 1) * (hh / 2);
                    if ((my + off) % hh == hh - 1) m = V3{};
                    avg *= (float)(hh - 1) / (float)hh;
                }
                // Per color, as crt.frag (spatial redistribution).
                const float softPeak = !maskSoft ? 1.0f : maskW >= 4 ? 0.75f : 0.5f;
                auto fit = [&](float c, float mc, float ms) {
                    return MaskedChannelSoft(c, mc, ms, softPeak, maskStrength, maskHighlights, avg);
                };
                col = V3{fit(col.r, m.r, mSoft.r), fit(col.g, m.g, mSoft.g), fit(col.b, m.b, mSoft.b)};
                const float sHigh = maskStrength * maskHighlights;
                top *= 1.0f / (1.0f - sHigh + sHigh * avg);
            }
            if (glow > 0.0f) col = Mix(col, G.Linear(u * srcW, p_y * srcH), glow);
            col = col * brightness;
            const float peak = MaxC(col);
            if (top > 1.0001f && peak > 0.7f) {
                const float n = (top - 0.7f) / 0.3f, t = std::clamp((peak - 0.7f) / (top - 0.7f), 0.0f, 1.0f);
                col = col * ((0.7f + 0.3f * (1.0f - std::pow(1.0f - t, n))) / peak);
            }
            out[(size_t)py * W + px] = enc(col.r) << 16 | enc(col.g) << 8 | enc(col.b);
        }
    }
}

SampleInset MakeSampleInset(const std::vector<uint32_t>& sample, int sampleW, int sampleH, int width) {
    SampleInset in;
    in.width = width;
    in.w = std::max(1, (width + 3) / 4);
    in.h = std::max(1, (sampleH + 3) / 4);
    in.x = std::clamp((int)(sampleW * 0.30) - in.w / 2, 0, std::max(0, sampleW - in.w));
    in.y = std::clamp(sampleH / 2 - in.h / 2, 0, std::max(0, sampleH - in.h));
    in.px.resize((size_t)width * sampleH);
    for (int y = 0; y < sampleH; ++y)
        for (int x = 0; x < width; ++x)
            in.px[(size_t)y * width + x] = sample[(size_t)std::min(sampleH - 1, in.y + y / 4) * sampleW + std::min(sampleW - 1, in.x + x / 4)];
    return in;
}

}  // namespace phosphor
