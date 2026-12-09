#include "detect.h"

#include <dwmapi.h>
#include <algorithm>
#include <psapi.h>
#include <tlhelp32.h>

#include "anticheat.h"
#include "games.h"

namespace phosphor {

namespace {

const wchar_t* kIgnored[] = {
    L"explorer.exe", L"applicationframehost.exe", L"textinputhost.exe", L"searchhost.exe", L"searchapp.exe",
    L"startmenuexperiencehost.exe", L"shellexperiencehost.exe", L"systemsettings.exe", L"lockapp.exe",
    L"phosphor.exe", L"flatline.exe", L"steamwebhelper.exe", L"msiafterburner.exe", L"rtss.exe",
    L"nvidia app.exe", L"nvcontainer.exe", L"nvidia overlay.exe", L"taskmgr.exe", L"gamebar.exe",
    L"gamebarftserver.exe", L"xboxpcapp.exe", L"widgets.exe", L"cmd.exe", L"windowsterminal.exe",
    L"conhost.exe", L"powershell.exe", L"pwsh.exe",
    // Browsers and chat or launcher apps draw with Direct3D 11 or OpenGL too, but are never the game
    L"chrome.exe", L"msedge.exe", L"msedgewebview2.exe", L"firefox.exe", L"brave.exe", L"opera.exe", L"vivaldi.exe",
    L"discord.exe", L"slack.exe", L"ms-teams.exe", L"teams.exe", L"spotify.exe", L"code.exe", L"steam.exe",
    L"epicgameslauncher.exe", L"galaxyclient.exe", L"eadesktop.exe", L"ubisoftconnect.exe", L"battle.net.exe",
    L"obs64.exe", L"claude.exe",
    // Phosphor's screen-copy filter, and Store apps it filters by copying the screen (0.22)
    L"phosphor_screen.exe", L"photos.exe", L"microsoft.media.player.exe",
    // OLED text-fringing fixes: their windows are never the game
    L"oledtextfix.exe", L"puretype.exe", L"puretypeui.exe", L"mactray.exe", L"macloader.exe", L"macloader64.exe",
};

struct EnumCtx {
    std::vector<ProcInfo>* out;
    DWORD self;
};

BOOL CALLBACK EnumProc(HWND w, LPARAM lp) {
    auto* ctx = reinterpret_cast<EnumCtx*>(lp);
    if (!IsAppWindow(w)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == 0 || pid == ctx->self) return TRUE;
    for (const auto& p : *ctx->out)
        if (p.pid == pid) return TRUE;
    ProcInfo info;
    if (!InspectProcess(pid, w, info)) return TRUE;
    if (IsIgnoredProcess(FileName(info.path))) return TRUE;
    ctx->out->push_back(info);
    return TRUE;
}

}  // namespace

bool IsIgnoredProcess(const std::wstring& exeName) {
    const std::wstring n = Lower(exeName);
    for (const wchar_t* i : kIgnored)
        if (n == i) return true;
    return false;
}

bool IsScreenTextFix(const std::wstring& exeName) { return Lower(exeName) == L"oledtextfix.exe"; }

bool ScreenTextFixRunning() {
    static ULONGLONG checked = 0;
    static bool running = false;
    const ULONGLONG now = GetTickCount64();
    if (checked && now - checked < 10000) return running;   // one process list every 10 s at most
    checked = now;
    running = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e{sizeof(e)};
    for (BOOL ok = Process32FirstW(snap, &e); ok && !running; ok = Process32NextW(snap, &e))
        running = IsScreenTextFix(e.szExeFile);
    CloseHandle(snap);
    return running;
}

std::wstring ScreenTextFixNote(bool running, bool gameFullscreen) {
    if (!running || gameFullscreen) return L"";
    return L"OLEDTextFix softens the CRT mask in windowed games. Press Ctrl+Alt+F to pause it while you play.";
}

bool IsAppWindow(HWND w) {
    if (!w || !IsWindowVisible(w)) return false;
    if (GetWindow(w, GW_OWNER)) return false;
    if (GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return false;
    BOOL cloaked = FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return false;
    RECT r;
    if (!GetWindowRect(w, &r)) return false;
    if (!IsIconic(w) && (r.right - r.left < 320 || r.bottom - r.top < 200)) return false;
    return true;
}

bool InspectProcess(DWORD pid, HWND window, ProcInfo& out) {
    out = ProcInfo{};
    out.pid = pid;
    out.window = window;
    if (window) {
        wchar_t title[256] = {};
        GetWindowTextW(window, title, 256);
        out.title = title;
        HMONITOR mon = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        RECT r;
        if (GetMonitorInfoW(mon, &mi) && GetWindowRect(window, &r) && !IsIconic(window))
            out.fullscreen = r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right &&
                             r.bottom >= mi.rcMonitor.bottom;
    }

    HANDLE limited = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!limited) return false;
    if (WaitForSingleObject(limited, 0) == WAIT_OBJECT_0) {   // already exited
        CloseHandle(limited);
        return false;
    }
    std::vector<wchar_t> buf(32768);
    DWORD len = (DWORD)buf.size();
    if (QueryFullProcessImageNameW(limited, 0, buf.data(), &len)) out.path.assign(buf.data(), len);
    FILETIME c, e, k, u;
    if (GetProcessTimes(limited, &c, &e, &k, &u)) out.created = ((uint64_t)c.dwHighDateTime << 32) | c.dwLowDateTime;
    BOOL wow = FALSE;
    if (IsWow64Process(limited, &wow)) out.is32bit = wow != FALSE;
    CloseHandle(limited);

    // The loader matches the path GetModuleFileNameW gives inside the game, which keeps the case the game was
    // started with. GetModuleFileNameExW reads the same string from outside.
    HANDLE full = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (full) {
        DWORD n = GetModuleFileNameExW(full, nullptr, buf.data(), (DWORD)buf.size());
        if (n > 0 && n < buf.size()) out.path.assign(buf.data(), n);
        CloseHandle(full);
    }

    std::vector<std::wstring> modules, paths;
    HANDLE snap = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 3; ++attempt) {
        snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snap != INVALID_HANDLE_VALUE || GetLastError() != ERROR_BAD_LENGTH) break;
    }
    if (snap != INVALID_HANDLE_VALUE) {
        out.readable = true;
        MODULEENTRY32W me{sizeof(me)};
        for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me)) {
            modules.emplace_back(me.szModule);
            paths.emplace_back(me.szExePath);
        }
        CloseHandle(snap);
    } else if (HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid)) {
        // Some systems (Wine among them) can't snapshot a 32-bit game's modules from a 64-bit program; psapi can.
        std::vector<HMODULE> list(1024);
        DWORD bytes = 0;
        if (EnumProcessModulesEx(h, list.data(), (DWORD)(list.size() * sizeof(HMODULE)), &bytes, LIST_MODULES_ALL)) {
            out.readable = true;
            list.resize(std::min<size_t>(list.size(), bytes / sizeof(HMODULE)));
            wchar_t name[MAX_PATH];
            for (HMODULE m : list)
                if (GetModuleBaseNameW(h, m, name, MAX_PATH)) {
                    modules.emplace_back(name);
                    paths.emplace_back(GetModuleFileNameExW(h, m, buf.data(), (DWORD)buf.size()) ? buf.data() : L"");
                }
        }
        CloseHandle(h);
    }
    wchar_t windir[MAX_PATH] = {};
    const UINT windirLen = GetWindowsDirectoryW(windir, MAX_PATH);
    for (size_t i = 0; i < modules.size(); ++i) {
        const wchar_t* n = modules[i].c_str();
        // DirectX DLLs from the game's folder (or anywhere but Windows' own) are a translation layer such as DXVK
        // or dgVoodoo2.
        static const wchar_t* const kWrapped[] = {L"d3d8.dll", L"ddraw.dll", L"d3d9.dll", L"d3d10core.dll",
                                                  L"d3d11.dll", L"dxgi.dll"};
        for (const wchar_t* w : kWrapped)
            if (_wcsicmp(n, w) == 0 && windirLen && i < paths.size() && !paths[i].empty() &&
                _wcsnicmp(paths[i].c_str(), windir, windirLen) != 0)
                out.wrapper = true;
        std::wstring lower = modules[i];
        for (auto& c : lower) c = (wchar_t)towlower(c);
        auto starts = [&](const wchar_t* prefix) { return lower.rfind(prefix, 0) == 0; };
        const bool nvidia = starts(L"nvoglv");   // NVIDIA's OpenGL and Vulkan driver
        if (nvidia || starts(L"amdvlk") || starts(L"igvk") || starts(L"vulkan_")) out.vulkanDriver = true;
        if (nvidia || starts(L"atio6axx") || starts(L"atioglxx") || (starts(L"ig") && lower.find(L"icd") != std::wstring::npos))
            out.openglDriver = true;
        if (_wcsicmp(n, L"vulkan-1.dll") == 0) out.vulkan = true;
        else if (_wcsicmp(n, L"d3d12.dll") == 0) out.d3d12 = true;
        else if (_wcsicmp(n, L"d3d11.dll") == 0) out.d3d11 = true;
        else if (_wcsicmp(n, L"d3d10.dll") == 0 || _wcsicmp(n, L"d3d10_1.dll") == 0) out.d3d10 = true;
        else if (_wcsicmp(n, L"opengl32.dll") == 0) out.opengl = true;
        else if (_wcsicmp(n, L"d3d9.dll") == 0) out.d3d9 = true;
        else if (_wcsicmp(n, L"d3d8.dll") == 0 || _wcsicmp(n, L"ddraw.dll") == 0) out.legacy = true;
        else if (_wcsicmp(n, L"phosphor_dx.dll") == 0 || _wcsicmp(n, L"phosphor_dx32.dll") == 0) out.dxModule = true;
    }
    if (!out.path.empty()) out.antiCheat = DetectAntiCheat(out.path, modules, NearbyEntries(out.path));
    return !out.path.empty();
}

std::vector<ProcInfo> ListWindowProcesses() {
    std::vector<ProcInfo> out;
    EnumCtx ctx{&out, GetCurrentProcessId()};
    EnumWindows(EnumProc, reinterpret_cast<LPARAM>(&ctx));
    return out;
}

std::vector<std::wstring> NearbyEntries(const std::wstring& exePath) {
    std::vector<std::wstring> out;
    std::wstring dir = exePath.substr(0, exePath.find_last_of(L"\\/"));
    for (int level = 0; level < 4 && dir.size() > 3; ++level) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
        if (h != INVALID_HANDLE_VALUE) {
            int count = 0;
            do {
                if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) out.emplace_back(fd.cFileName);
            } while (++count < 4000 && FindNextFileW(h, &fd));
            FindClose(h);
        }
        size_t slash = dir.find_last_of(L"\\/");
        if (slash == std::wstring::npos) break;
        dir = dir.substr(0, slash);
    }
    return out;
}

}  // namespace phosphor
