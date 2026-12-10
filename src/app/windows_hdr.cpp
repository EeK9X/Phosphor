#include "windows_hdr.h"

#include <dxgi1_6.h>

#include <vector>

namespace phosphor {
namespace {

// Windows 11 24H2 (build 26100) names, not in every SDK's wingdi.h yet.
constexpr int kGetAdvancedColorInfo2 = 15;   // DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2
constexpr int kSetHdrState = 16;             // DISPLAYCONFIG_DEVICE_INFO_SET_HDR_STATE
struct AdvancedColorInfo2 {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    UINT32 value;   // bit 0 advanced color supported, 1 active, 3 limited by policy, 4 HDR supported, 5 HDR user enabled
    UINT32 colorEncoding, bitsPerColorChannel, activeColorMode;
};
struct SetHdrStateInfo {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    UINT32 value;   // bit 0: enable HDR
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

// The display path (adapter and target) that shows a GDI device such as \\.\DISPLAY1.
bool FindTarget(const std::wstring& device, LUID& adapter, UINT32& target) {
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
        if (_wcsicmp(name.viewGdiDeviceName, device.c_str()) != 0) continue;
        adapter = p[i].targetInfo.adapterId;
        target = p[i].targetInfo.id;
        return true;
    }
    return false;
}

}  // namespace

std::wstring MonitorDeviceName(HMONITOR monitor) {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    return monitor && GetMonitorInfoW(monitor, &mi) ? std::wstring(mi.szDevice) : std::wstring();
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

bool WindowsHdrSupported(HMONITOR monitor) {
    LUID adapter{};
    UINT32 target = 0;
    if (!FindTarget(MonitorDeviceName(monitor), adapter, target)) return false;
    if (WindowsBuild() >= 26100) {
        AdvancedColorInfo2 info{};
        info.header.type = (DISPLAYCONFIG_DEVICE_INFO_TYPE)kGetAdvancedColorInfo2;
        info.header.size = sizeof(info);
        info.header.adapterId = adapter;
        info.header.id = target;
        if (DisplayConfigGetDeviceInfo(&info.header) == ERROR_SUCCESS) return (info.value >> 4) & 1;
    }
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO info{};
    info.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
    info.header.size = sizeof(info);
    info.header.adapterId = adapter;
    info.header.id = target;
    return DisplayConfigGetDeviceInfo(&info.header) == ERROR_SUCCESS && info.advancedColorSupported &&
           !info.advancedColorForceDisabled;
}

bool SetWindowsHdrByName(const std::wstring& device, bool on) {
    LUID adapter{};
    UINT32 target = 0;
    if (device.empty() || !FindTarget(device, adapter, target)) return false;
    if (WindowsBuild() >= 26100) {
        // 24H2: the old call switches "advanced color", which with Auto color management on is not HDR.
        SetHdrStateInfo s{};
        s.header.type = (DISPLAYCONFIG_DEVICE_INFO_TYPE)kSetHdrState;
        s.header.size = sizeof(s);
        s.header.adapterId = adapter;
        s.header.id = target;
        s.value = on ? 1u : 0u;
        if (DisplayConfigSetDeviceInfo(&s.header) == ERROR_SUCCESS) return true;
    }
    DISPLAYCONFIG_SET_ADVANCED_COLOR_STATE s{};
    s.header.type = DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE;
    s.header.size = sizeof(s);
    s.header.adapterId = adapter;
    s.header.id = target;
    s.enableAdvancedColor = on ? 1u : 0u;
    return DisplayConfigSetDeviceInfo(&s.header) == ERROR_SUCCESS;
}

bool SetWindowsHdr(HMONITOR monitor, bool on) { return SetWindowsHdrByName(MonitorDeviceName(monitor), on); }

}  // namespace phosphor
