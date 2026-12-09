// Stands in for Phosphor.exe in tests/quit_test.sh: opens the control block and a window like the app does,
// then quits cleanly (clears guiWindow) or, with --crash, ends without clearing it.
//   fakeapp.exe <seconds open> [--crash]
#include <windows.h>

#include <cstdlib>
#include <cstring>
#include <cwchar>

#include "../src/common/control.h"

int wmain(int argc, wchar_t** argv) {
    const int seconds = argc > 1 ? _wtoi(argv[1]) : 5;
    const bool crash = argc > 2 && wcscmp(argv[2], L"--crash") == 0;
    HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(phosphor::ControlBlock),
                                    L"Local\\PhosphorControl");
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
    const DWORD end = GetTickCount() + seconds * 1000;
    MSG m;
    while (GetTickCount() < end) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        Sleep(20);
    }
    if (crash) TerminateProcess(GetCurrentProcess(), 3);   // the window goes, guiWindow stays set
    __atomic_store_n(&c->guiWindow, 0, __ATOMIC_RELEASE);  // what Phosphor.exe does in WM_DESTROY
    DestroyWindow(w);
    return 0;
}
