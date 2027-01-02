#pragma once
// Finding the running game. Everything here runs on demand (app opened, app activated, another window came to
// the front, the layer reported in, or the program in front is still starting).

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "game_filter.h"

namespace phosphor {

struct ProcInfo {
    DWORD pid = 0;
    HWND window = nullptr;
    std::wstring title;          // window title
    std::wstring path;           // exe path exactly as the Vulkan loader sees it (falls back to the image path)
    bool readable = false;       // modules readable; false for games run as administrator or protected
    bool vulkan = false;         // vulkan-1.dll loaded
    bool d3d12 = false;          // d3d12.dll loaded
    bool d3d11 = false;          // d3d11.dll loaded
    bool d3d10 = false;          // d3d10.dll or d3d10_1.dll loaded
    bool opengl = false;         // opengl32.dll loaded
    // Graphics drivers load only while their API is in use (the Vulkan loader frees them with the last VkInstance,
    // OpenGL loads them with the first pixel format), so they tell an API in use from one merely linked. NVIDIA's
    // driver shows Vulkan and OpenGL games through a DXGI swap chain, which loads d3d12.dll into them too.
    bool vulkanDriver = false;   // a Vulkan driver is loaded (NVIDIA nvoglv, AMD amdvlk, Intel igvk, Mesa vulkan_*)
    bool openglDriver = false;   // an OpenGL driver is loaded (NVIDIA nvoglv, AMD atio*, Intel ig*icd*)
    bool d3d9 = false;           // d3d9.dll loaded
    bool legacy = false;         // d3d8.dll or ddraw.dll loaded (DirectX 8 and older)
    bool wrapper = false;        // a DirectX DLL from outside Windows' folder: DXVK, dgVoodoo2 or similar
    bool dxModule = false;       // Phosphor's Direct3D/OpenGL module (phosphor_dx.dll or phosphor_dx32.dll) is already in the game
    bool is32bit = false;
    bool fullscreen = false;     // window covers its whole monitor
    bool small = false;          // only a window smaller than AppSized() was found: a game only if Phosphor is on for it
    uint64_t created = 0;        // process start, FILETIME
    std::wstring core;           // 0.38: the libretro core RetroArch has loaded ("genesis_plus_gx"), or empty
    std::wstring antiCheat;      // anti-cheat found, or empty
    GameEvidence evidence = GameEvidence::None;   // signs of a game (game_filter.h)
};

// Looks at one process. window may be null. Returns false if the process is gone or can't be opened at all.
bool InspectProcess(DWORD pid, HWND window, ProcInfo& out);

// Processes with a visible top-level app window (one per process), except Phosphor itself. Callers rank them (Score).
std::vector<ProcInfo> ListWindowProcesses();

// True for programs that are never games (game_filter.h): the person's "Not a game" list, the built-in list (Windows
// apps, browsers, launchers, chat, tools, office apps) and programs in the Windows folder. exePath may be a bare name.
bool IsIgnoredProcess(const std::wstring& exePath);
// The person's "Not a game" list, phosphor.ini [app] not_games ("a.exe, b.exe").
void SetNotGameList(const std::wstring& list);

// OLEDTextFix, an OLED text-fringing fix that redraws a copy of the whole screen over it. Its color shift softens
// the CRT mask and scanlines when it draws over a windowed game (it pauses for fullscreen ones).
bool IsScreenTextFix(const std::wstring& exeName);
bool ScreenTextFixRunning();   // checks the process list at most every 10 seconds
// The one-line note for the game card; empty when it isn't running or the game is fullscreen.
std::wstring ScreenTextFixNote(bool running, bool gameFullscreen);

// A window that is a plausible game window (visible, top-level, not a tool window, not cloaked, not tiny).
bool IsAppWindow(HWND w);
// Big enough for a game nobody has said is one (320 x 200, or minimized). A listed game may be smaller.
bool AppSized(HWND w);
// The process's app window, a big enough one first.
HWND MainWindowOf(DWORD pid);

}  // namespace phosphor
