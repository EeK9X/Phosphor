// Test stand-in for a Vulkan game, used to check the Phosphor app under Wine without a GPU.
//   fakegame.exe            a window that loads vulkan-1.dll (a Vulkan game without the layer)
//   fakegame.exe --dll NAME a window that loads NAME instead (for example d3d8.dll: an old DirectX game)
//   fakegame.exe --layer    also behaves like the layer: status block, messages to the app, reads the control block
//                           (F10: like Ctrl+F10; F7 / F8: like the previous / next preset shortcuts;
//                           F9: like Ctrl+=)
//   fakegame.exe --core A --core2 B   like RetroArch (0.38): also loads core DLL A, titles the window "RetroArch A 1.0",
//                           and F6 swaps to core B (unloads one, loads the other, retitles), as loading other content does
//   fakegame.exe --layer --hdr   says its HDR output is waiting while Phosphor's HDR switch is on, so Phosphor turns
//                           Windows HDR on (0.44)
//   fakegame.exe --layer --cant-draw   says its filter never draws
//   fakegame.exe --layer --one-picture   shows one picture the filter isn't on, then nothing Phosphor sees
//   fakegame.exe --layer --before-update   a game still open from before an update, with 0.44's filter in it: keeps that
//                           version's control block alive and logs "old block changed" if the app writes to it
// With --layer it appends every settings change it receives to fakegame.log next to itself.

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "../src/common/control.h"
#include "../src/layer/status.h"

namespace {

bool g_layer = false;
bool g_hdr = false;     // --hdr
bool g_cantDraw = false;
bool g_onePicture = false;
bool g_hdrOn = true;    // the HDR switch in the settings Phosphor sent last
phosphor::StatusBlock* g_status = nullptr;
phosphor::ControlBlock* g_control = nullptr;
uint32_t g_generation = 0;
phosphor::ControlBlock* g_oldBlock = nullptr;   // --before-update
uint64_t g_frames = 0;
bool g_on = true;
int g_mask = 1;
std::string g_log;
std::wstring g_cores[2];
HMODULE g_core = nullptr;
int g_coreIndex = 0;

std::wstring Arg(const wchar_t* cmd, const wchar_t* name) {
    const wchar_t* d = wcsstr(cmd, name);
    if (!d) return {};
    std::wstring v = d + wcslen(name);
    return v.substr(0, v.find(L' '));
}

void LoadCore(HWND w, int index) {
    if (g_cores[index].empty()) return;
    if (g_core) FreeLibrary(g_core);
    g_core = LoadLibraryW(g_cores[index].c_str());
    g_coreIndex = index;
    std::wstring name = g_cores[index].substr(0, g_cores[index].find(L"_libretro"));
    SetWindowTextW(w, (L"RetroArch " + name + L" 1.0").c_str());
}

void Log(const char* text) {
    FILE* f = std::fopen(g_log.c_str(), "a");
    if (!f) return;
    std::fprintf(f, "%s\n", text);
    std::fclose(f);
}

void Notify(int event) {
    if (!g_control) {
        HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, phosphor::ControlName().c_str());
        if (h) {
            g_control = (phosphor::ControlBlock*)MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(phosphor::ControlBlock));
            // The handle stays open, as in the real module (runtime.cpp's TryOpenControl): a Phosphor opened again after a
            // crash then uses the same block.
            if (g_control) g_generation = g_control->generation;
        }
    }
    if (g_control && g_control->guiWindow)
        PostMessageW((HWND)(uintptr_t)g_control->guiWindow, phosphor::kMsgGameEvent, GetCurrentProcessId(), event);
}

void Frame() {
    ++g_frames;
    if (g_oldBlock && (g_oldBlock->guiWindow || g_oldBlock->generation)) {
        Log("old block changed");
        g_oldBlock = nullptr;
    }
    if (g_control && g_control->generation != g_generation) {
        g_generation = g_control->generation;
        char buf[512];
        const auto& s = g_control->settings;
        std::snprintf(buf, sizeof(buf), "exe=%s enabled=%u lines=%d decimate=%u mask=%d scan=%.2f maskStr=%.2f blur=%.2f bright=%.2f",
                      g_control->exe, s.enabled, s.sourceLines, s.decimateX, s.mask, s.scanStrength, s.maskStrength,
                      s.blur, s.brightness);
        Log(buf);
        g_hdrOn = s.hdrOutput != 0;
        if (std::strcmp(g_control->exe, "conker.exe") == 0) {
            g_on = s.enabled != 0;
            g_mask = s.mask;
        }
    }
    phosphor::WriteStatus(g_status, g_on, g_on ? 0.42f : -1.0f, 480, g_frames, g_on, g_mask, g_cantDraw ? phosphor::kOutputCantDraw : g_onePicture ? 0 : 1,
                          g_hdr && g_hdrOn ? phosphor::kHdrWaiting : phosphor::kHdrOff);
}

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER) {
        if (w == 1) Frame();
        if (w == 2 && !g_oldBlock) Notify(phosphor::kEventTick);
        return 0;
    }
    if (m == WM_KEYDOWN && w == VK_F6) {   // other content: RetroArch swaps its core
        LoadCore(h, 1 - g_coreIndex);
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
    if (m == WM_KEYDOWN && w == VK_F9) {   // like Ctrl+=: one line more (0.56)
        Notify(phosphor::LinesEvent(1));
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
    g_hdr = wcsstr(cmd, L"--hdr") != nullptr;
    g_cantDraw = wcsstr(cmd, L"--cant-draw") != nullptr;
    g_onePicture = wcsstr(cmd, L"--one-picture") != nullptr;
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    char selfA[MAX_PATH];
    WideCharToMultiByte(CP_UTF8, 0, self, -1, selfA, MAX_PATH, nullptr, nullptr);
    g_log = selfA;
    g_log = g_log.substr(0, g_log.find_last_of("\\/")) + "\\fakegame.log";

    std::wstring dll = L"vulkan-1.dll";
    if (wcsstr(cmd, L"--dll ")) dll = Arg(cmd, L"--dll ");
    g_cores[0] = Arg(cmd, L"--core ");
    g_cores[1] = Arg(cmd, L"--core2 ");
    LoadLibraryW(dll.c_str());
    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = inst;
    wc.hbrBackground = CreateSolidBrush(RGB(10, 60, 30));
    wc.lpszClassName = L"FakeGame";
    RegisterClassW(&wc);
    HWND w = CreateWindowW(L"FakeGame", L"Conker: Live & Reloaded", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 900, 600,
                           nullptr, nullptr, inst, nullptr);
    LoadCore(w, 0);
    if (g_layer) {
        g_status = phosphor::OpenStatusBlock(phosphor::kApiVulkan, GetCurrentProcessId());
        if (wcsstr(cmd, L"--before-update")) {
            HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(phosphor::ControlBlock), L"Local\\PhosphorControl");
            g_oldBlock = (phosphor::ControlBlock*)MapViewOfFile(h, FILE_MAP_WRITE, 0, 0, sizeof(phosphor::ControlBlock));
            g_oldBlock->magic = phosphor::kControlMagic;
            g_oldBlock->version = 13;
            g_status->version = 4;
            g_status->control = 0;
            g_on = false;   // Phosphor closed for the update
        } else {
            Notify(phosphor::kEventStarted);
        }
        if (g_onePicture) {
            Frame();
        } else {
            SetTimer(w, 1, 16, nullptr);     // frames
            SetTimer(w, 2, 1000, nullptr);   // once-a-second tick, like the layer
        }
        Log("started with layer");
    }
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
