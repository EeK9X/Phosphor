#include "look.h"

#include <algorithm>
#include <cmath>

namespace phosphor {
namespace {

M3 Inverse(const M3& a) {
    const auto& m = a.m;
    double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                 m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    M3 r{};
    r.m[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) / det;
    r.m[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / det;
    r.m[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / det;
    r.m[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) / det;
    r.m[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / det;
    r.m[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / det;
    r.m[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) / det;
    r.m[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / det;
    r.m[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / det;
    return r;
}

// RGB -> XYZ for a set of primaries (x, y of red, green, blue) with a D65 white.
M3 RgbToXyz(const double p[6]) {
    const double wx = 0.3127, wy = 0.3290;
    M3 P{};
    for (int c = 0; c < 3; ++c) {
        const double x = p[2 * c], y = p[2 * c + 1];
        P.m[0][c] = x / y;
        P.m[1][c] = 1.0;
        P.m[2][c] = (1.0 - x - y) / y;
    }
    const double W[3] = {wx / wy, 1.0, (1.0 - wx - wy) / wy};
    M3 inv = Inverse(P);
    double S[3];
    for (int i = 0; i < 3; ++i) S[i] = inv.m[i][0] * W[0] + inv.m[i][1] * W[1] + inv.m[i][2] * W[2];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) P.m[r][c] *= S[c];
    return P;
}

// Linear Rec.709 RGB of a white of the given color temperature (CIE daylight locus).
void WhiteRgb(double kelvin, double out[3]) {
    const double t = kelvin;
    const double x = t <= 7000.0 ? -4.6070e9 / (t * t * t) + 2.9678e6 / (t * t) + 0.09911e3 / t + 0.244063
                                 : -2.0064e9 / (t * t * t) + 1.9018e6 / (t * t) + 0.24748e3 / t + 0.237040;
    const double y = -3.0 * x * x + 2.87 * x - 0.275;
    const double X = x / y, Z = (1.0 - x - y) / y;
    static const double p709[6] = {0.64, 0.33, 0.30, 0.60, 0.15, 0.06};
    const M3 toRgb = Inverse(RgbToXyz(p709));
    for (int i = 0; i < 3; ++i) out[i] = toRgb.m[i][0] * X + toRgb.m[i][1] + toRgb.m[i][2] * Z;
}

M3 ColorMatrix(const Settings& st) {
    static const double prim[kPhosphorsCount][6] = {
        {0.64, 0.33, 0.30, 0.60, 0.15, 0.06},      // Rec.709 / sRGB
        {0.630, 0.340, 0.310, 0.595, 0.155, 0.070}, // SMPTE-C
        {0.64, 0.33, 0.29, 0.60, 0.15, 0.06},       // EBU
        // NTSC-J (0.23): the P22 phosphors of Japanese TVs as listed with ARIB TR-B9 (the same set Dolphin's
        // NTSC-J color correction uses). Their bluish 9300 K white is the White point setting, not adapted back.
        {0.618, 0.350, 0.280, 0.605, 0.152, 0.063},
    };
    const int ph = std::clamp(st.phosphors, 0, kPhosphorsCount - 1);
    M3 m = Mul(Inverse(RgbToXyz(prim[0])), RgbToXyz(prim[ph]));
    // White point relative to 6500 K, scaled so no channel gains (no clipping).
    double w[3], w65[3];
    WhiteRgb(std::clamp((double)st.temperature, 4000.0, 25000.0), w);
    WhiteRgb(6500.0, w65);
    double g[3], top = 0.0;
    for (int i = 0; i < 3; ++i) { g[i] = w[i] / w65[i]; top = std::max(top, g[i]); }
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) m.m[i][j] *= g[i] / top;
    // Saturation around Rec.709 luma.
    const double L[3] = {0.2126, 0.7152, 0.0722};
    const double sat = std::clamp((double)st.saturation, 0.0, 2.0);
    M3 S{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) S.m[i][j] = (1.0 - sat) * L[j] + (i == j ? sat : 0.0);
    return Mul(S, m);
}

}  // namespace

void TubeColorMatrix(const Settings& st, double out[3][3]) {
    const M3 m = ColorMatrix(st);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) out[r][c] = m.m[r][c];
}

float MaskedChannel(float c, float m, float strength, float highlights, float avg) {
    return MaskedChannelSoft(c, m, m, 1.0f, strength, highlights, avg);
}

float MaskedChannelSoft(float c, float m, float mSoft, float softPeak, float strength, float highlights, float avg) {
    const float st = std::max(strength, 1e-4f);
    const float need = ((1.0f - st + st * avg) / std::max(c, 1e-4f) - (1.0f - st)) / st;   // highest peak that fits
    const float k = softPeak < 1.0f ? std::clamp((1.0f - need) / (1.0f - softPeak), 0.0f, 1.0f) * (1.0f - highlights) : 0.0f;
    const float mk = m + (mSoft - m) * k, peak = 1.0f + (softPeak - 1.0f) * k;
    const float fit =
        std::min(strength, std::max(0.0f, (1.0f - c) / std::max(1e-4f, 1.0f - avg - c * (1.0f - peak))));
    const float s = fit + (strength - fit) * highlights;
    return c * (1.0f + (mk - 1.0f) * s) / (1.0f - s + s * avg);
}

void CompositeDecode(YiqAt row, const void* ctx, int x, int line, int frame, int timing, double columns, float out[3]) {
    const double kTwoPi = 6.28318530717958647692;
    const double pc = columns / 170.667;   // source pixels per carrier cycle (signal.frag kCarrierCycles)
    const double step = timing == 2 ? 1.0 / 3.0 : timing == 3 ? 0.0 : 0.5;
    double phase0 = step * ((double)line + (double)(frame % 6));
    phase0 -= std::floor(phase0);
    const int reach = std::min((int)std::ceil(2.5 * pc) + 1, 12);
    const double x0 = x + 0.5;
    // Brightness: the composite signal averaged over exactly one carrier cycle, integrated pixel by pixel.
    const double lo = x0 - 0.5 * pc, hi = x0 + 0.5 * pc, k2 = pc / kTwoPi;
    double ySum = 0;
    for (int p = (int)std::floor(lo); p <= (int)std::floor(hi); ++p) {
        const double a = std::max(lo, (double)p), b = std::min(hi, (double)p + 1.0);
        if (b <= a) continue;
        float c[3];
        row(ctx, p, c);
        const double ta = kTwoPi * (a / pc + phase0), tb = kTwoPi * (b / pc + phase0);
        ySum += c[0] * (b - a) + c[1] * k2 * (std::sin(tb) - std::sin(ta)) - c[2] * k2 * (std::cos(tb) - std::cos(ta));
    }
    const double yW = pc;
    // Color: the signal times the carrier, smoothed over about two cycles, sampled eight times a cycle.
    const double h = pc / 8.0;
    const int n = 20;
    double iSum = 0, qSum = 0, cW = 0;
    for (int k = -n; k <= n; ++k) {
        const double d = k * h;
        const int p = std::clamp((int)std::floor(x0 + d) - x, -reach, reach);
        float c[3];
        row(ctx, x + p, c);
        const double theta = kTwoPi * ((x0 + d) / pc + phase0);
        const double ct = std::cos(theta), st = std::sin(theta);
        const double sig = c[0] + c[1] * ct + c[2] * st;
        const double wc = std::exp(-0.5 * (d / pc) * (d / pc));
        iSum += sig * 2.0 * ct * wc; qSum += sig * 2.0 * st * wc; cW += wc;
    }
    out[0] = (float)(ySum / yW);
    out[1] = (float)(iSum / cW);
    out[2] = (float)(qSum / cW);
}

void BlendDither(LightAt at, const void* ctx, int x, int y, float out[3]) {
    struct Rgb { float v[3]; };
    auto dot = [&](int dx, int dy) {
        Rgb c;
        at(ctx, x + dx, y + dy, c.v);
        for (float& v : c.v) v = std::sqrt(std::max(v, 0.0f));
        return c;
    };
    auto distance = [](const Rgb& a, const Rgb& b) {
        float d = 0;
        for (int i = 0; i < 3; ++i) d += (a.v[i] - b.v[i]) * (a.v[i] - b.v[i]);
        return d;
    };
    auto smooth = [](float lo, float hi, int v) {
        const float t = std::clamp(((float)v - lo) / (hi - lo), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    at(ctx, x, y, out);
    const Rgb own = dot(0, 0);
    Rgb bestOther{};
    float best = 0, bestLimit = 0;
    bool checker = false;
    for (int side = -1; side <= 1; side += 2) {
        const Rgb other = dot(side, 0);
        const float limit = 0.25f * distance(own, other);
        if (best >= 1.0f || limit < 1e-4f) continue;
        struct Bits { int same, swapped; };
        auto rowBits = [&](int dy) {
            Bits b{0, 0};
            for (int i = 0; i < 7; ++i) {
                const Rgb c = dot(i - 3, dy);
                const int isOwn = distance(c, own) < limit ? 1 << i : 0, isOther = distance(c, other) < limit ? 1 << i : 0;
                b.same |= i & 1 ? isOwn : isOther;
                b.swapped |= i & 1 ? isOther : isOwn;
            }
            return b;
        };
        const int row = rowBits(0).same;
        const int three = (row & 28) == 28 ? 28 : (row & 56) == 56 ? 56 : 14;
        if ((row & three) != three) continue;
        int squares = 0, tall = 1;
        for (int dir = -1; dir <= 1; dir += 2) {
            int before = row, square = 12;
            bool column = true;
            for (int j = 1; j <= 12 && (j <= 4 || column); ++j) {
                const Bits b = rowBits(dir * j);
                column = column && (b.same & three) == three;
                if (column) ++tall;
                if (j > 4) continue;
                const int now = j & 1 ? b.swapped : b.same;
                int both = now & before;
                both &= both >> 1;
                square &= both;
                for (int i = 0; i < 5; ++i) square |= both & (square << 1 | square >> 1);
                squares += __builtin_popcount((unsigned)square);
                before = now;
            }
        }
        float sure = smooth(4, 9, squares);
        const bool isChecker = sure > 0;
        if (!isChecker && tall > 8) {
            int wide = 1;
            for (int dir = -1; dir <= 1; dir += 2)
                for (int i = 1; i <= 5 && distance(dot(dir * i, 0), i & 1 ? other : own) < limit; ++i) ++wide;
            if (wide >= 6) sure = smooth(8, 16, tall);
        }
        if (sure > best) { best = sure; bestLimit = limit; bestOther = other; checker = isChecker; }
    }
    if (best <= 0) return;
    static const int kNext[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
    float sum[3] = {}, n = 0;
    for (int k = 0; k < (checker ? 4 : 2); ++k) {
        const Rgb c = dot(kNext[k][0], kNext[k][1]);
        if (distance(c, bestOther) >= bestLimit) continue;
        for (int i = 0; i < 3; ++i) sum[i] += c.v[i] * c.v[i];
        n += 1;
    }
    for (int i = 0; i < 3; ++i) out[i] += (0.5f * (own.v[i] * own.v[i] + sum[i] / std::max(n, 1.0f)) - out[i]) * best;
}

}  // namespace phosphor
