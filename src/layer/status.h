#pragma once
// Status block that Flatline (or any tool) can read to know the filter is active in a game.
//
// Linux: the first part of the game's file in <data folder>/Running (src/linux/link.h).
// Windows: a named shared-memory block "Local\PhosphorStatus-<pid>" holding StatusBlock.
// Readers open it with OpenFileMappingW(FILE_MAP_READ, FALSE, name) for the game's process id.
// Fields are written with plain stores once per frame; `sequence` increments on every write,
// so a reader that sees the same odd/even sequence before and after copying has a consistent copy.

#include <cstdint>

namespace phosphor {

struct StatusBlock {
    uint32_t magic;         // 'PHOS' = 0x534F4850
    uint32_t version;       // layout version, 3 (older readers stay valid: fields were only appended)
    uint32_t pid;
    uint32_t enabled;       // 1 while the filter is drawing
    float    gpuMs;         // average GPU time of the pass over the current period, -1 if unknown
    uint32_t sourceLines;
    uint64_t frames;        // frames presented through the layer
    uint32_t sequence;
    char     appVersion[12];
    // version 2
    uint32_t filterOn;      // the user's on/off state (Ctrl+F10 or the app); enabled = filterOn and the output is supported
    int32_t  mask;          // mask in use (0 off, 1 RGB, 2 BGR, 3 magenta/green)
    uint32_t output;        // 0 = no swapchain yet, 1 = filtered, 2 = not supported (HDR or unusual format),
                            // kOutputCantDraw (0.52.1)
    // version 3
    uint32_t api;           // graphics API the filter runs in: 1 Vulkan, 2 Direct3D 12, 3 Direct3D 11, 4 Direct3D 10, 5 OpenGL,
                            // 6 Direct3D 9
    // version 4 (0.31)
    uint32_t hdr;           // Phosphor's HDR output: kHdrOff, kHdrActive, kHdrWaiting (until the swap chain resizes),
                            // kHdrUnsupported (the game's API can't); since 0.44: kHdrGame (the game runs in
                            // its own HDR), kHdrAsk (it may, nothing says so), kHdrNotThisGame (its SDR format can't);
                            // since 0.55: kHdrRestart (a Vulkan game has to restart for it)
    // version 5 (0.48)
    uint32_t control;       // the control block version this module reads (control.h); 0 in older ones
    // version 6 (0.54): the answer to "Find" (line_finder.h)
    uint32_t findId;        // the control block's findId this answers
    uint32_t findLines;     // 0 = can't tell
    uint32_t findFiner;     // parts of the picture have about this many lines, 0 = none seen
    uint32_t findBars;      // 1 = black bars above and below, the lines are the picture's between them
    // version 7 (0.57)
    uint32_t findWidth;     // dots across, 0 = the picture's shape gives them, or can't tell
};

// The filter is on and has let many frames in a row through without ever drawing. The first seconds are normal: the
// shaders take a moment.
constexpr uint32_t kOutputCantDraw = 3;
constexpr uint32_t kCantDrawFrames = 300;
// The output to report after a frame. missed: frames in a row the filter was on for and didn't draw, kept by the caller.
inline uint32_t OutputAfterFrame(uint32_t output, bool on, bool drawing, uint32_t& missed) {
    if (output != 0 && output != kOutputCantDraw) return output;
    missed = on && !drawing ? missed + (missed <= kCantDrawFrames) : 0;
    return missed > kCantDrawFrames ? kOutputCantDraw : 0;
}

constexpr uint32_t kHdrOff = 0, kHdrActive = 1, kHdrWaiting = 2, kHdrUnsupported = 3, kHdrGame = 4, kHdrAsk = 5, kHdrNotThisGame = 6,
                   kHdrRestart = 7;   // Vulkan, 0.55: HDR came on after the game started

constexpr uint32_t kApiVulkan = 1;
constexpr uint32_t kApiD3D12 = 2;
constexpr uint32_t kApiD3D11 = 3;
constexpr uint32_t kApiD3D10 = 4;
constexpr uint32_t kApiOpenGL = 5;
constexpr uint32_t kApiD3D9 = 6;

void InitStatus(StatusBlock* s, uint32_t api);   // a block of zeros
#ifdef _WIN32
StatusBlock* OpenStatusBlock(uint32_t api, uint32_t pid);
void CloseStatusBlock(StatusBlock* s);
#endif
void WriteStatus(StatusBlock* s, bool enabled, float gpuMs, int sourceLines, uint64_t frames, bool filterOn, int mask,
                 uint32_t output, uint32_t hdr = kHdrOff);
// Only what the shortcuts change, before the app is told to look.
void WriteSwitches(StatusBlock* s, bool filterOn, int mask);
void WriteFound(StatusBlock* s, uint32_t id, int lines, int finer, bool bars, int width = 0);

}  // namespace phosphor
