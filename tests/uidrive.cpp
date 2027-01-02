// Drives Phosphor's dialogs in UI tests (Wine has no input tools here).
//   uidrive.exe <dialog title> button <id>      waits for a Phosphor dialog and presses a button or choice (1 = OK)
//   uidrive.exe <dialog title> command <id>     the same (kept for older scripts)
//   uidrive.exe - press <control> [<choice> | <n>%]   presses a control of the main window by its name in
//                                               src/app/widgets.h without "W_" (ROW+2: the third row): its middle, a
//                                               choice of it (from 0), or a part of its width. press2: twice, quickly
//   uidrive.exe - point <control> [...]         puts the pointer there (tooltips)
//   uidrive.exe - mouse <control> [...]         as press, with the mouse itself: an open menu sees it first
//   uidrive.exe - where <control> [...]         prints that place, and its left, top, right and bottom, in client pixels
//   uidrive.exe - state <control>               prints "[disabled ]on|off <selected choice, or -1>", or "not shown"
//   uidrive.exe - slide <control> <n>% <n>%     presses a slider there and drags it, without letting go
//   uidrive.exe - release                       lets go
//   uidrive.exe - click <x> <y>                 clicks in Phosphor's main window (client pixels)
//   uidrive.exe - doubleclick <x> <y>           double-clicks there
//   uidrive.exe - repaint                       draws the whole main window again
//   uidrive.exe - endsession                    tells the main window that Windows is shutting down
//   uidrive.exe - origin                        prints where the main window's client area starts on the screen
//   uidrive.exe <window title> cancel-window   presses Cancel in a system file dialog
//   uidrive.exe <window title> save-as <path>   types a file name into a system file dialog and presses Save / Open
//   uidrive.exe <dialog title> wait             waits for the dialog to show; prints its text
//   uidrive.exe <dialog title> field <n> <text> waits for the dialog and types text into its n-th text box (from 0)
//   uidrive.exe - getclip                       prints the clipboard's text
//   uidrive.exe - menu                          waits for a popup menu to open, prints its items, and closes it
//   uidrive.exe - pick <n>                      waits for a popup menu and picks its n-th item (from 0) with the keyboard, or "last"
//   uidrive.exe - menukeys <vk>...              sends keys (decimal virtual-key codes) to the open popup menu on top
//   uidrive.exe - key <class> <vk>              sends a key press to the first window of a class (a test game)
//   uidrive.exe - ctrl <vk> [ms]                holds Ctrl and a key for a second, or that long, for whatever window has the keyboard
//   uidrive.exe - focus <class>                 brings the first window of a class to the front, as a click on it does
//   uidrive.exe - front                         prints the class of the window in front
//   uidrive.exe - close                         closes the main window, as its X does
//   uidrive.exe - visible                       prints whether the main window is shown
//   uidrive.exe - rect <class>                  prints the screen rectangle of the first window of a class
// Dialogs are Phosphor's message dialogs and, since 0.37, Browse presets and the Filter Overlay (their own classes).
// Exit 0 when done, 2 when the dialog never showed (10 seconds).
#include <windows.h>

#include <cstdio>
#include <cwchar>
#include <string>

#include "../src/app/widgets.h"

static const wchar_t* kDialogClasses[] = {L"PhosphorDialog", L"PhosphorBrowse", L"PhosphorPicker"};

static HWND WaitDialog(const wchar_t* title) {
    for (int i = 0; i < 100; ++i) {
        for (const wchar_t* c : kDialogClasses)
            if (HWND h = FindWindowW(c, title)) {
                Sleep(400);   // let it finish laying out
                return h;
            }
        Sleep(100);
    }
    return nullptr;
}

// Phosphor's dialogs copy their text to the clipboard on WM_COPY.
static std::wstring DialogText(HWND dlg) {
    std::wstring s;
    if (OpenClipboard(nullptr)) {   // else a window that doesn't answer yet would give the text of the one before it
        EmptyClipboard();
        CloseClipboard();
    }
    SendMessageW(dlg, WM_COPY, 0, 0);
    if (!OpenClipboard(nullptr)) return s;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
        if (const wchar_t* p = (const wchar_t*)GlobalLock(h)) {
            s = p;
            GlobalUnlock(h);
        }
    CloseClipboard();
    return s;
}

