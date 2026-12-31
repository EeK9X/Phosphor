// "Find" beside Resolution: the lines a game draws, from made-up pictures. run.sh runs them natively and as a 32-bit
// Windows program too: there the numbers are rounded differently, and the first version named a wrong count (0.54).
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
    CHECK_EQ(FindLines(214, 1080, false, 5).lines, 216);   // the filter's lines go over these bars too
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

int main() { return check::RunAll() ? 1 : 0; }
