#include "dialog.h"

#include <dwmapi.h>
#include <windowsx.h>
#include <commctrl.h>

#include <algorithm>
#include <cmath>

#include "../common/uifont.h"
#include "draw.h"

namespace phosphor {

namespace {

const wchar_t* kDialogClass = L"PhosphorDialog";
const wchar_t* kCaption = L"Phosphor";

DialogPalette g_pal = {true,
                       RGB(30, 33, 39),    RGB(40, 44, 52),    RGB(50, 55, 65),   RGB(238, 241, 245), RGB(166, 174, 187),
                       RGB(118, 127, 141), RGB(56, 61, 72),    RGB(74, 166, 255), RGB(36, 113, 204),  RGB(255, 255, 255),
                       RGB(71, 201, 120),  RGB(245, 194, 66),  RGB(245, 120, 120)};

// Layout, in DIPs.
constexpr float kW = 440;          // client width
constexpr float kSide = 24;        // left and right padding
constexpr float kTop = 20;
constexpr float kBottom = 20;      // under the content, above the footer
constexpr float kIcon = 26;
constexpr float kFooterH = 64;
constexpr float kButtonH = 32;
constexpr float kButtonMinW = 104;
constexpr float kLabelW = 96;      // a text box's label, left of it
constexpr float kListH = 222;      // the scrolling list
float RowH(const DlgRow& r) { return r.type == DlgRow::Heading ? 28.f : r.type == DlgRow::Check && !r.inner ? 44.f : 36.f; }

enum Kind { kField, kListRow, kChoice, kLink, kButton };
struct Hit {
    Kind kind;
    int index;
    bool operator==(const Hit& o) const { return kind == o.kind && index == o.index; }
};
constexpr Hit kNoHit{kButton, -1};

struct Block {
    RECT rc;
    std::wstring s;
};

struct State {
    DlgSpec* spec = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    float s = 1.f;
    HFONT heading = nullptr, body = nullptr, strong = nullptr, small = nullptr, smallStrong = nullptr;
    // layout
    int width = 0, height = 0;
    RECT icon{}, headingRc{};
    std::vector<Block> paras;
    RECT listTitle{};
    std::vector<RECT> itemRc;   // text; the marker sits left of it
    std::vector<RECT> fieldLabel, fieldRc;   // label line, and the box around the text box (0.20)
    std::vector<HWND> edits;
    RECT imageRc{};
    std::vector<unsigned> imagePx;
    int imagePxW = 0, imagePxH = 0;
    RECT errorRc{};
    RECT listRc{};                 // the scrolling list, and its rows from the top of their content
    std::vector<RECT> rowRc;
    int listH = 0, scroll = 0;
    bool dragThumb = false;
    HWND tip = nullptr;            // the heading's tooltip
    std::vector<RECT> choiceRc, choiceTitle, choiceDetail;
    std::vector<int> choiceTitleW;
    int bodyLineH = 0, strongLineH = 0, pillW = 0;
    RECT note{};
    std::vector<RECT> linkRc;
    RECT footer{};
    std::vector<RECT> buttonRc;
    // interaction
    Hit hot = kNoHit, pressed = kNoHit, focus = kNoHit;
    bool keyboard = false;
    bool tracking = false;
    bool done = false;
    int result = IDCANCEL;
};

int Px(const State& st, float v) { return (int)std::lround(v * st.s); }

// px: the size at 100%, in pixels (Windows 11 type ramp).
HFONT Font(const State& st, int px, int weight) { return MakeUiFont((int)std::lround(px * st.dpi / 96.f), weight); }

void FreeFonts(State& st) {
    for (HFONT* f : {&st.heading, &st.body, &st.strong, &st.small, &st.smallStrong})
        if (*f) DeleteObject(*f), *f = nullptr;
}

void MakeFonts(State& st) {
    FreeFonts(st);
    st.heading = Font(st, 16, FW_SEMIBOLD);
    st.body = Font(st, 14, FW_NORMAL);
    st.strong = Font(st, 14, FW_SEMIBOLD);
    st.small = Font(st, 12, FW_NORMAL);
    st.smallStrong = Font(st, 14, FW_SEMIBOLD);
}

constexpr UINT kWrap = DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX;

// Height of wrapped text in `width` pixels.
int Measure(HDC dc, HFONT f, const std::wstring& s, int width) {
    SelectObject(dc, f);
    RECT r{0, 0, width, 0};
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, kWrap | DT_CALCRECT);
    return r.bottom;
}

std::vector<std::wstring> Paragraphs(const std::wstring& text) {
    std::vector<std::wstring> out;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find(L"\n\n", start);
        std::wstring p = text.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
        if (!p.empty()) out.push_back(p);
        if (end == std::wstring::npos) break;
        start = end + 2;
    }
    return out;
}

std::wstring Marker(const DlgSpec& d, size_t i) { return d.numbered ? std::to_wstring(i + 1) + L"." : L""; }

