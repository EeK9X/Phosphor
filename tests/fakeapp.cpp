// Stands in for Phosphor.exe in tests/quit_test.sh: opens the control block and a window like the app does,
// then quits cleanly (clears guiWindow) or, with --crash, ends without clearing it.
//   fakeapp.exe <seconds open> [--crash] [--ctrl-f10 <s>] [--hold-ctrl-f6 <s>] [--switch-on <s> <exe>]
// --hold-ctrl-f6 holds the compare shortcut from s seconds on, for 8 seconds.
// --ctrl-f10 presses the filter's on/off shortcut after s seconds (the game must have the focus); --switch-on sends the
// game's settings with the filter on, as the app's switch does.
// Each time a game says it started or a shortcut was pressed, prints the filter state its status block has at that
// moment, as the app reads it: "started filter=1", "shortcut filter=0".
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

#include "../src/common/control.h"
#include "../src/layer/status.h"

static void HoldCtrl(BYTE key, DWORD ms) {
    keybd_event(VK_CONTROL, 0, 0, 0);
    keybd_event(key, 0, 0, 0);
    Sleep(ms);
    keybd_event(key, 0, KEYEVENTF_KEYUP, 0);
    keybd_event(VK_CONTROL, 0, KEYEVENTF_KEYUP, 0);
}

static void SwitchOn(phosphor::ControlBlock* c, const wchar_t* exe) {
    phosphor::Settings s;
    s.enabledAtStart = true;
    s.sourceLines = 120;
    __atomic_fetch_add(&c->sequence, 1, __ATOMIC_ACQ_REL);   // odd: being written
    std::memset(c->exe, 0, sizeof(c->exe));
    for (size_t i = 0; exe[i] && i + 1 < sizeof(c->exe); ++i) c->exe[i] = (char)exe[i];
    c->settings = phosphor::ToLive(s);
    c->oledCare = 0;
    __atomic_fetch_add(&c->sequence, 1, __ATOMIC_ACQ_REL);
    __atomic_fetch_add(&c->generation, 1, __ATOMIC_ACQ_REL);
}

static void PrintState(DWORD pid, const char* what) {
    wchar_t name[64];
    std::swprintf(name, 64, L"Local\\PhosphorStatus-%lu", (unsigned long)pid);
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
    if (const auto* s = h ? (const phosphor::StatusBlock*)MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(phosphor::StatusBlock)) : nullptr) {
        std::printf("%s filter=%u\n", what, s->filterOn);
        std::fflush(stdout);
        UnmapViewOfFile(s);
    }
    if (h) CloseHandle(h);
}

int wmain(int argc, wchar_t** argv) {
    const int seconds = argc > 1 ? _wtoi(argv[1]) : 5;
    bool crash = false;
    DWORD keyAt = 0, holdAt = 0, onAt = 0;   // seconds, 0: never
    const wchar_t* onExe = L"";
    for (int a = 2; a < argc; ++a) {
        if (wcscmp(argv[a], L"--crash") == 0) crash = true;
        else if (wcscmp(argv[a], L"--ctrl-f10") == 0 && a + 1 < argc) keyAt = _wtoi(argv[++a]);
        else if (wcscmp(argv[a], L"--hold-ctrl-f6") == 0 && a + 1 < argc) holdAt = _wtoi(argv[++a]);
        else if (wcscmp(argv[a], L"--switch-on") == 0 && a + 2 < argc) onAt = _wtoi(argv[++a]), onExe = argv[++a];
    }
    HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(phosphor::ControlBlock),
                                    phosphor::ControlName().c_str());
    if (!map) return 1;
    const bool existed = GetLastError() == ERROR_ALREADY_EXISTS;
    auto* c = (phosphor::ControlBlock*)MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, sizeof(phosphor::ControlBlock));
    if (!c) return 1;
    if (!existed || c->magic != phosphor::kControlMagic) {
        std::memset(c, 0, sizeof(*c));
        c->version = phosphor::kControlVersion;
        __atomic_store_n(&c->magic, phosphor::kControlMagic, __ATOMIC_RELEASE);
    }
    HWND w = CreateWindowExW(0, L"STATIC", L"fakeapp", 0, 0, 0, 10, 10, HWND_MESSAGE, nullptr, nullptr, nullptr);
    __atomic_store_n(&c->guiWindow, (uint64_t)(uintptr_t)w, __ATOMIC_RELEASE);
    const DWORD start = GetTickCount(), end = start + seconds * 1000;
    MSG m;
    while (GetTickCount() < end) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == phosphor::kMsgGameEvent && m.lParam == phosphor::kEventStarted) PrintState((DWORD)m.wParam, "started");
            if (m.message == phosphor::kMsgGameEvent && m.lParam == phosphor::kEventHotkey) PrintState((DWORD)m.wParam, "shortcut");
            DispatchMessageW(&m);
        }
        if (keyAt && GetTickCount() - start >= keyAt * 1000) {
            keyAt = 0;
            HoldCtrl(VK_F10, 1500);   // the game looks once per frame, and a frame can take a while on a busy runner
        }
        if (holdAt && GetTickCount() - start >= holdAt * 1000) holdAt = 0, HoldCtrl(VK_F6, 8000);
        if (onAt && GetTickCount() - start >= onAt * 1000) onAt = 0, SwitchOn(c, onExe);
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);   // at once when a game says something
    }
    if (crash) TerminateProcess(GetCurrentProcess(), 3);   // the window goes, guiWindow stays set
    __atomic_store_n(&c->guiWindow, 0, __ATOMIC_RELEASE);  // what Phosphor.exe does in WM_DESTROY
    DestroyWindow(w);
    return 0;
}
