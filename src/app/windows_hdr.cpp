#include "windows_hdr.h"

#include "games.h"

#include <dxgi1_6.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <vector>

namespace phosphor {
#ifdef PHOSPHOR_TEST_SERVER
// The tests' Phosphor.exe (never packed): PHOSPHOR_TEST_WINDOWS_HDR names a file that stands in for a screen with HDR
// ("on" or "off" in it). While "<file>.refuse" exists, "Windows" refuses the change.
std::wstring TestScreen() {
    wchar_t f[MAX_PATH] = {};
    GetEnvironmentVariableW(L"PHOSPHOR_TEST_WINDOWS_HDR", f, MAX_PATH);
    return f;
}
std::wstring MonitorDeviceName(HMONITOR) { return L"\\\\?\\DISPLAY#TEST#1"; }
bool WindowsHdrSupported(HMONITOR) { return !TestScreen().empty(); }
namespace {
// "<file>.color" is "Automatically manage color for apps" ("on" or "off"; no file: Windows older than 24H2).
// "<file>.log" gets every change in order. While "<file>.color.refuse" exists, turning that setting on is refused.
// While "<file>.late" exists, a change shows only 700 ms after it was accepted.
bool Exists(const wchar_t* suffix) { return GetFileAttributesW((TestScreen() + suffix).c_str()) != INVALID_FILE_ATTRIBUTES; }
bool FileSaysOn(const std::wstring& file) {
    char text[8] = {};
    if (FILE* f = _wfopen(file.c_str(), L"r")) {
        std::fgets(text, sizeof(text), f);
        std::fclose(f);
    }
    return std::strncmp(text, "on", 2) == 0;
}
void Write(const std::wstring& file, const char* text, const wchar_t* mode) {
    if (FILE* f = _wfopen(file.c_str(), mode)) {
        std::fputs(text, f);
        std::fclose(f);
    }
}
struct Late {   // a change that was accepted and doesn't show yet
    bool set, on;
    ULONGLONG at;
} g_late[2];
bool Change(int which, bool on) {   // 0 HDR, 1 color
    const std::wstring file = TestScreen() + (which ? L".color" : L"");
    Write(TestScreen() + L".log", which ? on ? "color on\n" : "color off\n" : on ? "hdr on\n" : "hdr off\n", L"a");
    if (Exists(L".late")) g_late[which] = {true, on, GetTickCount64() + 700};
    else Write(file, on ? "on\n" : "off\n", L"w");
    return true;
}
bool ReadScreen(const std::wstring& device, bool& hdr, bool& color) {
    if (device != MonitorDeviceName(nullptr) || !Exists(L".color")) return false;
    for (int i = 0; i < 2; ++i)
        if (g_late[i].set && GetTickCount64() >= g_late[i].at) {
            Write(TestScreen() + (i ? L".color" : L""), g_late[i].on ? "on\n" : "off\n", L"w");
            g_late[i].set = false;
        }
    hdr = FileSaysOn(TestScreen());
    color = FileSaysOn(TestScreen() + L".color");
    return true;
}
bool RequestHdr(const std::wstring& device, bool on) {
    return device == MonitorDeviceName(nullptr) && !TestScreen().empty() && !Exists(L".refuse") && Change(0, on);
}
bool RequestColor(const std::wstring& device, bool on) {
    if (device != MonitorDeviceName(nullptr)) return false;
    if (!on || !Exists(L".color.refuse")) return Change(1, on);
    Write(TestScreen() + L".log", "refused\n", L"a");
    return false;
}
}  // namespace
bool WindowsHdrOn(HMONITOR) { return FileSaysOn(TestScreen()); }
#else
namespace {

// Windows 11 24H2 (build 26100) names, not in every SDK's wingdi.h yet.
constexpr int kGetAdvancedColorInfo2 = 15;   // DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2
constexpr int kSetHdrState = 16;             // DISPLAYCONFIG_DEVICE_INFO_SET_HDR_STATE
constexpr int kSetWcgState = 17;             // DISPLAYCONFIG_DEVICE_INFO_SET_WCG_STATE
struct AdvancedColorInfo2 {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    UINT32 value;   // bit 0 advanced color supported, 1 active, 3 limited by policy, 4 HDR supported, 5 HDR user enabled,
                    // 6 wide color supported, 7 wide color user enabled ("Automatically manage color for apps")
    UINT32 colorEncoding, bitsPerColorChannel;
    UINT32 activeColorMode;   // 0 SDR, 1 wide color, 2 HDR
};
struct SetStateInfo {   // for HDR and for wide color
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    UINT32 value;   // bit 0: on
};

DWORD WindowsBuild() {
    static const DWORD build = [] {
        using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
        OSVERSIONINFOW v{sizeof(v)};
        auto fn = (RtlGetVersionFn)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
        return fn && fn(&v) == 0 ? v.dwBuildNumber : 0ul;
    }();
    return build;
}

std::wstring GdiName(HMONITOR monitor) {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    return monitor && GetMonitorInfoW(monitor, &mi) ? std::wstring(mi.szDevice) : std::wstring();
}

// The display path (adapter and target) of a screen: a GDI device such as \\.\DISPLAY1, or the screen's device path.
bool FindTarget(const std::wstring& device, LUID& adapter, UINT32& target, std::wstring* path = nullptr) {
    UINT32 paths = 0, modes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes) != ERROR_SUCCESS) return false;
    std::vector<DISPLAYCONFIG_PATH_INFO> p(paths);
    std::vector<DISPLAYCONFIG_MODE_INFO> m(modes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, p.data(), &modes, m.data(), nullptr) != ERROR_SUCCESS) return false;
    for (UINT32 i = 0; i < paths; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME name{};
        name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        name.header.size = sizeof(name);
        name.header.adapterId = p[i].sourceInfo.adapterId;
        name.header.id = p[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS) continue;
        DISPLAYCONFIG_TARGET_DEVICE_NAME screen{};
        screen.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        screen.header.size = sizeof(screen);
        screen.header.adapterId = p[i].targetInfo.adapterId;
        screen.header.id = p[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&screen.header) != ERROR_SUCCESS) screen.monitorDevicePath[0] = 0;
        if (_wcsicmp(name.viewGdiDeviceName, device.c_str()) != 0 && _wcsicmp(screen.monitorDevicePath, device.c_str()) != 0)
            continue;
        if (path) *path = screen.monitorDevicePath;
        adapter = p[i].targetInfo.adapterId;
        target = p[i].targetInfo.id;
        return true;
    }
    return false;
}

}  // namespace

