#include "line_finder.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numeric>

#include "runtime.h"

namespace phosphor::rt {

namespace {
// Calls row(y) for each row a grid's line starts on; soft: and for the row next to it the blend may be in.
template <typename F>
void GridRows(const LineGrid& g, int n, bool soft, F row) {
    int last = 0;
    for (int k = 0; k <= g.lines; ++k) {
        const double edge = g.offset + k * g.pitch - 0.5;      // in row centers
        const int y = (int)std::ceil(edge - 1e-6);
        const double part = edge - std::floor(edge);
        const bool whole = part < 1e-3 || part > 1 - 1e-3;
        for (int at = y - (soft && (whole || part <= 0.5)); at <= y + (soft && (whole || part > 0.5)); ++at)
            if (at > last && at < n) row(last = at);
    }
}
constexpr double kClear = 0.8;       // the fit that leaves no doubt
constexpr double kAlike = 0.06;      // fits closer than this can't be told apart
constexpr int kDark = 12;
double Sum(const std::vector<float>& rows) { return std::accumulate(rows.begin(), rows.end(), 0.0); }
// The screen's black and the picture's first line differ: that says nothing about its lines.
void ClearBorders(std::vector<float>& rows, int before, int after) {
    const int n = (int)rows.size();
    if (before) rows[before] = rows[before + 1] = 0;
    if (after) rows[n - after] = rows[n - after - 1] = 0;
}
}  // namespace

void AddChanges(const uint8_t* levels, uint32_t n, std::vector<float>& rows) {
    rows.resize(n);
    // Strong edges count alike (at most 40 a column), so one bright shape doesn't outweigh the rest. Changes this small
    // come from shading and noise.
    for (uint32_t i = 0; i < kProbeLines; ++i) {
        const uint8_t* v = levels + (size_t)i * n;
        for (uint32_t y = 1; y < n; ++y) {
            const int d = std::abs(v[y] - v[y - 1]);
            if (d > 4) rows[y] += (float)std::min(d, 40);
        }
    }
}

double GridFit(const std::vector<float>& rows, double all, const LineGrid& g, bool soft) {
    double on = 0;
    int count = 0;
    if (all <= 0 || (soft && g.pitch < 4)) return 0;
    GridRows(g, (int)rows.size(), soft, [&](int y) { on += rows[y]; ++count; });
    const double chance = (double)count / rows.size();
    return chance < 1 ? (on / all - chance) / (1 - chance) : 0;
}

void GridSearch::Start(std::vector<float> rows, uint32_t before, uint32_t after, double fit, int from, bool part) {
    rows_ = std::move(rows);
    before_ = before;
    after_ = after;
    all_ = Sum(rows_);
    needed_ = fit;
    from_ = next_ = from;
    soft_ = false;
    result_ = {};
    tried_.clear();
    // Too few changes, or all in one part of the picture, fit many grids.
    float most = 0;
    for (float v : rows_) most = std::max(most, v);
    int changes = 0, first = -1, last = 0;
    for (int y = 0; y < (int)rows_.size(); ++y)
        if (rows_[y] > most * 0.02f) {
            ++changes;
            if (first < 0) first = y;
            last = y;
        }
    if (changes < 16 || (!part && (last - first) * 5 < (int)(rows_.size() - before_ - after_) * 2)) next_ = kLinesMax + 1;
}

bool GridSearch::Step() {
    if (!Running()) return true;
    const int n = (int)rows_.size();
    const double high = n - (double)before_ - after_;
    const int top = std::min(kLinesMax, (int)(high / 2));   // a line needs two rows to be seen
    for (int i = 0; i < kAtOnce && next_ <= top; ++i, ++next_) {
        LineGrid g{next_, high / next_, (double)before_, 0};
        g.fit = GridFit(rows_, all_, g, soft_);
        // Lines of uneven height: a game that enlarges its picture itself may round every start up, or every one down, where
        // a graphics card takes the nearest row. About half of them are on this grid then.
        if (!soft_ && g.fit > 0.2 && g.fit < 0.95 && std::fmod(high, next_) != 0)
            for (const double shift : {0.5, -0.499}) {
                LineGrid other{next_, g.pitch, before_ + shift, 0};
                other.fit = GridFit(rows_, all_, other, false);
                if (other.fit > g.fit) g = other;
            }
        // A game that gives every line the same number of rows may leave bars too thin to see (239 lines of 6 rows are 3
        // short of a 1440-row screen on each side).
        const int rows = n / next_, over = (n - rows * next_) / 2;
        if (!before_ && !after_ && rows >= 2 && over > 0 && over < rows && over * 100 < n) {
            LineGrid whole{next_, (double)rows, (double)over, 0};
            whole.fit = GridFit(rows_, all_, whole, soft_);
            if (whole.fit > g.fit) g = whole;
        }
        tried_.push_back(g);
    }
    if (next_ <= top) return false;
    Finish();
    if (!result_.lines && !soft_ && !tried_.empty()) {
        soft_ = true;
        next_ = from_;
        needed_ = std::max(needed_, kClear);
        tried_.clear();
        return false;
    }
    next_ = 0;
    return true;
}

void GridSearch::Finish() {
    double best = 0;
    for (const LineGrid& g : tried_) best = std::max(best, g.fit);
    if (best < needed_) return;
    const int pitch3 = (int)((rows_.size() - before_ - after_) / 3);
    for (const LineGrid& g : tried_) {
        if (!result_.lines) {
            // Lines under three rows high come close to any picture, so they have to fit without a doubt.
            if (g.fit >= best - 0.02 && (g.lines <= pitch3 || g.fit >= 0.9)) result_ = g;
        } else if (g.lines < result_.lines * 1.3 && g.fit >= result_.fit - kAlike) {
            result_ = {};   // two counts that close fit as well: can't tell
            return;
        }
    }
}

void Borders::Add(const uint8_t* levels, uint32_t n) {
    int a[kProbeLines], b[kProbeLines];
    for (uint32_t i = 0; i < kProbeLines; ++i) {
        const uint8_t* v = levels + (size_t)i * n;
        a[i] = b[i] = 0;
        while (a[i] < (int)n && v[a[i]] <= kDark) ++a[i];
        if (a[i] == (int)n) continue;
        while (v[n - 1 - b[i]] <= kDark) ++b[i];
        if (before >= 0 && (a[i] < before - 1 || b[i] < after - 1)) straight = 0;   // the picture is larger than it looked
        before = before < 0 ? a[i] : std::min(before, a[i]);
        after = after < 0 ? b[i] : std::min(after, b[i]);
    }
    for (uint32_t i = 0; i < kProbeLines; ++i) {
        if (a[i] == (int)n) continue;
        ++lit;
        straight += a[i] <= before + 1 && b[i] <= after + 1;
    }
}

void LineFinder::Add(const uint8_t* levels, uint32_t n) {
    if (n != rows_.size()) *this = LineFinder{};
    if (Full()) return;
    AddChanges(levels, n, rows_);
    borders_.Add(levels, n);
    ++pictures_;
}

bool LineFinder::Step() {
    if (done_) return true;
    if (!search_.Running() && !finer_) {
        if (!borders_.Sure((uint32_t)rows_.size())) return done_ = true;   // text on black, or too dark to tell the picture from its bars
        ClearBorders(rows_, borders_.Before(), borders_.After());
        search_.Start(rows_, borders_.Before(), borders_.After(), 0.6);
    }
    if (!search_.Step()) return false;
    const LineGrid g = search_.Result();
    if (!finer_) {
        main_ = g;
        answer_.strength = (float)g.fit;
        if (!g.lines) return done_ = true;
        answer_.lines = g.lines;
        answer_.grid = g;
        answer_.bars = g.offset >= 1;
        if (g.fit > 0.95) return done_ = true;
        // What isn't on those lines may be text or a map drawn finer.
        finer_ = true;
        std::vector<float> rest = rows_;
        GridRows(g, (int)rest.size(), g.pitch >= 4, [&](int y) { rest[y] = 0; });   // a blended row beside them too
        search_.Start(std::move(rest), borders_.Before(), borders_.After(), kClear, g.lines * 5 / 4, true);
        return false;
    }
    if (g.lines && g.lines % main_.lines) answer_.finer = g.lines;
    return done_ = true;
}

int DotsAcross(const LineAnswer& lines, const LineAnswer& width) {
    if (!lines.lines || !width.lines) return 0;
    const double high = lines.lines * lines.grid.pitch, wide = width.lines * width.grid.pitch;
    return width.lines == (int)(lines.lines * wide / high + 0.5) ? 0 : width.lines;
}

void LineTracker::Agree(const LineGrid& g, int needed) {
    const bool same = g.lines == next_.lines && std::abs(g.offset - next_.offset) < 1.5;
    agreed_ = same ? agreed_ + 1 : 1;
    next_ = g;
    if (agreed_ < needed) return;
    grid_ = g;
    next_ = {};
    agreed_ = wait_ = pause_ = 0;
}

void LineTracker::Look(const uint8_t* levels, uint32_t n) {
    if (n != n_) {
        *this = LineTracker{};
        n_ = n;
    }
    if (search_.Running()) return;
    Borders b;
    b.Add(levels, n);
    if (!b.Sure(n) || b.lit * 2 < (int)kProbeLines) {
        looks_.clear();
        next_ = {};
        agreed_ = 0;
        return;
    }
    if (b.Before() != before_ || b.After() != after_) looks_.clear();
    before_ = b.Before();
    after_ = b.After();
    std::vector<float> now;
    AddChanges(levels, n, now);
    ClearBorders(now, before_, after_);
    looks_.push_back(std::move(now));
    if (looks_.size() > kLooks) looks_.erase(looks_.begin());
    std::vector<float> sum = looks_[0];
    for (size_t i = 1; i < looks_.size(); ++i)
        for (uint32_t y = 0; y < n; ++y) sum[y] += looks_[i][y];

    double all = Sum(sum);
    const auto fit = [&](const LineGrid& g) {
        const double at = g.offset * 100 < n ? 0 : g.offset;   // thin bars aren't in before_
        return std::abs(at - before_) < 1.5 ? std::max(GridFit(sum, all, g, false), GridFit(sum, all, g, true)) : 0;
    };
    if (grid_.lines && fit(grid_) >= 0.92) {
        // A picture with half the lines fits too (a game back from 480 to 240): wait longer, a calm scene may look like it.
        for (int k : {3, 2}) {
            LineGrid g = grid_;
            g.lines /= k;
            g.pitch *= k;
            if (grid_.lines % k || g.lines < GridSearch::kLinesMin || GridFit(sum, all, g, false) < 0.95) continue;
            return Agree(g, kAgreeFewer);
        }
        next_ = {};
        agreed_ = wait_ = pause_ = 0;
        fits_ = true;
        return;
    }
    if (fits_) {   // the picture changed: what it looked like before doesn't count any more
        fits_ = false;
        looks_.erase(looks_.begin(), looks_.end() - 1);
        sum = looks_[0];
        all = Sum(sum);
    }
    if (next_.lines && fit(next_) >= kClear) return Agree(next_, kAgree);
    next_ = {};
    agreed_ = 0;
    if (wait_ > 0) return void(--wait_);
    search_.Start(std::move(sum), before_, after_, kClear);
    pause_ = std::min(pause_ ? pause_ * 2 : 2, 30);   // a smoothed picture never fits: about one search every two seconds
    wait_ = pause_;
}

void LineTracker::Step() {
    if (!search_.Running() || !search_.Step()) return;
    if (const LineGrid g = search_.Result(); g.lines) {
        wait_ = 0;
        Agree(g, kAgree);
    }
}

}  // namespace phosphor::rt
