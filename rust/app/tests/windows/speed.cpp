// speed.exe <exe> <window class> <starts>: time from the start to a window that answers, and at rest the processor time and
// memory. Prints one line.
#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

static double Cpu(HANDLE p) {
    FILETIME made, ended, kernel, user;
    GetProcessTimes(p, &made, &ended, &kernel, &user);
    auto ms = [](FILETIME t) { return (((ULONGLONG)t.dwHighDateTime << 32) | t.dwLowDateTime) / 1e4; };
    return ms(kernel) + ms(user);
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 4) return 2;
    const int n = std::max(1, _wtoi(argv[3]));
    std::wstring dir = argv[1];
    dir = dir.substr(0, dir.find_last_of(L"\\/"));
    LARGE_INTEGER second, from, now;
    QueryPerformanceFrequency(&second);
    std::vector<double> starts, work;
    PROCESS_MEMORY_COUNTERS_EX memory{};
    double rest = 0;
    for (int i = 0; i < n; ++i) {
        STARTUPINFOW si{sizeof si};
        PROCESS_INFORMATION pi{};
        QueryPerformanceCounter(&from);
        if (!CreateProcessW(argv[1], nullptr, nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) return 1;
        for (;;) {
            HWND w = FindWindowW(argv[2], nullptr);
            DWORD_PTR r;
            if (w && IsWindowVisible(w) && SendMessageTimeoutW(w, WM_NULL, 0, 0, 0, 5000, &r)) break;
            QueryPerformanceCounter(&now);
            if (now.QuadPart - from.QuadPart > 20 * second.QuadPart) {
                std::printf("no window\n");
                TerminateProcess(pi.hProcess, 0);
                return 1;
            }
            Sleep(1);
        }
        QueryPerformanceCounter(&now);
        starts.push_back((now.QuadPart - from.QuadPart) * 1000.0 / second.QuadPart);
        work.push_back(Cpu(pi.hProcess));
        if (i == n - 1) {
            Sleep(3000);
            rest = Cpu(pi.hProcess);
            Sleep(10000);
            rest = Cpu(pi.hProcess) - rest;
            memory.cb = sizeof memory;
            GetProcessMemoryInfo(pi.hProcess, (PROCESS_MEMORY_COUNTERS*)&memory, sizeof memory);
        }
        TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        Sleep(300);
    }
    std::sort(starts.begin(), starts.end());
    std::sort(work.begin(), work.end());
    std::printf("window after %.0f ms (%.0f to %.0f), processor time for that %.0f ms, at rest %.0f ms in 10 s, own memory %.1f MB, "
                "in use %.1f MB\n",
                starts[n / 2], starts[0], starts[n - 1], work[n / 2], rest, memory.PrivateUsage / 1048576.0,
                memory.WorkingSetSize / 1048576.0);
    return 0;
}
