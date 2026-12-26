#include "picker.h"

#include <dwmapi.h>
#include <gdiplus.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <map>

#include "../common/uifont.h"
#include "dialog.h"

namespace phosphor {

namespace {

namespace gp = Gdiplus;

// ---------------------------------------------------------------- drawing shared by both windows

const DialogPalette& Pal() { return DialogColors(); }

struct Ui {
    UINT dpi = 96;
    float s = 1.f;   // pixels per DIP
    HFONT heading = nullptr, body = nullptr, strong = nullptr, small = nullptr;
    int bodyH = 0, strongH = 0, smallH = 0, headingH = 0;   // line heights
};

int P(const Ui& ui, float dip) { return (int)std::lround(dip * ui.s); }

void FreeUi(Ui& ui) {
    for (HFONT* f : {&ui.heading, &ui.body, &ui.strong, &ui.small})
        if (*f) DeleteObject(*f), *f = nullptr;
}

int LineHeight(HFONT f) {
    HDC dc = CreateCompatibleDC(nullptr);
    SelectObject(dc, f);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    DeleteDC(dc);
    return tm.tmHeight;
}

// Type ramp at 100%: heading 16 px Semibold, body 14 px, titles 14 px Semibold, captions 12 px.
void MakeUi(Ui& ui, UINT dpi) {
    FreeUi(ui);
    ui.dpi = dpi;
    ui.s = dpi / 96.f;
    auto font = [&](int px, int weight) { return MakeUiFont((int)std::lround(px * ui.s), weight); };
    ui.heading = font(16, FW_SEMIBOLD);
    ui.body = font(14, FW_NORMAL);
    ui.strong = font(14, FW_SEMIBOLD);
    ui.small = font(12, FW_NORMAL);
    ui.headingH = LineHeight(ui.heading);
    ui.bodyH = LineHeight(ui.body);
    ui.strongH = LineHeight(ui.strong);
    ui.smallH = LineHeight(ui.small);
}

COLORREF Mix(COLORREF a, COLORREF b, float t) {
    auto m = [&](int x, int y) { return (BYTE)std::lround(x + (y - x) * t); };
    return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}
gp::Color Gc(COLORREF c) { return gp::Color(255, GetRValue(c), GetGValue(c), GetBValue(c)); }

void RoundPath(gp::GraphicsPath& path, const RECT& r, float radius) {
    const float x = (float)r.left, y = (float)r.top, w = (float)(r.right - r.left), h = (float)(r.bottom - r.top);
    const float d = std::max(1.f, std::min({radius * 2, w, h}));
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
}

// A rounded rectangle (its own GDI+ pass, so GDI text can be drawn between shapes).
void Round(HDC dc, const Ui& ui, const RECT& r, float radiusDip, COLORREF fill, COLORREF border = CLR_INVALID) {
    gp::Graphics g(dc);
    g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
    gp::GraphicsPath path;
    RoundPath(path, r, radiusDip * ui.s);
    if (fill != CLR_INVALID) {
        gp::SolidBrush b(Gc(fill));
        g.FillPath(&b, &path);
    }
    if (border != CLR_INVALID) {
        RECT e{r.left, r.top, r.right - 1, r.bottom - 1};
        gp::GraphicsPath edge;
        RoundPath(edge, e, radiusDip * ui.s - 0.5f);
        gp::Pen pen(Gc(border), std::max(1.f, ui.s));
        g.DrawPath(&pen, &edge);
    }
}

void FocusRing(HDC dc, const Ui& ui, RECT r, float radiusDip) {
    const int o = P(ui, 3);
    InflateRect(&r, o, o);
    gp::Graphics g(dc);
    g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    gp::GraphicsPath path;
    RoundPath(path, r, (radiusDip + 3) * ui.s);
    gp::Pen pen(Gc(Pal().accent), 2 * ui.s);
    g.DrawPath(&pen, &path);
}

void Fill(HDC dc, const RECT& r, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

constexpr UINT kLine = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX;
constexpr UINT kWrap = DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX;

void Text(HDC dc, const std::wstring& s, RECT r, HFONT f, COLORREF c, UINT flags) {
    SelectObject(dc, f);
    SetTextColor(dc, c);
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, flags | DT_NOPREFIX);
}
int TextHeight(HFONT f, const std::wstring& s, int width) {
    HDC dc = CreateCompatibleDC(nullptr);
    SelectObject(dc, f);
    RECT r{0, 0, std::max(1, width), 0};
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, kWrap | DT_CALCRECT);
    DeleteDC(dc);
    return r.bottom;
}
int TextWidth(HFONT f, const std::wstring& s) {
    HDC dc = CreateCompatibleDC(nullptr);
    SelectObject(dc, f);
    SIZE sz{};
    GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &sz);
    DeleteDC(dc);
    return sz.cx;
}

struct Picture {
    std::vector<unsigned> px;
    int w = 0, h = 0;
};
void Blit(HDC dc, const RECT& r, const Picture& p) {
    if (p.px.empty()) return;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = p.w;
    bi.bmiHeader.biHeight = -p.h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    SetDIBitsToDevice(dc, r.left, r.top, p.w, p.h, 0, 0, 0, p.h, p.px.data(), &bi, DIB_RGB_COLORS);
    HBRUSH br = CreateSolidBrush(Pal().border);
    FrameRect(dc, &r, br);
    DeleteObject(br);
}
void RenderInto(const PickRender& render, int entry, const RECT& r, Picture& p) {
    p.w = r.right - r.left;
    p.h = r.bottom - r.top;
    p.px.clear();
    if (render && entry >= 0 && p.w > 0 && p.h > 0) render(entry, p.w, p.h, p.px);
    if (p.px.size() != (size_t)p.w * p.h) p.px.clear();
}

// A large sample picture like the CRT model card's: the picture and, at its right, the middle of the color bars
// enlarged 4 times, so the mask and the lines show (0.37).
struct Sample {
    Picture main, inset;
    int entry = -2;
    bool model = false;
    RECT crop{};   // in main's pixels
};
void RenderSampleInto(const PickRender& render, int entry, const RECT& r, int gap, Sample& out) {
    const int h = r.bottom - r.top, insetW = std::max(1, h * 64 / 76);
    RECT main{r.left, r.top, r.right - insetW - gap, r.bottom};
    RenderInto(render, entry, main, out.main);
    out.inset = Picture{};
    out.entry = entry;
    if (out.main.px.empty()) return;
    const int w = out.main.w;
    const int cw = std::max(1, (insetW + 3) / 4), ch = std::max(1, (h + 3) / 4);
    const int cx = std::clamp((int)(w * 0.30) - cw / 2, 0, std::max(0, w - cw)), cy = std::clamp(h / 2 - ch / 2, 0, std::max(0, h - ch));
    out.crop = {cx, cy, cx + cw, cy + ch};
    out.inset.w = insetW;
    out.inset.h = h;
    out.inset.px.resize((size_t)insetW * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < insetW; ++x)
            out.inset.px[(size_t)y * insetW + x] = out.main.px[(size_t)std::min(h - 1, cy + y / 4) * w + std::min(w - 1, cx + x / 4)];
}
void DrawSample(HDC dc, const Ui& ui, const RECT& r, const Sample& smp, HFONT chipFont) {
    if (smp.main.px.empty()) return;
    RECT main{r.left, r.top, r.left + smp.main.w, r.bottom};
    RECT inset{r.right - smp.inset.w, r.top, r.right, r.bottom};
    Blit(dc, main, smp.main);
    Blit(dc, inset, smp.inset);
    // Where the inset comes from: a light frame with a dark edge (seen on any color).
    const int t = std::max(1, P(ui, 1));
    for (int ring = 0; ring < 2; ++ring) {
        HBRUSH br = CreateSolidBrush(ring ? RGB(20, 22, 26) : RGB(235, 238, 242));
        const RECT f{main.left + smp.crop.left - (ring + 1) * t, main.top + smp.crop.top - (ring + 1) * t,
                     main.left + smp.crop.right + (ring + 1) * t, main.top + smp.crop.bottom + (ring + 1) * t};
        const RECT edges[4] = {{f.left, f.top, f.right, f.top + t}, {f.left, f.bottom - t, f.right, f.bottom},
                               {f.left, f.top, f.left + t, f.bottom}, {f.right - t, f.top, f.right, f.bottom}};
        for (const RECT& e : edges) FillRect(dc, &e, br);
        DeleteObject(br);
    }
    RECT chip{r.right - P(ui, 24), r.bottom - P(ui, 17), r.right - P(ui, 2), r.bottom - P(ui, 2)};
    Fill(dc, chip, RGB(20, 22, 26));
    Text(dc, L"4×", chip, chipFont, RGB(220, 224, 230), kLine | DT_CENTER);
}

