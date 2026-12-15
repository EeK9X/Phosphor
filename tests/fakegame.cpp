// Test stand-in for a Vulkan game, used to check the Phosphor app under Wine without a GPU.
//   fakegame.exe            a window that loads vulkan-1.dll (a Vulkan game without the layer)
//   fakegame.exe --dll NAME a window that loads NAME instead (for example d3d8.dll: an old DirectX game)
//   fakegame.exe --layer    also behaves like the layer: status block, messages to the app, reads the control block
//                           (F10: like Ctrl+F10; F7 / F8: like the previous / next preset shortcuts)
// With --layer it appends every settings change it receives to fakegame.log next to itself.

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "../src/common/control.h"
#include "../src/layer/status.h"

namespace {

bool g_layer = false;
phosphor::StatusBlock* g_status = nullptr;
phosphor::ControlBlock* g_control = nullptr;
uint32_t g_generation = 0;
uint64_t g_frames = 0;
bool g_on = true;
int g_mask = 1;
std::string g_log;

void Log(const char* text) {
    FILE* f = std::fopen(g_log.c_str(), "a");
    if (!f) return;
    std::fprintf(f, "%s\n", text);
    std::fclose(f);
}

void Notify(int event) {
    if (!g_control) {
        HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Local\\PhosphorControl");
        if (h) {
            g_control = (phosphor::ControlBlock*)MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(phosphor::ControlBlock));
            CloseHandle(h);
            if (g_control) g_generation = g_control->generation;
        }
    }
    if (g_control && g_control->guiWindow)
        PostMessageW((HWND)(uintptr_t)g_control->guiWindow, phosphor::kMsgGameEvent, GetCurrentProcessId(), event);
}

void Frame() {
    ++g_frames;
    if (g_control && g_control->generation != g_generation) {
        g_generation = g_control->generation;
        char buf[512];
        const auto& s = g_control->settings;
        std::snprintf(buf, sizeof(buf), "exe=%s enabled=%u lines=%d decimate=%u mask=%d scan=%.2f maskStr=%.2f blur=%.2f bright=%.2f",
                      g_control->exe, s.enabled, s.sourceLines, s.decimateX, s.mask, s.scanStrength, s.maskStrength,
                      s.blur, s.brightness);
        Log(buf);
        if (std::strcmp(g_control->exe, "conker.exe") == 0) {
            g_on = s.enabled != 0;
            g_mask = s.mask;
        }
    }
    phosphor::WriteStatus(g_status, g_on, g_on ? 0.42f : -1.0f, 480, g_frames, g_on, g_mask, 1);
}

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER) {
        if (w == 1) Frame();
        if (w == 2) Notify(phosphor::kEventTick);
        return 0;
    }
    if (m == WM_KEYDOWN && w == VK_F10) {   // like Ctrl+F10
        g_on = !g_on;
        Frame();
        Notify(phosphor::kEventHotkey);
        return 0;
    }
    if (m == WM_KEYDOWN && (w == VK_F7 || w == VK_F8)) {   // like Ctrl+F7 / Ctrl+F8: previous / next preset (0.37)
        Notify(w == VK_F8 ? phosphor::kEventPresetNext : phosphor::kEventPresetPrev);
        return 0;
    }
    if (m == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR cmd, int) {
    g_layer = wcsstr(cmd, L"--layer") != nullptr;
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    char selfA[MAX_PATH];
    WideCharToMultiByte(CP_UTF8, 0, self, -1, selfA, MAX_PATH, nullptr, nullptr);
    g_log = selfA;
    g_log = g_log.substr(0, g_log.find_last_of("\\/")) + "\\fakegame.log";

    std::wstring dll = L"vulkan-1.dll";
    if (const wchar_t* d = wcsstr(cmd, L"--dll ")) {
        dll = d + 6;
        dll = dll.substr(0, dll.find(L' '));
    }
    LoadLibraryW(dll.c_str());
    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = inst;
    wc.hbrBackground = CreateSolidBrush(RGB(10, 60, 30));
    wc.lpszClassName = L"FakeGame";
    RegisterClassW(&wc);
    HWND w = CreateWindowW(L"FakeGame", L"Conker: Live & Reloaded", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 900, 600,
                           nullptr, nullptr, inst, nullptr);
    if (g_layer) {
        g_status = phosphor::OpenStatusBlock(phosphor::kApiVulkan);
        Notify(phosphor::kEventStarted);
        SetTimer(w, 1, 16, nullptr);     // frames
        SetTimer(w, 2, 1000, nullptr);   // once-a-second tick, like the layer
        Log("started with layer");
    }
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
