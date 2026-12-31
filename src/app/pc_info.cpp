#include "pc_info.h"

#include <windows.h>
#include <dxgi.h>
#include <shlobj.h>

#include "windows_hdr.h"

namespace phosphor {

std::wstring WindowsText() {
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    OSVERSIONINFOW v{sizeof(v)};
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto fn = (RtlGetVersionFn)(void*)GetProcAddress(ntdll, "RtlGetVersion");
    if (!fn || fn(&v) != 0) return L"Windows";
    std::wstring out = v.dwMajorVersion == 10 ? (v.dwBuildNumber >= 22000 ? L"Windows 11" : L"Windows 10") : L"Windows";
    out += L" (" + std::to_wstring(v.dwMajorVersion) + L"." + std::to_wstring(v.dwMinorVersion) + L"." + std::to_wstring(v.dwBuildNumber) + L")";
    if (GetProcAddress(ntdll, "wine_get_version")) out += L", Wine";
    return out;
}

std::vector<std::wstring> GraphicsCards() {
    std::vector<std::wstring> out;
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory))) return out;
    IDXGIAdapter1* card = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &card) == S_OK; ++i) {
        DXGI_ADAPTER_DESC1 d{};
        if (SUCCEEDED(card->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            std::wstring text = d.Description;
            LARGE_INTEGER n{};
            if (SUCCEEDED(card->CheckInterfaceSupport(__uuidof(IDXGIDevice), &n)))
                text += L", driver " + std::to_wstring(HIWORD(n.HighPart)) + L"." + std::to_wstring(LOWORD(n.HighPart)) + L"." +
                        std::to_wstring(HIWORD(n.LowPart)) + L"." + std::to_wstring(LOWORD(n.LowPart));
            out.push_back(text);
        }
        card->Release();
    }
    factory->Release();
    return out;
}

std::vector<std::wstring> Screens() {
    std::vector<std::wstring> out;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM list) -> BOOL {
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (!GetMonitorInfoW(m, &info) || !EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode)) return TRUE;
        std::wstring text = std::to_wstring(mode.dmPelsWidth) + L" x " + std::to_wstring(mode.dmPelsHeight) + L", " +
                            std::to_wstring(mode.dmDisplayFrequency) + L" Hz";
        using GetDpiFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
        static const HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto dpi = shcore ? (GetDpiFn)(void*)GetProcAddress(shcore, "GetDpiForMonitor") : nullptr;
        UINT x = 0, y = 0;
        if (dpi && SUCCEEDED(dpi(m, 0, &x, &y))) text += L", " + std::to_wstring(MulDiv(x, 100, 96)) + L"%";
        text += WindowsHdrOn(m) ? L", HDR on" : L", HDR off";
        if (info.dwFlags & MONITORINFOF_PRIMARY) text += L", main";
        ((std::vector<std::wstring>*)list)->push_back(text);
        return TRUE;
    }, (LPARAM)&out);
    return out;
}

std::vector<std::wstring> OwnerNames() {
    std::vector<std::wstring> out;
    wchar_t name[MAX_PATH] = {};
    DWORD n = MAX_PATH;
    if (GetUserNameW(name, &n)) out.push_back(name);
    n = MAX_PATH;
    if (GetComputerNameW(name, &n)) out.push_back(name);
    wchar_t* folder = nullptr;   // often not the same as the account's name
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &folder))) {
        const std::wstring path = folder;
        out.push_back(path.substr(path.find_last_of(L'\\') + 1));
    }
    CoTaskMemFree(folder);
    return out;
}

}  // namespace phosphor
