// "Find" beside Resolution: the lines a game draws, from made-up pictures. run.sh runs them natively and as a 32-bit
// Windows program too: there the numbers are rounded differently, and the first version named a wrong count (0.54).
#include "../../src/common/edit.h"
#include "../../src/common/version.h"
#include "../../src/layer/line_finder.h"
#include "../../src/layer/runtime.h"
#include "../dither_picture.h"
#include "check.h"

#include <algorithm>
#include <random>

using namespace phosphor;

namespace {
// A tile game's picture of any size in dots: flat tiles, tiles with detail, and big areas of one tile.
struct TileGame {
    int w, h;
    std::vector<uint8_t> dots;
    TileGame(int width, int height, unsigned seed, int scroll) : w(width), h(height), dots((size_t)width * height) {
        std::mt19937 r(seed);
        uint8_t tiles[16][64];
        for (int k = 0; k < 16; ++k) {
            const int base = 30 + r() % 200;
            for (uint8_t& d : tiles[k]) d = (uint8_t)(k < 5 || r() % 3 ? base : std::min(255, base + (int)(r() % 90) - 20));
        }
        std::vector<int> map((size_t)(w / 8 + 2) * (h / 8 + 4));
        int area = 0;
        for (int& m : map) {
            if (r() % 4 == 0) area = r() % 16;
            m = r() % 3 ? area : r() % 16;
        }
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int yy = y + scroll;
                dots[(size_t)y * w + x] = tiles[map[(size_t)(yy / 8) * (w / 8 + 2) + x / 8]][(yy % 8) * 8 + x % 8];
            }
    }
    double At(double x, double y, bool smooth) const {
        auto dot = [&](int a, int b) { return (double)dots[(size_t)std::clamp(b, 0, h - 1) * w + std::clamp(a, 0, w - 1)]; };
        if (!smooth) return dot((int)std::floor(x), (int)std::floor(y));
        const int ix = (int)std::floor(x - .5), iy = (int)std::floor(y - .5);
        const double fx = x - .5 - ix, fy = y - .5 - iy;
        return (dot(ix, iy) * (1 - fx) + dot(ix + 1, iy) * fx) * (1 - fy) + (dot(ix, iy + 1) * (1 - fx) + dot(ix + 1, iy + 1) * fx) * fy;
    }
};

// What "Find" says about that game, `lines` high, on a screen `rows` high. hud: lines of a finer part at the top left.
rt::LineAnswer FindLines(int lines, int rows, bool smooth = false, int bar = 0, int hud = 0, bool dark = false) {
    rt::LineFinder f;
    const int width = rows * 16 / 9, high = rows - 2 * bar;
    const double scale = (double)high / lines, hudScale = hud ? (double)high / hud : 1;
    const TileGame over(640, std::max(hud, 8), 99, 0);
    std::vector<uint8_t> cols((size_t)rows * 8);
    for (int k = 0; !f.Full(); ++k) {
        const TileGame game((int)(width / scale) + 2, lines, 3, k / 3);
        for (int i = 0; i < 8; ++i) {
            const int x = std::clamp((2 * i + 1) * width / 16 + k * 37 % (width / 8) - width / 16, 0, width - 1);
            for (int y = 0; y < rows; ++y) {
                const int in = y - bar;
                double v = 0;
                if (in >= 0 && in < high)
                    v = hud && in < high * .35 && x < width * .6 ? over.At((x + .5) / hudScale, (in + .5) / hudScale, false)
                                                                 : game.At((x + .5) / scale, (in + .5) / scale, smooth);
                cols[(size_t)i * rows + y] = (uint8_t)std::clamp(dark ? v / 11 : v, 0., 255.);
            }
        }
        f.Add(cols.data(), rows);
    }
    while (!f.Step()) {}
    return f.Answer();
}
}  // namespace

TEST("Find: the lines a game draws, at any size on the screen") {
    for (int rows : {720, 1080, 2160})
        for (int lines : {144, 160, 217, 224, 240, 270, 360}) {
            if (rows < lines * 2) continue;
            const rt::LineAnswer a = FindLines(lines, rows);
            CHECK_EQ(a.lines, lines);
            CHECK_EQ(a.finer, 0);
            CHECK(!a.bars);
        }
}

TEST("Find: a smoothed picture gets no answer or the right one, and one as fine as the screen gets none") {
    for (int lines : {144, 217, 240, 360}) {
        const int found = FindLines(lines, 1080, true).lines;
        CHECK(found == 0 || found == lines);
    }
    CHECK_EQ(FindLines(1080, 1080).lines, 0);
}

TEST("Find: black bars, and a finer part of the picture") {
    const rt::LineAnswer bars = FindLines(240, 1080, false, 60);
    CHECK_EQ(bars.lines, 240);
    CHECK(bars.bars);
    const rt::LineAnswer hud = FindLines(217, 2160, false, 0, 360);
    CHECK_EQ(hud.lines, 217);
    CHECK_EQ(hud.finer, 360);
}

