// The display a game shows on, for HDR output (Direct3D 11 and 12: hdr_output.cpp; Vulkan: phosphor_layer.cpp).
#include "hdr_display.h"

#include <dxgi1_6.h>
#include <psapi.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <mutex>
#include <string>
#include <vector>

namespace phosphor::dx::hdr {
namespace {

template <typename T>
void SafeRelease(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

// Windows' SDR content brightness for a display (GDI name like \\.\DISPLAY1), in nits; 0 when unknown.
float SdrWhiteNits(const wchar_t* gdiName) {
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) return 0.0f;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) != ERROR_SUCCESS)
        return 0.0f;
    for (UINT32 i = 0; i < pathCount; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = paths[i].sourceInfo.adapterId;
        source.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || _wcsicmp(source.viewGdiDeviceName, gdiName) != 0)
            continue;
        struct SdrWhiteLevel {
            DISPLAYCONFIG_DEVICE_INFO_HEADER header;
            ULONG level;   // 1000 = 80 nits
        } white{};
        white.header.type = static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(11);   // DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL
        white.header.size = sizeof(white);
        white.header.adapterId = paths[i].targetInfo.adapterId;
        white.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&white.header) != ERROR_SUCCESS || white.level == 0) return 0.0f;
        return (float)(white.level / 1000.0 * 80.0);
    }
    return 0.0f;
}

// Tests under Wine (PHOSPHOR_TEST_HDR_DISPLAY=1), which has no HDR displays; Windows never sets it.
bool TestDisplay(Output& out) {
    if (GetEnvironmentVariableW(L"PHOSPHOR_TEST_HDR_DISPLAY", nullptr, 0) == 0) return false;
    out.paperNits = 203.0f;
    out.peakNits = 1000.0f;
    return true;
}

IDXGIFactory1* NewFactory() {
    using CreateFn = HRESULT(WINAPI*)(REFIID, void**);
    // Windows' own by its full path: a dxgi.dll from the game's folder (DXVK, ReShade) may tell another story, and a
    // Vulkan game may have none.
    static const CreateFn create = [] {
        wchar_t path[MAX_PATH + 16];
        const UINT n = GetSystemDirectoryW(path, MAX_PATH);
        if (!n || n >= MAX_PATH) return (CreateFn) nullptr;
        wcscpy(path + n, L"\\dxgi.dll");
        HMODULE dxgi = LoadLibraryW(path);
        return dxgi ? (CreateFn)(void*)GetProcAddress(dxgi, "CreateDXGIFactory1") : (CreateFn) nullptr;
    }();
    IDXGIFactory1* fresh = nullptr;
    return create && SUCCEEDED(create(__uuidof(IDXGIFactory1), (void**)&fresh)) ? fresh : nullptr;
}

bool LookUpDisplay(IDXGIFactory1* factory, HMONITOR monitor, Output& out) {
    bool found = false, hdr = false;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT a = 0; !found && factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
        IDXGIOutput* output = nullptr;
        for (UINT o = 0; !found && adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
            IDXGIOutput6* output6 = nullptr;
            DXGI_OUTPUT_DESC1 desc{};
            if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6), (void**)&output6)) && output6 &&
                SUCCEEDED(output6->GetDesc1(&desc)) && desc.Monitor == monitor) {
                found = true;
                hdr = desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                out.peakNits = desc.MaxLuminance;
                out.paperNits = SdrWhiteNits(desc.DeviceName);
            }
            SafeRelease(output6);
            output->Release();
        }
        adapter->Release();
    }
    if (!(out.paperNits > 0.0f)) out.paperNits = 203.0f;   // the HDR reference white (ITU-R BT.2408)
    if (!(out.peakNits > 0.0f)) out.peakNits = 1000.0f;
    return found && hdr;
}

}  // namespace

// Whether the display under the swap chain's window has Windows HDR on; its peak and paper white.
// The game's own DXGI factory may still know the displays as they were before Windows HDR went on, so not that one.
bool DisplayHdr(HWND window, Output& out) {
    if (TestDisplay(out)) return true;
    IDXGIFactory1* factory = NewFactory();
    if (!factory) return false;
    const bool hdr = LookUpDisplay(factory, MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), out);
    factory->Release();
    return hdr;
}

bool DisplayHdrNow(HWND window, Output& out) {
    if (TestDisplay(out)) return true;
    static std::mutex lock;
    static IDXGIFactory1* factory = nullptr;   // kept while the screens stay as they are
    static HMONITOR seen = nullptr;
    static Output last;
    static bool hdr = false;
    std::lock_guard<std::mutex> hold(lock);
    const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    const bool current = factory && factory->IsCurrent();
    if (!current || monitor != seen) {
        if (!current) {
            SafeRelease(factory);
            factory = NewFactory();
            if (!factory) return false;
        }
        last = Output{};
        hdr = LookUpDisplay(factory, monitor, last);
        seen = monitor;
    }
    out = last;
    return hdr;
}

// Another HDR conversion in the game: RenoDX, Luma, Special K or the AutoHDR add-on (by their files' names).
bool OtherHdrLoaded() {
    HMODULE mods[1024];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &bytes)) return false;
    const DWORD n = std::min<DWORD>(bytes / sizeof(HMODULE), 1024);
    for (DWORD i = 0; i < n; ++i) {
        wchar_t name[MAX_PATH] = {};
        if (!K32GetModuleBaseNameW(GetCurrentProcess(), mods[i], name, MAX_PATH)) continue;
        std::wstring s(name);
        for (auto& ch : s) ch = (wchar_t)std::towlower(ch);
        for (const wchar_t* part : {L"renodx", L"luma", L"specialk", L"autohdr"})
            if (s.find(part) != std::wstring::npos) return true;
    }
    return false;
}

}  // namespace phosphor::dx::hdr
