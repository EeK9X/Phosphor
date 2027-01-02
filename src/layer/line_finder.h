#pragma once
// The size a game draws at, read from its picture (0.54, a stricter way and the width since 0.57). A game that draws 217
// lines and enlarges them changes color only where one of its lines ends. So every possible count is laid over the
// picture as a grid, and the one whose lines hold (nearly) all changes is the answer. Twice the count holds them too:
// the smallest wins. A game that smooths its enlarged picture, or draws at the screen's own size, fits no grid: no answer.
// Used by "Find" (LineFinder, once for the lines and once for the width) and by Resolution: Auto (LineTracker).

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace phosphor::rt {

// Where a game's lines are on the screen: the first starts at row `offset`, each is `pitch` rows high.
struct LineGrid {
    int lines = 0;                       // 0: none
    double pitch = 0, offset = 0;
    double fit = 0;                      // 1: every change is on the grid, 0: as many as chance puts there
};

// How strongly the picture changes from each row to the next, from one probe (runtime.h FeedProbe), added to `rows`.
void AddChanges(const uint8_t* levels, uint32_t n, std::vector<float>& rows);
// soft: a changed row's neighbor counts too, for pictures that are sharp except for one blended row between lines.
// all: the sum of `rows`.
double GridFit(const std::vector<float>& rows, double all, const LineGrid& g, bool soft);

// Tries every count, a few at a time so a game never stalls.
class GridSearch {
public:
    static constexpr int kLinesMin = 120, kLinesMax = 720;
    static constexpr int kAtOnce = 60;   // counts in one step: under 0.2 ms at 4K
    // before, after: the black rows above and below the picture. fit: what the best grid must reach.
    // part: the changes may all be in one part of the picture.
    void Start(std::vector<float> rows, uint32_t before, uint32_t after, double fit, int from = kLinesMin, bool part = false);
    bool Running() const { return next_ > 0; }
    bool Step();                         // true once all counts are tried
    LineGrid Result() const { return result_; }

private:
    void Finish();
    std::vector<float> rows_;
    std::vector<LineGrid> tried_;
    LineGrid result_;
    uint32_t before_ = 0, after_ = 0;
    double all_ = 0, needed_ = 0;
    int from_ = kLinesMin, next_ = 0;
    bool soft_ = false;
};

// Where the picture starts and ends, over one probe or more, and whether that is really its border: text on a black
// screen starts anywhere. Bars under 1% on either side count as picture, as the Auto shape has it (the grid may still find them).
struct Borders {
    int before = -1, after = -1;         // the narrowest black seen at each end, -1: all dark
    int lit = 0, straight = 0;           // columns with picture, and those that start and end within a row of these
    void Add(const uint8_t* levels, uint32_t n);
    int Before() const { return thin_ ? 0 : before; }
    int After() const { return thin_ ? 0 : after; }
    bool Sure(uint32_t n) {
        thin_ = std::min(before, after) * 100 < (int)n;   // black at one end only belongs to the game's picture
        return before >= 0 && (thin_ || (straight * 2 >= lit && std::abs(before - after) <= 2 && before * 4 <= (int)n));
    }
private:
    bool thin_ = false;
};

struct LineAnswer {
    int lines = 0;        // 0: can't tell
    int finer = 0;        // parts of the picture have about this many lines, 0: none seen
    bool bars = false;    // black bars above and below (vertical game: at the sides); lines are the picture's, between them
    float strength = 0;   // 0..1, how well the lines fit
    LineGrid grid;        // and where they are
};

// "Find", for one direction: the lines from a probe's columns, the width from its rows.
class LineFinder {
public:
    static constexpr int kPictures = 24;                 // frames looked at, kProbeLines columns each
    // One probe: 8 lines of n levels across the game's lines. Another size starts over.
    void Add(const uint8_t* levels, uint32_t n);
    bool Full() const { return pictures_ == kPictures; }
    bool Step();                                         // true once all is worked through
    LineAnswer Answer() const { return answer_; }        // after Step returned true

private:
    std::vector<float> rows_;
    Borders borders_;
    int pictures_ = 0;
    GridSearch search_;
    LineAnswer answer_;
    LineGrid main_;
    bool finer_ = false, done_ = false;
};

// The width to set with these lines: 0 when the picture's shape already gives it (square dots), or it can't be told.
int DotsAcross(const LineAnswer& lines, const LineAnswer& width);

// Resolution: Auto. Keeps the grid it has for as long as the picture fits it, and changes only when several looks in a row
// agree on another. Fades, dark scenes, text on black and smoothed pictures change nothing.
class LineTracker {
public:
    static constexpr int kLooks = 6;                     // looks the changes are added up over
    static constexpr int kAgree = 3, kAgreeFewer = 8;    // looks in a row for another grid, and for half or a third of the lines
    void Look(const uint8_t* levels, uint32_t n);        // one probe
    void Step();                                         // each present: goes on with a search
    LineGrid Grid() const { return grid_; }              // lines 0: nothing found yet, use the setting
    uint32_t Height() const { return n_; }

private:
    void Agree(const LineGrid& g, int needed);
    uint32_t n_ = 0;
    int before_ = 0, after_ = 0;
    std::vector<std::vector<float>> looks_;
    LineGrid grid_, next_;
    int agreed_ = 0, wait_ = 0, pause_ = 0;
    bool fits_ = false;
    GridSearch search_;
};

}  // namespace phosphor::rt
