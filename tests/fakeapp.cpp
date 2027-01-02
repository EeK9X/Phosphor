// Stands in for Phosphor.exe in tests/quit_test.sh: opens the control block and a window like the app does,
// then quits cleanly (clears guiWindow) or, with --crash, ends without clearing it.
//   fakeapp.exe <seconds open> [--crash] [--ctrl-f10 <s>] [--ctrl-f5 <s>] [--hold-ctrl-f6 <s>] [--switch-on <s> <exe>]
//                              [--find <s> <process name>] [--lines <s> <process name>]
// --lines holds the shortcut for more lines (Ctrl+=) until that game says so, sends it that many lines more, as the app does,
// and quits once the game draws them: "lines=241 steps=1". The game shows the number for two seconds.
// --find asks that game how many lines it draws, as "Find" does, and quits once it answers: "found lines=217 finer=0 bars=0".
// --hold-ctrl-f6 holds the compare shortcut from s seconds on, for 8 seconds.
// --ctrl-f10 presses the filter's on/off shortcut after s seconds (the game must have the focus); --switch-on sends the
// game's settings with the filter on, as the app's switch does.
// Each time a game says it started or a shortcut was pressed, prints the filter state its status block has at that
// moment, as the app reads it: "started filter=1", "shortcut filter=0". --ctrl-f5 presses "Open settings": "settings".
#include <windows.h>
#include <tlhelp32.h>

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
    const phosphor::Hotkeys keys;
    c->hotkeyToggle = keys.toggle, c->hotkeyMask = keys.mask, c->hotkeyReload = keys.reload, c->hotkeyCompare = keys.compare;
    c->hotkeyPresetPrev = keys.presetPrev, c->hotkeyPresetNext = keys.presetNext, c->hotkeySettings = keys.settings;
    __atomic_fetch_add(&c->sequence, 1, __ATOMIC_ACQ_REL);
    __atomic_fetch_add(&c->generation, 1, __ATOMIC_ACQ_REL);
}

static void Ctrl(BYTE key, bool down) {
    keybd_event(down ? VK_CONTROL : key, 0, down ? 0 : KEYEVENTF_KEYUP, 0);
    keybd_event(down ? key : VK_CONTROL, 0, down ? 0 : KEYEVENTF_KEYUP, 0);
}

static bool ReadGame(DWORD pid, phosphor::StatusBlock& out) {
    wchar_t name[64];
    std::swprintf(name, 64, L"Local\\PhosphorStatus-%lu", (unsigned long)pid);
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
    const auto* s = h ? (const phosphor::StatusBlock*)MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(phosphor::StatusBlock)) : nullptr;
    if (s) out = *s, UnmapViewOfFile(s);
    if (h) CloseHandle(h);
    return s;
}

static void PrintState(DWORD pid, const char* what) {
    phosphor::StatusBlock s;
    if (ReadGame(pid, s)) std::printf("%s filter=%u\n", what, s.filterOn);
    std::fflush(stdout);
}

static DWORD PidOf(const wchar_t* exe) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e{};
    e.dwSize = sizeof(e);
    DWORD pid = 0;
    for (BOOL more = Process32FirstW(snap, &e); more && !pid; more = Process32NextW(snap, &e))
        if (!_wcsicmp(e.szExeFile, exe)) pid = e.th32ProcessID;
    CloseHandle(snap);
    return pid;
}

int wmain(int argc, wchar_t** argv) {
    const int seconds = argc > 1 ? _wtoi(argv[1]) : 5;
    bool crash = false;
    DWORD keyAt = 0, openAt = 0, holdAt = 0, onAt = 0, findAt = 0, linesAt = 0;   // seconds, 0: never
    const wchar_t *onExe = L"", *findExe = L"", *linesExe = L"";
    int steps = 0, lines = 0;
    DWORD findPid = 0;
    bool found = false;
    for (int a = 2; a < argc; ++a) {
        if (wcscmp(argv[a], L"--crash") == 0) crash = true;
        else if (wcscmp(argv[a], L"--ctrl-f10") == 0 && a + 1 < argc) keyAt = _wtoi(argv[++a]);
        else if (wcscmp(argv[a], L"--ctrl-f5") == 0 && a + 1 < argc) openAt = _wtoi(argv[++a]);
        else if (wcscmp(argv[a], L"--find") == 0 && a + 2 < argc) findAt = _wtoi(argv[++a]), findExe = argv[++a];
        else if (wcscmp(argv[a], L"--lines") == 0 && a + 2 < argc) linesAt = _wtoi(argv[++a]), linesExe = argv[++a];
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
    while (GetTickCount() < end && !found) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == phosphor::kMsgGameEvent && m.lParam == phosphor::kEventStarted) PrintState((DWORD)m.wParam, "started");
            if (m.message == phosphor::kMsgGameEvent && m.lParam == phosphor::kEventHotkey) PrintState((DWORD)m.wParam, "shortcut");
            if (m.message == phosphor::kMsgGameEvent && m.lParam == phosphor::kEventSettings) std::puts("settings"), std::fflush(stdout);
            phosphor::StatusBlock s;
            if (m.message == phosphor::kMsgGameEvent && m.lParam == phosphor::kEventFound && m.wParam == findPid && ReadGame(findPid, s)) {
                std::printf("found lines=%u width=%u finer=%u bars=%u\n", s.findLines, s.findWidth, s.findFiner, s.findBars);
                found = s.findId == findPid;
            }
            if (m.message == phosphor::kMsgGameEvent && ((int)m.lParam & 0xffff) == phosphor::kEventLines && m.wParam == PidOf(linesExe) && ReadGame((DWORD)m.wParam, s)) {
                if (!lines) lines = (int)s.sourceLines;
                Ctrl(VK_OEM_PLUS, false);
                findPid = (DWORD)m.wParam;
                steps += phosphor::EventSteps((int)m.lParam);
                phosphor::Settings look;
                look.sourceLines = lines += phosphor::EventSteps((int)m.lParam);
                char exe[128] = {};
                for (int i = 0; linesExe[i] && i < 127; ++i) exe[i] = (char)towlower(linesExe[i]);
                phosphor::WriteControl(c, exe, look, phosphor::Hotkeys(), false);
            }
            DispatchMessageW(&m);
        }
        if (keyAt && GetTickCount() - start >= keyAt * 1000) {
            keyAt = 0;
            HoldCtrl(VK_F10, 1500);   // the game looks once per frame, and a frame can take a while on a busy runner
        }
        if (openAt && GetTickCount() - start >= openAt * 1000) openAt = 0, HoldCtrl(VK_F5, 1500);
        if (findAt && GetTickCount() - start >= findAt * 1000 && (findPid = PidOf(findExe)) != 0) {
            findAt = 0;
            phosphor::AskLines(c, findPid, findPid);   // any number does, once per game
        }
        if (linesAt && GetTickCount() - start >= linesAt * 1000) linesAt = 0, Ctrl(VK_OEM_PLUS, true);
        phosphor::StatusBlock drawn;
        if (steps && ReadGame(findPid, drawn) && (int)drawn.sourceLines == lines) {
            std::printf("lines=%d steps=%d\n", lines, steps);
            found = true;
            std::fflush(stdout);
            Sleep(500);   // the screen shows a frame a few frames after the game has drawn it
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
