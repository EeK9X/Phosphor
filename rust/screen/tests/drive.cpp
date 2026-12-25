// Stands in for the app in the screen copy's tests: starts it, tells it which old game to filter, and looks at its windows.
//   drive.exe app <screen copy> <game or 0> <s>   starts it as its parent, waits, ends
//   drive.exe game <pid>                          names another old game, 0 for none
//   drive.exe look                                "overlay shown 0,0 1280x720 notice hidden ..."
//   drive.exe close <class>                       closes the first window of a class, as Windows' tools do
//   drive.exe pid <exe>                           a running program's number
//   drive.exe cpu <exe> <s>                       processor time it uses in that many seconds
#include <windows.h>
#include <tlhelp32.h>

#include <cstdio>
#include <cwchar>

#define NAME L"PhosphorRustScreen"

DWORD Find(const wchar_t* exe) {
    DWORD pid = 0;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e{sizeof(e)};
    for (BOOL ok = Process32FirstW(s, &e); ok; ok = Process32NextW(s, &e))
        if (_wcsicmp(e.szExeFile, exe) == 0) pid = e.th32ProcessID;
    CloseHandle(s);
    return pid;
}

void Show(const char* name, const wchar_t* cls) {
    HWND w = FindWindowW(cls, nullptr);
    RECT r{};
    GetWindowRect(w, &r);
    std::printf("%s %s %ld,%ld %ldx%ld ", name, !w ? "none" : IsWindowVisible(w) ? "shown" : "hidden", r.left, r.top,
                r.right - r.left, r.bottom - r.top);
}

unsigned long long Used(HANDLE p) {
    FILETIME a, b, k, u;
    if (!GetProcessTimes(p, &a, &b, &k, &u)) return 0;
    return ((unsigned long long)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((unsigned long long)u.dwHighDateTime << 32 | u.dwLowDateTime);
}

int wmain(int argc, wchar_t** argv) {
    const wchar_t* what = argc > 1 ? argv[1] : L"";
    if (!wcscmp(what, L"app") && argc > 4) {
        wchar_t line[600];
        swprintf(line, 600, L"\"%ls\" --parent %lu --game %ls", argv[2], GetCurrentProcessId(), argv[3]);
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(argv[2], line, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return 1;
        Sleep(_wtoi(argv[4]) * 1000);
        return 0;
    }
    if (!wcscmp(what, L"game") && argc > 2)
        return !PostMessageW(FindWindowExW(HWND_MESSAGE, nullptr, NAME L"Copy", nullptr), WM_APP + 0x51, _wtoi(argv[2]), 0);
    if (!wcscmp(what, L"close") && argc > 2) return !PostMessageW(FindWindowW(argv[2], nullptr), WM_CLOSE, 0, 0);
    if (!wcscmp(what, L"pid") && argc > 2) return std::printf("%lu\n", Find(argv[2])), 0;
    if (!wcscmp(what, L"look")) {
        Show("overlay", NAME L"Overlay");
        Show("notice", NAME L"Notice");
        std::printf("\n");
        return 0;
    }
    if (!wcscmp(what, L"cpu") && argc > 3) {
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Find(argv[2]));
        const unsigned long long before = Used(p);
        Sleep(_wtoi(argv[3]) * 1000);
        std::printf("%.1f ms\n", (Used(p) - before) / 10000.0);
        return 0;
    }
    return 2;
}
