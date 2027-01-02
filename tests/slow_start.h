#pragma once
// For the stand-in games, --slow-start: what a game may still be at the moment its window comes to the front. Until 0.55.0
// Phosphor looked only then, so such a game got no filter until the player switched away and back.
//   --slow-start cloak     in front, but kept off the screen (cloaked) for 4 s, as some games do until their first picture
//   --slow-start vulkan    has vulkan-1.dll only, and its real graphics API 4 s later
//   --slow-start busy      loads and frees DLLs all the time for 4 s, which can make its list of DLLs unreadable
#include <windows.h>

#include <cstring>

inline void SlowStart(HWND hwnd, const char* kind) {
    const bool cloak = !std::strcmp(kind, "cloak"), busy = !std::strcmp(kind, "busy");
    using SetAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto setAttribute = cloak ? (SetAttributeFn)(void*)GetProcAddress(LoadLibraryW(L"dwmapi.dll"), "DwmSetWindowAttribute") : nullptr;
    auto hide = [&](BOOL on) { if (setAttribute) setAttribute(hwnd, 13 /* DWMWA_CLOAK */, &on, sizeof(on)); };
    if (!std::strcmp(kind, "vulkan")) LoadLibraryW(L"vulkan-1.dll");
    hide(TRUE);
    const ULONGLONG end = GetTickCount64() + 4000;
    bool shown = false;
    while (GetTickCount64() < end) {
        if (busy)
            for (const wchar_t* dll : {L"winmm.dll", L"version.dll", L"wininet.dll", L"msacm32.dll", L"avifil32.dll", L"oledlg.dll"})
                if (HMODULE m = LoadLibraryW(dll)) FreeLibrary(m);
        if (!shown) ShowWindow(hwnd, SW_SHOW), SetForegroundWindow(hwnd), shown = true;
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        if (!busy) Sleep(10);
    }
    hide(FALSE);
}