// A button like the dialogs': primary is filled with the accent.
struct Btn {
    RECT rc{};
    std::wstring label;
    bool primary = false;
    int id = 0;
};
void DrawButton(HDC dc, const Ui& ui, const Btn& b, bool hot, bool down, bool focus, bool enabled = true) {
    const auto& pal = Pal();
    COLORREF fill = hot && enabled ? pal.hover : pal.surface, border = pal.border;
    if (b.primary && enabled) {
        fill = down ? Mix(pal.accentFill, RGB(0, 0, 0), 0.15f) : hot ? Mix(pal.accentFill, RGB(255, 255, 255), 0.12f) : pal.accentFill;
        border = fill;
    }
    if (down && !b.primary) fill = pal.page;
    Round(dc, ui, b.rc, 6, fill, border);
    if (focus) FocusRing(dc, ui, b.rc, 6);
    const COLORREF tc = !enabled ? pal.muted : b.primary ? pal.onAccent : pal.text;
    Text(dc, b.label, b.rc, ui.body, tc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}
int ButtonWidth(const Ui& ui, const std::wstring& label) {
    return std::max(P(ui, 96), TextWidth(ui.body, label) + P(ui, 36));
}

void ApplyFrame(HWND hwnd, bool round) {
    BOOL dark = Pal().dark;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    COLORREF caption = Pal().surface;
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
    COLORREF border = Pal().divider;
    DwmSetWindowAttribute(hwnd, 34 /* DWMWA_BORDER_COLOR */, &border, sizeof(border));
    if (round) {
        int pref = 2;   // DWMWCP_ROUND (Windows 11)
        DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &pref, sizeof(pref));
    }
}

void PutOnClipboard(HWND hwnd, const std::wstring& text) {
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        if (void* p = GlobalLock(h)) {
            memcpy(p, text.c_str(), bytes);
            GlobalUnlock(h);
            if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
        } else GlobalFree(h);
    }
    CloseClipboard();
}

std::wstring Lower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