void Layout(State& st) {
    const DlgSpec& d = *st.spec;
    HDC dc = CreateCompatibleDC(nullptr);
    const int x0 = Px(st, kSide), cw = Px(st, kW) - 2 * x0;
    int y = Px(st, kTop);
    st.bodyLineH = Measure(dc, st.body, L"Ag", 1000);
    st.strongLineH = Measure(dc, st.strong, L"Ag", 1000);
    st.pillW = (int)TextSize(dc, st.smallStrong, L"Recommended").cx + Px(st, 14);

    // Heading, with the icon to its left.
    int hx = x0;
    const int lineH = Measure(dc, st.heading, L"Ag", 1000);
    if (d.icon != DlgIcon::None) {
        const int is = Px(st, kIcon);
        st.icon = {x0, y + (lineH - is) / 2, x0 + is, y + (lineH - is) / 2 + is};
        hx = x0 + is + Px(st, 12);
    } else {
        st.icon = {};
    }
    // With an icon, everything under the heading lines up with the heading's text.
    const int left = hx;
    const int hh = Measure(dc, st.heading, d.heading, x0 + cw - hx);
    st.headingRc = {hx, y, x0 + cw, y + hh};
    y += hh;

    st.imageRc = {};
    const bool image = d.renderImage && d.imageW > 0 && d.imageH > 0;
    const int imageTop = y + Px(st, 12), textLeft = image ? left + Px(st, d.imageW + 16) : left;
    st.paras.clear();
    const auto paras = Paragraphs(d.text);
    for (size_t i = 0; i < paras.size(); ++i) {
        y += Px(st, i || image ? 12 : 6);
        const int h = Measure(dc, st.body, paras[i], x0 + cw - textLeft);
        st.paras.push_back({{textLeft, y, x0 + cw, y + h}, paras[i]});
        y += h;
    }

    if (image) {
        const int textBottom = y, w = Px(st, d.imageW), h = Px(st, d.imageH);
        y = imageTop;
        st.imageRc = {left, y, left + w, y + h};
        if (w != st.imagePxW || h != st.imagePxH) {
            st.imagePx.clear();
            d.renderImage(w, h, st.imagePx);
            st.imagePxW = w, st.imagePxH = h;
            if (st.imagePx.size() != (size_t)w * h) st.imagePx.clear();
        }
        y = std::max(y + h, textBottom);
    }

    st.listRc = {};
    st.rowRc.clear();
    st.listH = 0;
    if (!d.rows.empty()) {
        y += Px(st, 8);
        st.listRc = {left, y, x0 + cw, y + Px(st, kListH)};
        for (const auto& r : d.rows) {
            st.rowRc.push_back({left + 1, st.listH, x0 + cw - Px(st, 8), st.listH + Px(st, RowH(r))});
            st.listH = st.rowRc.back().bottom;
        }
        st.scroll = std::max(0, std::min(st.scroll, st.listH - (int)(st.listRc.bottom - st.listRc.top - 2)));
        y = st.listRc.bottom;
    }

    st.itemRc.clear();
    st.listTitle = {};
    if (!d.items.empty()) {
        y += Px(st, 16);
        if (!d.listTitle.empty()) {
            const int h = Measure(dc, st.smallStrong, d.listTitle, x0 + cw - left);
            st.listTitle = {left, y, x0 + cw, y + h};
            y += h + Px(st, 8);
        }
        const int indent = Px(st, 22);
        for (size_t i = 0; i < d.items.size(); ++i) {
            if (i) y += Px(st, 8);
            const int h = Measure(dc, st.body, d.items[i], x0 + cw - left - indent);
            st.itemRc.push_back({left + indent, y, x0 + cw, y + h});
            y += h;
        }
    }

    st.fieldLabel.clear(), st.fieldRc.clear();
    for (size_t i = 0; i < d.fields.size(); ++i) {
        y += Px(st, i == 0 ? 12 : 8);
        st.fieldLabel.push_back({left, y, left + Px(st, kLabelW), y + Px(st, 32)});
        st.fieldRc.push_back({left + Px(st, kLabelW), y, x0 + cw, y + Px(st, 32)});
        y += Px(st, 32);
    }

    st.choiceRc.clear(), st.choiceTitle.clear(), st.choiceDetail.clear(), st.choiceTitleW.clear();
    if (!d.choices.empty()) {
        y += Px(st, 16);
        const int pad = Px(st, 16), chevron = Px(st, 28);
        for (size_t i = 0; i < d.choices.size(); ++i) {
            if (i) y += Px(st, 8);
            const auto& c = d.choices[i];
            const int inner = x0 + cw - left - 2 * pad - chevron;
            const int th = Measure(dc, st.strong, c.title, inner);
            const int dh = c.detail.empty() ? 0 : Measure(dc, st.small, c.detail, inner);
            const int h = std::max(Px(st, 56), pad + th + (dh ? Px(st, 4) + dh : 0) + pad);
            const int top = y + (h - (th + (dh ? Px(st, 4) + dh : 0))) / 2;
            st.choiceRc.push_back({left, y, x0 + cw, y + h});
            st.choiceTitle.push_back({left + pad, top, left + pad + inner, top + th});
            st.choiceDetail.push_back({left + pad, top + th + Px(st, 4), left + pad + inner, top + th + Px(st, 4) + dh});
            st.choiceTitleW.push_back(std::min(inner, (int)TextSize(dc, st.strong, c.title).cx));
            y += h;
        }
    }

    st.note = {};
    if (!d.note.empty()) {
        y += Px(st, 16);
        const int h = Measure(dc, st.small, d.note, x0 + cw - left);
        st.note = {left, y, x0 + cw, y + h};
        y += h;
    }
    st.linkRc.clear();
    if (!d.links.empty()) {
        y += Px(st, d.note.empty() ? 16 : 8);
        const int h = Measure(dc, st.small, L"Ag", 1000);
        int x = left;
        for (const auto& l : d.links) {
            const int w = (int)TextSize(dc, st.small, l.label).cx;
            if (x > left && x + w > x0 + cw) x = left, y += h + Px(st, 8);
            st.linkRc.push_back({x, y, x + w, y + h});
            x += w + Px(st, 24);
        }
        y += h;
    }
    st.errorRc = {};
    if (!d.error.empty()) {
        y += Px(st, 12);
        const int h = Measure(dc, st.body, d.error, x0 + cw - left);
        st.errorRc = {left, y, x0 + cw, y + h};
        y += h;
    }
    y += Px(st, kBottom);

    st.footer = {0, y, Px(st, kW), y + Px(st, kFooterH)};
    st.buttonRc.assign(d.buttons.size(), RECT{});
    {
        const int bh = Px(st, kButtonH), gap = Px(st, 8), by = y + (Px(st, kFooterH) - bh) / 2;
        // Equally wide, at the right edge; one may sit at the left edge. Too long for that: each its own width.
        std::vector<int> ws;
        int widest = 0;
        const int n = (int)d.buttons.size();
        for (const auto& b : d.buttons) {
            ws.push_back(std::max(Px(st, kButtonMinW), (int)TextSize(dc, st.body, b.label).cx + Px(st, 24)));
            widest = std::max(widest, ws.back());
        }
        if (widest * n + gap * (n - 1) <= cw) std::fill(ws.begin(), ws.end(), widest);
        int x = x0 + cw + gap, at = x0;
        for (int i = n - 1; i >= 0; --i) {
            if (d.buttons[i].left) continue;
            x -= ws[i] + gap;
            st.buttonRc[i] = {x, by, x + ws[i], by + bh};
        }
        for (int i = 0; i < n; ++i) {
            if (!d.buttons[i].left) continue;
            st.buttonRc[i] = {at, by, at + ws[i], by + bh};
            at += ws[i] + gap;
        }
    }
    st.width = Px(st, kW);
    st.height = st.footer.bottom;
#ifdef PHOSPHOR_LAYOUT_CHECK   // tests/text_check.h
    std::wstring words = d.heading + L" " + d.text + L" " + d.note;
    for (const auto& f : d.fields) words += L" " + f.label;
    for (const auto& c : d.choices)
        if (!c.detail.empty()) words += L" " + c.title + L" " + c.detail;   // without one it is a name in a list
    for (const auto& l : d.links) words += L" " + l.label;
    if (d.listTitle != L"What's new")
        for (const auto& i : d.items) words += L" " + i;
    CheckWords(words, 35, L"a dialog");
    std::vector<RECT> boxes = st.choiceRc;
    for (const RECT& r : boxes)
        if (r.left != st.headingRc.left) LayoutFault(L"a box isn't on the heading's left edge in " + d.heading);
    boxes.insert(boxes.end(), st.fieldRc.begin(), st.fieldRc.end());
    boxes.insert(boxes.end(), st.buttonRc.begin(), st.buttonRc.end());
    CheckGaps(boxes, st.s, L"the dialog " + d.heading);
    CheckButtonRow(st.buttonRc, st.s, L"the dialog " + d.heading);
#endif
    DeleteDC(dc);
}