TEST("Find: a scene too dark to tell the bars gets no answer, and bars too thin to crop count as lines") {
    CHECK_EQ(FindLines(217, 2160, false, 72, 0, true).lines, 0);
    const rt::LineAnswer thin = FindLines(239, 1440, false, 3);
    CHECK_EQ(thin.lines, 239);   // six rows each leave three above and below
    CHECK_NEAR(thin.grid.offset, 3, 0.01);
}

TEST("Find: the same answer in every moment of a scrolling scene") {
    for (int start = 0; start < 32; ++start) {
        rt::LineFinder f;
        for (int k = 0; !f.Full(); ++k) {
            const std::vector<uint32_t> px = DitherPixels(1280, 720, 217, start + k, false);
            std::vector<uint8_t> cols(720 * 8);
            for (int i = 0; i < 8; ++i)
                for (int y = 0; y < 720; ++y) {
                    const uint32_t p = px[(size_t)y * 1280 + i * 160 + k * 37 % 160];
                    cols[(size_t)i * 720 + y] = (uint8_t)std::max({p & 255, p >> 8 & 255, p >> 16 & 255});
                }
            f.Add(cols.data(), 720);
        }
        while (!f.Step()) {}
        CHECK_EQ(f.Answer().lines, 217);
    }
}

// Eight columns of a tile game `lines` high on `rows` rows, its picture `k` frames on. light: 1 as drawn, 0 black.
std::vector<uint8_t> Columns(int lines, int rows, int k, double light = 1, bool smooth = false, double soft = 0) {
    static TileGame game(1, 1, 0, 0);
    static int seen[2] = {};
    if (seen[0] != lines || seen[1] != k / 3 % 24) game = TileGame(640, lines, 3, k / 3 % 24), seen[0] = lines, seen[1] = k / 3 % 24;
    const double scale = (double)rows / lines;
    std::vector<uint8_t> cols((size_t)rows * 8);
    for (int i = 0; i < 8; ++i)
        for (int y = 0; y < rows; ++y) {
            const double x = 20 + i * 70 + k * 5 % 60, at = (y + .5) / scale, edge = std::round(at);
            double v = game.At(x, at, smooth);
            if (soft > 0 && edge > 0 && edge < lines && std::abs(at - edge) * scale < .499)   // one blended row
                v += ((game.At(x, edge - .5, false) + game.At(x, edge + .5, false)) / 2 - v) * soft;
            cols[(size_t)i * rows + y] = (uint8_t)(v * light);
        }
    return cols;
}

// `looks` probes of a game, the search going on in between as it does in a real one. True when Auto never left `only`.
bool Play(rt::LineTracker& t, int lines, int rows, int looks, int from = 0, double light = 1, bool smooth = false, double soft = 0, int only = -1) {
    for (int k = from; k < from + looks; ++k) {
        t.Look(Columns(lines, rows, k, light, smooth, soft).data(), rows);
        for (int i = 0; i < 4; ++i) t.Step();
        if (only >= 0 && t.Grid().lines != only) return false;
    }
    return true;
}

TEST("Find: the width of 4:3 games with dots that aren't square, and none when the shape gives it") {
    // 1440 x 1080: 256 and 320 dots across. 224 lines there make 299 by the shape.
    for (int across : {256, 320, 512}) {
        rt::LineFinder down, over;
        for (int k = 0; !down.Full(); ++k) {
            down.Add(Columns(224, 1080, k).data(), 1080);
            over.Add(Columns(across, 1440, k).data(), 1440);
        }
        while (!down.Step()) {}
        while (!over.Step()) {}
        CHECK_EQ(rt::DotsAcross(down.Answer(), over.Answer()), across);
        rt::LineAnswer square = down.Answer(), none;
        square.grid.pitch = over.Answer().grid.pitch;   // as high as wide
        CHECK_EQ(rt::DotsAcross(square, over.Answer()), 0);
        CHECK_EQ(rt::DotsAcross(down.Answer(), none), 0);
    }
}

TEST("Find: a few lines of text on a black screen are not a picture between bars") {
    rt::LineFinder f;
    for (int k = 0; !f.Full(); ++k) {
        std::vector<uint8_t> cols = Columns(224, 1080, k);
        for (int i = 0; i < 8; ++i)   // text on rows 380 to 700, in some of the columns
            for (int y = 0; y < 1080; ++y)
                if (y < 380 + i * 24 || y >= 700 - i * 10 || i % 3 == 0) cols[(size_t)i * 1080 + y] = 0;
        f.Add(cols.data(), 1080);
    }
    while (!f.Step()) {}
    const int found = f.Answer().lines;
    CHECK(found == 0 || found == 224);
}