// Puts a UTF-8 file's text on the clipboard. Returns the exit code.
static int PutClip(const wchar_t* path) {
    FILE* f = _wfopen(path, L"rb");
    if (!f) return 2;
    std::string bytes;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) bytes.append(buf, n);
    fclose(f);
    const int wn = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), nullptr, 0);
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (wn + 1) * sizeof(wchar_t));
    wchar_t* w = (wchar_t*)GlobalLock(h);
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), w, wn);
    w[wn] = 0;
    GlobalUnlock(h);
    if (!OpenClipboard(nullptr)) return 3;
    EmptyClipboard();
    SetClipboardData(CF_UNICODETEXT, h);
    CloseClipboard();
    return 0;
}

static void PrintText(HWND dlg) {
    SendMessageW(dlg, WM_COPY, 0, 0);
    if (!OpenClipboard(nullptr)) return;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
        if (const wchar_t* p = (const wchar_t*)GlobalLock(h)) {
            std::wstring s = p;
            GlobalUnlock(h);
            size_t start = 0;
            while (start < s.size()) {
                size_t end = s.find(L'\n', start);
                std::wstring line = s.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
                if (!line.empty() && line.back() == L'\r') line.pop_back();
                std::wprintf(L"  text: %ls\n", line.c_str());
                if (end == std::wstring::npos) break;
                start = end + 1;
            }
        }
    CloseClipboard();
}

static HWND MainWindow() {
    HWND main = nullptr;
    for (int i = 0; i < 100 && !(main = FindWindowW(L"PhosphorMainWindow", nullptr)); ++i) Sleep(100);
    return main;
}

// The main window's controls by name: as in src/app/widgets.h, without "W_", and for the n-th row of a list "ROW+n".
static int WidgetFrom(std::wstring name) {
#define N(w) {L ## #w, phosphor::W_ ## w}
    static const struct { const wchar_t* name; int id; } kNames[] = {
        N(TAB_GAMES), N(TAB_FILTER), N(TAB_OPTIONS), N(TAB_KEYS), N(TAB_VIDEOS), N(NOW), N(NOW_ON),
        N(NOW_PROFILE), N(NOW_STATUS), N(IGNORE), N(REPORT), N(LEARN_START), N(TRY), N(NOT_NOW),
        N(SORT), N(ADD), N(REMOVE), N(OPEN_CRT), N(IGNORED), N(UPDATE), N(VID_PLAYERS),
        N(VID_SCREEN), N(VID_ADD), N(VID_REMOVE), N(VID_LOOK), N(VID_MPV), N(GAME_PICK), N(FILTER),
        N(OVERLAY), N(LOOKS), N(BROWSE), N(SAMPLE), N(HDR), N(MODEL_SHAPE), N(PAGE),
        N(LINES), N(FIND), N(CONTENT), N(SHAPE), N(EVEN), N(SCAN), N(HDR_MODE),
        N(LEARN_HDR), N(MASK), N(MASKSIZE), N(MASKSTR), N(HIGHLIGHT), N(MASK_SOFT), N(TATE),
        N(CABLE), N(RING), N(BLUR), N(GLOW), N(DITHER), N(LEARN_DITHER), N(COMPOSITE),
        N(GAMMA), N(TEMP), N(SAT), N(PHOS), N(BRIGHT), N(HDR_WHITE), N(CURVE),
        N(CURVETYPE), N(CONVERGE), N(FOCUS), N(BLACK), N(LEVELS), N(BEZEL), N(BEZEL_COLOR),
        N(BEZEL_EXT), N(BEZEL_SIZE), N(BEZEL_REFL), N(BEZEL_GLOW), N(PAGE_RESET), N(PROFILE), N(RESET),
        N(UNDO), N(SAVE), N(KEY_SETTINGS), N(KEY_OVERLAY), N(KEY_TOGGLE), N(KEY_COMPARE), N(KEY_RELOAD),
        N(KEY_PROFILE), N(KEY_PRESET_PREV), N(KEY_PRESET_NEXT), N(KEY_MASK), N(KEY_MORE_LINES), N(KEY_FEWER_LINES), N(KEY_RESET),
        N(OPT_CLOSE), N(OPT_OLED), N(OPT_VIDEOS), N(OPT_AUTOSAVE), N(OPT_OLDGAMES), N(OPT_STARTUP), N(OPT_TRAYSTART),
        N(OPT_THEME), N(OPT_TEXTSIZE), N(WIN_RESET), N(UPD_CHANNEL), N(UPD_AUTO), N(PROF_OPEN), N(PROF_CHANGE),
        N(ABOUT), N(GUIDE), N(SOURCE), N(LICENSE), N(SUPPORT), N(CREDITS), N(UNINSTALL),
        N(ROW), N(ROW_ON), N(ROW_PROFILE), N(VID_ROW), N(VID_SUGGEST), N(MODEL), N(PRESET_GROUP),
        N(SUGGESTED), N(PRESET),
    };
#undef N
    int plus = 0;
    if (const size_t at = name.find(L'+'); at != std::wstring::npos) {
        plus = _wtoi(name.c_str() + at + 1);
        name.resize(at);
    }
    for (const auto& n : kNames)
        if (name == n.name) return n.id + plus;
    return 0;
}