// ---------------------------------------------------------------- focus and hits

std::vector<Hit> FocusOrder(const State& st) {
    std::vector<Hit> out;
    for (size_t i = 0; i < st.fieldRc.size(); ++i) out.push_back({kField, (int)i});
    for (size_t i = 0; i < st.rowRc.size(); ++i)
        if (st.spec->rows[i].type != DlgRow::Heading) out.push_back({kListRow, (int)i});
    for (size_t i = 0; i < st.choiceRc.size(); ++i) out.push_back({kChoice, (int)i});
    for (size_t i = 0; i < st.linkRc.size(); ++i) out.push_back({kLink, (int)i});
    for (size_t i = 0; i < st.buttonRc.size(); ++i) out.push_back({kButton, (int)i});
    return out;
}

// A list row where it is now, cut to what the list shows (empty when it is scrolled out).
RECT RowNow(const State& st, int i) {
    RECT r = st.rowRc[i], list = st.listRc, out{};
    OffsetRect(&r, 0, st.listRc.top + 1 - st.scroll);
    InflateRect(&list, -1, -1);
    IntersectRect(&out, &r, &list);
    return out;
}

const RECT* RectOf(const State& st, Hit h) {
    if (h.index < 0) return nullptr;
    if (h.kind == kListRow) {
        static RECT r;
        if (h.index >= (int)st.rowRc.size()) return nullptr;
        r = RowNow(st, h.index);
        return &r;
    }
    const auto& v = h.kind == kField ? st.fieldRc : h.kind == kChoice ? st.choiceRc : h.kind == kLink ? st.linkRc : st.buttonRc;
    return h.index < (int)v.size() ? &v[h.index] : nullptr;
}

int IdOf(const State& st, Hit h) {
    const DlgSpec& d = *st.spec;
    if (h.index < 0) return 0;
    if (h.kind == kField) return d.fields[h.index].id;
    if (h.kind == kListRow) return d.rows[h.index].id;
    if (h.kind == kChoice) return d.choices[h.index].id;
    if (h.kind == kLink) return d.links[h.index].id;
    return d.buttons[h.index].id;
}

Hit HitTest(const State& st, int x, int y) {
    POINT p{x, y};
    for (Hit h : FocusOrder(st)) {
        RECT r = *RectOf(st, h);
        if (h.kind == kLink) InflateRect(&r, Px(st, 4), Px(st, 8));
        if (PtInRect(&r, p)) return h;
    }
    return kNoHit;
}

Hit FindId(const State& st, int id) {
    for (Hit h : FocusOrder(st))
        if (IdOf(st, h) == id) return h;
    return kNoHit;
}

void ScrollList(State& st, int to) {
    st.scroll = std::max(0, std::min(to, st.listH - (int)(st.listRc.bottom - st.listRc.top - 2)));
    InvalidateRect(st.hwnd, nullptr, FALSE);
}

bool ListThumb(const State& st, RECT* thumb) {
    const int view = st.listRc.bottom - st.listRc.top - 2;
    if (st.listH <= view) return false;
    const int h = std::max(Px(st, 24), view * view / st.listH), y = st.listRc.top + 1 + (view - h) * st.scroll / (st.listH - view);
    *thumb = {st.listRc.right - Px(st, 6), y, st.listRc.right - Px(st, 2), y + h};
    return true;
}

void SetFocusTo(State& st, Hit h) {
    st.focus = h;
    if (h.kind == kListRow && h.index >= 0) {
        const RECT& r = st.rowRc[h.index];
        const int view = st.listRc.bottom - st.listRc.top - 2;
        if (r.top < st.scroll) ScrollList(st, r.top);
        else if (r.bottom > st.scroll + view) ScrollList(st, r.bottom - view);
    }
    if (h.kind == kField && h.index >= 0 && h.index < (int)st.edits.size()) {
        if (GetFocus() != st.edits[h.index]) {
            SetFocus(st.edits[h.index]);
            SendMessageW(st.edits[h.index], EM_SETSEL, 0, -1);
        }
    } else if (GetFocus() != st.hwnd) {
        SetFocus(st.hwnd);
    }
    InvalidateRect(st.hwnd, nullptr, FALSE);
}

// Text boxes sit inside their drawn boxes, the text centered on one line.
void PlaceEdits(State& st) {
    for (size_t i = 0; i < st.edits.size() && i < st.fieldRc.size(); ++i) {
        const RECT& r = st.fieldRc[i];
        const int pad = Px(st, 10), h = st.bodyLineH + Px(st, 2);
        MoveWindow(st.edits[i], r.left + pad, r.top + (r.bottom - r.top - h) / 2, r.right - r.left - 2 * pad, h, TRUE);
    }
}

void SyncFields(State& st) {
    for (size_t i = 0; i < st.edits.size() && i < st.spec->fields.size(); ++i) {
        const int n = GetWindowTextLengthW(st.edits[i]);
        std::wstring t(n, L'\0');
        if (n) GetWindowTextW(st.edits[i], t.data(), n + 1);
        st.spec->fields[i].value = t;
    }
}

