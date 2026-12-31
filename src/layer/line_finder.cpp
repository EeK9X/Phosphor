#include "line_finder.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "runtime.h"

namespace phosphor::rt {

void LineFinder::Add(const uint8_t* levels, uint32_t n) {
    if (n != n_) *this = LineFinder{};
    if (Full()) return;
    // Bars as the Auto shape sees them; a dark scene only makes them look wider, so the narrowest counts.
    const int bar = BarFinder::Bar(levels, n);
    if (bar >= 0) bar_ = pictures_.empty() || n_ == 0 ? (uint32_t)bar : std::min(bar_, (uint32_t)bar);
    else if (n_ == 0) bar_ = n;
    n_ = n;
    // Strong edges count alike (at most 40 a column), so one bright shape doesn't outweigh the rest. Changes this small
    // come from shading and noise.
    std::vector<uint8_t> change(n, 0);
    for (uint32_t y = 1; y < n; ++y) {
        int sum = 0;
        for (uint32_t i = 0; i < kProbeLines; ++i) {
            const uint8_t* v = levels + (size_t)i * n + y;
            const int d = std::abs(v[0] - v[-1]);
            if (d > 4) sum += std::min(d, 40);
        }
        change[y] = (uint8_t)std::min(sum * 255 / (40 * (int)kProbeLines), 255);
    }
    pictures_.push_back(std::move(change));
}

bool LineFinder::Step() {
    if (next_ >= pictures_.size()) return true;
    const uint32_t from = bar_ * 2 < n_ ? bar_ : 0, len = n_ - 2 * from;
    const int top = std::min<int>(kLinesMax, (int)(len / 1.8));   // a line needs almost two rows to be seen
    if (power_.empty()) power_.assign((size_t)std::max(top, 0) + 1, 0.0);
    const uint8_t* e = pictures_[next_].data() + from;
    double all = 0;
    for (uint32_t y = 0; y < len; ++y) all += e[y];
    if (all > 0) {
        total_ += all * all;
        // Goertzel: each count's Fourier component with one multiplication a row, eight counts at a time
        constexpr int kAtOnce = 8;
        for (int first = 8; first <= top; first += kAtOnce) {
            double k[kAtOnce], a[kAtOnce] = {}, b[kAtOnce] = {};
            for (int i = 0; i < kAtOnce; ++i) k[i] = 2.0 * std::cos(6.283185307179586 * (first + i) / len);
            for (uint32_t y = 0; y < len; ++y)
                for (int i = 0; i < kAtOnce; ++i) {
                    const double c = e[y] + k[i] * a[i] - b[i];
                    b[i] = a[i];
                    a[i] = c;
                }
            for (int i = 0; i < kAtOnce && first + i <= top; ++i) power_[first + i] += a[i] * a[i] + b[i] * b[i] - k[i] * a[i] * b[i];
        }
    }
    return ++next_ >= pictures_.size();
}

LineAnswer LineFinder::Answer() const {
    LineAnswer r;
    if (total_ <= 0 || (int)power_.size() <= kLinesMin) return r;
    if (bar_ * 2 >= n_) return r;   // too dark to tell the picture from its bars
    const int top = (int)power_.size() - 1;
    auto at = [&](int n) { return n < 8 || n > top ? 0.0 : std::sqrt(power_[n] / total_); };
    auto peak = [&](int n) {
        for (int d = 1; d <= 3; ++d)   // not 0: 32-bit code may round the same value twice, once each way
            if (at(n + d) > at(n) || at(n - d) > at(n)) return false;
        return true;
    };
    double best = 0, low = 0;
    for (int n = kLinesMin; n <= top; ++n) best = std::max(best, at(n));
    r.strength = (float)best;
    if (best < 0.4) return r;
    // Twice and three times the count fit as well where every line has a whole number of rows: the smallest is it.
    int lines = 0;
    for (int n = kLinesMin; n <= top && !lines; ++n)
        if (at(n) >= 0.6 * best && peak(n)) lines = n;
    if (!lines) return r;
    // Menus and grids repeat too, in far fewer rows: a rhythm as strong below the smallest count is one of those.
    for (int n = 8; n < kLinesMin - 3; ++n) low = std::max(low, at(n));
    if (low > 0.85 * at(lines)) return r;
    r.lines = lines;
    r.bars = bar_ > 0;
    // A second, finer rhythm: text or menus drawn at another size. Not twice or three times the lines (nor those counts
    // folded back at the screen's own rows, where uneven line heights show up), and not the tiles the picture is built
    // of, which show as strongly at the distance to one of these.
    const int rows = (int)(n_ - 2 * bar_);
    double second = 0.2;
    for (int n = lines * 5 / 4; n <= top; ++n) {
        if (at(n) <= second || !peak(n)) continue;
        bool own = true;
        for (int k = 1; k <= 12 && own; ++k) {
            const int m = k * lines % rows;
            for (int off : {std::abs(n - m), std::abs(n - (rows - m))})
                if (off <= 6 || (k <= 3 && at(n) < 2.5 * at(off))) own = false;
        }
        if (!own) continue;
        second = at(n);
        r.finer = n;
    }
    return r;
}

}  // namespace phosphor::rt
