#pragma once
// "Find" next to Resolution: how many lines a game draws, read from the picture itself. A game that draws 217 lines and
// enlarges them changes color only where one of its lines ends, so the changes down the picture repeat 217 times. The
// strength of every possible count is measured in the changes (their Fourier component) and the clear winner is the
// answer. Bars too thin for Shape: Auto (under 1%) count as picture, as the filter's own lines go over them too: 214 lines
// five rows high on a 1080-row screen need 216, or the filter's lines drift against the game's. A game that smooths its enlarged picture, or draws at the screen's own size, has no such rhythm: no answer.

#include <cstdint>
#include <vector>

namespace phosphor::rt {

struct LineAnswer {
    int lines = 0;        // 0: can't tell
    int finer = 0;        // parts of the picture have about this many lines, 0: none seen
    bool bars = false;    // black bars above and below (vertical game: at the sides); lines are the picture's, between them
    float strength = 0;   // 0..1, how clear the rhythm is
};

class LineFinder {
public:
    static constexpr int kPictures = 24;                 // frames looked at, kProbeLines columns each
    static constexpr int kLinesMin = 120, kLinesMax = 600;
    // One probe (runtime.h FeedProbe): 8 lines of n levels across the game's lines. Another size starts over.
    void Add(const uint8_t* levels, uint32_t n);
    bool Full() const { return (int)pictures_.size() == kPictures; }
    // Works through one picture (about a millisecond at 4K, so a game never stalls). True once all are done.
    bool Step();
    LineAnswer Answer() const;                           // after Step returned true

private:
    std::vector<std::vector<uint8_t>> pictures_;         // the changes from one row to the next, one entry per row
    uint32_t n_ = 0, bar_ = 0;
    size_t next_ = 0;
    std::vector<double> power_;                          // by line count
    double total_ = 0;
};

}  // namespace phosphor::rt