std::wstring MonitorDeviceName(HMONITOR monitor) {
    LUID adapter{};
    UINT32 target = 0;
    std::wstring path;
    const std::wstring gdi = GdiName(monitor);
    return FindTarget(gdi, adapter, target, &path) && !path.empty() ? path : gdi;
}

bool WindowsHdrOn(HMONITOR monitor) {
    IDXGIFactory1* f = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f))) return false;
    bool on = false, found = false;
    IDXGIAdapter1* a = nullptr;
    for (UINT i = 0; !found && f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
        IDXGIOutput* o = nullptr;
        for (UINT j = 0; !found && a->EnumOutputs(j, &o) != DXGI_ERROR_NOT_FOUND; ++j) {
            DXGI_OUTPUT_DESC d;
            if (SUCCEEDED(o->GetDesc(&d)) && d.Monitor == monitor) {
                found = true;
                IDXGIOutput6* o6 = nullptr;
                if (SUCCEEDED(o->QueryInterface(__uuidof(IDXGIOutput6), (void**)&o6))) {
                    DXGI_OUTPUT_DESC1 d1{};
                    on = SUCCEEDED(o6->GetDesc1(&d1)) && d1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                    o6->Release();
                }
            }
            o->Release();
        }
        a->Release();
    }
    f->Release();
    return on;
}

namespace {

bool GetInfo2(LUID adapter, UINT32 target, AdvancedColorInfo2& info) {
    if (WindowsBuild() < 26100) return false;
    info = {};
    info.header.type = (DISPLAYCONFIG_DEVICE_INFO_TYPE)kGetAdvancedColorInfo2;
    info.header.size = sizeof(info);
    info.header.adapterId = adapter;
    info.header.id = target;
    return DisplayConfigGetDeviceInfo(&info.header) == ERROR_SUCCESS;
}

bool SetState(int type, LUID adapter, UINT32 target, bool on) {
    SetStateInfo s{};
    s.header.type = (DISPLAYCONFIG_DEVICE_INFO_TYPE)type;
    s.header.size = sizeof(s);
    s.header.adapterId = adapter;
    s.header.id = target;
    s.value = on ? 1u : 0u;
    return DisplayConfigSetDeviceInfo(&s.header) == ERROR_SUCCESS;
}

// Whether the screen shows HDR and whether "Automatically manage color for apps" is on. False if the screen isn't
// connected or Windows is older than 24H2, which can't tell the two apart.
bool ReadScreen(const std::wstring& device, bool& hdr, bool& color) {
    LUID adapter{};
    UINT32 target = 0;
    AdvancedColorInfo2 info;
    if (device.empty() || !FindTarget(device, adapter, target) || !GetInfo2(adapter, target, info)) return false;
    hdr = info.activeColorMode == 2;
    color = (info.value >> 7) & 1;
    return true;
}

bool RequestColor(const std::wstring& device, bool on) {
    LUID adapter{};
    UINT32 target = 0;
    return FindTarget(device, adapter, target) && SetState(kSetWcgState, adapter, target, on);
}

bool RequestHdr(const std::wstring& device, bool on) {
    LUID adapter{};
    UINT32 target = 0;
    if (device.empty() || !FindTarget(device, adapter, target)) return false;
    // From 24H2 on only the new call: the old one switches "advanced color", which can be the color setting, not HDR.
    if (WindowsBuild() >= 26100) return SetState(kSetHdrState, adapter, target, on);
    DISPLAYCONFIG_SET_ADVANCED_COLOR_STATE s{};
    s.header.type = DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE;
    s.header.size = sizeof(s);
    s.header.adapterId = adapter;
    s.header.id = target;
    s.enableAdvancedColor = on ? 1u : 0u;
    return DisplayConfigSetDeviceInfo(&s.header) == ERROR_SUCCESS;
}

}  // namespace