// Runs a modal loop until *done; WM_QUIT is passed on.
bool ModalLoop(const bool& done) {
    MSG m;
    while (!done) {
        if (!GetMessageW(&m, nullptr, 0, 0)) {
            PostQuitMessage((int)m.wParam);
            return false;
        }
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return true;
}

void RegisterClassOnce(const wchar_t* name, WNDPROC proc, UINT style) {
    WNDCLASSEXW wc{sizeof(wc)};
    HINSTANCE inst = GetModuleHandleW(nullptr);
    if (GetClassInfoExW(inst, name, &wc)) return;
    wc = WNDCLASSEXW{sizeof(wc)};
    wc.style = style;
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = name;
    RegisterClassExW(&wc);
}

// ---------------------------------------------------------------- Browse presets

const wchar_t* kBrowseClass = L"PhosphorBrowse";
enum Focus { kFSearch, kFGroups, kFList, kFUse, kFMore, kFClose, kFocusCount };
// Hit codes.
enum { kHitNone = 0, kHitUse, kHitMore, kHitClose, kHitFolder, kHitThumb, kHitGroup = 100, kHitRow = 1000 };

struct Browse {
    BrowseHost* host = nullptr;
    HWND hwnd = nullptr, edit = nullptr;
    HBRUSH editBrush = nullptr;
    Ui ui;
    int group = -1;              // -1: All
    std::wstring query;
    std::vector<int> shown;      // entries in the list, after the group and the search
    int sel = -1;                // index into shown
    int scroll = 0;              // pixels
    // layout
    RECT search{}, groupsRc{}, list{}, preview{}, pic{}, footer{}, folder{}, note{};
    std::vector<RECT> groupRc;   // [0] All, [1 + n] group n
    Btn buttons[3];              // Use, More..., Close
    int rowH = 0;
    // pictures
    std::map<int, Picture> thumbs;
    Sample big;
    // interaction
    int focus = kFList;
    bool keyboard = true;
    int hot = kHitNone, pressed = kHitNone;
    bool tracking = false, dragging = false;
    int dragY = 0, dragScroll = 0;
    bool done = false;
    int result = -1;
};

int Entry(const Browse& b) { return b.sel >= 0 && b.sel < (int)b.shown.size() ? b.shown[b.sel] : -1; }
int ContentH(const Browse& b) { return (int)b.shown.size() * b.rowH; }
int MaxScroll(const Browse& b) { return std::max(0, ContentH(b) - (int)(b.list.bottom - b.list.top)); }

void Filter(Browse& b) {
    const int keep = Entry(b);
    b.shown.clear();
    const std::wstring q = Lower(b.query);
    auto add = [&](int e) {
        const PickEntry& p = b.host->entries[e];
        if (q.empty() || Lower(p.name).find(q) != std::wstring::npos || Lower(p.description).find(q) != std::wstring::npos)
            b.shown.push_back(e);
    };
    if (b.group >= 0 && b.group < (int)b.host->groups.size()) {
        for (int e : b.host->groups[b.group].entries) add(e);
    } else {
        for (int e = 0; e < (int)b.host->entries.size(); ++e) add(e);
    }
    auto it = std::find(b.shown.begin(), b.shown.end(), keep);
    b.sel = it != b.shown.end() ? (int)(it - b.shown.begin()) : b.shown.empty() ? -1 : 0;
    b.scroll = std::clamp(b.scroll, 0, MaxScroll(b));
}

void EnsureVisible(Browse& b) {
    if (b.sel < 0) return;
    const int h = b.list.bottom - b.list.top, top = b.sel * b.rowH;
    if (top < b.scroll) b.scroll = top;
    else if (top + b.rowH > b.scroll + h) b.scroll = top + b.rowH - h;
    b.scroll = std::clamp(b.scroll, 0, MaxScroll(b));
}

void Layout(Browse& b) {
    RECT c;
    GetClientRect(b.hwnd, &c);
    const Ui& ui = b.ui;
    const int pad = P(ui, 16), gap = P(ui, 12), W = c.right, H = c.bottom;
    b.rowH = P(ui, 60);
    b.footer = {0, H - P(ui, 64), W, H};
    const int bottom = b.footer.top - pad;
    const int groupsW = P(ui, 156);
    const int previewW = std::clamp((int)(W * 0.34f), P(ui, 240), P(ui, 360));
    const int listL = pad + groupsW + gap, listR = W - pad - previewW - P(ui, 16);
    b.search = {listL, pad, listR, pad + P(ui, 32)};
    const int listTop = b.search.bottom + P(ui, 8);
    b.list = {listL, listTop, listR, listTop + std::max(1, (bottom - listTop) / b.rowH) * b.rowH};   // whole rows
    b.groupsRc = {pad, pad, pad + groupsW, bottom};
    b.groupRc.clear();
    const int n = 1 + (int)b.host->groups.size();
    const int gh = std::max(P(ui, 26), std::min(P(ui, 32), (bottom - pad) / std::max(1, n)));
    for (int i = 0; i < n; ++i) b.groupRc.push_back({pad, pad + i * gh, pad + groupsW, pad + (i + 1) * gh});
    b.preview = {W - pad - previewW, pad, W - pad, bottom};
    b.pic = {b.preview.left, pad, b.preview.right, pad + (int)(previewW * 0.38f)};
    // Footer: which game Use applies to and the folder link on the left, the buttons on the right.
    const int bh = P(ui, 32), by = b.footer.top + (b.footer.bottom - b.footer.top - bh) / 2;
    int x = W - pad;
    for (int i = 2; i >= 0; --i) {
        const int w = ButtonWidth(ui, b.buttons[i].label);
        b.buttons[i].rc = {x - w, by, x, by + bh};
        x -= w + P(ui, 8);
    }
    const int lh = ui.smallH;
    const int top = b.footer.top + (b.footer.bottom - b.footer.top - 2 * lh - P(ui, 4)) / 2;
    b.note = {pad, top, x - P(ui, 8), top + lh};
    b.folder = {pad, top + lh + P(ui, 4), pad + TextWidth(ui.small, L"Open presets folder"), top + 2 * lh + P(ui, 4)};
    if (b.edit) {
        const int ix = P(ui, 10);
        const int eh = ui.bodyH;
        MoveWindow(b.edit, b.search.left + ix, b.search.top + (P(ui, 32) - eh) / 2, b.search.right - b.search.left - 2 * ix, eh,
                   TRUE);
    }
    b.scroll = std::clamp(b.scroll, 0, MaxScroll(b));
}

RECT RowRect(const Browse& b, int i) {
    const int y = b.list.top + i * b.rowH - b.scroll;
    return {b.list.left, y, b.list.right - P(b.ui, 12), y + b.rowH};
}
RECT ThumbRect(const Browse& b) {   // the scroll bar's thumb, or empty
    const int h = b.list.bottom - b.list.top, content = ContentH(b);
    if (content <= h) return {};
    const int th = std::max(P(b.ui, 28), h * h / content);
    const int y = b.list.top + (h - th) * b.scroll / std::max(1, MaxScroll(b));
    return {b.list.right - P(b.ui, 6), y, b.list.right, y + th};
}

int HitTest(const Browse& b, int x, int y) {
    POINT p{x, y};
    for (int i = 0; i < 3; ++i)
        if (PtInRect(&b.buttons[i].rc, p)) return kHitUse + i;
    if (PtInRect(&b.folder, p)) return kHitFolder;
    for (size_t i = 0; i < b.groupRc.size(); ++i)
        if (PtInRect(&b.groupRc[i], p)) return kHitGroup + (int)i;
    RECT t = ThumbRect(b);
    InflateRect(&t, P(b.ui, 4), 0);
    if (!IsRectEmpty(&t) && PtInRect(&t, p)) return kHitThumb;
    if (PtInRect(&b.list, p)) {
        const int i = (y - b.list.top + b.scroll) / std::max(1, b.rowH);
        if (i >= 0 && i < (int)b.shown.size() && x < b.list.right - P(b.ui, 12)) return kHitRow + i;
    }
    return kHitNone;
}

void SetGroup(Browse& b, int g) {
    g = std::clamp(g, -1, (int)b.host->groups.size() - 1);
    if (g == b.group) return;
    b.group = g;
    b.scroll = 0;
    const int keep = Entry(b);
    Filter(b);
    if (Entry(b) != keep) b.sel = b.shown.empty() ? -1 : 0;
    EnsureVisible(b);
    InvalidateRect(b.hwnd, nullptr, FALSE);
}

void Select(Browse& b, int i) {
    if (b.shown.empty()) return;
    b.sel = std::clamp(i, 0, (int)b.shown.size() - 1);
    EnsureVisible(b);
    InvalidateRect(b.hwnd, nullptr, FALSE);
}

void Finish(Browse& b, int result) {
    b.result = result;
    b.done = true;
}

void More(Browse& b) {
    const int e = Entry(b);
    if (e < 0 || !b.host->more) return;
    const std::wstring key = b.host->entries[e].key;
    const bool used = b.host->more(b.hwnd, e);
    SetForegroundWindow(b.hwnd);
    if (used) {
        Finish(b, -1);
        return;
    }
    // The list may have changed (renamed, removed): keep the selection on the same file when it is still there.
    b.thumbs.clear();
    b.big.entry = -2;
    if (b.group >= (int)b.host->groups.size()) b.group = -1;
    b.sel = -1;
    Filter(b);
    for (size_t i = 0; i < b.shown.size(); ++i)
        if (b.host->entries[b.shown[i]].key == key) b.sel = (int)i;
    if (b.sel < 0 && !b.shown.empty()) b.sel = 0;
    Layout(b);
    EnsureVisible(b);
    InvalidateRect(b.hwnd, nullptr, FALSE);
}

void Press(Browse& b, int hit) {
    if (hit == kHitUse) {
        if (Entry(b) >= 0) Finish(b, Entry(b));
    } else if (hit == kHitMore) {
        More(b);
    } else if (hit == kHitClose) {
        Finish(b, -1);
    } else if (hit == kHitFolder) {
        if (b.host->openFolder) b.host->openFolder();
    }
}

std::wstring AllText(const Browse& b) {
    std::wstring t = L"Browse presets\r\n";
    t += L"Group: " + (b.group < 0 ? std::wstring(L"All") : b.host->groups[b.group].name) + L"\r\n";
    t += L"Groups: All " + std::to_wstring(b.host->entries.size());
    for (const auto& g : b.host->groups) t += L", " + g.name + L" " + std::to_wstring(g.entries.size());
    t += L"\r\n";
    if (!b.query.empty()) t += L"Search: " + b.query + L"\r\n";
    if (b.shown.empty()) t += L"No presets match.\r\n";
    for (size_t i = 0; i < b.shown.size(); ++i) {
        const PickEntry& p = b.host->entries[b.shown[i]];
        t += std::wstring((int)i == b.sel ? L"* " : L"> ") + p.name + L": " + (p.inUse ? L"In use · " : L"") + p.byline +
             L" · " + p.description + L"\r\n";
    }
    if (const int e = Entry(b); e >= 0) t += L"Selected: " + b.host->entries[e].name + L"\r\n";
    t += b.host->footnote + L"\r\n[Use] [More…] [Close]";
    return t;
}

void PaintBrowse(Browse& b, HDC target) {
    const auto& pal = Pal();
    const Ui& ui = b.ui;
    RECT c;
    GetClientRect(b.hwnd, &c);
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, c.right, c.bottom);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    HGDIOBJ oldFont = SelectObject(dc, ui.body);
    SetBkMode(dc, TRANSPARENT);
    Fill(dc, c, pal.surface);
    Fill(dc, b.footer, pal.page);
    Fill(dc, {0, b.footer.top, c.right, b.footer.top + std::max(1, P(ui, 1))}, pal.divider);

    // Groups.
    for (size_t i = 0; i < b.groupRc.size(); ++i) {
        const int g = (int)i - 1;
        const RECT& r = b.groupRc[i];
        RECT in{r.left, r.top + P(ui, 2), r.right, r.bottom - P(ui, 2)};
        const bool on = g == b.group, hot = b.hot == kHitGroup + (int)i;
        if (on) Round(dc, ui, in, 6, Mix(pal.surface, pal.accent, pal.dark ? 0.20f : 0.14f));
        else if (hot) Round(dc, ui, in, 6, pal.hover);
        if (on && b.focus == kFGroups && b.keyboard) FocusRing(dc, ui, in, 6);
        const std::wstring name = g < 0 ? L"All" : b.host->groups[g].name;
        const size_t count = g < 0 ? b.host->entries.size() : b.host->groups[g].entries.size();
        RECT t{in.left + P(ui, 10), in.top, in.right - P(ui, 10), in.bottom};
        Text(dc, std::to_wstring(count), t, ui.small, pal.muted, kLine | DT_RIGHT);
        t.right -= P(ui, 28);
        Text(dc, name, t, on ? ui.strong : ui.body, pal.text, kLine);
    }

    // Search box (the text box itself is a child window).
    Round(dc, ui, b.search, 6, pal.page, b.focus == kFSearch ? pal.accent : pal.border);

    // List.
    const int saved = SaveDC(dc);
    IntersectClipRect(dc, b.list.left, b.list.top, b.list.right, b.list.bottom);
    if (b.shown.empty()) {
        const std::wstring empty = b.query.empty() ? L"No presets here yet." : L"No presets match “" + b.query + L"”.";
        RECT r{b.list.left, b.list.top + P(ui, 24), b.list.right, b.list.top + P(ui, 80)};
        Text(dc, empty, r, ui.body, pal.muted, DT_CENTER | kWrap);
    }
    const int first = std::max(0, b.scroll / std::max(1, b.rowH));
    for (int i = first; i < (int)b.shown.size(); ++i) {
        const RECT r = RowRect(b, i);
        if (r.top >= b.list.bottom) break;
        const int e = b.shown[i];
        const PickEntry& p = b.host->entries[e];
        const bool on = i == b.sel, hot = b.hot == kHitRow + i;
        RECT in{r.left, r.top + P(ui, 2), r.right, r.bottom - P(ui, 2)};
        if (on) Round(dc, ui, in, 6, Mix(pal.surface, pal.accent, pal.dark ? 0.20f : 0.14f));
        else if (hot) Round(dc, ui, in, 6, pal.hover);
        if (on && b.focus == kFList && b.keyboard) FocusRing(dc, ui, in, 6);
        const int th = P(ui, 44), tw = P(ui, 88);
        RECT tr{in.left + P(ui, 8), in.top + (in.bottom - in.top - th) / 2, in.left + P(ui, 8) + tw, 0};
        tr.bottom = tr.top + th;
        Picture& pic = b.thumbs[e];
        if (pic.w != tw || pic.h != th || pic.px.empty()) RenderInto(b.host->render, e, tr, pic);
        Blit(dc, tr, pic);
        const int tx = tr.right + P(ui, 12);
        RECT t1{tx, in.top + P(ui, 8), in.right - P(ui, 8), in.top + P(ui, 8) + ui.strongH};
        RECT t2{tx, t1.bottom + P(ui, 2), in.right - P(ui, 8), t1.bottom + P(ui, 2) + ui.smallH};
        if (p.inUse) {
            const int w = TextWidth(ui.small, L"In use");
            Text(dc, L"In use", {t1.right - w, t1.top, t1.right, t1.bottom}, ui.small, pal.accent, kLine);
            t1.right -= w + P(ui, 8);
        }
        // The group's own name is left out; in All and in search results the full name says where it belongs.
        Text(dc, b.group >= 0 && b.query.empty() ? p.title : p.name, t1, ui.strong, pal.text, kLine);
        Text(dc, p.description, t2, ui.small, pal.muted, kLine);
    }
    RestoreDC(dc, saved);
    const RECT thumb = ThumbRect(b);
    if (!IsRectEmpty(&thumb)) Round(dc, ui, thumb, 3, b.hot == kHitThumb || b.dragging ? pal.muted : pal.border);

    // Preview of the selected preset.
    const int e = Entry(b);
    if (e >= 0) {
        if (b.big.entry != e || b.big.main.h != b.pic.bottom - b.pic.top || b.big.main.px.empty() ||
            b.big.main.w + b.big.inset.w + P(ui, 6) != b.pic.right - b.pic.left)
            RenderSampleInto(b.host->render, e, b.pic, P(ui, 6), b.big);
        DrawSample(dc, ui, b.pic, b.big, ui.small);
        const PickEntry& p = b.host->entries[e];
        const int w = b.preview.right - b.preview.left;
        int y = b.pic.bottom + P(ui, 12);
        const int hh = TextHeight(ui.heading, p.name, w);
        Text(dc, p.name, {b.preview.left, y, b.preview.right, y + hh}, ui.heading, pal.text, kWrap);
        y += hh + P(ui, 2);
        const std::wstring by = (p.inUse ? L"In use · " : L"") + p.byline;
        if (!by.empty()) {
            const int bh = TextHeight(ui.small, by, w);
            Text(dc, by, {b.preview.left, y, b.preview.right, y + bh}, ui.small, pal.muted, kWrap);
            y += bh;
        }
        y += P(ui, 8);
        Text(dc, p.description, {b.preview.left, y, b.preview.right, b.preview.bottom}, ui.body, pal.text, kWrap | DT_END_ELLIPSIS);
    } else {
        Round(dc, ui, b.pic, 0, pal.page, pal.border);
    }

    // Footer.
    Text(dc, b.host->footnote, b.note, ui.small, pal.muted, kLine);
    Text(dc, L"Open presets folder", b.folder, ui.small, pal.accent, kLine);
    if (b.hot == kHitFolder) Fill(dc, {b.folder.left, b.folder.bottom - std::max(1, P(ui, 1)), b.folder.right, b.folder.bottom}, pal.accent);
    for (int i = 0; i < 3; ++i) {
        const bool enabled = i == 2 || e >= 0;
        DrawButton(dc, ui, b.buttons[i], b.hot == kHitUse + i, b.pressed == kHitUse + i && b.hot == kHitUse + i,
                   b.keyboard && b.focus == kFUse + i, enabled);
    }

    BitBlt(target, 0, 0, c.right, c.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldFont);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

void SetFocusTo(Browse& b, int f) {
    b.focus = (f + kFocusCount) % kFocusCount;
    if (b.focus == kFSearch) SetFocus(b.edit);
    else if (GetFocus() != b.hwnd) SetFocus(b.hwnd);
    InvalidateRect(b.hwnd, nullptr, FALSE);
}

// Keys from the window or from the search box. True: handled.
bool Key(Browse& b, WPARAM key) {
    const bool shift = GetKeyState(VK_SHIFT) < 0;
    const int page = std::max(1, (int)(b.list.bottom - b.list.top) / std::max(1, b.rowH) - 1);
    b.keyboard = true;
    switch (key) {
    case VK_TAB: SetFocusTo(b, b.focus + (shift ? -1 : 1)); return true;
    case VK_ESCAPE: Finish(b, -1); return true;
    case VK_RETURN:
        if (b.focus >= kFUse) Press(b, kHitUse + (b.focus - kFUse));
        else if (b.focus == kFGroups) SetFocusTo(b, kFList);
        else Press(b, kHitUse);   // the list and the search box: use the selected preset
        return true;
    case VK_UP:
    case VK_DOWN:
        if (b.focus == kFGroups) SetGroup(b, b.group + (key == VK_DOWN ? 1 : -1));
        else {
            if (b.focus != kFList && b.focus != kFSearch) SetFocusTo(b, kFList);
            Select(b, b.sel + (key == VK_DOWN ? 1 : -1));
        }
        return true;
    case VK_PRIOR: Select(b, b.sel - page); return true;
    case VK_NEXT: Select(b, b.sel + page); return true;
    case VK_HOME:
        if (b.focus == kFSearch) return false;
        Select(b, 0);
        return true;
    case VK_END:
        if (b.focus == kFSearch) return false;
        Select(b, (int)b.shown.size() - 1);
        return true;
    case VK_LEFT:
    case VK_RIGHT:
        if (b.focus == kFList || b.focus == kFGroups) SetGroup(b, b.group + (key == VK_RIGHT ? 1 : -1));
        else if (b.focus >= kFUse) SetFocusTo(b, std::clamp(b.focus + (key == VK_RIGHT ? 1 : -1), (int)kFUse, (int)kFClose));
        else return false;
        return true;
    case VK_SPACE:
        if (b.focus >= kFUse) {
            Press(b, kHitUse + (b.focus - kFUse));
            return true;
        }
        return false;
    }
    return false;
}

WNDPROC g_searchProc = nullptr;
LRESULT CALLBACK SearchProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* b = reinterpret_cast<Browse*>(GetWindowLongPtrW(GetParent(hwnd), GWLP_USERDATA));
    if (msg == WM_KEYDOWN && b && (wp == VK_TAB || wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_UP || wp == VK_DOWN ||
                                   wp == VK_PRIOR || wp == VK_NEXT)) {
        Key(*b, wp);
        return 0;
    }
    if (msg == WM_CHAR && (wp == L'\t' || wp == L'\r' || wp == L'\x1b' || wp == L'\n')) return 0;
    if (msg == WM_SETFOCUS && b) {
        b->focus = kFSearch;
        InvalidateRect(b->hwnd, nullptr, FALSE);
    }
    if (msg == WM_GETDLGCODE) return DLGC_WANTCHARS | DLGC_WANTARROWS | DLGC_HASSETSEL;
    return CallWindowProcW(g_searchProc, hwnd, msg, wp, lp);
}

