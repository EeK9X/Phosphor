#pragma once
// Drawing the main window, its dialogs and the preset windows share. Scale: pixels per DIP.

#include <windows.h>

#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace phosphor {

namespace gp = Gdiplus;

inline gp::Color Gc(COLORREF c) { return gp::Color(255, GetRValue(c), GetGValue(c), GetBValue(c)); }

inline COLORREF Mix(COLORREF a, COLORREF b, float t) {
    auto m = [&](int x, int y) { return (BYTE)std::lround(x + (y - x) * t); };
    return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}

inline void RoundPath(gp::GraphicsPath& path, const RECT& r, float radius) {
    const float x = (float)r.left, y = (float)r.top, w = (float)(r.right - r.left), h = (float)(r.bottom - r.top);
    const float d = std::max(1.f, std::min({radius * 2, w, h}));
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
}

inline void FillRound(gp::Graphics& g, const RECT& r, float radius, COLORREF fill, COLORREF border, float scale) {
    gp::GraphicsPath path;
    RoundPath(path, r, radius);
    gp::SolidBrush brush(Gc(fill));
    g.FillPath(&brush, &path);
    if (border != CLR_INVALID) {
        gp::GraphicsPath edge;
        RoundPath(edge, RECT{r.left, r.top, r.right - 1, r.bottom - 1}, radius - 0.5f);
        gp::Pen pen(Gc(border), std::max(1.f, scale));
        g.DrawPath(&pen, &edge);
    }
}

inline void FocusRing(gp::Graphics& g, RECT r, float radius, COLORREF color, float scale) {
    const int out = (int)std::lround(3 * scale);
    InflateRect(&r, out, out);
    gp::GraphicsPath path;
    RoundPath(path, r, radius + 3 * scale);
    gp::Pen pen(Gc(color), 2 * scale);
    g.DrawPath(&pen, &path);
}

inline void Text(HDC dc, const std::wstring& s, RECT r, HFONT font, COLORREF color, UINT flags) {
    SelectObject(dc, font);
    SetTextColor(dc, color);
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, flags | DT_NOPREFIX);
}

inline SIZE TextSize(HDC dc, HFONT font, const std::wstring& s) {
    SelectObject(dc, font);
    SIZE size{};
    GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &size);
    return size;
}

inline void Fill(HDC dc, const RECT& r, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

// The selected one of a row of pages or lists: gray with a blue line under it (solid blue is for settings). in: the
// button's box inside the row's border.
inline void FillPageTab(gp::Graphics& g, const RECT& in, COLORREF selected, COLORREF accent, float scale) {
    FillRound(g, in, 4 * scale, selected, CLR_INVALID, scale);
    const int side = (int)std::lround(8 * scale), h = std::max(2, (int)std::lround(3 * scale));
    FillRound(g, RECT{in.left + side, in.bottom - h, in.right - side, in.bottom}, h / 2.f, accent, CLR_INVALID, scale);
}

// A frame t pixels thick, inside r.
inline void Frame(HDC dc, const RECT& r, int t, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    for (const RECT& edge : {RECT{r.left, r.top, r.right, r.top + t}, RECT{r.left, r.bottom - t, r.right, r.bottom},
                             RECT{r.left, r.top, r.left + t, r.bottom}, RECT{r.right - t, r.top, r.right, r.bottom}})
        FillRect(dc, &edge, b);
    DeleteObject(b);
}

// w x h pixels, top row first, 0x00RRGGBB.
inline void DrawPixels(HDC dc, int x, int y, int w, int h, const std::vector<uint32_t>& px) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    SetDIBitsToDevice(dc, x, y, w, h, 0, 0, 0, h, px.data(), &bi, DIB_RGB_COLORS);
}

// On a sample picture: a light frame with a dark edge around the part the inset enlarges (seen on any color), and "4x"
// on a small dark chip in the inset's corner. The same in both themes, as they sit on the picture.
inline void DrawInsetMarks(HDC dc, const RECT& part, const RECT& inset, HFONT font, float scale) {
    auto px = [&](float dip) { return (int)std::lround(dip * scale); };
    const int t = std::max(1, px(1));
    Frame(dc, RECT{part.left - t, part.top - t, part.right + t, part.bottom + t}, t, RGB(235, 238, 242));
    Frame(dc, RECT{part.left - 2 * t, part.top - 2 * t, part.right + 2 * t, part.bottom + 2 * t}, t, RGB(20, 22, 26));
    const RECT chip{inset.right - px(24), inset.bottom - px(17), inset.right - px(2), inset.bottom - px(2)};
    Fill(dc, chip, RGB(20, 22, 26));
    Text(dc, L"4\u00d7", chip, font, RGB(220, 224, 230), DT_SINGLELINE | DT_VCENTER | DT_CENTER);
}

}  // namespace phosphor
