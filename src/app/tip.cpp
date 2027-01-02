#include "tip.h"

#include "../common/uifont.h"
#include "dialog.h"
#include "draw.h"

namespace phosphor {

namespace {

constexpr UINT kWrap = DT_LEFT | DT_WORDBREAK | DT_NOPREFIX;
constexpr float kMaxW = 320, kPadX = 12, kPadY = 9;

HWND g_tip = nullptr;
HFONT g_font = nullptr;
float g_scale = 0;

int Px(float dip) { return (int)std::lround(dip * g_scale); }

LRESULT CALLBACK TipProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        const DialogPalette& pal = DialogColors();
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT r;
        GetClientRect(hwnd, &r);
        Fill(dc, r, pal.dark ? pal.hover : pal.surface);
        HPEN edge = CreatePen(PS_SOLID, 1, pal.border);
        HGDIOBJ op = SelectObject(dc, edge), ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RoundRect(dc, r.left, r.top, r.right, r.bottom, Px(12), Px(12));
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(edge);
        wchar_t text[1024];
        GetWindowTextW(hwnd, text, 1024);
        SetBkMode(dc, TRANSPARENT);
        HGDIOBJ old = SelectObject(dc, g_font);
        Text(dc, text, {r.left + Px(kPadX), r.top + Px(kPadY), r.right - Px(kPadX), r.bottom - Px(kPadY)}, g_font, pal.text, kWrap);
        SelectObject(dc, old);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_TIMER) {
        HideTipWindow();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

void ShowTipWindow(HWND owner, const RECT& anchor, const std::wstring& text, float scale) {
    HideTipWindow();
    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = TipProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"PhosphorTip";
    RegisterClassExW(&wc);   // fails from the second time on
    g_tip = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"PhosphorTip", text.c_str(), WS_POPUP, 0, 0, 10, 10,
                            owner, nullptr, wc.hInstance, nullptr);
    if (!g_tip) return;
    if (scale != g_scale) {
        if (g_font) DeleteObject(g_font);
        g_font = MakeUiFont((int)std::lround(14 * scale), FW_NORMAL);
        g_scale = scale;
    }
    HDC dc = GetDC(g_tip);
    RECT m{0, 0, Px(kMaxW - 2 * kPadX), 0};
    HGDIOBJ old = SelectObject(dc, g_font);
    DrawTextW(dc, text.c_str(), -1, &m, DT_CALCRECT | kWrap);
    SelectObject(dc, old);
    ReleaseDC(g_tip, dc);
    const int w = m.right + Px(2 * kPadX) + 2, h = m.bottom + Px(2 * kPadY) + 2;
    RECT win;
    GetWindowRect(owner, &win);
    POINT pt;
    GetCursorPos(&pt);
    const int x = std::clamp((int)pt.x - Px(16), (int)win.left + Px(8), std::max((int)win.left + Px(8), (int)win.right - w - Px(8)));
    int y = anchor.bottom + Px(6);
    if (y + h > win.bottom - Px(4)) y = anchor.top - Px(6) - h;
    SetWindowRgn(g_tip, CreateRoundRectRgn(0, 0, w + 1, h + 1, Px(12), Px(12)), FALSE);   // rounded, radius 6
    SetWindowPos(g_tip, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetTimer(g_tip, 1, 12000, nullptr);
}

void HideTipWindow() {
    if (g_tip) DestroyWindow(g_tip);
    g_tip = nullptr;
}

void HoverTip::Move(HWND owner, int now, const RECT& at, const std::wstring& what) {
    if (now == target) return;
    Hide(owner);
    target = now;
    anchor = at;
    text = what;
    if (now >= 0 && !what.empty()) SetTimer(owner, kHoverTipTimer, 500, nullptr);
}

void HoverTip::Show(HWND owner, float scale) {
    KillTimer(owner, kHoverTipTimer);
    if (target < 0 || text.empty()) return;
    RECT a = anchor;
    MapWindowPoints(owner, nullptr, reinterpret_cast<POINT*>(&a), 2);
    ShowTipWindow(owner, a, text, scale);
}

void HoverTip::Hide(HWND owner) {
    KillTimer(owner, kHoverTipTimer);
    HideTipWindow();
    target = -1;
}

}  // namespace phosphor