LRESULT CALLBACK BrowseProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* b = reinterpret_cast<Browse*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        b = reinterpret_cast<Browse*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)b);
        b->hwnd = hwnd;
    }
    if (!b) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        PaintBrowse(*b, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        Layout(*b);
        EnsureVisible(*b);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
        RECT r{0, 0, P(b->ui, 640), P(b->ui, 420)};
        AdjustWindowRectExForDpi(&r, (DWORD)GetWindowLongW(hwnd, GWL_STYLE), FALSE, (DWORD)GetWindowLongW(hwnd, GWL_EXSTYLE),
                                 b->ui.dpi);
        mm->ptMinTrackSize = {r.right - r.left, r.bottom - r.top};
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!b->tracking) {
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd, 0};
            b->tracking = TrackMouseEvent(&t);
        }
        const int y = GET_Y_LPARAM(lp);
        if (b->dragging) {
            const int h = b->list.bottom - b->list.top, content = ContentH(*b);
            const RECT t = ThumbRect(*b);
            const int travel = std::max(1, h - (int)(t.bottom - t.top));
            b->scroll = std::clamp(b->dragScroll + (y - b->dragY) * (content - h) / travel, 0, MaxScroll(*b));
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        const int h = HitTest(*b, GET_X_LPARAM(lp), y);
        if (h != b->hot) {
            b->hot = h;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        b->tracking = false;
        b->hot = kHitNone;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && b->hot == kHitFolder) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        const int h = HitTest(*b, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        b->keyboard = false;
        b->pressed = h;
        if (h == kHitThumb) {
            b->dragging = true;
            b->dragY = GET_Y_LPARAM(lp);
            b->dragScroll = b->scroll;
        } else if (h >= kHitRow) {
            if (b->focus != kFList) SetFocusTo(*b, kFList);
            Select(*b, h - kHitRow);
            if (msg == WM_LBUTTONDBLCLK) Press(*b, kHitUse);   // double-click uses it
        } else if (h >= kHitGroup) {
            SetFocusTo(*b, kFGroups);
            SetGroup(*b, h - kHitGroup - 1);
        } else if (b->focus == kFSearch) {
            SetFocusTo(*b, kFList);
        }
        SetCapture(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        const int h = HitTest(*b, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        const int was = b->pressed;
        b->pressed = kHitNone;
        b->dragging = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        if (was == h && h >= kHitUse && h <= kHitFolder) Press(*b, h);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const int lines = -GET_WHEEL_DELTA_WPARAM(wp) * 3 / WHEEL_DELTA;
        b->scroll = std::clamp(b->scroll + lines * b->rowH / 2, 0, MaxScroll(*b));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN:
        if (Key(*b, wp)) return 0;
        if (wp == 'F' && GetKeyState(VK_CONTROL) < 0) {
            SetFocusTo(*b, kFSearch);
            return 0;
        }
        break;
    case WM_CHAR:   // typing anywhere searches
        if (wp >= 32 && wp != 127 && b->focus != kFSearch && !(b->focus >= kFUse && wp == L' ')) {
            SetFocusTo(*b, kFSearch);
            SendMessageW(b->edit, WM_CHAR, wp, lp);
        }
        return 0;
    case WM_COPY: PutOnClipboard(hwnd, AllText(*b)); return 0;
    case WM_CTLCOLOREDIT: {
        HDC edc = (HDC)wp;
        SetTextColor(edc, Pal().text);
        SetBkColor(edc, Pal().page);
        if (!b->editBrush) b->editBrush = CreateSolidBrush(Pal().page);
        return (LRESULT)b->editBrush;
    }
    case WM_COMMAND: {
        if (lp) {   // the search box
            if (HIWORD(wp) == EN_CHANGE) {
                const int n = GetWindowTextLengthW(b->edit);
                std::wstring q(n, L'\0');
                GetWindowTextW(b->edit, q.data(), n + 1);
                b->query = q;
                b->scroll = 0;
                Filter(*b);
                EnsureVisible(*b);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        const int id = LOWORD(wp);
        if (id == kBrowseUse) Press(*b, kHitUse);
        else if (id == kBrowseMore) Press(*b, kHitMore);
        else if (id == kBrowseFolder) Press(*b, kHitFolder);
        else if (id == IDCANCEL) Finish(*b, -1);
        else if (id >= kBrowseAll && id <= kBrowseAll + (int)b->host->groups.size()) SetGroup(*b, id - kBrowseAll - 1);
        else if (id >= kBrowseFirst && id < kBrowseFirst + (int)b->host->entries.size()) {
            auto it = std::find(b->shown.begin(), b->shown.end(), id - kBrowseFirst);
            if (it == b->shown.end()) {   // not in this group or search: show all
                SetWindowTextW(b->edit, L"");
                SetGroup(*b, -1);
                it = std::find(b->shown.begin(), b->shown.end(), id - kBrowseFirst);
            }
            if (it != b->shown.end()) Select(*b, (int)(it - b->shown.begin()));
        }
        return 0;
    }
    case WM_CLOSE: Finish(*b, -1); return 0;
    case WM_DPICHANGED: {
        MakeUi(b->ui, HIWORD(wp));
        SendMessageW(b->edit, WM_SETFONT, (WPARAM)b->ui.body, TRUE);
        b->thumbs.clear();
        b->big.entry = -2;
        const RECT* sug = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(hwnd, nullptr, sug->left, sug->top, sug->right - sug->left, sug->bottom - sug->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SETTINGCHANGE: InvalidateRect(hwnd, nullptr, FALSE); break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- Pick over the game

const wchar_t* kPickerClass = L"PhosphorPicker";
constexpr UINT_PTR kSettleTimer = 1;
constexpr UINT kSettleMs = 180;   // arrow keys apply once the selection rests this long (holding a key never flashes looks)
enum { kPHitNone = 0, kPHitKeep, kPHitUndo, kPHitPresets, kPHitModels, kPHitPrev, kPHitNext, kPHitRow = 1000 };

struct Picker {
    PickerHost* host = nullptr;
    HWND hwnd = nullptr;
    Ui ui;
    bool models = false;
    int group = 0;
    int sel = -1;                          // index into the list shown, -1: none yet
    struct { bool model = false; int entry = -1; } applied;   // what the game shows
    bool changed = false;
    int scroll = 0, rows = 6;
    // layout
    int width = 0, height = 0;
    RECT title{}, target{}, seg[2]{}, prev{}, next{}, groupText{}, pic{}, list{}, hint{};
    Btn buttons[2];                         // Undo, Keep
    int rowH = 0;
    Sample big;
    int hot = kPHitNone, pressed = kPHitNone;
    bool tracking = false;
    bool done = false, kept = false;
};

const std::vector<int>& Items(const Picker& k) {
    static std::vector<int> models;
    if (k.models) {
        models.resize(k.host->models.size());
        for (size_t i = 0; i < models.size(); ++i) models[i] = (int)i;
        return models;
    }
    static const std::vector<int> none;
    return k.group >= 0 && k.group < (int)k.host->groups.size() ? k.host->groups[k.group].entries : none;
}
const PickEntry& EntryOf(const Picker& k, bool model, int e) { return model ? k.host->models[e] : k.host->presets[e]; }
int MaxScroll(const Picker& k) { return std::max(0, (int)Items(k).size() - k.rows); }

// The list's selection: the item the game shows when it is in this list.
void SelectApplied(Picker& k) {
    const auto& items = Items(k);
    k.sel = -1;
    if (k.applied.model == k.models)
        for (size_t i = 0; i < items.size(); ++i)
            if (items[i] == k.applied.entry) k.sel = (int)i;
    k.scroll = std::clamp(k.sel - k.rows / 2, 0, MaxScroll(k));
}

std::wstring Hint(bool presets) {
    return presets ? L"Up and Down try a preset in the game, Left and Right change the group. Enter keeps it, Esc undoes."
                   : L"Up and Down try a CRT model in the game. Enter keeps it, Esc undoes.";
}

void LayoutPicker(Picker& k, int maxH) {
    const Ui& ui = k.ui;
    const int pad = P(ui, 16), W = P(ui, 360), cw = W - 2 * pad;
    k.rowH = P(ui, 32);
    int y = pad;
    k.title = {pad, y, W - pad, y + ui.strongH};
    k.target = {pad, k.title.bottom, W - pad, k.title.bottom + ui.smallH};
    y = k.target.bottom + P(ui, 10);
    k.seg[0] = {pad, y, pad + cw / 2, y + P(ui, 32)};
    k.seg[1] = {pad + cw / 2, y, W - pad, y + P(ui, 32)};
    y += P(ui, 40);
    k.prev = {pad, y, pad + P(ui, 32), y + P(ui, 32)};
    k.next = {W - pad - P(ui, 32), y, W - pad, y + P(ui, 32)};
    k.groupText = {k.prev.right + P(ui, 8), y, k.next.left - P(ui, 8), y + P(ui, 32)};
    y += P(ui, 40);
    k.pic = {pad, y, W - pad, y + (int)(cw * 0.34f)};
    y = k.pic.bottom + P(ui, 8);
    const std::wstring hintText = Hint(true);   // the longer one: the layout is the same in both modes
    const int hintH = TextHeight(ui.small, hintText, cw);
    const int fixedBelow = P(ui, 8) + hintH + P(ui, 12) + P(ui, 32) + pad;
    k.rows = std::clamp((maxH - y - fixedBelow) / k.rowH, 3, 5);
    k.list = {pad, y, W - pad, y + k.rows * k.rowH};
    y = k.list.bottom + P(ui, 8);
    k.hint = {pad, y, W - pad, y + hintH};
    y = k.hint.bottom + P(ui, 12);
    int x = W - pad;
    for (int i = 1; i >= 0; --i) {
        const int w = std::max(P(ui, 88), TextWidth(ui.body, k.buttons[i].label) + P(ui, 36));
        k.buttons[i].rc = {x - w, y, x, y + P(ui, 32)};
        x -= w + P(ui, 8);
    }
    k.width = W;
    k.height = y + P(ui, 32) + pad;
    k.scroll = std::clamp(k.scroll, 0, MaxScroll(k));
}

int HitTest(const Picker& k, int x, int y) {
    POINT p{x, y};
    if (PtInRect(&k.buttons[0].rc, p)) return kPHitUndo;
    if (PtInRect(&k.buttons[1].rc, p)) return kPHitKeep;
    if (PtInRect(&k.seg[0], p)) return kPHitPresets;
    if (PtInRect(&k.seg[1], p)) return kPHitModels;
    if (!k.models && PtInRect(&k.prev, p)) return kPHitPrev;
    if (!k.models && PtInRect(&k.next, p)) return kPHitNext;
    if (PtInRect(&k.list, p)) {
        const int i = k.scroll + (y - k.list.top) / std::max(1, k.rowH);
        if (i < (int)Items(k).size()) return kPHitRow + i;
    }
    return kPHitNone;
}

void ApplySelection(Picker& k) {
    KillTimer(k.hwnd, kSettleTimer);
    const auto& items = Items(k);
    if (k.sel < 0 || k.sel >= (int)items.size()) return;
    const int e = items[k.sel];
    if (k.applied.model == k.models && k.applied.entry == e) return;
    k.applied = {k.models, e};
    k.changed = true;
    if (k.host->apply) k.host->apply(k.models, e);
    InvalidateRect(k.hwnd, nullptr, FALSE);
}

void SelectItem(Picker& k, int i, bool now) {
    const auto& items = Items(k);
    if (items.empty()) return;
    k.sel = std::clamp(i, 0, (int)items.size() - 1);
    if (k.sel < k.scroll) k.scroll = k.sel;
    if (k.sel >= k.scroll + k.rows) k.scroll = k.sel - k.rows + 1;
    InvalidateRect(k.hwnd, nullptr, FALSE);
    if (now) ApplySelection(k);
    else SetTimer(k.hwnd, kSettleTimer, kSettleMs, nullptr);
}

void SetMode(Picker& k, bool models) {
    if (k.models == models) return;
    ApplySelection(k);   // a pick still settling counts
    k.models = models;
    SelectApplied(k);
    InvalidateRect(k.hwnd, nullptr, FALSE);
}

void StepGroup(Picker& k, int dir) {
    if (k.models || k.host->groups.empty()) return;
    ApplySelection(k);
    const int n = (int)k.host->groups.size();
    k.group = ((k.group + dir) % n + n) % n;
    SelectApplied(k);
    InvalidateRect(k.hwnd, nullptr, FALSE);
}

void Close(Picker& k, bool keep) {
    if (keep) ApplySelection(k);
    else {
        KillTimer(k.hwnd, kSettleTimer);
        if (k.changed && k.host->undo) k.host->undo();
    }
    k.kept = keep;
    k.done = true;
}

void PressPicker(Picker& k, int hit) {
    if (hit == kPHitKeep) Close(k, true);
    else if (hit == kPHitUndo) Close(k, false);
    else if (hit == kPHitPresets) SetMode(k, false);
    else if (hit == kPHitModels) SetMode(k, true);
    else if (hit == kPHitPrev) StepGroup(k, -1);
    else if (hit == kPHitNext) StepGroup(k, 1);
}

std::wstring AllText(const Picker& k) {
    std::wstring t = L"Pick over the game\r\nOn: " + k.host->target + L"\r\n";
    t += std::wstring(L"Showing: ") + (k.models ? L"CRT models" : L"Presets") + L"\r\n";
    if (!k.models && !k.host->groups.empty())
        t += L"Group: " + k.host->groups[k.group].name + L" (" + std::to_wstring(k.group + 1) + L" of " +
             std::to_wstring(k.host->groups.size()) + L")\r\n";
    const auto& items = Items(k);
    for (size_t i = 0; i < items.size(); ++i) {
        const bool shown = k.applied.model == k.models && k.applied.entry == items[i];
        t += std::wstring((int)i == k.sel ? L"* " : L"> ") + EntryOf(k, k.models, items[i]).title + (shown ? L" [in the game]" : L"") +
             L"\r\n";
    }
    t += L"[Undo] [Keep]";
    return t;
}

void PaintPicker(Picker& k, HDC target) {
    const auto& pal = Pal();
    const Ui& ui = k.ui;
    RECT c;
    GetClientRect(k.hwnd, &c);
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, c.right, c.bottom);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    HGDIOBJ oldFont = SelectObject(dc, ui.body);
    SetBkMode(dc, TRANSPARENT);
    Fill(dc, c, pal.surface);
    HBRUSH edge = CreateSolidBrush(pal.divider);
    FrameRect(dc, &c, edge);
    DeleteObject(edge);

    Text(dc, L"Pick over the game", k.title, ui.strong, pal.text, kLine);
    Text(dc, L"On: " + k.host->target, k.target, ui.small, pal.muted, kLine);

    // Presets | CRT models.
    RECT segAll{k.seg[0].left, k.seg[0].top, k.seg[1].right, k.seg[1].bottom};
    Round(dc, ui, segAll, 6, pal.page, pal.border);
    for (int i = 0; i < 2; ++i) {
        const bool on = (i == 1) == k.models, hot = k.hot == kPHitPresets + i;
        RECT r = k.seg[i];
        InflateRect(&r, -P(ui, 3), -P(ui, 3));
        if (on) Round(dc, ui, r, 4, pal.accentFill);
        else if (hot) Round(dc, ui, r, 4, pal.hover);
        Text(dc, i ? L"CRT models" : L"Presets", r, on ? ui.strong : ui.body, on ? pal.onAccent : pal.text,
             DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    // Group row.
    std::wstring groupLine;
    if (k.models) groupLine = std::to_wstring(k.host->models.size()) + L" CRT models";
    else if (k.host->groups.empty()) groupLine = L"No presets yet";
    else
        groupLine = k.host->groups[k.group].name + L" · " + std::to_wstring(k.host->groups[k.group].entries.size()) +
                    (k.host->groups[k.group].entries.size() == 1 ? L" preset" : L" presets");
    Text(dc, groupLine, k.groupText, ui.strong, pal.text, kLine | DT_CENTER);
    if (!k.models && k.host->groups.size() > 1)
        for (int i = 0; i < 2; ++i) {
            const RECT& r = i ? k.next : k.prev;
            const bool hot = k.hot == kPHitPrev + i, down = hot && k.pressed == kPHitPrev + i;
            Round(dc, ui, r, 6, down ? pal.page : hot ? pal.hover : pal.surface, pal.border);
            Text(dc, i ? L"›" : L"‹", r, ui.heading, pal.text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

    // The picture: the selected item, else what the game shows.
    const auto& items = Items(k);
    bool pm = k.models;
    int pe = k.sel >= 0 && k.sel < (int)items.size() ? items[k.sel] : -1;
    if (pe < 0) pm = k.applied.model, pe = k.applied.entry;
    if (pe >= 0) {
        if (pe != k.big.entry || pm != k.big.model || k.big.main.px.empty()) {
            RenderSampleInto(pm ? k.host->renderModel : k.host->renderPreset, pe, k.pic, P(ui, 6), k.big);
            k.big.model = pm;
        }
        DrawSample(dc, ui, k.pic, k.big, ui.small);
    } else {
        Round(dc, ui, k.pic, 0, pal.page, pal.border);
    }

    // List.
    for (int r = 0; r < k.rows; ++r) {
        const int i = k.scroll + r;
        if (i >= (int)items.size()) break;
        RECT rc{k.list.left, k.list.top + r * k.rowH, k.list.right, k.list.top + (r + 1) * k.rowH};
        RECT in{rc.left, rc.top + P(ui, 1), rc.right - P(ui, 10), rc.bottom - P(ui, 1)};
        const bool on = i == k.sel, hot = k.hot == kPHitRow + i;
        if (on) Round(dc, ui, in, 6, Mix(pal.surface, pal.accent, pal.dark ? 0.22f : 0.15f));
        else if (hot) Round(dc, ui, in, 6, pal.hover);
        RECT t{in.left + P(ui, 10), in.top, in.right - P(ui, 10), in.bottom};
        if (k.applied.model == k.models && k.applied.entry == items[i]) {
            const int w = TextWidth(ui.small, L"In the game");
            Text(dc, L"In the game", {t.right - w, t.top, t.right, t.bottom}, ui.small,
                 pal.dark ? Mix(pal.accent, RGB(255, 255, 255), 0.35f) : pal.accentFill, kLine);
            t.right -= w + P(ui, 8);
        }
        Text(dc, EntryOf(k, k.models, items[i]).title, t, on ? ui.strong : ui.body, pal.text, kLine);
    }
    if ((int)items.size() > k.rows) {   // where the list is scrolled to
        const int h = k.list.bottom - k.list.top, th = std::max(P(ui, 20), h * k.rows / (int)items.size());
        const int y = k.list.top + (h - th) * k.scroll / std::max(1, MaxScroll(k));
        Round(dc, ui, {k.list.right - P(ui, 4), y, k.list.right, y + th}, 2, pal.muted);
    }

    Text(dc, Hint(!k.models), k.hint,
         ui.small, pal.muted, kWrap);
    for (int i = 0; i < 2; ++i) {
        const int hit = i ? kPHitKeep : kPHitUndo;
        DrawButton(dc, ui, k.buttons[i], k.hot == hit, k.hot == hit && k.pressed == hit, false);
    }
    BitBlt(target, 0, 0, c.right, c.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldFont);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

bool PickerKey(Picker& k, WPARAM key) {
    const auto& items = Items(k);
    switch (key) {
    case VK_UP: SelectItem(k, k.sel < 0 ? 0 : k.sel - 1, false); return true;
    case VK_DOWN: SelectItem(k, k.sel < 0 ? 0 : k.sel + 1, false); return true;
    case VK_PRIOR: SelectItem(k, std::max(0, k.sel) - k.rows, false); return true;
    case VK_NEXT: SelectItem(k, std::max(0, k.sel) + k.rows, false); return true;
    case VK_HOME: SelectItem(k, 0, false); return true;
    case VK_END: SelectItem(k, (int)items.size() - 1, false); return true;
    case VK_LEFT: StepGroup(k, -1); return true;
    case VK_RIGHT: StepGroup(k, 1); return true;
    case VK_TAB: SetMode(k, !k.models); return true;
    case VK_RETURN: Close(k, true); return true;
    case VK_ESCAPE: Close(k, false); return true;
    }
    return false;
}

LRESULT CALLBACK PickerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* k = reinterpret_cast<Picker*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        k = reinterpret_cast<Picker*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)k);
        k->hwnd = hwnd;
    }
    if (!k) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        PaintPicker(*k, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_NCHITTEST: {   // the title area moves the panel
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &p);
        if (p.y < k->seg[0].top - P(k->ui, 4)) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_MOUSEMOVE: {
        if (!k->tracking) {
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd, 0};
            k->tracking = TrackMouseEvent(&t);
        }
        const int h = HitTest(*k, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));   // pointing only highlights
        if (h != k->hot) {
            k->hot = h;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        k->tracking = false;
        k->hot = kPHitNone;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        k->pressed = HitTest(*k, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        SetCapture(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        const int h = HitTest(*k, GET_X_LPARAM(lp), GET_Y_LPARAM(lp)), was = k->pressed;
        k->pressed = kPHitNone;
        if (GetCapture() == hwnd) ReleaseCapture();
        if (h == was && h >= kPHitRow) SelectItem(*k, h - kPHitRow, true);   // a click applies at once
        else if (h == was && h != kPHitNone) PressPicker(*k, h);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEWHEEL:   // scrolls without picking
        k->scroll = std::clamp(k->scroll - GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA, 0, MaxScroll(*k));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_TIMER:
        if (wp == kSettleTimer) ApplySelection(*k);
        return 0;
    case WM_KEYDOWN:
        if (PickerKey(*k, wp)) return 0;
        break;
    case WM_GETDLGCODE: return DLGC_WANTALLKEYS;
    case WM_COPY: PutOnClipboard(hwnd, AllText(*k)); return 0;
    case WM_COMMAND: {
        const int id = LOWORD(wp);
        if (id == kPickKeep) PressPicker(*k, kPHitKeep);
        else if (id == kPickUndo || id == IDCANCEL) PressPicker(*k, kPHitUndo);
        else if (id == kPickPresets) PressPicker(*k, kPHitPresets);
        else if (id == kPickModels) PressPicker(*k, kPHitModels);
        else if (id == kPickPrevGroup) PressPicker(*k, kPHitPrev);
        else if (id == kPickNextGroup) PressPicker(*k, kPHitNext);
        else if (id >= kPickFirst && id < kPickFirst + (int)Items(*k).size()) SelectItem(*k, id - kPickFirst, true);
        return 0;
    }
    case WM_CLOSE: Close(*k, false); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int BrowsePresets(HWND owner, BrowseHost& host, int startGroup, int startEntry) {
    RegisterClassOnce(kBrowseClass, BrowseProc, CS_DBLCLKS);
    ULONG_PTR gdiplus = 0;
    gp::GdiplusStartupInput gsi;
    gp::GdiplusStartup(&gdiplus, &gsi, nullptr);
    if (owner) owner = GetAncestor(owner, GA_ROOT);
    const bool ownerShown = owner && IsWindowVisible(owner) && !IsIconic(owner);

    Browse b;
    b.host = &host;
    b.buttons[0] = {{}, L"Use", true, kBrowseUse};
    b.buttons[1] = {{}, L"More…", false, kBrowseMore};
    b.buttons[2] = {{}, L"Close", false, IDCANCEL};
    b.group = startGroup >= 0 && startGroup < (int)host.groups.size() ? startGroup : -1;
    Filter(b);
    for (size_t i = 0; i < b.shown.size(); ++i)
        if (b.shown[i] == startEntry) b.sel = (int)i;

    HMONITOR mon = ownerShown ? MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST) : MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    const RECT work = mi.rcWork;
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN;
    const DWORD ex = ownerShown ? 0 : WS_EX_APPWINDOW;
    HWND hwnd = CreateWindowExW(ex, kBrowseClass, L"Browse presets", style, (work.left + work.right) / 2,
                                (work.top + work.bottom) / 2, 100, 100, ownerShown ? owner : nullptr, nullptr,
                                GetModuleHandleW(nullptr), &b);
    if (!hwnd) {
        gp::GdiplusShutdown(gdiplus);
        return -1;
    }
    MakeUi(b.ui, GetDpiForWindow(hwnd));
    ApplyFrame(hwnd, false);
    b.edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 10, 10, hwnd,
                             (HMENU)(INT_PTR)5000, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(b.edit, WM_SETFONT, (WPARAM)b.ui.body, FALSE);
    SendMessageW(b.edit, EM_LIMITTEXT, 40, 0);
    SendMessageW(b.edit, 0x1501 /* EM_SETCUEBANNER */, TRUE, (LPARAM)L"Search presets");
    g_searchProc = (WNDPROC)SetWindowLongPtrW(b.edit, GWLP_WNDPROC, (LONG_PTR)SearchProc);

    // Opens at its default size, smaller when the screen is (4K at 300% leaves 1280 x 690 DIPs).
    RECT frame{0, 0, P(b.ui, 920), P(b.ui, 600)};
    AdjustWindowRectExForDpi(&frame, style, FALSE, ex, b.ui.dpi);
    const int w = std::min<int>(frame.right - frame.left, work.right - work.left);
    const int h = std::min<int>(frame.bottom - frame.top, work.bottom - work.top);
    RECT around = work;
    if (ownerShown) GetWindowRect(owner, &around);
    int x = (around.left + around.right) / 2 - w / 2, y = (around.top + around.bottom) / 2 - h / 2;
    x = std::max<int>(work.left, std::min<int>(x, work.right - w));
    y = std::max<int>(work.top, std::min<int>(y, work.bottom - h));
    SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    Layout(b);
    EnsureVisible(b);

    const bool ownerWasEnabled = ownerShown && IsWindowEnabled(owner);
    if (ownerWasEnabled) EnableWindow(owner, FALSE);
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    const bool ok = ModalLoop(b.done);
    if (ownerWasEnabled) EnableWindow(owner, TRUE);
    if (ownerShown) SetActiveWindow(owner);
    DestroyWindow(hwnd);
    FreeUi(b.ui);
    if (b.editBrush) DeleteObject(b.editBrush);
    gp::GdiplusShutdown(gdiplus);
    return ok ? b.result : -1;
}

bool PickOverGame(HWND owner, PickerHost& host) {
    RegisterClassOnce(kPickerClass, PickerProc, 0);
    ULONG_PTR gdiplus = 0;
    gp::GdiplusStartupInput gsi;
    gp::GdiplusStartup(&gdiplus, &gsi, nullptr);
    if (owner) owner = GetAncestor(owner, GA_ROOT);

    Picker k;
    k.host = &host;
    k.buttons[0] = {{}, L"Undo", false, kPickUndo};
    k.buttons[1] = {{}, L"Keep", true, kPickKeep};
    k.models = host.startModels || host.groups.empty();
    k.group = std::clamp(host.startGroup, 0, std::max(0, (int)host.groups.size() - 1));
    k.applied = {k.models, host.startEntry};

    HWND screenOf = host.screenOf && IsWindow(host.screenOf) ? host.screenOf : owner;
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(screenOf, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT work = mi.rcWork;
    // WS_EX_TOOLWINDOW: no taskbar button of its own; topmost: stays over the game.
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kPickerClass, L"Pick over the game", WS_POPUP,
                                work.left + 50, work.bottom - 150, 100, 100, nullptr, nullptr, GetModuleHandleW(nullptr), &k);
    if (!hwnd) {
        gp::GdiplusShutdown(gdiplus);
        return false;
    }
    MakeUi(k.ui, GetDpiForWindow(hwnd));
    ApplyFrame(hwnd, true);
    LayoutPicker(k, work.bottom - work.top - 2 * P(k.ui, 24));
    SelectApplied(k);
    // TV style: the bottom left corner of the game's screen.
    const int margin = P(k.ui, 24);
    SetWindowPos(hwnd, HWND_TOPMOST, work.left + margin, std::max<int>(work.top, work.bottom - margin - k.height), k.width,
                 k.height, SWP_NOACTIVATE);

    const bool ownerShown = owner && IsWindowVisible(owner);
    if (ownerShown) {
        ShowWindow(owner, SW_HIDE);
        EnableWindow(owner, FALSE);   // as for a dialog: a panel is open
    }
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    const bool ok = ModalLoop(k.done);
    DestroyWindow(hwnd);
    if (ownerShown) {
        EnableWindow(owner, TRUE);
        ShowWindow(owner, SW_SHOW);
        SetForegroundWindow(owner);
    }
    FreeUi(k.ui);
    gp::GdiplusShutdown(gdiplus);
    return ok && k.kept;
}

}  // namespace phosphor
