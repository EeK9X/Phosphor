#pragma once
// Game-side state shared by the Vulkan layer and the Direct3D/OpenGL module: settings, hotkeys, the app's control
// block, the status block for Flatline and the log. Everything here runs on the game's present path, so it
// only reads memory and a few key states per frame.

#include <cmath>
#include <cstdint>
#include <string>

#include "../common/settings.h"

namespace phosphor::rt {

// The filter runs in two passes (push constants in Vulkan, root constants in Direct3D 12, constant buffers in
// Direct3D 10/11, uniform blocks in OpenGL, float constants in Direct3D 9):
//   1. signal pass (signal.frag): the game's frame -> the signal texture, one texel per cell of the original grid;
//   2. CRT pass (crt.frag): the signal texture -> the back buffer.
// The signal texture has a fixed size, so changing the line count never reallocates anything; the picture uses
// its first srcW x srcH texels.
constexpr uint32_t kSignalTexW = 1728, kSignalTexH = 768;   // 0.55: 480 lines across a 32:9 screen (1707); was 1280
constexpr uint32_t kCompositeMaxW = 1280;   // Real composite: the signal shader's reach is too short for more

// Pass 1 parameters, in the order signal.frag declares them.
struct SignalParams {
    float row0[4], row1[4], row2[4];   // color matrix rows; w: tube gamma, ringing, noise
    float inRect[4];                   // picture in the frame, uv: x, y, w, h
    float inW, inH;                    // frame size in pixels
    float srcW, srcH;                  // original grid
    float cable[4];                    // luma sigma, chroma sigma, ghost offset, ghost strength
    int32_t decodeSrgb, lineAverage, frame;
    float black;                       // black level 0..0.1
    int32_t limited, transpose;   // limited-range video; vertical game (the grid is transposed), + 2 x the 480i field
    int32_t composite;            // real composite: 0 off, 1..3 console timing (settings.h)
    int32_t whiteNits;            // games in their own HDR: the nits of normal white (ApplyGameHdr)
};
static_assert(sizeof(SignalParams) == 128, "layout must match signal.frag");

// Pass 2 parameters, in the order crt.frag declares them.
struct CrtParams {
    float outRect[4];                  // picture on screen, pixels: x, y, w, h
    float outW, outH;
    float srcW, srcH;
    float texW, texH;                  // signal texture size
    float scanStrength, beamMin, beamMax, maskStrength, maskHighlights, blur, glow, brightness, curve;
    int32_t maskType, maskSize;
    int32_t decimateX;                 // + 2 x the lines to show as a number, 0 = none (shaders/digits.h)
    int32_t encodeSrgb;
    float convergence;                 // PackConvergence (look.h)
    float bezelSize, bezelReflect, bezelGlow;   // 0.14: tube and bezel
    int32_t curveType, bezelStyle, bezelExtended;
    int32_t transpose;                 // vertical game: the rectangles above are for the transposed screen; + 2 x the 480i field
    float ditherStep;                  // one output step (1/255 for 8 bits), 0 = no dither
};
static_assert(sizeof(CrtParams) == 128, "layout must match crt.frag");

struct PassParams {
    SignalParams signal;
    CrtParams crt;
    uint32_t srcW, srcH;               // signal pass viewport (the picture's part of the signal texture)
};

// Windows: in a Vulkan game with Flatline's motion clarity, phosphor_dx.dll filters Flatline's window and the layer knows how.
// phosphor_layer.dll's PhosphorLayerFilter fills in the rest; false when that window must not be filtered now.
struct LayerFilter {
    uint32_t size;      // sizeof(LayerFilter)
    void* window;
    uint32_t width, height;
    int32_t shaderSrgb, outBits;   // as for MakeParams
    PassParams params;
};

void Log(const char* fmt, ...)
#ifdef __GNUC__
    __attribute__((format(printf, 1, 2)))
#endif
    ;
std::string ExeName();
// phosphor_screen.exe (Windows): draw for an old game from now on, with its own settings, status block and shortcuts,
// as if this process were the game. An empty exe goes back to the video look. No frame may be drawn meanwhile.
void ActFor(const std::string& exe, unsigned long pid);

// Loads this game's settings once. Safe to call repeatedly.
void EnsureSettings();
// In a game with anti-cheat (`why`): the filter does nothing in this process from now on, whatever the app sends.
void StayOut(const std::string& why);
// False in helper processes and games the filter must stay out of.
bool Active();
// The user's on/off state (settings, Ctrl+F10, the app); false while the compare shortcut is held.
bool Enabled();
// The game's HDR settings, without copying all of them (asked once per present).
struct HdrSettings {
    bool on = false;         // the "HDR" switch
    int game = 0;            // Settings::hdrGame
    float white = 203.0f;    // Settings::hdrWhite
};
HdrSettings CurrentHdr();
inline bool HdrOutputOn() { return CurrentHdr().on; }

// Once per present, before drawing: hotkeys, settings from the app. The first call opens the status block
// (api = kApiVulkan, kApiD3D12, ...) and tells the app the game is running with Phosphor.
void PollHotkeys(uint32_t api);
// Shortcuts also count while this other process has the focus (the screen copy: the filtered browser's). 0: none.
void SetShortcutProcess(unsigned long pid);
// Once per present, after drawing. gpuMs < 0 when unknown or the filter did not draw.
void NoteFrame(bool drawing, double gpuMs);
// What the status block reports as output: 0 no swapchain yet, 1 filtered, 2 not supported.
void SetOutput(uint32_t output);
void CantDraw();   // kOutputCantDraw from now on, until a pass is set up again
// Phosphor's HDR output state for the status block (status.h kHdrOff...), once per present.
void SetHdrState(uint32_t hdr);

// Recovery for a pass that failed to set up or submit (a swapchain rebuilt while the game was in the background,
// video memory short for a moment). The pass calls NoteFailure when it gives up and asks ShouldRetry once per
// present while failed: true after Ctrl+F9, after the app switches the filter on, or (up to 5 times) about
// 2 seconds after the failure. No timers: it counts presents.
struct RetryGate {
    uint32_t epoch = 0;
    uint64_t frame = 0;
    int tries = 0;
};
void NoteFailure(RetryGate& gate, const char* what);
bool ShouldRetry(RetryGate& gate);
// True once a frame has come by in this process.
bool FramesSeen();
uint64_t FrameCount();    // pictures seen so far
uint64_t FramesDrawn();   // those that got the filter

// "Auto" picture shape (Settings::aspect == kShapeAuto): finds black bars around the picture (a 4:3 video in a
// 16:9 player, a widescreen film letterboxed in a 16:9 frame), so the line grid covers the picture, not the bars.
// Every 4th present while Auto is on, a pass copies kProbeLines one-pixel columns and rows of the frame to memory
// the CPU reads a few frames later (never waiting for the GPU) and hands their brightness to FeedProbe.
constexpr int kShapeAuto = 3;
// The same, and the picture is then drawn 4:3 (0.43): DOS games (320 x 200) and consoles whose pixels weren't square.
constexpr int kShapeStretch = 4;
constexpr uint32_t kProbeLines = 8;
// Column i's x (or row i's y) in a frame n pixels wide (high): spread evenly, away from the edges.
inline uint32_t ProbePos(uint32_t i, uint32_t n) { return (uint32_t)(((uint64_t)(2 * i + 1) * n) / (2 * kProbeLines)); }
// Brightness 0..255 of one pixel: 8-bit RGBA/BGRA/XRGB (any order: the brightest of the first three bytes) or a
// packed 10-bit format (the brightest of the three 10-bit fields).
inline uint8_t Level8(const uint8_t* px) {
    uint8_t m = px[0] > px[1] ? px[0] : px[1];
    return m > px[2] ? m : px[2];
}
inline uint8_t Level10(uint32_t v) {
    uint32_t a = v & 1023u, b = (v >> 10) & 1023u, c = (v >> 20) & 1023u;
    uint32_t m = a > b ? a : b;
    return (uint8_t)((m > c ? m : c) >> 2);
}
// Red, green and blue of a linear 16-bit float pixel (scRGB). The square root stands in for the gamma curve.
inline uint8_t LevelFloat(const uint16_t* half) {
    float m = 0.0f;
    for (int i = 0; i < 3; ++i) {
        const int e = (half[i] >> 10) & 31;
        if ((half[i] & 0x8000u) || e == 0) continue;   // negative, or too small to see
        const float v = std::ldexp(1.0f + (float)(half[i] & 1023u) / 1024.0f, e - 15);
        if (v > m) m = v;
    }
    return (uint8_t)(m >= 1.0f ? 255.0f : 255.0f * std::sqrt(m));
}
// Where a probe takes column i (or row i): as ProbePos, moved from probe to probe while "Find" looks for the game's lines,
// so that it sees the whole picture.
uint32_t ProbeAt(uint32_t i, uint32_t n);
// True when this present should take a probe (filter on, and Auto shape or "Find" needs one).
bool WantProbe();
// A probe of a width x height frame: cols holds kProbeLines columns of height levels (column i at cols + i * height),
// rows kProbeLines rows of width levels.
void FeedProbe(uint32_t width, uint32_t height, const uint8_t* cols, const uint8_t* rows);
// The first probe a pass takes (logged once: "Auto picture shape: looking for black bars").
void ProbeStarted(const char* api);
// A pass that can't take probes says so once (the picture then fills the frame, as with "Fill").
void NoProbe(const char* api);

// The bar finder behind FeedProbe, kept apart for the tests. Bars are taken as equal on both sides (letterbox and
// pillarbox are centered), using the narrower side, so a dark scene in one bar never crops the picture; the picture
// grows only when it shows on both sides, so subtitles or controls in one bar don't grow it. A new size must repeat before it is used: 2 probes when the picture grows; when it shrinks, 6 for
// the first bars and 45 (about 3 s) once bars are in use, so the picture doesn't jump in dark scenes (0.31).
struct BarFinder {
    uint32_t width = 0, height = 0;
    uint32_t barX = 0, barY = 0;         // bar width at the left and right / height above and below, in use
    uint32_t candX = 0, candY = 0;       // what the last probes saw
    int countX = 0, countY = 0;          // how many probes in a row saw it
    // down, across: the lines and the width the filter is set to, 0 when it isn't (see Bar).
    void Feed(uint32_t w, uint32_t h, const uint8_t* cols, const uint8_t* rows, int down = 0, int across = 0);
    // The picture in the frame, uv: x, y, w, h (the whole frame until bars are found, or for another size).
    void Rect(uint32_t w, uint32_t h, double out[4]) const;
    // Bar size along one axis from kProbeLines lines of n levels each, or -1 when every line is dark (no answer).
    // both: the smallest wider side of a line (how far picture reaches into both bars), -1 if none.
    // count: how many of the game's lines (or dots) there are in this direction, 0 when that isn't known.
    static int Bar(const uint8_t* lines, uint32_t n, int* both = nullptr, int count = 0);
};

// Parameters of both passes for a frame of width x height. encodeSrgb / decodeSrgb: the shader encodes on write /
// decodes on read (UNORM formats holding sRGB values).
// outBits: bits per color of the back buffer (8 or 10), for the dither step.
PassParams MakeParams(uint32_t width, uint32_t height, bool encodeSrgb, bool decodeSrgb, int outBits = 8);
struct LineGrid;
// The same for given settings (tests). field: 480i's field for this frame, 1 or 2; 0 = every line.
PassParams MakeParamsFor(const Settings& set, uint32_t width, uint32_t height, bool encodeSrgb, bool decodeSrgb, int outBits = 8,
                         int field = 0, const LineGrid* grid = nullptr);   // grid: the game's lines as Auto found them

// 480i (0.45, Experimental): a TV drew every other line of the picture, then the lines between them, 60 fields a second.
// Which field the next frame shows, called once per frame with the seconds since the last one: 1, 2, 1, 2... at 60 frames
// a second. A faster game keeps each field for as many frames as it takes to stay near 60 fields: without vsync a 60 Hz
// screen might otherwise show only every second frame, always the same field. 0 (every line at once) while the game is
// slower than about 40 frames a second, where the switching would flicker badly. Once in 3600 fields one shows twice, so
// an LCD panel never sees the same bright-dark swap for long, which can leave a faint temporary ghost on some of them.
struct FieldClock {
    double seconds = 1.0 / 30.0;   // smoothed frame time
    bool running = false;
    uint32_t fields = 0;           // fields begun so far
    int32_t  held = 0;             // frames this field has been shown
    int Next(double sinceLast);
};
// A shortcut that repeats while it is held (0.56: more or fewer lines): 1 when it goes down, then, after 0.4 s, 1 twenty
// times a second, and 5 at a time once it has been held for 2 s. now: seconds.
struct KeyRepeat {
    bool down = false;
    double since = 0.0, next = 0.0;
    int Next(bool held, double now) {
        const bool first = held && !down;
        down = held;
        if (!held) return 0;
        if (first) {
            since = now;
            next = now + 0.4;
            return 1;
        }
        int steps = 0;
        for (int i = 0; i < 4 && now >= next; ++i, next += 0.05) steps += next - since >= 2.0 ? 5 : 1;   // a slow game's frame is worth several
        if (next < now) next = now;   // but not a long pause
        return steps;
    }
};
// How far a field's lines sit from the grid's own place, in line heights (SignalParams / CrtParams transpose).
inline float FieldShift(int32_t transpose) {
    const int field = transpose >> 1;
    return field ? 0.5f * (float)field - 0.75f : 0.0f;
}

// HDR output (0.25): the CRT pass writes linear scRGB into a 16-bit float swap chain. Paper
// white comes from Windows' SDR content brightness, the headroom from the display's peak (crt.frag: encodeSrgb
// carries 2 + paper white in nits, ditherStep the headroom). Headroom is peak / paper white, 1 to 8.
float HdrHeadroom(float peakNits, float paperNits);
void ApplyHdrOutput(PassParams& p, float paperNits, float peakNits);
// A game that runs in its own HDR (0.44): both passes read and write the game's format, HDR10 (hdr10) or scRGB, in BT.2020
// light with the game's normal white (whiteNits, Settings::hdrWhite) at 1.0.
void ApplyGameHdr(PassParams& p, bool hdr10, float whiteNits, float peakNits);

}  // namespace phosphor::rt
