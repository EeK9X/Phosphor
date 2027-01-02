#include "picker.h"

#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <map>

#include "../common/uifont.h"
#include "../common/sample.h"
#include "dialog.h"
#include "draw.h"
#include "tip.h"

namespace phosphor {

namespace {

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

// A rounded rectangle (its own GDI+ pass, so GDI text can be drawn between shapes).
void Round(HDC dc, const Ui& ui, const RECT& r, float radiusDip, COLORREF fill, COLORREF border = CLR_INVALID) {
    gp::Graphics g(dc);
    g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
    FillRound(g, r, radiusDip * ui.s, fill, border, ui.s);
}

void FocusRing(HDC dc, const Ui& ui, const RECT& r, float radiusDip) {
    gp::Graphics g(dc);
    g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    phosphor::FocusRing(g, r, radiusDip * ui.s, Pal().accent, ui.s);
}

constexpr UINT kLine = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX;
constexpr UINT kWrap = DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX;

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
    const int w = TextSize(dc, f, s).cx;
    DeleteDC(dc);
    return w;
}

struct Picture {
    std::vector<unsigned> px;
    int w = 0, h = 0;
};
void Blit(HDC dc, const RECT& r, const std::vector<unsigned>& px) {
    if (px.empty()) return;
    DrawPixels(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, px);
    Frame(dc, r, 1, Pal().border);
}
void RenderInto(const PickRender& render, int entry, const RECT& r, Picture& p) {
    p.w = r.right - r.left;
    p.h = r.bottom - r.top;
    p.px.clear();
    if (render && entry >= 0 && p.w > 0 && p.h > 0) render(entry, p.w, p.h, p.px);
    if (p.px.size() != (size_t)p.w * p.h) p.px.clear();
}

// A large sample picture like the CRT model card's: the picture and its inset at the right, so the mask and the lines
// show (0.37).
struct Sample {
    Picture main;
    SampleInset inset;
    int entry = -2;
    bool model = false;
};
void RenderSampleInto(const PickRender& render, int entry, const RECT& r, int gap, Sample& out) {
    const int insetW = std::max(1, (int)(r.bottom - r.top) * 64 / 76);
    out.entry = entry;
    RenderInto(render, entry, RECT{r.left, r.top, r.right - insetW - gap, r.bottom}, out.main);
    if (!out.main.px.empty()) out.inset = MakeSampleInset(out.main.px, out.main.w, out.main.h, insetW);
}
void DrawSample(HDC dc, const Ui& ui, const RECT& r, const Sample& smp, HFONT chipFont) {
    if (smp.main.px.empty()) return;
    const SampleInset& in = smp.inset;
    const RECT main{r.left, r.top, r.left + smp.main.w, r.bottom}, inset{r.right - in.width, r.top, r.right, r.bottom};
    Blit(dc, main, smp.main.px);
    Blit(dc, inset, in.px);
    DrawInsetMarks(dc, RECT{main.left + in.x, main.top + in.y, main.left + in.x + in.w, main.top + in.y + in.h}, inset, chipFont, ui.s);
}

// A button like the dialogs': primary is filled with the accent.
struct Btn {
    RECT rc{};
    std::wstring label;
    int style = kDlgNormal;
    int id = 0;
};
void DrawButton(HDC dc, const Ui& ui, const Btn& b, bool hot, bool down, bool focus, bool enabled = true) {
    const auto& pal = Pal();
    const bool primary = b.style == kDlgPrimary && enabled, danger = b.style == kDlgDanger && enabled;
    COLORREF fill = hot && enabled ? pal.hover : pal.surface, border = enabled ? danger ? pal.bad : pal.border : pal.divider;
    if (primary) {
        fill = down ? Mix(pal.accentFill, RGB(0, 0, 0), 0.15f) : hot ? Mix(pal.accentFill, RGB(255, 255, 255), 0.12f) : pal.accentFill;
        border = fill;
    }
    if (down && !primary && enabled) fill = pal.page;
    Round(dc, ui, b.rc, 6, fill, border);
    if (focus) FocusRing(dc, ui, b.rc, 6);
    const COLORREF tc = !enabled ? Mix(pal.surface, pal.muted, 0.7f) : primary ? pal.onAccent : danger ? pal.bad : pal.text;
    Text(dc, b.label, b.rc, primary ? ui.strong : ui.body, tc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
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
constexpr float kBrowseW = 688, kBrowseH = 508, kPad = 16, kBodyY = 60, kBodyH = 372, kSideW = 208;
// What a place in the window does: a button's id, or one of these.
enum { kHitNone = 0, kHitThumb = 1, kHitGroup = 100, kHitRow = 1000 };
// The focus: one of these, or a button's id.
enum { kFSearch = 10, kFGroups, kFList };
bool IsButton(int focus) { return focus == IDCANCEL || focus >= kBrowseUse; }

struct Browse {
    BrowseHost* host = nullptr;
    HWND hwnd = nullptr, edit = nullptr;
    Ui ui;
    int group = -1;              // -1: All
    std::wstring query;
    std::vector<int> shown;      // entries in the list, after the group and the search
    int sel = -1;                // index into shown
    int scroll = 0;              // pixels
    RECT search{}, list{}, pic{}, footer{};
    std::vector<RECT> groupRc;   // [0] All, [1 + n] group n
    std::vector<Btn> buttons;
    int rowH = 0;
    std::map<int, Picture> thumbs;
    Picture big;
    int bigEntry = -2;
    int focus = kFList;
    bool keyboard = true;
    int hot = kHitNone, pressed = kHitNone;
    bool tracking = false, dragging = false;
    int dragY = 0, dragScroll = 0;
    HoverTip tip;
    bool done = false;
    int result = -1;
};

int Entry(const Browse& b) { return b.sel >= 0 && b.sel < (int)b.shown.size() ? b.shown[b.sel] : -1; }
int ContentH(const Browse& b) { return (int)b.shown.size() * b.rowH + 2 * P(b.ui, 4); }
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
        for (const auto& g : b.host->groups)
            for (int e : g.entries) add(e);
    }
    auto it = std::find(b.shown.begin(), b.shown.end(), keep);
    b.sel = it != b.shown.end() ? (int)(it - b.shown.begin()) : b.shown.empty() ? -1 : 0;
    b.scroll = std::clamp(b.scroll, 0, MaxScroll(b));
}

void EnsureVisible(Browse& b) {
    if (b.sel < 0) return;
    const int pad = P(b.ui, 4), h = b.list.bottom - b.list.top, top = pad + b.sel * b.rowH;
    if (top - pad < b.scroll) b.scroll = top - pad;
    else if (top + b.rowH + pad > b.scroll + h) b.scroll = top + b.rowH + pad - h;
    b.scroll = std::clamp(b.scroll, 0, MaxScroll(b));
}

void Layout(Browse& b) {
    const Ui& ui = b.ui;
    const auto box = [&](float x, float y, float w, float h) { return RECT{P(ui, x), P(ui, y), P(ui, x + w), P(ui, y + h)}; };
    b.rowH = P(ui, 48);
    b.search = box(kPad, kPad, kBrowseW - 2 * kPad - 136 - 2 * 96 - 3 * 8, 32);
    b.list = box(kPad + 116 + 12, kBodyY, kBrowseW - 2 * kPad - 116 - kSideW - 24, kBodyH);
    b.groupRc.clear();
    const float gh = std::min(32.f, kBodyH / (1 + b.host->groups.size()));
    for (size_t i = 0; i <= b.host->groups.size(); ++i) b.groupRc.push_back(box(kPad, kBodyY + i * gh, 116, gh));
    b.pic = box(kBrowseW - kPad - kSideW, kBodyY, kSideW, 115);
    b.footer = box(0, kBrowseH - 60, kBrowseW, 60);

    const int e = Entry(b);
    const bool inUse = e >= 0 && b.host->entries[e].inUse;
    b.buttons = {{box(kBrowseW - kPad - 2 * 96 - 8 - 136 - 8, kPad, 136, 32), L"Add current look", kDlgNormal, kBrowseAdd},
                 {box(kBrowseW - kPad - 2 * 96 - 8, kPad, 96, 32), L"Import file", kDlgNormal, kBrowseImport},
                 {box(kBrowseW - kPad - 96, kPad, 96, 32), L"Paste text", kDlgNormal, kBrowsePaste}};
    if (e >= 0) {
        const float x = kBrowseW - kPad - kSideW, y = kBodyY + 284;
        b.buttons.push_back({box(x, y, 100, 32), L"Export file", kDlgNormal, kBrowseExport});
        b.buttons.push_back({box(x + 108, y, 100, 32), L"Copy as text", kDlgNormal, kBrowseCopy});
        if (b.host->entries[e].own) {
            b.buttons.push_back({box(x, y + 40, 100, 32), L"Rename", kDlgNormal, kBrowseRename});
            b.buttons.push_back({box(x + 108, y + 40, 100, 32), L"Delete preset", kDlgDanger, kBrowseDelete});
        }
    }
    b.buttons.push_back({box(kBrowseW - kPad - 2 * 104 - 8, kBrowseH - 46, 104, 32), L"Use", inUse ? kDlgNormal : kDlgPrimary, kBrowseUse});
    b.buttons.push_back({box(kBrowseW - kPad - 104, kBrowseH - 46, 104, 32), L"Close", kDlgNormal, IDCANCEL});
    if (b.edit)
        MoveWindow(b.edit, b.search.left + P(ui, 10), b.search.top + (P(ui, 32) - ui.bodyH) / 2, b.search.right - b.search.left - 2 * P(ui, 10),
                   ui.bodyH, TRUE);
    b.scroll = std::clamp(b.scroll, 0, MaxScroll(b));
}

bool Enabled(const Browse& b, int id) {
    return id != kBrowseUse || (Entry(b) >= 0 && !b.host->entries[Entry(b)].inUse);
}

const wchar_t* ButtonTip(int id) {
    switch (id) {
    case kBrowseAdd: return L"Keeps the look in use under Custom, for any game.";
    case kBrowseImport: return L"Adds a .phosphor file. Or drop one on this window.";
    case kBrowsePaste: return L"Adds a preset that someone sent you as text.";
    case kBrowseExport: return L"Saves a small file you can share.";
    case kBrowseCopy: return L"For pasting in a chat or forum.";
    default: return L"";
    }
}

RECT RowRect(const Browse& b, int i) {
    const int y = b.list.top + P(b.ui, 4) + i * b.rowH - b.scroll;
    return {b.list.left + P(b.ui, 4), y, b.list.right - P(b.ui, 8), y + b.rowH};
}
RECT ThumbRect(const Browse& b) {   // the scroll bar's thumb, or empty
    const int h = b.list.bottom - b.list.top, content = ContentH(b);
    if (content <= h) return {};
    const int th = std::max(P(b.ui, 28), h * h / content);
    const int y = b.list.top + (h - th) * b.scroll / std::max(1, MaxScroll(b));
    return {b.list.right - P(b.ui, 6), y, b.list.right - P(b.ui, 2), y + th};
}

int HitTest(const Browse& b, int x, int y) {
    POINT p{x, y};
    for (const Btn& k : b.buttons)
        if (PtInRect(&k.rc, p)) return k.id;
    for (size_t i = 0; i < b.groupRc.size(); ++i)
        if (PtInRect(&b.groupRc[i], p)) return kHitGroup + (int)i;
    RECT t = ThumbRect(b);
    InflateRect(&t, P(b.ui, 4), 0);
    if (!IsRectEmpty(&t) && PtInRect(&t, p)) return kHitThumb;
    if (PtInRect(&b.list, p))
        for (int i = 0; i < (int)b.shown.size(); ++i) {
            const RECT r = RowRect(b, i);
            if (PtInRect(&r, p)) return kHitRow + i;
        }
    return kHitNone;
}

void Changed(Browse& b) {
    Layout(b);
    const bool there = !IsButton(b.focus) || std::any_of(b.buttons.begin(), b.buttons.end(), [&](const Btn& k) { return k.id == b.focus; });
    if (!there) b.focus = kFList;
    EnsureVisible(b);
    InvalidateRect(b.hwnd, nullptr, FALSE);
}

void SetGroup(Browse& b, int g) {
    g = std::clamp(g, -1, (int)b.host->groups.size() - 1);
    if (g == b.group) return;
    b.group = g;
    b.scroll = 0;
    Filter(b);
    Changed(b);
}

void Select(Browse& b, int i) {
    if (b.shown.empty()) return;
    b.sel = std::clamp(i, 0, (int)b.shown.size() - 1);
    Changed(b);
}

// Selects an entry, leaving the group or the search when it isn't shown there.
void ShowEntry(Browse& b, int e) {
    auto it = std::find(b.shown.begin(), b.shown.end(), e);
    if (it == b.shown.end()) {
        b.query.clear();
        SetWindowTextW(b.edit, L"");
        b.group = -1;
        Filter(b);
        it = std::find(b.shown.begin(), b.shown.end(), e);
    }
    if (it != b.shown.end()) b.sel = (int)(it - b.shown.begin());
    Changed(b);
}

void Finish(Browse& b, int result) {
    b.result = result;
    b.done = true;
}

void Press(Browse& b, int id, const std::wstring& file = {}) {
    if (!Enabled(b, id)) return;
    const int e = Entry(b);
    if (id == IDCANCEL) Finish(b, -1);
    else if (id == kBrowseUse) Finish(b, e);
    else if (b.host->act && (e >= 0 || id <= kBrowsePaste || id == kBrowseDrop)) {
        const std::wstring key = e >= 0 ? b.host->entries[e].key : L"", group = b.group >= 0 ? b.host->groups[b.group].name : L"";
        b.tip.Hide(b.hwnd);
        const int now = b.host->act(b.hwnd, id, e, file);
        SetForegroundWindow(b.hwnd);
        if (now == kBrowseUsed) return Finish(b, -1);
        b.thumbs.clear();
        b.bigEntry = -2;
        b.group = -1;
        for (size_t i = 0; i < b.host->groups.size(); ++i)
            if (b.host->groups[i].name == group) b.group = (int)i;
        b.sel = -1;
        Filter(b);
        int keep = now;
        for (size_t i = 0; keep < 0 && i < b.host->entries.size(); ++i)
            if (b.host->entries[i].key == key) keep = (int)i;
        if (now >= 0) ShowEntry(b, now);
        else {
            for (size_t i = 0; i < b.shown.size(); ++i)
                if (b.shown[i] == keep) b.sel = (int)i;
            Changed(b);
        }
    }
}

std::wstring AllText(const Browse& b) {
    std::wstring t = L"Browse presets\r\n";
    t += L"Group: " + (b.group < 0 ? std::wstring(L"All") : b.host->groups[b.group].name) + L"\r\n";
    t += L"Groups: All " + std::to_wstring(b.host->entries.size());
    for (const auto& g : b.host->groups) t += L", " + g.name + L" " + std::to_wstring(g.entries.size());
    t += L"\r\n";
    if (!b.query.empty()) t += L"Search: " + b.query + L"\r\n";
    if (b.shown.empty()) t += L"No presets match\r\n";
    for (size_t i = 0; i < b.shown.size(); ++i) {
        const PickEntry& p = b.host->entries[b.shown[i]];
        t += std::wstring((int)i == b.sel ? L"* " : L"> ") + p.name + L": " + (p.inUse ? L"In use · " : L"") + p.byline +
             L" · " + p.description + L"\r\n";
    }
    if (const int e = Entry(b); e >= 0) t += L"Selected: " + b.host->entries[e].name + L"\r\n";
    t += b.host->footnote + L"\r\n";
    for (const Btn& k : b.buttons) t += L"[" + k.label + (Enabled(b, k.id) ? L"] " : L" (off)] ");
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

    for (size_t i = 0; i < b.groupRc.size(); ++i) {
        const int g = (int)i - 1;
        const RECT& r = b.groupRc[i];
        const bool on = g == b.group;
        if (on) Round(dc, ui, r, 6, pal.selected);
        else if (b.hot == kHitGroup + (int)i) Round(dc, ui, r, 6, pal.hover);
        if (on && b.focus == kFGroups && b.keyboard) FocusRing(dc, ui, r, 6);
        RECT t{r.left + P(ui, 10), r.top, r.right - P(ui, 10), r.bottom};
        Text(dc, std::to_wstring(g < 0 ? b.host->entries.size() : b.host->groups[g].entries.size()), t, ui.body, pal.muted, kLine | DT_RIGHT);
        t.right -= P(ui, 24);
        Text(dc, g < 0 ? std::wstring(L"All") : b.host->groups[g].name, t, on ? ui.strong : ui.body, pal.text, kLine);
    }

    // Search box (the text box itself is a child window).
    Round(dc, ui, b.search, 6, pal.page, b.focus == kFSearch ? pal.accent : pal.border);

    Round(dc, ui, b.list, 6, pal.page, pal.divider);
    const int saved = SaveDC(dc);
    IntersectClipRect(dc, b.list.left + 1, b.list.top + 1, b.list.right - 1, b.list.bottom - 1);
    if (b.shown.empty())
        Text(dc, L"No presets match", {b.list.left + P(ui, 14), b.list.top + P(ui, 14), b.list.right, b.list.top + P(ui, 34)}, ui.body, pal.muted, kLine);
    for (int i = 0; i < (int)b.shown.size(); ++i) {
        const RECT r = RowRect(b, i);
        if (r.bottom <= b.list.top) continue;
        if (r.top >= b.list.bottom) break;
        const int e = b.shown[i];
        const bool on = i == b.sel;
        if (on) Round(dc, ui, r, 6, pal.selected);
        else if (b.hot == kHitRow + i) Round(dc, ui, r, 6, pal.hover);
        if (on && b.focus == kFList && b.keyboard) {
            RECT in = r;
            InflateRect(&in, -P(ui, 4), -P(ui, 4));
            FocusRing(dc, ui, in, 3);
        }
        const int th = P(ui, 32), tw = P(ui, 56), y = (r.top + r.bottom - th) / 2;
        const RECT tr{r.left + P(ui, 8), y, r.left + P(ui, 8) + tw, y + th};
        Picture& pic = b.thumbs[e];
        if (pic.w != tw || pic.h != th || pic.px.empty()) RenderInto(b.host->render, e, tr, pic);
        Blit(dc, tr, pic.px);
        Text(dc, b.host->entries[e].title, {tr.right + P(ui, 10), r.top, r.right - P(ui, 8), r.bottom}, on ? ui.strong : ui.body, pal.text, kLine);
    }
    RestoreDC(dc, saved);
    const RECT thumb = ThumbRect(b);
    if (!IsRectEmpty(&thumb)) Round(dc, ui, thumb, 2, b.hot == kHitThumb || b.dragging ? pal.muted : pal.border);

    if (const int e = Entry(b); e >= 0) {
        if (b.bigEntry != e || b.big.px.empty() || b.big.w != b.pic.right - b.pic.left) RenderInto(b.host->render, e, b.pic, b.big), b.bigEntry = e;
        Blit(dc, b.pic, b.big.px);
        const PickEntry& p = b.host->entries[e];
        const int x = b.pic.left, right = b.pic.right;
        int y = b.pic.bottom + P(ui, 10);
        Text(dc, p.title, {x, y, right, y + P(ui, 20)}, ui.strong, pal.text, kLine);
        y += P(ui, 20);
        Text(dc, (p.inUse ? L"In use · " : L"") + p.byline, {x, y, right, y + P(ui, 20)}, ui.body, pal.muted, kLine);
        y += P(ui, 26);
        Text(dc, p.description, {x, y, right, P(ui, kBodyY + 276)}, ui.body, pal.text, kWrap | DT_END_ELLIPSIS);
    }

    int right = c.right;
    for (const Btn& k : b.buttons)
        if (k.id == kBrowseUse) right = k.rc.left;
    Text(dc, b.host->footnote, {P(ui, kPad), b.footer.top, right - P(ui, 12), b.footer.bottom}, ui.body, pal.muted, kLine);
    for (const Btn& k : b.buttons)
        DrawButton(dc, ui, k, b.hot == k.id, b.pressed == k.id && b.hot == k.id, b.keyboard && b.focus == k.id, Enabled(b, k.id));

    DimBehindDialog(b.hwnd, dc, c);
    BitBlt(target, 0, 0, c.right, c.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldFont);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

void SetFocusTo(Browse& b, int f) {
    b.focus = f;
    if (f == kFSearch) SetFocus(b.edit);
    else if (GetFocus() != b.hwnd) SetFocus(b.hwnd);
    InvalidateRect(b.hwnd, nullptr, FALSE);
}

// Tab: the search box, the three buttons beside it, the groups, the list, the preset's buttons, the footer.
void StepFocus(Browse& b, int dir) {
    std::vector<int> order{kFSearch};
    for (const Btn& k : b.buttons) {
        if (Enabled(b, k.id)) order.push_back(k.id);
        if (k.id == kBrowsePaste) order.insert(order.end(), {kFGroups, kFList});
    }
    const int n = (int)order.size(), at = (int)(std::find(order.begin(), order.end(), b.focus) - order.begin()) % n;
    SetFocusTo(b, order[(at + dir + n) % n]);
}

// Keys from the window or from the search box. True: handled.
bool Key(Browse& b, WPARAM key) {
    const int page = std::max(1, (int)(b.list.bottom - b.list.top) / std::max(1, b.rowH) - 1);
    const bool button = IsButton(b.focus);
    b.keyboard = true;
    b.tip.Hide(b.hwnd);
    switch (key) {
    case VK_TAB: StepFocus(b, GetKeyState(VK_SHIFT) < 0 ? -1 : 1); return true;
    case VK_ESCAPE: Finish(b, -1); return true;
    case VK_RETURN: Press(b, button ? b.focus : kBrowseUse); return true;
    case VK_SPACE:
        if (button) Press(b, b.focus);
        return button;
    case VK_UP:
    case VK_DOWN:
        if (b.focus == kFGroups) SetGroup(b, b.group + (key == VK_DOWN ? 1 : -1));
        else {
            if (button) SetFocusTo(b, kFList);
            Select(b, b.sel + (key == VK_DOWN ? 1 : -1));
        }
        return true;
    case VK_PRIOR: Select(b, b.sel - page); return true;
    case VK_NEXT: Select(b, b.sel + page); return true;
    case VK_HOME:
    case VK_END:
        if (b.focus == kFSearch) return false;
        Select(b, key == VK_HOME ? 0 : (int)b.shown.size() - 1);
        return true;
    case VK_LEFT:
    case VK_RIGHT:
        if (b.focus == kFSearch) return false;
        if (button) StepFocus(b, key == VK_RIGHT ? 1 : -1);
        else SetGroup(b, b.group + (key == VK_RIGHT ? 1 : -1));
        return true;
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

// The tooltip under the pointer: a button's, or the whole name of a preset that doesn't fit its row.
void TrackTip(Browse& b, int hit) {
    for (const Btn& k : b.buttons)
        if (k.id == hit) return b.tip.Move(b.hwnd, hit, k.rc, ButtonTip(hit));
    if (hit >= kHitRow) {
        const RECT r = RowRect(b, hit - kHitRow);
        const std::wstring& title = b.host->entries[b.shown[hit - kHitRow]].title;
        const bool fits = TextWidth(hit - kHitRow == b.sel ? b.ui.strong : b.ui.body, title) <= r.right - r.left - P(b.ui, 82);
        return b.tip.Move(b.hwnd, hit, r, fits ? L"" : title);
    }
    b.tip.Move(b.hwnd, -1, {}, L"");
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
    case WM_TIMER:
        if (wp == kHoverTipTimer) b->tip.Show(hwnd, b->ui.s);
        return 0;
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
        if (b->pressed == kHitNone) TrackTip(*b, h);
        if (h != b->hot) {
            b->hot = h;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        b->tip.Hide(hwnd);
        b->tracking = false;
        b->hot = kHitNone;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        const int h = HitTest(*b, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        b->tip.Hide(hwnd);
        b->keyboard = false;
        b->pressed = h;
        if (h == kHitThumb) {
            b->dragging = true;
            b->dragY = GET_Y_LPARAM(lp);
            b->dragScroll = b->scroll;
        } else if (h >= kHitRow) {
            if (b->focus != kFList) SetFocusTo(*b, kFList);
            Select(*b, h - kHitRow);
            if (msg == WM_LBUTTONDBLCLK) Press(*b, kBrowseUse);   // double-click uses it
        } else if (h >= kHitGroup && h < kBrowseUse) {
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
        if (was == h && (h == IDCANCEL || (h >= kBrowseUse && h < kHitRow))) Press(*b, h);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEWHEEL:
        b->tip.Hide(hwnd);
        b->scroll = std::clamp(b->scroll - GET_WHEEL_DELTA_WPARAM(wp) * 3 * b->rowH / 2 / WHEEL_DELTA, 0, MaxScroll(*b));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_KEYDOWN:
        if (wp == 'F' && GetKeyState(VK_CONTROL) < 0) {
            SetFocusTo(*b, kFSearch);
            return 0;
        }
        if (Key(*b, wp)) return 0;
        break;
    case WM_CHAR:   // typing anywhere searches
        if (wp >= 32 && wp != 127 && b->focus != kFSearch && !(IsButton(b->focus) && wp == L' ')) {
            SetFocusTo(*b, kFSearch);
            SendMessageW(b->edit, WM_CHAR, wp, lp);
        }
        return 0;
    case WM_DROPFILES: {
        wchar_t path[2048] = {};
        DragQueryFileW((HDROP)wp, 0, path, 2048);
        DragFinish((HDROP)wp);
        Press(*b, kBrowseDrop, path);
        return 0;
    }
    case WM_COPY: CopyToClipboard(hwnd, AllText(*b)); return 0;
    case WM_CTLCOLOREDIT: {
        HDC edc = (HDC)wp;
        SetTextColor(edc, BehindDialog(hwnd, Pal().text));
        SetBkColor(edc, BehindDialog(hwnd, Pal().page));
        SetDCBrushColor(edc, BehindDialog(hwnd, Pal().page));
        return (LRESULT)GetStockObject(DC_BRUSH);
    }
    case WM_ENABLE:   // a dialog opened or closed over this window
        ApplyFrame(hwnd);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        return 0;
    case WM_COMMAND: {
        if (lp) {   // the search box
            if (HIWORD(wp) == EN_CHANGE) {
                const int n = GetWindowTextLengthW(b->edit);
                std::wstring q(n, L'\0');
                GetWindowTextW(b->edit, q.data(), n + 1);
                b->query = q;
                b->scroll = 0;
                Filter(*b);
                Changed(*b);
            }
            return 0;
        }
        const int id = LOWORD(wp);
        if (id == IDCANCEL || (id >= kBrowseUse && id < kBrowseDrop)) Press(*b, id);
        else if (id >= kBrowseAll && id <= kBrowseAll + (int)b->host->groups.size()) SetGroup(*b, id - kBrowseAll - 1);
        else if (id >= kBrowseFirst && id < kBrowseFirst + (int)b->host->entries.size()) ShowEntry(*b, id - kBrowseFirst);
        return 0;
    }
    case WM_CLOSE: Finish(*b, -1); return 0;
    case WM_DPICHANGED: {
        MakeUi(b->ui, HIWORD(wp));
        SendMessageW(b->edit, WM_SETFONT, (WPARAM)b->ui.body, TRUE);
        b->thumbs.clear();
        b->bigEntry = -2;
        const RECT* sug = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(hwnd, nullptr, sug->left, sug->top, sug->right - sug->left, sug->bottom - sug->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        Changed(*b);
        return 0;
    }
    case WM_SETTINGCHANGE: InvalidateRect(hwnd, nullptr, FALSE); break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- Filter Overlay

const wchar_t* kPickerClass = L"PhosphorPicker";
constexpr UINT_PTR kSettleTimer = 1;
constexpr UINT kSettleMs = 180;   // arrow keys apply once the selection rests this long (holding a key never flashes looks)
enum { kPHitNone = 0, kPHitSave, kPHitUndo, kPHitModels, kPHitPresets, kPHitPrev, kPHitNext, kPHitRow = 1000 };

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
    Btn buttons[2];                         // Undo, Save
    int rowH = 0;
    Sample big;
    int hot = kPHitNone, pressed = kPHitNone;
    bool tracking = false;
    UINT closeKey = 0;                      // the shortcut's key, while it is down
    bool done = false;
    PickResult result = PickResult::Undone;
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
    return presets ? L"Up and Down try a preset in the game, Left and Right change the group. Enter saves it, Esc undoes."
                   : L"Up and Down try a CRT model in the game. Enter saves it, Esc undoes.";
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
    if (PtInRect(&k.buttons[1].rc, p)) return kPHitSave;
    if (PtInRect(&k.seg[0], p)) return kPHitModels;
    if (PtInRect(&k.seg[1], p)) return kPHitPresets;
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

void Close(Picker& k, PickResult how) {
    if (how != PickResult::Undone) ApplySelection(k);
    else {
        KillTimer(k.hwnd, kSettleTimer);
        if (k.changed && k.host->undo) k.host->undo();
    }
    k.result = how;
    k.done = true;
}

void PressPicker(Picker& k, int hit) {
    if (hit == kPHitSave) Close(k, PickResult::Saved);
    else if (hit == kPHitUndo) Close(k, PickResult::Undone);
    else if (hit == kPHitPresets) SetMode(k, false);
    else if (hit == kPHitModels) SetMode(k, true);
    else if (hit == kPHitPrev) StepGroup(k, -1);
    else if (hit == kPHitNext) StepGroup(k, 1);
}

std::wstring AllText(const Picker& k) {
    std::wstring t = L"Filter Overlay\r\n" + k.host->target + L"\r\n";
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
    t += L"[Undo] [Save]";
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
    Frame(dc, c, 1, pal.divider);

    Text(dc, L"Filter Overlay", k.title, ui.strong, pal.text, kLine);
    Text(dc, k.host->target, k.target, ui.small, pal.muted, kLine);

    // CRT models | Presets, as on the CRT filter tab.
    RECT segAll{k.seg[0].left, k.seg[0].top, k.seg[1].right, k.seg[1].bottom};
    Round(dc, ui, segAll, 6, pal.page, pal.border);
    for (int i = 0; i < 2; ++i) {
        const bool on = (i == 0) == k.models, hot = k.hot == kPHitModels + i;
        RECT r = k.seg[i];
        InflateRect(&r, -P(ui, 3), -P(ui, 3));
        if (on) {
            gp::Graphics g(dc);
            g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
            g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
            FillPageTab(g, r, pal.selected, pal.accent, ui.s);
        }
        else if (hot) Round(dc, ui, r, 4, pal.hover);
        Text(dc, i ? L"Presets" : L"CRT models", r, on ? ui.strong : ui.body, pal.text,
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
        if (on) Round(dc, ui, in, 6, pal.selected);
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
        const int hit = i ? kPHitSave : kPHitUndo;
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
    case VK_RETURN: Close(k, PickResult::Saved); return true;
    case VK_ESCAPE: Close(k, PickResult::Undone); return true;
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
    case WM_SYSKEYDOWN:
        if (k->host->closes && k->host->closes((UINT)wp)) {
            if (!(lp & (1 << 30))) k->closeKey = (UINT)wp;   // a repeat is still the press that opened the panel
            return 0;
        }
        if (msg == WM_KEYDOWN && PickerKey(*k, wp)) return 0;
        break;
    case WM_KEYUP:
    case WM_SYSKEYUP:   // once it is up: the game would see it held down and open the panel again
        if (k->closeKey && k->closeKey == wp) {
            ClosePicker(false);
            return 0;
        }
        break;
    case WM_GETDLGCODE: return DLGC_WANTALLKEYS;
    case WM_COPY: CopyToClipboard(hwnd, AllText(*k)); return 0;
    case WM_COMMAND: {
        const int id = LOWORD(wp);
        if (id == kPickSave) PressPicker(*k, kPHitSave);
        else if (id == kPickLeave) Close(*k, PickResult::Kept);
        else if (id == kPickUndo || id == IDCANCEL) PressPicker(*k, kPHitUndo);
        else if (id == kPickPresets) PressPicker(*k, kPHitPresets);
        else if (id == kPickModels) PressPicker(*k, kPHitModels);
        else if (id == kPickPrevGroup) PressPicker(*k, kPHitPrev);
        else if (id == kPickNextGroup) PressPicker(*k, kPHitNext);
        else if (id >= kPickFirst && id < kPickFirst + (int)Items(*k).size()) SelectItem(*k, id - kPickFirst, true);
        return 0;
    }
    case WM_CLOSE: Close(*k, PickResult::Undone); return 0;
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
    b.group = startGroup >= 0 && startGroup < (int)host.groups.size() ? startGroup : -1;
    Filter(b);
    for (size_t i = 0; i < b.shown.size(); ++i)
        if (b.shown[i] == startEntry) b.sel = (int)i;

    HMONITOR mon = ownerShown ? MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST) : MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    const RECT work = mi.rcWork;
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    const DWORD ex = ownerShown ? 0 : WS_EX_APPWINDOW;
    HWND hwnd = CreateWindowExW(ex, kBrowseClass, L"Browse presets", style, (work.left + work.right) / 2,
                                (work.top + work.bottom) / 2, 100, 100, ownerShown ? owner : nullptr, nullptr,
                                GetModuleHandleW(nullptr), &b);
    if (!hwnd) {
        gp::GdiplusShutdown(gdiplus);
        return -1;
    }
    MakeUi(b.ui, GetDpiForWindow(hwnd));
    ApplyFrame(hwnd);
    b.edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 10, 10, hwnd,
                             (HMENU)(INT_PTR)5000, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(b.edit, WM_SETFONT, (WPARAM)b.ui.body, FALSE);
    SendMessageW(b.edit, EM_LIMITTEXT, 40, 0);
    SendMessageW(b.edit, 0x1501 /* EM_SETCUEBANNER */, TRUE, (LPARAM)L"Search");
    g_searchProc = (WNDPROC)SetWindowLongPtrW(b.edit, GWLP_WNDPROC, (LONG_PTR)SearchProc);

    DragAcceptFiles(hwnd, TRUE);
    RECT frame{0, 0, P(b.ui, kBrowseW), P(b.ui, kBrowseH)};
    AdjustWindowRectExForDpi(&frame, style, FALSE, ex, b.ui.dpi);
    const int w = frame.right - frame.left, h = frame.bottom - frame.top;
    RECT around = work;
    if (ownerShown) GetWindowRect(owner, &around);
    CenterOver(hwnd, around, work, w, h);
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
    b.tip.Hide(hwnd);
    DestroyWindow(hwnd);
    FreeUi(b.ui);
    gp::GdiplusShutdown(gdiplus);
    return ok ? b.result : -1;
}

namespace {
HWND g_panel = nullptr;      // the Filter Overlay, while it is open
bool g_panelLeft = false;    // ClosePicker closed it
}  // namespace

void ClosePicker(bool toOwner) {
    if (!g_panel) return;
    g_panelLeft = toOwner;
    PostMessageW(g_panel, WM_COMMAND, kPickLeave, 0);
}

void BringToFront(HWND window) {
    BringWindowToTop(window);
    if (SetForegroundWindow(window) && GetForegroundWindow() == window) return;
    // Windows keeps a game in front when its shortcut came through the screen copy, which isn't the program in front: as
    // part of the game's input, Phosphor may.
    HWND front = GetForegroundWindow();
    const DWORD thread = front ? GetWindowThreadProcessId(front, nullptr) : 0;
    if (!thread || !AttachThreadInput(GetCurrentThreadId(), thread, TRUE)) return;
    BringWindowToTop(window);
    SetForegroundWindow(window);
    AttachThreadInput(GetCurrentThreadId(), thread, FALSE);
}

bool PickerOpen() { return g_panel != nullptr; }

PickResult FilterOverlay(HWND owner, PickerHost& host) {
    RegisterClassOnce(kPickerClass, PickerProc, 0);
    ULONG_PTR gdiplus = 0;
    gp::GdiplusStartupInput gsi;
    gp::GdiplusStartup(&gdiplus, &gsi, nullptr);
    if (owner) owner = GetAncestor(owner, GA_ROOT);

    Picker k;
    k.host = &host;
    k.buttons[0] = {{}, L"Undo", kDlgNormal, kPickUndo};
    k.buttons[1] = {{}, L"Save", kDlgPrimary, kPickSave};
    k.models = host.startModels || host.groups.empty();
    k.group = std::clamp(host.startGroup, 0, std::max(0, (int)host.groups.size() - 1));
    k.applied = {k.models, host.startEntry};

    HWND screenOf = host.screenOf && IsWindow(host.screenOf) ? host.screenOf : owner;
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(screenOf, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT work = mi.rcWork;
    // WS_EX_TOOLWINDOW: no taskbar button of its own; topmost: stays over the game.
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kPickerClass, L"Filter Overlay", WS_POPUP,
                                work.left + 50, work.bottom - 150, 100, 100, nullptr, nullptr, GetModuleHandleW(nullptr), &k);
    if (!hwnd) {
        gp::GdiplusShutdown(gdiplus);
        return PickResult::Undone;
    }
    MakeUi(k.ui, GetDpiForWindow(hwnd));
    ApplyFrame(hwnd);
    const int round = 2;   // DWMWCP_ROUND (Windows 11)
    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));
    LayoutPicker(k, work.bottom - work.top - 2 * P(k.ui, 24));
    SelectApplied(k);
    // TV style: the bottom left corner of the game's screen.
    const int margin = P(k.ui, 24);
    SetWindowPos(hwnd, HWND_TOPMOST, work.left + margin, std::max<int>(work.top, work.bottom - margin - k.height), k.width,
                 k.height, SWP_NOACTIVATE);

    const bool ownerShown = owner && IsWindowVisible(owner);
    ShowWindow(hwnd, SW_SHOW);
    BringToFront(hwnd);
    SetFocus(hwnd);
    if (ownerShown) {   // after the panel is in front, or Windows would bring another program there
        ShowWindow(owner, SW_HIDE);
        EnableWindow(owner, FALSE);   // as for a dialog: a panel is open
    }
    g_panel = hwnd;
    g_panelLeft = false;
    const bool ok = ModalLoop(k.done);
    g_panel = nullptr;
    if (ownerShown) EnableWindow(owner, TRUE);
    // While the panel is still there: Windows lets only the program in front choose the next one.
    const bool inGame = ok && !g_panelLeft && host.backToGame && host.backToGame(k.result == PickResult::Saved);
    DestroyWindow(hwnd);
    if (ownerShown && !inGame) {
        ShowWindow(owner, SW_SHOW);
        SetForegroundWindow(owner);
    }
    FreeUi(k.ui);
    gp::GdiplusShutdown(gdiplus);
    return ok ? k.result : PickResult::Kept;
}

}  // namespace phosphor
