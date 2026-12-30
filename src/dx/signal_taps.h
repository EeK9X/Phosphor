#pragma once
// Direct3D 9's cable and real composite (signal_sm3.hlsl): how much each dot around the one drawn adds to its brightness and
// color. signal.frag works its sums out dot by dot; shader model 3.0 is too small for that. But every one of them is linear
// in the dots, and once the carrier's phase at the dot drawn is taken out, the shares depend only on how far away a dot is.
// So they are worked out here, once a frame. No Windows types: sm3check shares it (P is either's SignalParams).

#include <algorithm>
#include <cmath>

namespace phosphor::dx {

constexpr double kCarrierCycles = 170.667;   // signal.frag kCarrierCycles
constexpr int kMaxReach = 12;                // signal.frag kCompositeReach

template <typename P>
bool RealComposite(const P& p) { return (p.composite & 3) != 0; }

// Dots the cable filter reads on each side (signal.frag main's r).
template <typename P>
int FilterReach(const P& p) {
    const float ringing = p.row1[3] > 0.0f ? std::max(1.0f, p.cable[0] * 1.5f) : 0.0f;
    return (int)std::min(6.0f, std::ceil(2.5f * std::max({p.cable[0], p.cable[1], ringing})));
}

// Dots to read on each side in all. Real composite replaces the cable's blur, which then counts for the ringing only.
template <typename P>
int SignalReach(const P& p) {
    if (!RealComposite(p)) return FilterReach(p);
    const int real = std::min((int)std::ceil(2.5 * p.srcW / kCarrierCycles) + 1, kMaxReach);
    return p.row1[3] > 0.0f ? std::max(real, FilterReach(p)) : real;
}

// Registers c5 and up. c5: the carrier's phase (turns per line, first line, turns per dot). Then, for the dot itself and each
// distance from it: Y's shares (brightness, color window's cosine and sine) and the plain share of I and Q; with real composite
// one more, for I and Q (brightness window's cosine and sine, color window's at twice the carrier). They are the right side's;
// the left side's are the same but for the sines' sign. Returns how many registers.
constexpr int kTapRegs = 1 + 2 * (kMaxReach + 1);
template <typename P>
int SignalTaps(const P& p, float (&out)[kTapRegs][4]) {
    const int reach = SignalReach(p), perDot = RealComposite(p) ? 2 : 1, count = 1 + perDot * (reach + 1);
    const double turn = 6.283185307179586, ring = p.row1[3];
    for (int i = 0; i < count; ++i) std::fill(out[i], out[i] + 4, 0.0f);
    float left[8] = {};   // not kept
    const auto tap = [&](double x) {
        const int k = std::min((int)std::floor(x + 0.5), reach);
        return k < 0 ? left : &out[1 + perDot * k][0];
    };
    // A bell curve over the filter's dots that adds up to `total`, into one place of every dot.
    const auto bell = [&](double sigma, double total, int place) {
        const int r = FilterReach(p);
        const auto weight = [&](int k) { return sigma < 0.01 ? (k == 0 ? 1.0 : 0.0) : std::exp(-k * k / (2.0 * sigma * sigma)); };
        double sum = 0.0;
        for (int k = -r; k <= r; ++k) sum += weight(k);
        for (int k = -r; k <= r; ++k) tap(k)[place] += (float)(total * weight(k) / sum);
    };
    if (ring > 0.0) bell(std::max(1.0f, p.cable[0] * 1.5f), -ring, 0);   // overshoot on both sides of an edge
    if (!RealComposite(p)) {
        bell(p.cable[0], 1.0 + ring, 0);
        bell(p.cable[1], 1.0, 3);
        return count;
    }
    const int timing = p.composite & 3;
    const double pc = p.srcW / kCarrierCycles;   // dots per carrier cycle
    out[0][0] = timing == 2 ? 1.0f / 3.0f : timing == 3 ? 0.0f : 0.5f;
    out[0][1] = (float)(p.frame % 6);
    out[0][2] = (float)(1.0 / pc);
    // Brightness: averaged over one cycle, exactly.
    for (int k = -kMaxReach; k <= kMaxReach; ++k) {
        const double a = std::max(-0.5 * pc, k - 0.5), b = std::min(0.5 * pc, k + 0.5);
        if (b <= a) continue;
        float* t = tap(k);
        t[0] += (float)((1.0 + ring) * (b - a) / pc);
        t[4] += (float)((1.0 + ring) * (std::sin(turn * b / pc) - std::sin(turn * a / pc)) / turn);
        t[5] += (float)((1.0 + ring) * (std::cos(turn * a / pc) - std::cos(turn * b / pc)) / turn);
    }
    // Color: smoothed over about two cycles, eight samples a cycle.
    double sum = 0.0;
    for (int k = -20; k <= 20; ++k) sum += std::exp(-0.5 * (k / 8.0) * (k / 8.0));
    for (int k = -20; k <= 20; ++k) {
        const double w = std::exp(-0.5 * (k / 8.0) * (k / 8.0)) / sum, angle = turn * k / 8.0;
        float* t = tap(k * pc / 8.0);
        t[1] += (float)(w * std::cos(angle));
        t[2] += (float)(w * std::sin(angle));
        t[3] += (float)w;
        t[6] += (float)(w * std::cos(2.0 * angle));
        t[7] += (float)(w * std::sin(2.0 * angle));
    }
    return count;
}

}  // namespace phosphor::dx