void Resize(State& st) {
    RECT r{0, 0, st.width, st.height};
    AdjustWindowRectExForDpi(&r, (DWORD)GetWindowLongW(st.hwnd, GWL_STYLE), FALSE,
                             (DWORD)GetWindowLongW(st.hwnd, GWL_EXSTYLE), st.dpi);
    SetWindowPos(st.hwnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void Finish(State& st, int id) {
    SyncFields(st);
    st.result = id;
    st.done = true;
}

void Relayout(State& st) {
    Layout(st);
    Resize(st);
    PlaceEdits(st);
    const auto order = FocusOrder(st);
    if (std::find(order.begin(), order.end(), st.focus) == order.end()) st.focus = order.empty() ? kNoHit : order.back();
    st.hot = st.pressed = kNoHit;
    InvalidateRect(st.hwnd, nullptr, FALSE);
}

// A button or choice: onButton may keep the dialog open (and change it).
void Press(State& st, int id) {
    SyncFields(st);
    if (id != st.spec->cancelId && st.spec->onButton && !st.spec->onButton(st.hwnd, id, *st.spec)) {
        Relayout(st);
        return;
    }
    Finish(st, id);
}

void Activate(State& st, Hit h) {
    if (h.index < 0) return;
    const int id = IdOf(st, h);
    if (h.kind == kField) {   // Enter in a text box presses the default button
        const DlgSpec& d = *st.spec;
        Press(st, d.defaultId ? d.defaultId : (d.buttons.empty() ? IDOK : d.buttons[0].id));
        return;
    }
    if (h.kind == kListRow) {
        if (st.spec->onRow) st.spec->onRow(id, *st.spec);
        Relayout(st);
        st.focus = h;
        return;
    }
    if (h.kind == kLink && st.spec->onLink) {
        SyncFields(st);
        if (st.spec->onLink(st.hwnd, id, *st.spec)) return Finish(st, id);
        Relayout(st);
        return;
    }
    if (h.kind == kLink) return Finish(st, id);
    Press(st, id);
}

std::wstring AllText(const DlgSpec& d) {
    std::wstring s = d.heading;
    if (!d.text.empty()) s += L"\r\n\r\n" + d.text;
    if (!d.items.empty()) {
        s += L"\r\n";
        if (!d.listTitle.empty()) s += L"\r\n" + d.listTitle;
        for (size_t i = 0; i < d.items.size(); ++i) s += L"\r\n" + (d.numbered ? Marker(d, i) : L"-") + L" " + d.items[i];
    }
    for (const auto& f : d.fields) s += L"\r\n\r\n" + f.label + L": " + f.value;
    for (const auto& r : d.rows)
        s += L"\r\n" + std::wstring(r.type == DlgRow::Check ? r.on ? L"[x] " : L"[ ] " : r.type == DlgRow::Group ? r.on ? L"v " : L"> " : L"") +
             r.label + (r.count.empty() ? L"" : L" (" + r.count + L")");
    if (!d.choices.empty()) {
        s += L"\r\n";
        for (const auto& c : d.choices) s += L"\r\n> " + c.title + (c.detail.empty() ? L"" : L": " + c.detail);
    }
    if (!d.note.empty()) s += L"\r\n\r\n" + d.note;
    if (!d.error.empty()) s += L"\r\n\r\n" + d.error;
    if (!d.links.empty()) {
        s += L"\r\n";
        for (const auto& l : d.links) s += L"\r\n[" + l.label + L"]";
    }
    if (!d.buttons.empty()) {
        s += L"\r\n\r\n";
        for (const auto& b : d.buttons) s += L"[" + b.label + L"] ";
    }
    for (wchar_t& c : s)
        if (c == L' ') c = L' ';
    return s;
}

void CopyText(State& st) {
    SyncFields(st);
    CopyToClipboard(st.hwnd, AllText(*st.spec));
}

// ---------------------------------------------------------------- painting

void Paint(State& st, HDC target) {
    const DlgSpec& d = *st.spec;
    RECT client;
    GetClientRect(st.hwnd, &client);
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, client.right, client.bottom);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(dc, st.body);
    {
        gp::Graphics g(dc);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        gp::SolidBrush bg(Gc(g_pal.surface));
        g.FillRectangle(&bg, 0, 0, (INT)client.right, (INT)client.bottom);
        gp::SolidBrush foot(Gc(g_pal.page));
        g.FillRectangle(&foot, 0, (INT)st.footer.top, (INT)client.right, (INT)(client.bottom - st.footer.top));
        gp::SolidBrush div(Gc(g_pal.divider));
        g.FillRectangle(&div, 0, (INT)st.footer.top, (INT)client.right, (INT)std::max(1, Px(st, 1)));

        if (d.icon != DlgIcon::None) {
            const COLORREF c = d.icon == DlgIcon::Info ? g_pal.accent
                               : d.icon == DlgIcon::Success ? g_pal.ok
                               : d.icon == DlgIcon::Warning ? g_pal.warn
                                                            : g_pal.bad;
            gp::SolidBrush b(Gc(c));
            const RECT& r = st.icon;
            g.FillEllipse(&b, (float)r.left, (float)r.top, (float)(r.right - r.left), (float)(r.bottom - r.top));
            const COLORREF glyph = g_pal.dark ? g_pal.page : g_pal.onAccent;
            gp::Pen pen(Gc(glyph), 2.4f * st.s);
            pen.SetStartCap(gp::LineCapRound);
            pen.SetEndCap(gp::LineCapRound);
            pen.SetLineJoin(gp::LineJoinRound);
            const float cx = (r.left + r.right) / 2.f, cy = (r.top + r.bottom) / 2.f, u = (r.right - r.left) / 26.f;
            gp::SolidBrush gb(Gc(glyph));
            if (d.icon == DlgIcon::Success) {
                gp::PointF pts[] = {{cx - 6 * u, cy + 0.5f * u}, {cx - 1.8f * u, cy + 4.5f * u}, {cx + 6 * u, cy - 4 * u}};
                g.DrawLines(&pen, pts, 3);
            } else if (d.icon == DlgIcon::Info) {
                g.DrawLine(&pen, cx, cy - 1 * u, cx, cy + 6 * u);
                g.FillEllipse(&gb, cx - 1.6f * u, cy - 7 * u, 3.2f * u, 3.2f * u);
            } else {
                g.DrawLine(&pen, cx, cy - 6 * u, cx, cy + 1 * u);
                g.FillEllipse(&gb, cx - 1.6f * u, cy + 3.5f * u, 3.2f * u, 3.2f * u);
            }
        }

        // List markers (bullets).
        if (!d.numbered)
            for (const RECT& r : st.itemRc) {
                gp::SolidBrush b(Gc(g_pal.muted));
                const float lh = (float)st.bodyLineH;
                const float cx = r.left - 13 * st.s, cy = r.top + lh / 2.f, rad = 2.6f * st.s;
                g.FillEllipse(&b, cx - rad, cy - rad, rad * 2, rad * 2);
            }

        for (size_t i = 0; i < st.fieldRc.size(); ++i) {
            const bool focused = st.focus == Hit{kField, (int)i};
            FillRound(g, st.fieldRc[i], 6 * st.s, g_pal.page, focused ? g_pal.accent : g_pal.border, st.s);
        }

        if (!st.rowRc.empty()) {
            FillRound(g, st.listRc, 6 * st.s, g_pal.page, g_pal.divider, st.s);
            g.SetClip(gp::Rect(st.listRc.left + 1, st.listRc.top + 1, st.listRc.right - st.listRc.left - 2, st.listRc.bottom - st.listRc.top - 2));
            for (size_t i = 0; i < st.rowRc.size(); ++i) {
                const auto& row = d.rows[i];
                const RECT now = RowNow(st, (int)i);
                if (now.bottom <= now.top || row.type == DlgRow::Heading) continue;
                RECT r = st.rowRc[i];
                OffsetRect(&r, 0, st.listRc.top + 1 - st.scroll);
                const Hit h{kListRow, (int)i};
                if (row.type == DlgRow::Group && st.hot == h) {
                    gp::SolidBrush b(Gc(g_pal.hover));
                    g.FillRectangle(&b, (INT)r.left, (INT)r.top, (INT)(r.right - r.left), (INT)(r.bottom - r.top));
                }
                if (row.type == DlgRow::Check && i && d.rows[i - 1].type == DlgRow::Check) {
                    gp::SolidBrush b(Gc(g_pal.divider));
                    g.FillRectangle(&b, (INT)r.left, (INT)r.top, (INT)(st.listRc.right - 1 - r.left), std::max(1, Px(st, 1)));
                }
                const float cy = (r.top + r.bottom) / 2.f;
                if (row.type == DlgRow::Check) {
                    const float side = 18 * st.s, x = r.left + Px(st, row.inner ? 36 : 14);
                    const RECT box{(LONG)x, (LONG)std::lround(cy - side / 2), (LONG)(x + side), (LONG)std::lround(cy + side / 2)};
                    FillRound(g, box, 4 * st.s, row.on ? g_pal.accentFill : st.hot == h ? g_pal.hover : g_pal.page, row.on ? g_pal.accentFill : g_pal.border, st.s);
                    if (row.on) {
                        gp::Pen pen(Gc(g_pal.onAccent), 2 * st.s);
                        gp::PointF pts[] = {{x + side * 0.26f, cy}, {x + side * 0.43f, cy + side * 0.18f}, {x + side * 0.75f, cy - side * 0.19f}};
                        g.DrawLines(&pen, pts, 3);
                    }
                    if (st.focus == h && st.keyboard) FocusRing(g, box, 4 * st.s, g_pal.accent, st.s);
                } else {
                    const float cx = r.left + 17 * st.s, a = 4 * st.s;
                    gp::Pen pen(Gc(g_pal.muted), 1.7f * st.s);
                    gp::PointF open[] = {{cx - a, cy - a / 2}, {cx, cy + a / 2}, {cx + a, cy - a / 2}}, shut[] = {{cx - a / 2, cy - a}, {cx + a / 2, cy}, {cx - a / 2, cy + a}};
                    g.DrawLines(&pen, row.on ? open : shut, 3);
                    if (st.focus == h && st.keyboard) {
                        RECT ring = r;
                        InflateRect(&ring, -Px(st, 5), -Px(st, 5));
                        FocusRing(g, ring, 4 * st.s, g_pal.accent, st.s);
                    }
                }
            }
            RECT thumb;
            if (ListThumb(st, &thumb)) FillRound(g, thumb, 2 * st.s, g_pal.border, CLR_INVALID, st.s);
            g.ResetClip();
        }

        for (size_t i = 0; i < st.choiceRc.size(); ++i) {
            const Hit h{kChoice, (int)i};
            const bool hot = st.hot == h, down = st.pressed == h && hot;
            const bool danger = d.choices[i].danger;
            FillRound(g, st.choiceRc[i], 8 * st.s, down ? g_pal.page : hot ? g_pal.hover : g_pal.surface,
                      danger ? g_pal.bad : hot ? g_pal.text : g_pal.border, st.s);
            if (st.focus == h && st.keyboard) FocusRing(g, st.choiceRc[i], 8 * st.s, g_pal.accent, st.s);
            // chevron
            const RECT& r = st.choiceRc[i];
            const float cx = r.right - 18 * st.s, cy = (r.top + r.bottom) / 2.f, a = 4 * st.s;
            gp::Pen pen(Gc(hot ? g_pal.text : g_pal.muted), 1.8f * st.s);
            pen.SetStartCap(gp::LineCapRound);
            pen.SetEndCap(gp::LineCapRound);
            gp::PointF pts[] = {{cx - a / 2, cy - a}, {cx + a / 2, cy}, {cx - a / 2, cy + a}};
            g.DrawLines(&pen, pts, 3);
            if (d.choices[i].recommended) {
                const int tw = st.pillW;
                const RECT& t = st.choiceTitle[i];
                const int x = t.left + st.choiceTitleW[i] + Px(st, 10), th = st.strongLineH;
                const int ph = Px(st, 20);
                RECT pill{x, t.top + (th - ph) / 2, x + tw, t.top + (th - ph) / 2 + ph};
                if (pill.right <= t.right + Px(st, 28))
                    FillRound(g, pill, ph / 2.f, Mix(g_pal.surface, g_pal.accent, g_pal.dark ? 0.10f : 0.12f), CLR_INVALID, st.s);
            }
        }

        for (size_t i = 0; i < st.buttonRc.size(); ++i) {
            const Hit h{kButton, (int)i};
            const auto& b = d.buttons[i];
            const bool hot = st.hot == h, down = st.pressed == h && hot;
            COLORREF fill = hot ? g_pal.hover : g_pal.surface, border = g_pal.border;
            if (b.style == kDlgPrimary) {
                fill = down ? Mix(g_pal.accentFill, RGB(0, 0, 0), 0.15f) : hot ? Mix(g_pal.accentFill, RGB(255, 255, 255), 0.12f)
                                                                         : g_pal.accentFill;
                border = fill;
            } else if (b.style == kDlgDanger) {
                border = g_pal.bad;
            }
            if (down && b.style != kDlgPrimary) fill = g_pal.page;
            FillRound(g, st.buttonRc[i], 6 * st.s, fill, border, st.s);
            if (st.focus == h && st.keyboard) FocusRing(g, st.buttonRc[i], 6 * st.s, g_pal.accent, st.s);
        }
        for (size_t i = 0; i < st.linkRc.size(); ++i)
            if (st.focus == Hit{kLink, (int)i}) {
                RECT r = st.linkRc[i];
                InflateRect(&r, Px(st, 2), 0);
                FocusRing(g, r, 3 * st.s, g_pal.accent, st.s);
            }
    }

    if (!st.imagePx.empty()) {
        const RECT& r = st.imageRc;
        DrawPixels(dc, r.left, r.top, st.imagePxW, st.imagePxH, st.imagePx);
        Frame(dc, r, 1, g_pal.border);
    }

    // Text (GDI, ClearType).
    Text(dc, d.heading, st.headingRc, st.heading, g_pal.text, kWrap);
    for (const auto& p : st.paras) Text(dc, p.s, p.rc, st.body, g_pal.text, kWrap);
    if (!d.listTitle.empty() && !d.items.empty()) Text(dc, d.listTitle, st.listTitle, st.smallStrong, g_pal.muted, kWrap);
    for (size_t i = 0; i < st.itemRc.size(); ++i) {
        Text(dc, d.items[i], st.itemRc[i], st.body, g_pal.text, kWrap);
        if (d.numbered) {
            RECT m{st.itemRc[i].left - Px(st, 22), st.itemRc[i].top, st.itemRc[i].left - Px(st, 6), st.itemRc[i].bottom};
            Text(dc, Marker(d, i), m, st.strong, g_pal.muted, DT_RIGHT | DT_SINGLELINE | DT_TOP);
        }
    }
    if (!st.rowRc.empty()) {
        const int saved = SaveDC(dc);
        IntersectClipRect(dc, st.listRc.left + 1, st.listRc.top + 1, st.listRc.right - 1, st.listRc.bottom - 1);
        for (size_t i = 0; i < st.rowRc.size(); ++i) {
            const auto& row = d.rows[i];
            RECT r = st.rowRc[i];
            OffsetRect(&r, 0, st.listRc.top + 1 - st.scroll);
            if (r.bottom <= st.listRc.top || r.top >= st.listRc.bottom) continue;
            r.right -= Px(st, 12);
            if (!row.count.empty()) Text(dc, row.count, r, st.body, g_pal.muted, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
            r.left += Px(st, row.type == DlgRow::Heading ? 12 : row.type == DlgRow::Group ? 32 : row.inner ? 62 : 40);
            if (row.type == DlgRow::Heading) r.top += Px(st, 4);
            Text(dc, row.label, r, row.type == DlgRow::Heading ? st.small : st.body, row.type == DlgRow::Heading ? g_pal.muted : g_pal.text,
                 DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }
        RestoreDC(dc, saved);
    }
    for (size_t i = 0; i < st.choiceRc.size(); ++i) {
        const auto& c = d.choices[i];
        Text(dc, c.title, st.choiceTitle[i], st.strong, c.danger ? g_pal.bad : g_pal.text, kWrap);
        if (!c.detail.empty()) Text(dc, c.detail, st.choiceDetail[i], st.small, g_pal.muted, kWrap);
        if (c.recommended) {
            const RECT& t = st.choiceTitle[i];
            const int tw = st.pillW;
            const int x = t.left + st.choiceTitleW[i] + Px(st, 10), th = st.strongLineH;
            const int ph = Px(st, 20);
            RECT pill{x, t.top + (th - ph) / 2, x + tw, t.top + (th - ph) / 2 + ph};
            if (pill.right <= t.right + Px(st, 28))
                Text(dc, L"Recommended", pill, st.smallStrong, g_pal.accent, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }
    for (size_t i = 0; i < st.fieldLabel.size(); ++i) {
        Text(dc, d.fields[i].label, st.fieldLabel[i], st.body, g_pal.text, DT_SINGLELINE | DT_VCENTER);
    }
    if (!d.note.empty()) Text(dc, d.note, st.note, st.small, g_pal.muted, kWrap);
    if (!d.error.empty()) Text(dc, d.error, st.errorRc, st.body, g_pal.bad, kWrap);
    for (size_t i = 0; i < st.linkRc.size(); ++i) {
        const bool hot = st.hot == Hit{kLink, (int)i};
        Text(dc, d.links[i].label, st.linkRc[i], st.small, g_pal.accent, DT_SINGLELINE | DT_TOP);
        if (hot) {
            RECT u{st.linkRc[i].left, st.linkRc[i].bottom - std::max(1, Px(st, 1)), st.linkRc[i].right, st.linkRc[i].bottom};
            Fill(dc, u, g_pal.accent);
        }
    }
    for (size_t i = 0; i < st.buttonRc.size(); ++i) {
        const auto& b = d.buttons[i];
        const COLORREF c = b.style == kDlgPrimary ? g_pal.onAccent : b.style == kDlgDanger ? g_pal.bad : g_pal.text;
        Text(dc, b.label, st.buttonRc[i], st.body, c,
             DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    DimBehindDialog(st.hwnd, dc, client);
    BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldFont);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

void MoveFocus(State& st, int delta) {
    const auto order = FocusOrder(st);
    if (order.empty()) return;
    auto it = std::find(order.begin(), order.end(), st.focus);
    int i = it == order.end() ? 0 : (int)(it - order.begin());
    i = (i + delta + (int)order.size()) % (int)order.size();
    st.keyboard = true;
    SetFocusTo(st, order[i]);
}

WNDPROC g_editProc = nullptr;
// Text boxes hand Tab, Enter and Esc to the dialog (and don't beep on them).
LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KEYDOWN && (wp == VK_TAB || wp == VK_RETURN || wp == VK_ESCAPE)) {
        SendMessageW(GetParent(hwnd), WM_KEYDOWN, wp, lp);
        return 0;
    }
    if (msg == WM_CHAR && (wp == L'\t' || wp == L'\r' || wp == L'\x1b' || wp == L'\n')) return 0;
    if (msg == WM_GETDLGCODE) return DLGC_WANTCHARS | DLGC_WANTARROWS | DLGC_HASSETSEL;
    return CallWindowProcW(g_editProc, hwnd, msg, wp, lp);
}

LRESULT CALLBACK DialogProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        st = reinterpret_cast<State*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        st->hwnd = hwnd;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        Paint(*st, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (RECT thumb; st->dragThumb && ListThumb(*st, &thumb)) {   // the thumb's middle follows the mouse
            const int view = st->listRc.bottom - st->listRc.top - 2, h = thumb.bottom - thumb.top;
            ScrollList(*st, (GET_Y_LPARAM(lp) - st->listRc.top - h / 2) * (st->listH - view) / std::max(1, view - h));
            return 0;
        }
        if (!st->tracking) {
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd, 0};
            st->tracking = TrackMouseEvent(&t);
        }
        Hit h = HitTest(*st, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (!(h == st->hot)) {
            st->hot = h;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        st->tracking = false;
        st->hot = kNoHit;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(hwnd, &p);
            Hit h = HitTest(*st, p.x, p.y);
            SetCursor(LoadCursorW(nullptr, h.index >= 0 && h.kind == kLink ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_MOUSEWHEEL:
        if (!st->rowRc.empty()) ScrollList(*st, st->scroll - GET_WHEEL_DELTA_WPARAM(wp) * Px(*st, 72) / WHEEL_DELTA);
        return 0;
    case WM_LBUTTONDOWN: {
        RECT thumb;
        if (!st->rowRc.empty() && ListThumb(*st, &thumb) && GET_X_LPARAM(lp) >= st->listRc.right - Px(*st, 8) && GET_X_LPARAM(lp) < st->listRc.right &&
            GET_Y_LPARAM(lp) >= st->listRc.top && GET_Y_LPARAM(lp) < st->listRc.bottom) {
            st->dragThumb = true;
            SetCapture(hwnd);
            SendMessageW(hwnd, WM_MOUSEMOVE, wp, lp);
            return 0;
        }
        Hit h = HitTest(*st, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        st->pressed = h;
        st->hot = h;
        if (h.index >= 0 && h.kind == kField) {   // the padding around a text box
            st->keyboard = false;
            SetFocusTo(*st, h);
            return 0;
        }
        if (h.index >= 0) SetCapture(hwnd);
        st->keyboard = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        if (st->dragThumb) {
            st->dragThumb = false;
            ReleaseCapture();
            return 0;
        }
        Hit h = HitTest(*st, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        Hit was = st->pressed;
        st->pressed = kNoHit;
        if (GetCapture() == hwnd) ReleaseCapture();
        InvalidateRect(hwnd, nullptr, FALSE);
        if (was.index >= 0 && h == was && was.kind != kField) {
            st->focus = h;
            Activate(*st, h);
        }
        return 0;
    }
    case WM_KEYDOWN:
        switch (wp) {
        case VK_TAB: MoveFocus(*st, GetKeyState(VK_SHIFT) < 0 ? -1 : 1); return 0;
        case VK_DOWN:
        case VK_RIGHT: MoveFocus(*st, 1); return 0;
        case VK_UP:
        case VK_LEFT: MoveFocus(*st, -1); return 0;
        case VK_RETURN: Activate(*st, st->focus); return 0;
        case VK_SPACE:
            if (st->focus.kind != kField) Activate(*st, st->focus);
            return 0;
        case VK_ESCAPE: Finish(*st, st->spec->cancelId); return 0;
        case 'C':
            if (GetKeyState(VK_CONTROL) < 0) CopyText(*st);
            return 0;
        }
        break;
    case WM_COPY: CopyText(*st); return 0;
    case WM_CTLCOLOREDIT: {
        HDC edc = (HDC)wp;
        SetTextColor(edc, BehindDialog(hwnd, g_pal.text));
        SetBkColor(edc, BehindDialog(hwnd, g_pal.page));
        SetDCBrushColor(edc, BehindDialog(hwnd, g_pal.page));
        return (LRESULT)GetStockObject(DC_BRUSH);
    }
    case WM_ENABLE:   // another dialog opened or closed over this one
        ApplyFrame(hwnd);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        return 0;
    case WM_COMMAND: {   // tests (and anyone else) can press an id
        if (lp) {   // a text box: keep the focus ring on the one that has the keyboard
            if (HIWORD(wp) == EN_SETFOCUS)
                for (size_t i = 0; i < st->edits.size(); ++i)
                    if ((HWND)lp == st->edits[i] && !(st->focus == Hit{kField, (int)i})) {
                        st->focus = Hit{kField, (int)i};
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
            return 0;
        }
        const int id = LOWORD(wp);
        Hit h = FindId(*st, id);
        if (h.index >= 0 && h.kind != kField) Activate(*st, h);
        else if (id == st->spec->cancelId) Finish(*st, id);
        return 0;
    }
    case WM_CLOSE: Finish(*st, st->spec->cancelId); return 0;
    case WM_DPICHANGED: {
        st->dpi = HIWORD(wp);
        st->s = st->dpi / 96.f;
        MakeFonts(*st);
        for (HWND e : st->edits) SendMessageW(e, WM_SETFONT, (WPARAM)st->body, TRUE);
        Layout(*st);
        PlaceEdits(*st);
        const RECT* sug = reinterpret_cast<const RECT*>(lp);
        RECT r{0, 0, st->width, st->height};
        AdjustWindowRectExForDpi(&r, (DWORD)GetWindowLongW(hwnd, GWL_STYLE), FALSE, (DWORD)GetWindowLongW(hwnd, GWL_EXSTYLE),
                                 st->dpi);
        SetWindowPos(hwnd, nullptr, sug->left, sug->top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_SETTINGCHANGE: InvalidateRect(hwnd, nullptr, FALSE); break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void Register() {
    static bool done = false;
    if (done) return;
    done = true;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DialogProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                   GetSystemMetrics(SM_CYSMICON), 0);
    wc.lpszClassName = kDialogClass;
    RegisterClassExW(&wc);
}

}  // namespace

void SetDialogPalette(const DialogPalette& p) { g_pal = p; }
const DialogPalette& DialogColors() { return g_pal; }

// Windows 11's own dialogs put a 30% black layer over the window behind them (WinUI ContentDialogSmokeFill, #4D000000).
constexpr BYTE kSmoke = 0x4D;

COLORREF BehindDialog(HWND hwnd, COLORREF c) {
    if (IsWindowEnabled(hwnd)) return c;
    const auto dim = [](int v) { return v * (255 - kSmoke) / 255; };
    return RGB(dim(GetRValue(c)), dim(GetGValue(c)), dim(GetBValue(c)));
}

void DimBehindDialog(HWND hwnd, HDC dc, const RECT& r) {
    if (IsWindowEnabled(hwnd)) return;
    gp::Graphics g(dc);
    gp::SolidBrush smoke(gp::Color(kSmoke, 0, 0, 0));
    g.FillRectangle(&smoke, (INT)r.left, (INT)r.top, (INT)(r.right - r.left), (INT)(r.bottom - r.top));
}

void ApplyFrame(HWND hwnd) {
    BOOL dark = g_pal.dark;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    COLORREF caption = BehindDialog(hwnd, g_pal.surface);
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
    COLORREF border = BehindDialog(hwnd, g_pal.border);   // clearly visible (3:1) on any window behind
    DwmSetWindowAttribute(hwnd, 34 /* DWMWA_BORDER_COLOR */, &border, sizeof(border));
}

void CenterOver(HWND hwnd, const RECT& around, const RECT& work, int w, int h) {
    int x = (around.left + around.right) / 2 - w / 2, y = (around.top + around.bottom) / 2 - h / 2;
    x = std::max<int>(work.left, std::min<int>(x, work.right - w));
    y = std::max<int>(work.top, std::min<int>(y, work.bottom - h));
    SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

bool CopyToClipboard(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    bool ok = false;
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t))) {
        if (void* p = GlobalLock(h)) {
            memcpy(p, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(h);
            ok = SetClipboardData(CF_UNICODETEXT, h) != nullptr;
        }
        if (!ok) GlobalFree(h);
    }
    CloseClipboard();
    return ok;
}

int ShowDialog(HWND owner, DlgSpec& spec) {
    Register();
    if (spec.buttons.empty()) spec.buttons.push_back({IDOK, L"Close", kDlgPrimary});

    ULONG_PTR gdiplus = 0;
    gp::GdiplusStartupInput gsi;
    gp::GdiplusStartup(&gdiplus, &gsi, nullptr);

    if (owner) owner = GetAncestor(owner, GA_ROOT);
    const bool ownerShown = owner && IsWindowVisible(owner) && !IsIconic(owner);
    HMONITOR mon;
    if (ownerShown) {
        mon = MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
    } else {
        POINT p;
        GetCursorPos(&p);
        mon = MonitorFromPoint(p, MONITOR_DEFAULTTOPRIMARY);
    }
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    const RECT work = mi.rcWork;

    State st;
    st.spec = &spec;
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD ex = ownerShown ? 0 : WS_EX_APPWINDOW;
    // Created hidden on the right monitor first, so it gets that monitor's scale.
    HWND hwnd = CreateWindowExW(ex, kDialogClass, kCaption, style, (work.left + work.right) / 2, (work.top + work.bottom) / 2,
                                100, 100, ownerShown ? owner : nullptr, nullptr, GetModuleHandleW(nullptr), &st);
    if (!hwnd) {
        gp::GdiplusShutdown(gdiplus);
        return spec.cancelId;
    }
    st.dpi = GetDpiForWindow(hwnd);
    st.s = st.dpi / 96.f;
    MakeFonts(st);
    Layout(st);
    ApplyFrame(hwnd);
    for (size_t i = 0; i < spec.fields.size(); ++i) {
        HWND e = CreateWindowExW(0, L"EDIT", spec.fields[i].value.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                 0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)(5000 + i), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(e, WM_SETFONT, (WPARAM)st.body, FALSE);
        if (!spec.fields[i].hint.empty()) SendMessageW(e, EM_SETCUEBANNER, TRUE, (LPARAM)spec.fields[i].hint.c_str());
        SendMessageW(e, EM_LIMITTEXT, (WPARAM)std::max(1, spec.fields[i].maxChars), 0);
        SendMessageW(e, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
        WNDPROC old = (WNDPROC)SetWindowLongPtrW(e, GWLP_WNDPROC, (LONG_PTR)EditProc);
        if (!g_editProc) g_editProc = old;
        st.edits.push_back(e);
    }
    PlaceEdits(st);
    if (!spec.headingTip.empty()) {
        st.tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT,
                                 CW_USEDEFAULT, CW_USEDEFAULT, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        TTTOOLINFOW ti{TTTOOLINFOW_V1_SIZE, TTF_SUBCLASS, hwnd, 1, st.headingRc};
        HDC dc = GetDC(hwnd);
        ti.rect.right = ti.rect.left + TextSize(dc, st.heading, spec.heading).cx;
        ReleaseDC(hwnd, dc);
        ti.lpszText = spec.headingTip.data();
        SendMessageW(st.tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }

    // Focus: the first text box, else the default id, else the first button.
    st.focus = !spec.fields.empty() ? Hit{kField, 0} : spec.defaultId ? FindId(st, spec.defaultId) : Hit{kButton, 0};
    if (st.focus.index < 0) st.focus = Hit{kButton, 0};
    st.keyboard = true;   // show where Enter goes until the mouse is used

    RECT frame{0, 0, st.width, st.height};
    AdjustWindowRectExForDpi(&frame, style, FALSE, ex, st.dpi);
    const int w = frame.right - frame.left, h = frame.bottom - frame.top;
    RECT around = work;
    if (ownerShown) GetWindowRect(owner, &around);
    CenterOver(hwnd, around, work, w, h);

    const bool ownerWasEnabled = ownerShown && IsWindowEnabled(owner);
    if (ownerWasEnabled) EnableWindow(owner, FALSE);
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    if (st.focus.kind == kField) SetFocusTo(st, st.focus);

    MSG m;
    bool quit = false;
    WPARAM quitCode = 0;
    while (!st.done) {
        if (!GetMessageW(&m, nullptr, 0, 0)) {
            quit = true;
            quitCode = m.wParam;
            break;
        }
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (ownerWasEnabled) EnableWindow(owner, TRUE);
    if (ownerShown) SetActiveWindow(owner);
    DestroyWindow(hwnd);
    FreeFonts(st);
    gp::GdiplusShutdown(gdiplus);
    if (quit) PostQuitMessage((int)quitCode);
    return quit ? spec.cancelId : st.result;
}

void ShowMessage(HWND owner, DlgIcon icon, const std::wstring& heading, const std::wstring& text, const std::wstring& note) {
    DlgSpec d;
    d.icon = icon;
    d.heading = heading;
    d.text = text;
    d.note = note;
    d.buttons = {{IDOK, L"Close", kDlgPrimary}};
    d.cancelId = IDOK;
    ShowDialog(owner, d);
}

}  // namespace phosphor