bool WindowsHdrSupported(HMONITOR monitor) {
    LUID adapter{};
    UINT32 target = 0;
    if (!FindTarget(GdiName(monitor), adapter, target)) return false;
    AdvancedColorInfo2 info2;
    if (GetInfo2(adapter, target, info2)) return (info2.value >> 4) & 1;
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO info{};
    info.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
    info.header.size = sizeof(info);
    info.header.adapterId = adapter;
    info.header.id = target;
    return DisplayConfigGetDeviceInfo(&info.header) == ERROR_SUCCESS && info.advancedColorSupported &&
           !info.advancedColorForceDisabled;
}

#endif

bool SetWindowsHdr(HMONITOR monitor, bool on) { return RequestHdr(MonitorDeviceName(monitor), on); }

namespace {
constexpr wchar_t kHdrNote[] = L"exp.hdr_restore", kColorNote[] = L"exp.color_restore";

std::vector<std::wstring> ReadNote(const wchar_t* key) {
    std::vector<std::wstring> screens;
    std::wstringstream note(ReadAppValue(key, L""));
    for (std::wstring s; std::getline(note, s, L'|');)
        if (!s.empty()) screens.push_back(s);
    return screens;
}
void WriteNote(const wchar_t* key, const std::vector<std::wstring>& screens) {
    std::wstring note;
    for (const auto& s : screens) note += (note.empty() ? L"" : L"|") + s;
    WriteAppValue(L"app", key, note);
}
void AddToNote(const wchar_t* key, const std::wstring& device) {
    auto screens = ReadNote(key);
    if (std::find(screens.begin(), screens.end(), device) != screens.end()) return;
    screens.push_back(device);
    WriteNote(key, screens);
}
void RemoveFromNote(const wchar_t* key, const std::wstring& device) {
    auto screens = ReadNote(key);
    const auto end = std::remove(screens.begin(), screens.end(), device);
    if (end == screens.end()) return;
    screens.erase(end, screens.end());
    WriteNote(key, screens);
}

// HDR off, with the screen on the color note first if Windows manages its colors.
bool TurnHdrOff(const std::wstring& device, bool refreshColors) {
    bool hdr = false, color = false;
    const bool refresh = refreshColors && ReadScreen(device, hdr, color) && hdr && color;
    if (refresh) AddToNote(kColorNote, device);
    if (RequestHdr(device, false)) return true;
    if (refresh) RemoveFromNote(kColorNote, device);
    return false;
}
}  // namespace

void AddToHdrNote(const std::wstring& device) { AddToNote(kHdrNote, device); }
void RemoveFromHdrNote(const std::wstring& device) { RemoveFromNote(kHdrNote, device); }

bool RestoreHdrNote(const std::wstring& keep, bool refreshColors) {
    const auto screens = ReadNote(kHdrNote);
    std::vector<std::wstring> left;
    for (const auto& s : screens)
        if (s == keep || !TurnHdrOff(s, refreshColors)) left.push_back(s);
    if (left.size() != screens.size()) WriteNote(kHdrNote, left);
    return left.empty();
}

std::vector<std::wstring> ColorNote() { return ReadNote(kColorNote); }

bool RefreshColors(const std::wstring& device) {
    bool hdr = false, color = false;
    const auto wait = [&](auto done) {   // up to 3 seconds
        for (int i = 0; i < 60; ++i, Sleep(50))
            if (ReadScreen(device, hdr, color) && done()) return true;
        return false;
    };
    if (!ReadScreen(device, hdr, color)) return false;   // not connected right now
    if (!wait([&] { return !hdr; })) return color;   // HDR is on again: nothing looks dull
    bool sawOff = !color;   // off already: a crash came in between last time
    if (color) {
        Sleep(500);   // Windows settles the new mode
        if (!RequestColor(device, false)) return true;   // refused: it is still on
        sawOff = wait([&] { return !color; });
    }
    for (int i = 0; i < 3; ++i) {
        if (!RequestColor(device, true) || !wait([&] { return color; })) continue;
        if (sawOff) return true;
        Sleep(1000);   // "off" may still be on its way
        if (ReadScreen(device, hdr, color) && color) return true;
    }
    return false;
}

bool RestoreColorNote() {
    for (const auto& s : ColorNote())
        if (RefreshColors(s)) RemoveFromNote(kColorNote, s);
    return ColorNote().empty();
}

void RemoveFromColorNote(const std::wstring& device) { RemoveFromNote(kColorNote, device); }

}  // namespace phosphor