// Where to press it: its middle, its n-th choice (from 0), or a part of its width ("25%").
static bool WhereIs(HWND main, const wchar_t* name, const wchar_t* part, POINT* at) {
    const int id = WidgetFrom(name);
    if (!main || !id || !(SendMessageW(main, phosphor::kMsgWidget, id, 0) & 1)) {
        std::wprintf(L"not shown: %ls\n", name);
        return false;
    }
    const bool percent = part && std::wcschr(part, L'%');
    const LRESULT x = SendMessageW(main, phosphor::kMsgWidget, id, part && !percent ? 3 + _wtoi(part) : 1);
    const LRESULT y = SendMessageW(main, phosphor::kMsgWidget, id, 2);
    const int left = (short)LOWORD(x), right = (short)HIWORD(x);
    at->x = percent ? left + (right - left) * _wtoi(part) / 100 : (left + right) / 2;
    at->y = ((short)LOWORD(y) + (short)HIWORD(y)) / 2;
    return true;
}

static void Press(HWND main, POINT at, bool twice = false) {
    const LPARAM lp = MAKELPARAM(at.x, at.y);
    PostMessageW(main, WM_MOUSEMOVE, 0, lp);
    PostMessageW(main, WM_LBUTTONDOWN, MK_LBUTTON, lp);
    PostMessageW(main, WM_LBUTTONUP, 0, lp);
    if (!twice) return;
    PostMessageW(main, WM_LBUTTONDBLCLK, MK_LBUTTON, lp);
    PostMessageW(main, WM_LBUTTONUP, 0, lp);
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) return 1;
    const std::wstring verb = argv[2];
    if ((verb == L"press" || verb == L"press2" || verb == L"point" || verb == L"mouse" || verb == L"where") && argc > 3) {
        HWND main = MainWindow();
        POINT at{};
        if (!WhereIs(main, argv[3], argc > 4 ? argv[4] : nullptr, &at)) return 2;
        if (verb == L"press" || verb == L"press2") Press(main, at, verb == L"press2");
        if (verb == L"where") {
            const LRESULT x = SendMessageW(main, phosphor::kMsgWidget, WidgetFrom(argv[3]), 1);
            const LRESULT y = SendMessageW(main, phosphor::kMsgWidget, WidgetFrom(argv[3]), 2);
            std::wprintf(L"%ld %ld %d %d %d %d\n", at.x, at.y, (short)LOWORD(x), (short)LOWORD(y), (short)HIWORD(x), (short)HIWORD(y));
        }
        if (verb == L"point") PostMessageW(main, WM_MOUSEMOVE, 0, MAKELPARAM(at.x, at.y));
        if (verb == L"point" || verb == L"mouse") {
            ClientToScreen(main, &at);
            SetCursorPos(at.x, at.y);
        }
        if (verb == L"mouse") {
            Sleep(100);
            mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
            Sleep(60);
            mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
        }
        return 0;
    }
    if (verb == L"slide" && argc > 5) {
        HWND main = MainWindow();
        POINT from{}, to{};
        if (!WhereIs(main, argv[3], argv[4], &from) || !WhereIs(main, argv[3], argv[5], &to)) return 2;
        PostMessageW(main, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(from.x, from.y));
        for (int i = 1; i <= 10; ++i) {
            PostMessageW(main, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(from.x + (to.x - from.x) * i / 10, from.y));
            Sleep(50);
        }
        return 0;
    }
    if (verb == L"release") {
        HWND main = MainWindow();
        POINT at{};
        if (GetCursorPos(&at)) ScreenToClient(main, &at);
        return main && PostMessageW(main, WM_LBUTTONUP, 0, MAKELPARAM(at.x, at.y)) ? 0 : 2;
    }
    if (verb == L"state" && argc > 3) {
        const int id = WidgetFrom(argv[3]);
        const LRESULT s = id ? SendMessageW(MainWindow(), phosphor::kMsgWidget, id, 0) : 0;
        if (!id) std::wprintf(L"no such control: %ls\n", argv[3]);
        else if (!(s & 1)) std::wprintf(L"not shown\n");
        else std::wprintf(L"%ls%ls%d\n", s & 2 ? L"" : L"disabled ", s & 4 ? L"on " : L"off ", (int)(s >> 8) - 1);
        return 0;
    }
    if (std::wstring(argv[2]) == L"cancel-window" || (std::wstring(argv[2]) == L"save-as" && argc > 3)) {
        // Any top-level window with this title (a system file dialog): Cancel, or a file name and OK.
        HWND w = nullptr;
        for (int i = 0; i < 100 && !w; ++i) {
            w = FindWindowW(nullptr, argv[1]);
            if (!w) Sleep(100);
        }
        if (!w) {
            std::wprintf(L"no window \"%ls\"\n", argv[1]);
            return 2;
        }
        std::wprintf(L"window \"%ls\"\n", argv[1]);
        std::fflush(stdout);
        Sleep(400);
        if (std::wstring(argv[2]) == L"save-as") {
            // The file name box: cmb13 (0x47c) in the Explorer-style dialog, edt1 (0x480) in the old one.
            if (!SetDlgItemTextW(w, 0x47c, argv[3])) SetDlgItemTextW(w, 0x480, argv[3]);
            Sleep(200);
            PostMessageW(w, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
            return 0;
        }
        PostMessageW(w, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
        return 0;
    }
    if (std::wstring(argv[2]) == L"move" && argc > 4) {   // pointer over a point of the main window (tooltips)
        HWND main = FindWindowW(L"PhosphorMainWindow", nullptr);
        if (!main) return 2;
        POINT pt{_wtoi(argv[3]), _wtoi(argv[4])};
        ClientToScreen(main, &pt);
        SetCursorPos(pt.x, pt.y);
        PostMessageW(main, WM_MOUSEMOVE, 0, MAKELPARAM(_wtoi(argv[3]), _wtoi(argv[4])));
        return 0;
    }
    if (std::wstring(argv[2]) == L"wheel" && argc > 5) {   // mouse wheel over a point of the main window: wheel <x> <y> <clicks, + is up>
        HWND main = FindWindowW(L"PhosphorMainWindow", nullptr);
        if (!main) return 2;
        POINT pt{_wtoi(argv[3]), _wtoi(argv[4])};
        ClientToScreen(main, &pt);
        PostMessageW(main, WM_MOUSEWHEEL, MAKEWPARAM(0, _wtoi(argv[5]) * WHEEL_DELTA), MAKELPARAM(pt.x, pt.y));
        return 0;
    }
    if (std::wstring(argv[2]) == L"size" && argc > 2) {   // prints the main window's client size and title
        HWND main = nullptr;
        for (int i = 0; i < 100 && !(main = FindWindowW(L"PhosphorMainWindow", nullptr)); ++i) Sleep(100);
        if (!main) return 2;
        RECT c{};
        GetClientRect(main, &c);
        wchar_t title[128] = {};
        GetWindowTextW(main, title, 128);
        std::wprintf(L"client %ldx%ld title %ls\n", c.right, c.bottom, title);
        return 0;
    }
    if (std::wstring(argv[2]) == L"getclip") {   // prints the clipboard's text
        if (!OpenClipboard(nullptr)) return 3;
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
            if (const wchar_t* p = (const wchar_t*)GlobalLock(h)) {
                std::wstring t = p;
                GlobalUnlock(h);
                for (wchar_t& c : t)
                    if (c == L'\r') c = L' ';
                std::wprintf(L"%ls\n", t.c_str());
            }
        CloseClipboard();
        return 0;
    }
    if (std::wstring(argv[2]) == L"menu") {   // a popup menu (class #32768) opened by the app
        HWND m = nullptr;
        for (int i = 0; i < 50 && !(m = FindWindowW(L"#32768", nullptr)); ++i) Sleep(100);
        if (!m) {
            std::wprintf(L"no menu\n");
            return 2;
        }
        std::wprintf(L"menu open\n");
        // The items can be read only where the menu handle works across processes (Windows; not Wine).
        HMENU menu = (HMENU)SendMessageW(m, 0x01E1 /* MN_GETHMENU */, 0, 0);
        const int count = menu && IsMenu(menu) ? GetMenuItemCount(menu) : 0;
        for (int i = 0; i < count; ++i) {
            wchar_t t[256] = {};
            GetMenuStringW(menu, i, t, 256, MF_BYPOSITION);
            const UINT state = GetMenuState(menu, i, MF_BYPOSITION);
            std::wprintf(L"  item: %ls%ls%ls\n", t, (state & MF_CHECKED) ? L" [checked]" : L"", (state & MF_GRAYED) ? L" [grayed]" : L"");
        }
        std::wprintf(L"menu %d items\n", count);
        std::fflush(stdout);
        Sleep(1500);   // time for a screenshot
        HWND main = FindWindowW(L"PhosphorMainWindow", nullptr);
        if (main) PostMessageW(main, WM_CANCELMODE, 0, 0);
        PostMessageW(m, WM_KEYDOWN, VK_ESCAPE, 0);
        return 0;
    }
    if (std::wstring(argv[2]) == L"pick" && argc > 3) {   // pick <n>: picks the n-th item (from 0, separators not counted)
        HWND m = nullptr;                                     // of an open popup menu with the keyboard, like a user
        for (int i = 0; i < 50 && !(m = FindWindowW(L"#32768", nullptr)); ++i) Sleep(100);
        if (!m) {
            std::wprintf(L"no menu\n");
            return 2;
        }
        Sleep(300);
        PostMessageW(m, WM_KEYDOWN, VK_HOME, 0);   // the item under the mouse may be marked already
        Sleep(80);
        const bool last = std::wcscmp(argv[3], L"last") == 0;   // real Windows ignores Home, so only this works there
        for (int i = 0, n = last ? 1 : _wtoi(argv[3]); i < n; ++i) {
            PostMessageW(m, WM_KEYDOWN, last ? VK_UP : VK_DOWN, 0);
            Sleep(80);
        }
        PostMessageW(m, WM_KEYDOWN, VK_RETURN, 0);
        std::wprintf(L"picked\n");
        return 0;
    }
    if (std::wstring(argv[2]) == L"menukeys") {
        for (int a = 3; a < argc; ++a) {
            HWND m = nullptr;
            for (int i = 0; i < 50 && !(m = FindWindowW(L"#32768", nullptr)); ++i) Sleep(100);
            if (!m) {
                std::wprintf(L"no menu\n");
                return 2;
            }
            Sleep(300);
            PostMessageW(m, WM_KEYDOWN, _wtoi(argv[a]), 0);
        }
        std::wprintf(L"keys sent\n");
        return 0;
    }
    if (std::wstring(argv[2]) == L"key" && argc > 4) {
        HWND w = nullptr;
        for (int i = 0; i < 50 && !(w = FindWindowW(argv[3], nullptr)); ++i) Sleep(100);
        if (!w) return 2;
        PostMessageW(w, WM_KEYDOWN, _wtoi(argv[4]), 0);
        return 0;
    }
    if (std::wstring(argv[2]) == L"ctrl" && argc > 3) {
        const BYTE vk = (BYTE)_wtoi(argv[3]);
        keybd_event(VK_CONTROL, 0, 0, 0);
        keybd_event(vk, 0, 0, 0);
        Sleep(argc > 4 ? _wtoi(argv[4]) : 1000);   // a game looks once per frame
        keybd_event(vk, 0, KEYEVENTF_KEYUP, 0);
        keybd_event(VK_CONTROL, 0, KEYEVENTF_KEYUP, 0);
        return 0;
    }
    if (std::wstring(argv[2]) == L"focus" && argc > 3) {
        HWND w = nullptr;
        for (int i = 0; i < 50 && !(w = FindWindowW(argv[3], nullptr)); ++i) Sleep(100);
        return w && SetForegroundWindow(w) ? 0 : 2;
    }
    if (std::wstring(argv[2]) == L"front") {
        wchar_t name[128] = {};
        GetClassNameW(GetForegroundWindow(), name, 128);
        std::wprintf(L"%ls\n", name);
        return 0;
    }
    if (std::wstring(argv[2]) == L"close") {
        HWND main = FindWindowW(L"PhosphorMainWindow", nullptr);
        return main && PostMessageW(main, WM_CLOSE, 0, 0) ? 0 : 2;
    }
    if (std::wstring(argv[2]) == L"visible") {
        HWND main = FindWindowW(L"PhosphorMainWindow", nullptr);
        std::wprintf(main && IsWindowVisible(main) ? L"main visible\n" : L"main hidden\n");
        return 0;
    }
    if (std::wstring(argv[2]) == L"rect" && argc > 3) {
        HWND w = nullptr;
        for (int i = 0; i < 50 && !(w = FindWindowW(argv[3], nullptr)); ++i) Sleep(100);
        RECT r{};
        if (!w || !GetWindowRect(w, &r)) return 2;
        std::wprintf(L"rect %ld %ld %ld %ld\n", r.left, r.top, r.right, r.bottom);
        return 0;
    }
    if (std::wstring(argv[2]) == L"origin") {   // screen position of the client area, for cropping screenshots
        HWND main = nullptr;
        for (int i = 0; i < 100 && !(main = FindWindowW(L"PhosphorMainWindow", nullptr)); ++i) Sleep(100);
        if (!main) return 2;
        POINT pt{0, 0};
        ClientToScreen(main, &pt);
        std::wprintf(L"origin %ld %ld\n", pt.x, pt.y);
        return 0;
    }
    if (std::wstring(argv[2]) == L"resize" && argc > 4) {   // resize the main window as a drag would: resize <width> <height>, window pixels
        HWND main = FindWindowW(L"PhosphorMainWindow", nullptr);
        if (!main) return 2;
        SetWindowPos(main, nullptr, 0, 0, _wtoi(argv[3]), _wtoi(argv[4]), SWP_NOMOVE | SWP_NOZORDER);
        return 0;
    }
    if (std::wstring(argv[2]) == L"click" && argc > 4) {   // click in Phosphor's main window, client pixels
        HWND main = nullptr;
        for (int i = 0; i < 100 && !(main = FindWindowW(L"PhosphorMainWindow", nullptr)); ++i) Sleep(100);
        if (!main) return 2;
        const LPARAM at = MAKELPARAM(_wtoi(argv[3]), _wtoi(argv[4]));
        PostMessageW(main, WM_MOUSEMOVE, 0, at);
        PostMessageW(main, WM_LBUTTONDOWN, MK_LBUTTON, at);
        PostMessageW(main, WM_LBUTTONUP, 0, at);
        return 0;
    }
    if (std::wstring(argv[2]) == L"menushown") {   // whether a popup menu is open right now; leaves it alone
        const HWND m = FindWindowW(L"#32768", nullptr);
        std::wprintf(m && IsWindowVisible(m) ? L"menu open\n" : L"no menu\n");
        return 0;
    }
    if (std::wstring(argv[2]) == L"windows") {   // the windows of Phosphor and the stand-in game, front to back
        for (HWND w = GetTopWindow(nullptr); w; w = GetWindow(w, GW_HWNDNEXT)) {
            wchar_t name[64] = {};
            GetClassNameW(w, name, 64);
            if (IsWindowVisible(w) && (wcsncmp(name, L"Phosphor", 8) == 0 || std::wcscmp(name, L"FakeGame") == 0))
                std::wprintf(L"%ls%ls ", name, IsWindowEnabled(w) ? L"" : L"(disabled)");
        }
        std::wprintf(L"\n");
        return 0;
    }
    if (std::wstring(argv[2]) == L"doubleclick" && argc > 4) {
        HWND h = FindWindowW(L"PhosphorMainWindow", nullptr);
        if (!h) return 2;
        const LPARAM at = MAKELPARAM(_wtoi(argv[3]), _wtoi(argv[4]));
        for (const UINT m : {WM_LBUTTONDOWN, WM_LBUTTONUP, WM_LBUTTONDBLCLK, WM_LBUTTONUP}) SendMessageW(h, m, m == WM_LBUTTONUP ? 0 : MK_LBUTTON, at);
        return 0;
    }
    if (std::wstring(argv[2]) == L"repaint") {
        HWND main = FindWindowW(L"PhosphorMainWindow", nullptr);
        return main && RedrawWindow(main, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW) ? 0 : 2;
    }
    if (std::wstring(argv[2]) == L"endsession") {
        HWND main = FindWindowW(L"PhosphorMainWindow", nullptr);
        return main && PostMessageW(main, WM_ENDSESSION, TRUE, 0) ? 0 : 2;
    }
    if (std::wstring(argv[2]) == L"expect" && argc > 4) {   // <title> expect <text> <id>: waits for a dialog showing text, presses id (0: none), [file]: its text on the clipboard first
        for (int i = 0; i < 150; ++i) {
            for (const wchar_t* c : kDialogClasses)
            for (HWND h = FindWindowW(c, argv[1]); h; h = FindWindowExW(nullptr, h, c, argv[1])) {
                if (DialogText(h).find(argv[3]) == std::wstring::npos) continue;
                Sleep(300);
                PrintText(h);
                std::fflush(stdout);
                if (argc > 5) PutClip(argv[5]);   // reading the dialog's text used the clipboard
                if (_wtoi(argv[4])) PostMessageW(h, WM_COMMAND, MAKEWPARAM(_wtoi(argv[4]), BN_CLICKED), 0);
                return 0;
            }
            Sleep(100);
        }
        std::wprintf(L"no dialog showing \"%ls\"\n", argv[3]);
        return 2;
    }
    HWND dlg = WaitDialog(argv[1]);
    if (!dlg) {
        std::wprintf(L"no dialog \"%ls\"\n", argv[1]);
        return 2;
    }
    std::wprintf(L"dialog \"%ls\"\n", argv[1]);
    PrintText(dlg);
    std::fflush(stdout);
    const std::wstring what = argv[2];
    const int id = argc > 3 ? _wtoi(argv[3]) : 0;
    if (what == L"button" || what == L"command") PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), 0);
    if (what == L"field" && argc > 4) {   // the n-th Edit child, in creation order
        HWND e = nullptr;
        for (int i = 0; i <= id; ++i) e = FindWindowExW(dlg, e, L"Edit", nullptr);
        if (!e) return 3;
        SendMessageW(e, WM_SETTEXT, 0, (LPARAM)argv[4]);
    }
    return 0;
}
