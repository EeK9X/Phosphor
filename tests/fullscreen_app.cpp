// Stands in for a browser playing a video in full screen (tests/screen_test.sh, tests/windows/screen_test.ps1):
// a window that covers the primary screen (or, with --windowed, part of it) and shows a still test card: gray, with
// white and colored bars (a windows-subsystem program, -mwindows: a console one opens a terminal window in front on
// newer Windows). Clicks on it are written to the file given with --clicks. With --ctrl-f10 <s> it presses
// Ctrl+F10 itself after s seconds and again 3 s later (the filter's on/off shortcut, while this app has the focus);
// with --ctrl-f11 <s> it presses Ctrl+F11 once (the next mask: a new look).
//   fullscreen_app.exe <seconds open> [--windowed] [--clicks <file>] [--ctrl-f10 <s>] [--ctrl-f11 <s>]
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>

namespace {
const wchar_t* g_clicks = nullptr;
int g_presses = 0;

void CtrlKey(BYTE vk) {
    keybd_event(VK_CONTROL, 0, 0, 0);
    keybd_event(vk, 0, 0, 0);
    Sleep(300);   // held long enough for a filter that looks every 50 ms
    keybd_event(vk, 0, KEYEVENTF_KEYUP, 0);
    keybd_event(VK_CONTROL, 0, KEYEVENTF_KEYUP, 0);
}

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        HBRUSH gray = CreateSolidBrush(RGB(128, 128, 128));
        FillRect(dc, &rc, gray);
        DeleteObject(gray);
        const COLORREF bars[4] = {RGB(255, 255, 255), RGB(255, 0, 0), RGB(0, 255, 0), RGB(0, 0, 255)};
        for (int i = 0; i < 4; ++i) {
            RECT b{rc.right * (2 * i + 1) / 9, rc.bottom / 4, rc.right * (2 * i + 2) / 9, rc.bottom * 3 / 4};
            HBRUSH br = CreateSolidBrush(bars[i]);
            FillRect(dc, &b, br);
            DeleteObject(br);
        }
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_LBUTTONDOWN && g_clicks) {
        if (FILE* f = _wfopen(g_clicks, L"a")) {
            std::fprintf(f, "click %d %d\n", (int)(short)LOWORD(l), (int)(short)HIWORD(l));
            std::fclose(f);
        }
        return 0;
    }
    if (m == WM_TIMER && w == 3) {
        CtrlKey(VK_F11);
        KillTimer(h, 3);
        return 0;
    }
    if (m == WM_TIMER && w == 2) {
        CtrlKey(VK_F10);
        if (++g_presses == 2) KillTimer(h, 2);
        else SetTimer(h, 2, 3000, nullptr);
        return 0;
    }
    if (m == WM_TIMER) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const int seconds = argc > 1 ? _wtoi(argv[1]) : 30;
    bool windowed = false;
    int shortcutAt = 0, maskAt = 0;
    for (int i = 2; i < argc; ++i) {
        if (wcscmp(argv[i], L"--windowed") == 0) windowed = true;
        else if (wcscmp(argv[i], L"--clicks") == 0 && i + 1 < argc) g_clicks = argv[++i];
        else if (wcscmp(argv[i], L"--ctrl-f10") == 0 && i + 1 < argc) shortcutAt = _wtoi(argv[++i]);
        else if (wcscmp(argv[i], L"--ctrl-f11") == 0 && i + 1 < argc) maskAt = _wtoi(argv[++i]);
    }
    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"FullscreenStandIn";
    RegisterClassW(&wc);
    const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    HWND w = windowed ? CreateWindowExW(0, wc.lpszClassName, L"Video (windowed)", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40,
                                        sw / 2, sh / 2, nullptr, nullptr, wc.hInstance, nullptr)
                      : CreateWindowExW(0, wc.lpszClassName, L"Video (full screen)", WS_POPUP | WS_VISIBLE, 0, 0, sw, sh,
                                        nullptr, nullptr, wc.hInstance, nullptr);
    SetForegroundWindow(w);
    SetTimer(w, 1, (UINT)seconds * 1000, nullptr);
    if (shortcutAt > 0) SetTimer(w, 2, (UINT)shortcutAt * 1000, nullptr);
    if (maskAt > 0) SetTimer(w, 3, (UINT)maskAt * 1000, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
    return 0;
}
