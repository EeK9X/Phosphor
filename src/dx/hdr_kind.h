#pragma once
// What a Direct3D 11 or 12 game's own picture holds: SDR, or one of the two HDR kinds (0.44). No Windows types, so the
// unit tests can use it on Linux.

namespace phosphor::dx {

enum class HdrKind {
    kSdr,
    kHdr10,   // 10 bits per color, PQ, BT.2020
    kScRgb,   // 16-bit float, linear, 1.0 = 80 nits
    kAsk,     // 10 bits per color on an HDR screen: HDR10 or SDR, and nothing says which
    kOther,   // a format or color space Phosphor doesn't filter
};
enum class PixelKind { k8Bit, k10Bit, kFloat, kOther };

struct HdrClues {
    PixelKind pixels = PixelKind::k8Bit;
    bool known = false;         // the game's color space is known (it set one, or the swap chain is newer than Phosphor)
    int space = 0;              // DXGI_COLOR_SPACE_TYPE: 0 SDR, 1 linear (scRGB), 12 HDR10
    bool displayHdr = false;    // Windows HDR is on for the game's screen
    int answer = 0;             // Settings::hdrGame: what the user said, 1 HDR10, 2 SDR
};

inline HdrKind GameHdrKind(const HdrClues& c) {
    constexpr int kSpaceSdr = 0, kSpaceLinear = 1, kSpaceHdr10 = 12;
    switch (c.pixels) {
    case PixelKind::k8Bit: return HdrKind::kSdr;
    case PixelKind::k10Bit:
        if (c.known) return c.space == kSpaceSdr ? HdrKind::kSdr : c.space == kSpaceHdr10 ? HdrKind::kHdr10 : HdrKind::kOther;
        if (!c.displayHdr) return HdrKind::kSdr;
        return c.answer == 1 ? HdrKind::kHdr10 : c.answer == 2 ? HdrKind::kSdr : HdrKind::kAsk;
    case PixelKind::kFloat:
        // Linear is what a float swap chain holds until the game says otherwise (SDR isn't allowed for it).
        if (c.known && c.space != kSpaceLinear && c.space != kSpaceSdr) return HdrKind::kOther;
        return c.displayHdr ? HdrKind::kScRgb : HdrKind::kOther;
    default: return HdrKind::kOther;
    }
}

}  // namespace phosphor::dx