TEST("Find: a black strip at one end is part of the game's picture, and dots that start rounded up between side bars") {
    rt::LineFinder f, over;
    for (int k = 0; !f.Full(); ++k) {
        std::vector<uint8_t> cols = Columns(224, 1080, k), rows(1920 * 8);
        for (int i = 0; i < 8; ++i) std::fill_n(&cols[(size_t)i * 1080 + 1041], 39, 0);   // the last 8 lines
        const std::vector<uint8_t> dots = Columns(640, 640, k);
        for (int i = 0; i < 8; ++i)
            for (int x = 0; x < 1440; ++x) rows[(size_t)i * 1920 + 240 + x] = (uint8_t)std::max(20, (int)dots[(size_t)i * 640 + x * 640 / 1440]);
        f.Add(cols.data(), 1080);
        over.Add(rows.data(), 1920);
    }
    while (!f.Step()) {}
    while (!over.Step()) {}
    CHECK_EQ(f.Answer().lines, 224);
    CHECK(!f.Answer().bars);
    CHECK_EQ(over.Answer().lines, 640);
}

TEST("Auto: finds the lines, sharp or with a blended row between them, and follows a change within a second") {
    for (int rows : {1080, 1440, 2160})
        for (double soft : {0., 1.}) {
            rt::LineTracker t;
            CHECK_EQ(t.Grid().lines, 0);
            int at = 0;
            for (int lines : {224, 240, 239, 480, 240}) {
                if (lines == 480 && (rows < 1440 || soft > 0)) continue;
                Play(t, lines, rows, 15, at, 1, false, soft);   // 15 looks: a second at 60 fps
                CHECK_EQ(t.Grid().lines, lines);
                CHECK(Play(t, lines, rows, 30, at + 15, 1, false, soft, lines));
                at += 45;
            }
        }
}

TEST("Auto: fades, dark scenes, smoothed pictures and a paused picture change nothing") {
    rt::LineTracker t;
    Play(t, 224, 1080, 15);
    for (int k = 0; k <= 10; ++k) CHECK(Play(t, 224, 1080, 2, 15 + k * 2, 1 - k / 10., false, 0, 224));
    CHECK(Play(t, 300, 1080, 20, 40, 0, false, 0, 224));       // black
    CHECK(Play(t, 224, 1080, 40, 60, 1, true, 0, 224));        // a smoothed menu
    for (int k = 0; k < 40; ++k) {                             // paused
        t.Look(Columns(224, 1080, 100).data(), 1080);
        t.Step();
    }
    CHECK_EQ(t.Grid().lines, 224);
    rt::LineTracker smooth;
    CHECK(Play(smooth, 224, 1080, 150, 0, 1, true, 0, 0));
    Play(t, 224, 720, 1);                                      // the window got another size: from the start
    CHECK_EQ(t.Grid().lines, 0);
}

TEST("Auto: the filter's lines lie exactly on the ones found") {
    Settings s;
    s.aspect = 1;
    const rt::LineGrid g{239, 6, 3, 1};
    const rt::PassParams p = rt::MakeParamsFor(s, 2560, 1440, true, false, 8, 0, &g), set = rt::MakeParamsFor(s, 2560, 1440, true, false);
    CHECK_EQ(p.srcH, 239u);
    CHECK_EQ(set.srcH, (uint32_t)s.sourceLines);
    CHECK_NEAR(p.signal.inRect[1] * 1440, 3, 1e-3);
    CHECK_NEAR(p.signal.inRect[3] * 1440, 1434, 1e-3);
    s.evenLines = true;   // whole rows already: the picture keeps its size
    const rt::LineGrid tall{224, 9, 432, 1};
    CHECK_NEAR(rt::MakeParamsFor(s, 5120, 2880, true, false, 8, 0, &tall).crt.outRect[3], 2016, 1e-3);
}

TEST("Auto: only in the Experimental build, never for videos, and any other pick ends it") {
    Settings s;
    ApplyResolution(s, false, kResolutionAuto);
    CHECK(s.autoLines);
    CHECK(!FollowsLines(s, true));
    CHECK_EQ(FollowsLines(s, false), kExperimentalBuild);
    CHECK(ResolutionText(s, false) == (kExperimentalBuild ? L"Auto (480p)" : L"480p"));
    CHECK_EQ(ResolutionIndex(s, false) == kResolutionAuto, kExperimentalBuild);
    Settings other = s;
    ApplyResolution(other, false, 1);
    CHECK(!other.autoLines);
    other = s;
    CHECK(ApplyCustomResolution(other, "239", "") && !other.autoLines);
    GameTypeBefore before;
    ModelResolution(s, kModelPc, before);
    CHECK(!s.autoLines);
    ModelResolution(s, kModelPvm, before);
    CHECK(s.autoLines);
}

int main() { return check::RunAll() ? 1 : 0; }
