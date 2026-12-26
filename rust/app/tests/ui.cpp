// Drives the preview's window for the tests, by its test messages. Each argument is one step:
//   wait           until the window is there and visible (10 s)
//   gone           until the program ended (10 s)
//   press=ID       press a control; fails when it isn't on the page
//   q=N            print an answer of appkit's own (window::query); own=N one of the app's (Phosphor::query)
//   is=N:V own=N:V fail unless the answer is V (waits up to 5 s)
//   key=VK ctrl=VK alt=VK  a key, posted to the window
//   dialog=ID      press a button of the open question; shot by the script in between
//   title=TEXT     wait until a window with this title is up
//   click=X,Y      a click at a place in the window, in pixels
//   cmd=ID         a command of the Presets menu (9100..) or 2 for Quit; nodialog: no question is open
//   activate       the window comes to the front; fore=TITLE another one does
//   sleep=MS close size=W,H front max maxed=0|1
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static const wchar_t *kMain = L"Phosphor-Rust.Main";
constexpr UINT WM_POSTED = WM_APP + 1;   // appkit's
static HWND g_main;
static HWND Main() { return g_main = FindWindowW(kMain, nullptr); }

// The open question, also before the main window is there.
static HWND Dialog() {
    HWND d = FindWindowW(L"TDialog", nullptr);
    return d && IsWindowVisible(d) ? d : nullptr;
}

static long long Ask(unsigned long long n) {
    DWORD_PTR r = 0;
    if (!SendMessageTimeoutW(Main(), WM_APP + 31, n, 0, SMTO_NORMAL, 10000, &r)) return -9999;
    return (long long)r;
}

template <class F> static bool Until(F f, int ms) {
    for (DWORD t = GetTickCount(); GetTickCount() - t < DWORD(ms); Sleep(30))
        if (f()) return true;
    return f();
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i], v;
        if (size_t e = a.find('='); e != std::string::npos) v = a.substr(e + 1), a.resize(e);
        long long n = atoll(v.c_str());
        bool ok = true;
        if (a == "wait") ok = Until([] { return Main() && IsWindowVisible(g_main); }, 10000);
        else if (a == "gone") ok = Until([] { return !FindWindowW(L"Phosphor-Rust.Tray", nullptr); }, 10000);
        else if (a == "press") {
            // Posted, so a question it opens doesn't hold this program.
            ok = Until([&] { return Ask(1000 + n) == 1; }, 4000);
            PostMessageW(Main(), WM_APP + 30, WPARAM(n), 0);
            Sleep(60);
        } else if (a == "q" || a == "is" || a == "own") {
            unsigned long long q = n + (a == "own" ? 1ull << 32 : 0);
            size_t c = v.find(':');
            if (c == std::string::npos) printf("%s=%s\n", argv[i], std::to_string(Ask(q)).c_str());
            else {
                long long want = atoll(v.c_str() + c + 1), got = 0;
                ok = Until([&] { return (got = Ask(q)) == want; }, 5000);
                if (!ok) printf("%s: got %lld\n", argv[i], got);
            }
        } else if (a == "key") {
            PostMessageW(Main(), WM_KEYDOWN, WPARAM(n), 1);
            PostMessageW(Main(), WM_KEYUP, WPARAM(n), 0xC0000001);
            Sleep(40);
        } else if (a == "dialog") {
            // Not the one this program answered before: its answer may still be on the way.
            static HWND last;
            HWND d = nullptr;
            const DWORD t = GetTickCount();
            ok = Until([&] { return (d = Dialog()) != nullptr && d != last; }, 10000);
            last = d;
            if (getenv("UI_TIMES")) printf("dialog after %lu ms\n", GetTickCount() - t);
            if (ok) PostMessageW(d, WM_COMMAND, WPARAM(n), 0);
            Sleep(150);
        } else if (a == "title") {
            wchar_t w[200];
            MultiByteToWideChar(CP_UTF8, 0, v.c_str(), -1, w, 200);
            ok = Until([&] { return FindWindowW(nullptr, w) != nullptr; }, 5000);
        } else if (a == "click") {
            int x = 0, y = 0;
            sscanf(v.c_str(), "%d,%d", &x, &y);
            LPARAM at = MAKELPARAM(x, y);
            PostMessageW(Main(), WM_MOUSEMOVE, 0, at);
            PostMessageW(Main(), WM_LBUTTONDOWN, MK_LBUTTON, at);
            PostMessageW(Main(), WM_LBUTTONUP, 0, at);
            Sleep(60);
        } else if (a == "size") {
            int w = 0, h = 0;
            sscanf(v.c_str(), "%d,%d", &w, &h);
            SetWindowPos(Main(), nullptr, 0, 0, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        } else if (a == "front") SetForegroundWindow(Main());
        else if (a == "cmd") {   // a menu command, as the menu itself would send it
            PostMessageW(FindWindowW(L"Phosphor-Rust.Tray", nullptr), WM_COMMAND, WPARAM(n), 0);
            Sleep(100);
        } else if (a == "nodialog") ok = !Dialog();
        else if (a == "activate") {   // the window comes to the front: the app looks at everything again
            SendMessageW(Main(), WM_ACTIVATE, WA_INACTIVE, 0);
            SendMessageW(Main(), WM_ACTIVATE, WA_ACTIVE, 0);
        } else if (a == "fore") {   // Windows' news that another window came to the front, which Wine doesn't send
            wchar_t w[200];
            MultiByteToWideChar(CP_UTF8, 0, v.c_str(), -1, w, 200);
            HWND g = nullptr;
            ok = Until([&] { return (g = FindWindowW(nullptr, w)) != nullptr; }, 10000);
            SetForegroundWindow(g);
            PostMessageW(FindWindowW(L"Phosphor-Rust.Tray", nullptr), WM_POSTED, WPARAM(g), 1);
        }
        else if (a == "max") PostMessageW(Main(), WM_SYSCOMMAND, SC_MAXIMIZE, 0);
        else if (a == "maxed") ok = Until([&] { return IsZoomed(Main()) == n; }, 3000);
        else if (a == "sleep") Sleep(DWORD(n));
        else if (a == "close") PostMessageW(Main(), WM_CLOSE, 0, 0);
        else ok = false;
        if (!ok) {
            printf("FAILED at step %d: %s\n", i, argv[i]);
            return 1;
        }
    }
    return 0;
}
