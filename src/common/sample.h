#pragma once
// The CRT model sample picture (0.18): a close-up of a made-up test picture drawn with a model's look, on the CPU,
// with the same math as the game-side shaders (signal.frag, crt.frag) minus the tube shape and bezel. The app draws
// it once per model and keeps it, so nothing is drawn while the pointer moves and games are never touched.

#include <cstdint>
#include <vector>

#include "settings.h"

namespace phosphor {

struct SampleView {
    int width = 0, height = 0;    // size of the picture in screen pixels
    double pixelsPerLine = 4.5;   // screen pixels per original line in a game: screen height / Resolution lines
    double gameColumns = 427;     // pixels per line of the game's whole picture (sets the cable's bandwidth)
};

// Draws the sample into `out` (width x height, top-down rows, 0x00RRGGBB, sRGB). Only the look values of `s` are used
// (mask, scanlines, signal, color, brightness, Game type); the tube curve, misconvergence and bezel are not drawn.
void RenderSample(const Settings& s, const SampleView& view, std::vector<uint32_t>& out);

// The inset beside the sample: the middle of its color bars and gray steps, enlarged 4 times (whole pixels).
struct SampleInset {
    int x = 0, y = 0, w = 0, h = 0;   // the enlarged part, in the sample's pixels
    int width = 0;                    // of the picture below
    std::vector<uint32_t> px;         // width x the sample's height
};
SampleInset MakeSampleInset(const std::vector<uint32_t>& sample, int sampleW, int sampleH, int width);

// The test picture at art pixel (x, y) of a grid cols x rows: gray steps, color bars, a skin tone and a small
// sprite with one-pixel details. sRGB 0..1.
void SampleArt(int x, int y, int cols, int rows, float rgb[3]);
// The mist at the sprite's feet, a checkerboard like an old game's see-through effects (0.53): is art pixel (x, y) in it?
bool SampleMist(int x, int y, int cols, int rows);

}  // namespace phosphor
