#pragma once
// The dither blending test's picture (0.53): 256 dots by 224 or 240, as an old console draws them, stretched over the
// window by the stand-in games' --dither LINES. A black checkerboard (dots 20..60, both ways), light columns (100..140, 20..90), a
// checkerboard strip three dots wide (160..163, 20..60) and one-dot letters (20.., 120..127). They move one dot per frame.
// LINES 217240: a game that draws 217 lines, then 240 from frame 100 on, six seconds in at the earliest (Auto, 0.57).
#include <chrono>
#include <cstdint>
#include <cstring>
#include <vector>

template <typename Rect>   // rect(x, y, w, h, r, g, b), y from the top
void DitherPicture(int width, int height, int lines, int frame, Rect rect) {
    if (lines > 1000) {
        static const auto start = std::chrono::steady_clock::now();
        lines = frame < 100 || std::chrono::steady_clock::now() - start < std::chrono::seconds(6) ? lines / 1000 : lines % 1000;
    }
    const int move = frame % 32;
    auto dot = [&](int x, int y, float r, float g, float b) {
        const int x0 = (x + move) * width / 256, x1 = (x + move + 1) * width / 256, y0 = y * height / lines, y1 = (y + 1) * height / lines;
        rect(x0, y0, x1 - x0, y1 - y0, r, g, b);
    };
    rect(0, 0, width, height, 0.3f, 0.5f, 0.7f);
    for (int y = 20; y < 90; ++y)
        for (int x = 20; x < 163; ++x) {
            const bool checker = ((x + y) & 1) && y < 60 && (x < 60 || x >= 160);
            if (checker) dot(x, y, 0, 0, 0);
            else if (x >= 100 && x < 140 && (x & 1)) dot(x, y, 0.8f, 0.95f, 1);
        }
    static const char* const letters[7] = {"10001010001010001010101110", "10001011011010010010101001", "10001010101010100010101001",
                                           "11111010001011000010101110", "10001010001010100010101001", "10001010001010010010101001",
                                           "10001010001010001010101110"};
    for (int i = 0; i < 6; ++i)
        for (int y = 0; y < 7; ++y)
            for (int x = 0; letters[y][x]; ++x)
                if (letters[y][x] == '1') dot(20 + i * 30 + x, 120 + y, 1, 1, 1);
}

// The same as 8-bit RGBA pixels (bgr: BGRA).
inline std::vector<uint32_t> DitherPixels(int width, int height, int lines, int frame, bool bgr) {
    std::vector<uint32_t> px((size_t)width * height);
    DitherPicture(width, height, lines, frame, [&](int x, int y, int w, int h, float r, float g, float b) {
        auto byte = [](float v) { return (uint32_t)(v * 255.0f + 0.5f); };
        const uint32_t c = 0xff000000u | byte(bgr ? r : b) << 16 | byte(g) << 8 | byte(bgr ? b : r);
        for (int j = y; j < y + h; ++j)
            for (int i = x; i < x + w; ++i) px[(size_t)j * width + i] = c;
    });
    return px;
}
